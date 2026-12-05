#include "system/websocket_handler.h"

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "system/web_ui.h"
#include "update_mode.h"
#include "util/json_print.h"
#include "util/json_scan.h"
#include "util/list.h"
#include "util/redact.h"
#include "util/web_ui_http.h"
#include "util/ws_backpressure.h"
#include "util/ws_peer.h"
#include <errno.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

static const char* TAG = "websocket_handler";

// Payloads longer than this are logged as their size and their first characters only: writing a
// 3 KB chunk to the serial port takes a quarter of a second, during which the server does nothing
// else.
#define WS_LOG_PAYLOAD_MAX 512
#define WS_LOG_PAYLOAD_HEAD 96

/**
 * Log a frame's text. Anything that names the Wi-Fi password setting is logged by size only:
 * configList replies and configSet commands carry the password, and so can a console command
 * ("config set wifi_key ...") or its output. A frame with a JSON \u escape is treated the same,
 * since an escape can spell the name ("wifi\u005fkey").
 */
static void _log_payload(const char* what, const char* payload, size_t len) {
    if (payload == NULL) return;

    if (redact_mentions_secret(payload)) {
        ESP_LOGI(TAG, "%s: (%u bytes, not logged: may contain wifi_key)", what, (unsigned)len);
    } else if (len > WS_LOG_PAYLOAD_MAX) {
        ESP_LOGI(TAG, "%s: (%u bytes) %.*s...", what, (unsigned)len, WS_LOG_PAYLOAD_HEAD, payload);
    } else {
        ESP_LOGI(TAG, "%s: %s", what, payload);
    }
}

static list_t _cmd_list = LIST_DEFAULT();

// Connected clients. Only ever touched on the httpd task (open/close callbacks, request
// handlers and queued broadcast work), so it needs no locking of its own.
static list_t _client_list = LIST_DEFAULT();

// Running server, used to queue broadcasts onto the httpd task. Guarded by _server_lock so a
// broadcast can never be queued on a server that is being stopped.
static httpd_handle_t _server = NULL;
static SemaphoreHandle_t _server_lock = NULL;

// Broadcast jobs waiting to run on the httpd task. Readings are coalesced (at most one pending)
// and the total is capped, so a busy or stalled httpd task cannot accumulate a backlog.
#define WS_BROADCAST_MAX_PENDING 8
static uint8_t _pending_jobs = 0;
static bool _readings_pending = false;

// Next connection's clientList id. Only the httpd task opens connections.
static uint32_t _next_client_id = 1;

// Number of clients subscribed to readings. Written on the httpd task, read by the main loop to
// decide whether to build a readings frame at all.
static volatile int _readings_subscribers = 0;

// Samples turned down by websocket_readings_wanted or websocket_broadcast while someone was
// subscribed. Only the main loop writes it.
static volatile uint32_t _readings_skipped = 0;

// TCP keepalive: detect peers that vanished without closing (sleeping phone, WiFi drop) in
// about KEEPIDLE + KEEPINTVL * KEEPCNT seconds, so their slot is freed.
#define WS_KEEPALIVE_IDLE_S 10
#define WS_KEEPALIVE_INTERVAL_S 5
#define WS_KEEPALIVE_COUNT 3

// How long a client's send buffer may stay continuously full (EAGAIN) before we treat the
// peer as stalled and close its session. Must outlast normal 2.4 GHz Wi-Fi retransmissions
// (~1.5 s RTO) and BLE scan coexistence pauses without blocking the httpd task.
#define WS_CLIENT_STALL_TIMEOUT_MS 5000

// Maximum time to wait to finish the tail of a partially written WebSocket frame (0 < sent <
// total) so framing is preserved across brief buffer backpressure while keeping httpd bounded.
#define WS_PARTIAL_SEND_TIMEOUT_MS 350

typedef struct {
    char* payload;
    size_t len;
    int broadcast_flags;
} ws_broadcast_job_t;

static void _lock(void) {
    if (_server_lock == NULL) _server_lock = xSemaphoreCreateMutex();
    xSemaphoreTake(_server_lock, portMAX_DELAY);
}

static void _unlock(void) {
    xSemaphoreGive(_server_lock);
}

void websocket_server_started(httpd_handle_t server) {
    _lock();
    _server = server;
    _pending_jobs = 0;
    _readings_pending = false;
    _unlock();
}

void websocket_server_stopping(void) {
    _lock();
    _server = NULL;
    _unlock();
}

bool _is_websocket(websocket_client_t* client) {
    return httpd_ws_get_fd_info(client->server, client->fd) == HTTPD_WS_CLIENT_WEBSOCKET;
}

esp_err_t websocket_send_to_client(websocket_client_t* client, const char* msg) {
    if (!_is_websocket(client)) {
        return ESP_ERR_HTTPD_INVALID_REQ;
    }

    httpd_ws_frame_t ws_pkt;
    memset(&ws_pkt, 0, sizeof(httpd_ws_frame_t));
    ws_pkt.payload = (uint8_t*)msg;
    ws_pkt.len = strlen(msg);
    ws_pkt.type = HTTPD_WS_TYPE_TEXT;
    ws_pkt.final = true;

    return httpd_ws_send_frame_async(client->server, client->fd, &ws_pkt);
}

/**
 * Free internal heap, measured as getState's freeHeap.
 */
static size_t _free_heap(void) {
    return heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

/**
 * True if lwIP would report the socket writable: its unacknowledged data is under the send
 * low-water marks (TCP_SNDLOWAT bytes free, fewer than TCP_SNDQUEUELOWAT segments). Never waits.
 */
static bool _socket_writable(int fd) {
    fd_set wfds;
    FD_ZERO(&wfds);
    FD_SET(fd, &wfds);
    struct timeval tv = {0, 0};
    return select(fd + 1, NULL, &wfds, NULL, &tv) > 0;
}

/**
 * The client could not take a frame just now. Disconnect it once that has lasted
 * WS_CLIENT_STALL_TIMEOUT_MS without a frame going out whole. Returns ESP_FAIL if it was closed.
 */
static esp_err_t _note_stall(websocket_client_t* client) {
    int64_t now_ms = esp_timer_get_time() / 1000;
    if (!ws_stall_expired(&client->stall_since_ms, now_ms, WS_CLIENT_STALL_TIMEOUT_MS)) {
        return ESP_OK;
    }
    ESP_LOGW(
        TAG,
        "Client fd %d stalled for %lld ms, disconnecting",
        client->fd,
        (long long)(now_ms - client->stall_since_ms)
    );
    httpd_sess_trigger_close(client->server, client->fd);
    return ESP_FAIL;
}

/**
 * Send one complete text frame without blocking the httpd task on a dead reader.
 *
 * - If the whole frame fits at once, clear any stall timer and return.
 * - If the send buffer is temporarily full (0 bytes written / EAGAIN), drop this broadcast
 *   frame cleanly and return ESP_ERR_TIMEOUT: framing is still intact, and Wi-Fi/BLE
 *   coexistence or a single TCP retransmit (~1.5 s) will drain shortly. Only disconnect if the
 *   buffer stays full continuously for WS_CLIENT_STALL_TIMEOUT_MS.
 * - If lwIP accepted part of the frame (0 < sent < total), finish writing the remaining
 *   bytes within WS_PARTIAL_SEND_TIMEOUT_MS so the WebSocket stream is never left half-framed;
 *   disconnect only if the peer still cannot take those remaining bytes.
 */
static esp_err_t _send_frame_nonblocking(websocket_client_t* client, const char* payload, size_t len) {
    uint8_t header[4];
    size_t header_len;

    header[0] = 0x80 | HTTPD_WS_TYPE_TEXT; // FIN + text
    if (len <= 125) {
        header[1] = len;
        header_len = 2;
    } else if (len <= 0xFFFF) {
        header[1] = 126;
        header[2] = (len >> 8) & 0xFF;
        header[3] = len & 0xFF;
        header_len = 4;
    } else {
        return ESP_ERR_INVALID_SIZE;
    }

    size_t total = header_len + len;
    char* frame = malloc(total);
    if (frame == NULL) return ESP_ERR_NO_MEM;

    memcpy(frame, header, header_len);
    memcpy(frame + header_len, payload, len);

    int sent = httpd_socket_send(client->server, client->fd, frame, total, MSG_DONTWAIT);

    if (sent == (int)total) {
        free(frame);
        client->stall_since_ms = 0;
        return ESP_OK;
    }

    if (sent == HTTPD_SOCK_ERR_TIMEOUT || sent == 0) {
        free(frame);
        return _note_stall(client) == ESP_OK ? ESP_ERR_TIMEOUT : ESP_FAIL;
    }

    if (sent > 0) {
        size_t offset = (size_t)sent;
        int64_t deadline_us = esp_timer_get_time() + (WS_PARTIAL_SEND_TIMEOUT_MS * 1000LL);
        while (offset < total) {
            int64_t rem_us = deadline_us - esp_timer_get_time();
            if (rem_us <= 0) break;

            fd_set wfds;
            FD_ZERO(&wfds);
            FD_SET(client->fd, &wfds);
            struct timeval tv = {
                .tv_sec = (time_t)(rem_us / 1000000LL),
                .tv_usec = (suseconds_t)(rem_us % 1000000LL),
            };
            int ready = select(client->fd + 1, NULL, &wfds, NULL, &tv);
            if (ready < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (ready == 0) break;

            int n = httpd_socket_send(
                client->server, client->fd, frame + offset, total - offset, MSG_DONTWAIT
            );
            if (n > 0) {
                offset += (size_t)n;
            } else if (n != HTTPD_SOCK_ERR_TIMEOUT) {
                break;
            }
        }
        free(frame);
        if (offset == total) {
            client->stall_since_ms = 0;
            return ESP_OK;
        }
        ESP_LOGW(
            TAG,
            "Client fd %d not keeping up (partial send %u/%u), disconnecting",
            client->fd,
            (unsigned)offset,
            (unsigned)total
        );
        httpd_sess_trigger_close(client->server, client->fd);
        return ESP_FAIL;
    }

    free(frame);
    ESP_LOGW(TAG, "Client fd %d send failed (%d), disconnecting", client->fd, sent);
    httpd_sess_trigger_close(client->server, client->fd);
    return ESP_FAIL;
}

void websocket_client_set_readings(websocket_client_t* client, bool enable, uint16_t interval_ms) {
    if (client == NULL) return;

    bool was = (client->broadcast_flags & WS_BROADCAST_READINGS) != 0;

    if (enable) {
        client->broadcast_flags |= WS_BROADCAST_READINGS;
        client->readings_interval_ms = interval_ms;
        client->readings_next_ms = 0; // first frame goes out with the next sample
        if (!was) _readings_subscribers++;
    } else {
        client->broadcast_flags &= ~WS_BROADCAST_READINGS;
        if (was && _readings_subscribers > 0) _readings_subscribers--;
    }
}

bool websocket_readings_wanted(void) {
    if (_readings_subscribers <= 0) return false;

    // Skip building a frame while the previous one is still queued (it would be dropped anyway),
    // or while memory is short: then the frame itself, and every copy the network stack would
    // keep of it, are not made. Unlocked read of a bool; at worst one sample is skipped or built
    // in vain.
    if (_readings_pending || _free_heap() < WS_READINGS_MIN_FREE_HEAP) {
        _readings_skipped++;
        return false;
    }
    return true;
}

uint32_t websocket_readings_skipped(void) {
    return _readings_skipped;
}

/**
 * Per-client readings pacing. Readings jobs are produced once per control-loop sample; each
 * client only gets the ones that keep it at its requested rate. The schedule advances by the
 * interval (not "now + interval"), so the average rate matches the request even though samples
 * arrive on a coarser grid; after a gap (dropped jobs, busy httpd) it restarts instead of
 * bursting to catch up.
 */
static bool _readings_due(websocket_client_t* client, int64_t now_ms) {
    if (client->readings_interval_ms == 0) return true;
    if (now_ms < client->readings_next_ms) return false;

    int64_t next = client->readings_next_ms + client->readings_interval_ms;
    if (next <= now_ms) next = now_ms + client->readings_interval_ms;
    client->readings_next_ms = next;
    return true;
}

/**
 * Runs on the httpd task: fan a serialized broadcast out to every subscribed client.
 */
static void _broadcast_work(void* arg) {
    ws_broadcast_job_t* job = (ws_broadcast_job_t*)arg;
    bool readings = (job->broadcast_flags & WS_BROADCAST_READINGS) != 0;
    int64_t now_ms = esp_timer_get_time() / 1000;

    websocket_client_t* client = NULL;
    list_foreach(_client_list, client) {
        if (!(client->broadcast_flags & job->broadcast_flags) || !_is_websocket(client)) continue;

        if (!readings) {
            // Events and status are never held back; they are lost only if the send buffer is
            // full, which the readings check below keeps rare.
            if (_send_frame_nonblocking(client, job->payload, job->len) == ESP_ERR_TIMEOUT) {
                ESP_LOGW(TAG, "Client fd %d send buffer full, broadcast dropped", client->fd);
            }
            continue;
        }

        if (!_readings_due(client, now_ms)) continue;

        // Each frame sent stays in the network stack until the client acknowledges it, so a
        // client that falls behind gets no more readings until it has caught up (doc/WebSocket.md,
        // "Memory and dropped readings").
        switch (ws_readings_verdict(_free_heap(), _socket_writable(client->fd))) {
        case WS_READINGS_SEND:
            if (_send_frame_nonblocking(client, job->payload, job->len) != ESP_OK) {
                client->readings_dropped++;
            }
            break;
        case WS_READINGS_DROP_BACKLOG:
            client->readings_dropped++;
            _note_stall(client);
            break;
        default:
            client->readings_dropped++;
            break;
        }
    }

    _lock();
    if (_pending_jobs > 0) _pending_jobs--;
    if (job->broadcast_flags & WS_BROADCAST_READINGS) _readings_pending = false;
    _unlock();

    cJSON_free(job->payload);
    free(job);
}

/**
 * Queue a broadcast. Safe to call from any task and never blocks on the network: the actual
 * sends happen on the httpd task. Readings are dropped while a previous readings broadcast is
 * still pending (they are superseded by the next one anyway).
 */
esp_err_t websocket_broadcast(cJSON* root, int broadcast_flags) {
    bool readings = (broadcast_flags & WS_BROADCAST_READINGS) != 0;

    _lock();
    bool skip = _server == NULL || _pending_jobs >= WS_BROADCAST_MAX_PENDING ||
                (readings && _readings_pending);
    _unlock();
    if (skip) {
        if (readings && _server != NULL) _readings_skipped++;
        return ESP_OK;
    }

    char* str = cJSON_PrintUnformatted(root);
    if (str == NULL) {
        return ESP_ERR_NO_MEM;
    }

    if (!cJSON_HasObjectItem(root, "readings")) {
        ESP_LOGD(TAG, "Broadcasting: %s", str);
    }

    ws_broadcast_job_t* job = malloc(sizeof(ws_broadcast_job_t));
    if (job == NULL) {
        cJSON_free(str);
        return ESP_ERR_NO_MEM;
    }

    job->payload = str;
    job->len = strlen(str);
    job->broadcast_flags = broadcast_flags;

    esp_err_t err = ESP_FAIL;

    _lock();
    if (_server != NULL) {
        err = httpd_queue_work(_server, _broadcast_work, job);
        if (err == ESP_OK) {
            _pending_jobs++;
            if (readings) _readings_pending = true;
        }
    }
    _unlock();

    if (err != ESP_OK) {
        cJSON_free(str);
        free(job);
    }

    return ESP_OK;
}

int websocket_client_count(void) {
    int count = 0;
    websocket_client_t* client = NULL;
    list_foreach(_client_list, client) {
        if (_is_websocket(client)) count++;
    }
    return count;
}

int websocket_readings_subscriber_count(void) {
    return _readings_subscribers;
}

static bool _add_client(cJSON* array, const websocket_client_t* client, bool self, int64_t now_ms) {
    cJSON* entry = cJSON_CreateObject();
    if (entry == NULL) return false;
    bool readings = (client->broadcast_flags & WS_BROADCAST_READINGS) != 0;
    // The rate asked for, to 0.1 Hz; 0 when not subscribed.
    double hz = readings && client->readings_interval_ms > 0
                    ? (double)(int)(10000.0 / client->readings_interval_ms + 0.5) / 10.0
                    : 0;

    bool ok = cJSON_AddNumberToObject(entry, "id", client->id) != NULL &&
              (!self || cJSON_AddBoolToObject(entry, "you", true) != NULL) &&
              cJSON_AddStringToObject(entry, "ip", client->peer) != NULL &&
              cJSON_AddNumberToObject(entry, "port", client->port) != NULL &&
              cJSON_AddNumberToObject(entry, "connectedMs", now_ms - client->connected_ms) != NULL &&
              cJSON_AddNumberToObject(entry, "readingsHz", hz) != NULL &&
              cJSON_AddBoolToObject(
                  entry, "events", (client->broadcast_flags & WS_BROADCAST_EVENTS) != 0
              ) != NULL &&
              cJSON_AddNumberToObject(entry, "readingsDropped", client->readings_dropped) != NULL &&
              (client->last_command_ms == 0 ||
               cJSON_AddNumberToObject(
                   entry, "lastCommandAgoMs", now_ms - client->last_command_ms
               ) != NULL);
    if (!ok || !cJSON_AddItemToArray(array, entry)) {
        cJSON_Delete(entry);
        return false;
    }
    return true;
}

bool websocket_add_client_list(cJSON* array, const websocket_client_t* self) {
    int64_t now_ms = esp_timer_get_time() / 1000;
    websocket_client_t* client = NULL;
    list_foreach(_client_list, client) {
        if (!_is_websocket(client)) continue;
        if (!_add_client(array, client, client == self, now_ms)) return false;
    }
    return true;
}

static void _json_add_error(cJSON* root, const char* error) {
    const char* err_key = "error";
    if (root == NULL || !cJSON_IsObject(root)) {
        ESP_LOGW(TAG, "Attempt to add error to non-object: %s", error);
        return;
    }

    cJSON* err_obj = cJSON_GetObjectItem(root, err_key);

    if (err_obj == NULL) {
        cJSON_AddStringToObject(root, err_key, error);
        return;
    }

    if (!cJSON_IsArray(err_obj)) {
        cJSON* err_array = cJSON_CreateArray();
        cJSON_ReplaceItemViaPointer(root, err_obj, err_array);
        cJSON_AddItemToArray(err_array, err_obj);
    }

    cJSON* err_item = cJSON_CreateString(error);
    cJSON_AddItemToArray(err_obj, err_item);
}

void websocket_add_error(cJSON* response, const char* message, const char* code) {
    _json_add_error(response, message);
    // Keep the first code if several errors pile up in one response.
    if (code != NULL && cJSON_IsObject(response) && !cJSON_HasObjectItem(response, "code")) {
        cJSON_AddStringToObject(response, "code", code);
    }
}

static const char* _command_err_code(command_err_t err) {
    switch (err) {
    case CMD_FAIL: return "failed";
    case CMD_ARG_ERR: return "invalid_argument";
    case CMD_SUBCOMMAND_NOT_FOUND: return "subcommand_not_found";
    case CMD_SUBCOMMAND_REQUIRED: return "subcommand_required";
    case CMD_NOT_FOUND: return "not_found";
    default: return "error";
    }
}

void websocket_register_command(const websocket_command_t* command) {
    list_node_t* node = list_add(&_cmd_list, command);
    if (node == NULL) {
        ESP_LOGE(TAG, "Command registration failed, NO MEM!");
    } else {
        ESP_LOGD(TAG, "* Command: %s", command->command);
    }
}

void websocket_run_command(
    const char* command, cJSON* data, cJSON* response, websocket_client_t* client
) {
    ESP_LOGD(TAG, "Running command: %s", command);

    websocket_command_t* cmd = NULL;
    list_foreach(_cmd_list, cmd) {
        ESP_LOGD(TAG, "Checking %s", cmd->command);
        if (!strcmp(command, cmd->command)) {
            command_err_t err;
            if (cmd->during_update) {
                err = cmd->func(data, response, client);
            } else if (!update_mode_try_work()) {
                websocket_add_error(response, "Firmware update in progress", "busy");
                return;
            } else {
                err = cmd->func(data, response, client);
                update_mode_end_work();
            }
            if (err != CMD_OK) {
                cJSON_AddNumberToObject(response, "errno", err);
                if (!cJSON_HasObjectItem(response, "code")) {
                    cJSON_AddStringToObject(response, "code", _command_err_code(err));
                }
            }
            return;
        }
    }

    websocket_add_error(response, "NOT IMPLEMENTED", "unknown_command");
}

void websocket_run_commands(cJSON* commands, cJSON* response, websocket_client_t* client) {
    cJSON* el = NULL;
    char* key = NULL;

    cJSON_ArrayForEach(el, commands) {
        key = el->string;

        if (key != NULL) {
            cJSON* nonce = cJSON_GetObjectItem(el, "nonce");
            cJSON* cmd_rsp = cJSON_CreateObject();

            // A command that could not report its result, or whose reply the client could not
            // match to its request, is not run at all.
            if (cmd_rsp == NULL || (nonce != NULL && cJSON_AddNumberToObject(
                                                         cmd_rsp, "nonce", nonce->valueint
                                                     ) == NULL)) {
                cJSON_Delete(cmd_rsp);
                websocket_add_error(response, "Out of memory", "no_memory");
                continue;
            }

            websocket_run_command(key, el, cmd_rsp, client);

            if (cJSON_GetArraySize(cmd_rsp) == 0) {
                cJSON_Delete(cmd_rsp);
            } else if (!cJSON_AddItemToObject(response, key, cmd_rsp)) {
                // The command ran but its result cannot be sent.
                ESP_LOGE(TAG, "Out of memory: dropped the reply to %s", key);
                cJSON_Delete(cmd_rsp);
            }
        }
    }
}

esp_err_t websocket_open_fd(httpd_handle_t hd, int sockfd) {
    // The server's socket is IPv6 and takes IPv4 too: an IPv4 peer comes as ::ffff:a.b.c.d.
    char ipstr[INET6_ADDRSTRLEN] = "";
    uint16_t port = 0;
    struct sockaddr_storage addr;
    socklen_t addr_size = sizeof(addr);
    if (getpeername(sockfd, (struct sockaddr*)&addr, &addr_size) == 0) {
        if (addr.ss_family == AF_INET6) {
            struct sockaddr_in6* in6 = (struct sockaddr_in6*)&addr;
            if (!ws_peer_ipv4_text(in6->sin6_addr.s6_addr, ipstr, sizeof(ipstr))) {
                inet_ntop(AF_INET6, &in6->sin6_addr, ipstr, sizeof(ipstr));
            }
            port = ntohs(in6->sin6_port);
        } else if (addr.ss_family == AF_INET) {
            struct sockaddr_in* in4 = (struct sockaddr_in*)&addr;
            inet_ntop(AF_INET, &in4->sin_addr, ipstr, sizeof(ipstr));
            port = ntohs(in4->sin_port);
        }
    }

    ESP_LOGI(TAG, "websocket_open_fd(hd: %p, sockfd: %d) => IP: %s", hd, sockfd, ipstr);

    int keepalive = 1, idle = WS_KEEPALIVE_IDLE_S, interval = WS_KEEPALIVE_INTERVAL_S,
        count = WS_KEEPALIVE_COUNT, nodelay = 1;
    setsockopt(sockfd, SOL_SOCKET, SO_KEEPALIVE, &keepalive, sizeof(keepalive));
    setsockopt(sockfd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
    setsockopt(sockfd, IPPROTO_TCP, TCP_KEEPINTVL, &interval, sizeof(interval));
    setsockopt(sockfd, IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof(count));
    setsockopt(sockfd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));

    websocket_client_t* client = malloc(sizeof(websocket_client_t));
    if (client == NULL) {
        ESP_LOGE(TAG, "websocket_open_fd: out of memory");
        return ESP_ERR_NO_MEM;
    }
    client->fd = sockfd;
    client->server = hd;
    client->broadcast_flags = 0;
    client->stall_since_ms = 0;
    client->readings_interval_ms = 0;
    client->readings_next_ms = 0;
    client->readings_dropped = 0;
    client->id = _next_client_id++;
    strlcpy(client->peer, ipstr, sizeof(client->peer));
    client->port = port;
    client->connected_ms = esp_timer_get_time() / 1000;
    client->last_command_ms = 0;
    list_add(&_client_list, client);
    // Let ESP-IDF handle cleanup of client context on socket close:
    httpd_sess_set_ctx(hd, sockfd, client, free);
    return ESP_OK;
}

void websocket_close_fd(httpd_handle_t hd, int sockfd) {
    ESP_LOGI(TAG, "websocket_close_fd(hd: %p, sockfd: %d)", hd, sockfd);
    websocket_client_t* client = NULL;
    list_foreach(_client_list, client) {
        if (client->fd == sockfd) {
            websocket_client_set_readings(client, false, 0);
            list_remove(&_client_list, client);
            break;
        }
    }

    // When a close_fn is installed, esp_http_server does NOT close the socket itself (see
    // httpd_sess_delete); without this every finished session leaked an lwIP socket until
    // accept() failed with ENFILE and the server stopped responding.
    close(sockfd);
}

esp_err_t websocket_handler(httpd_req_t* req) {
    if (req->method == HTTP_GET) {
        // A GET here is either the upgrade or a browser opening the device's address. Checked
        // against ESP-IDF 4.4.6 (re-check on an IDF upgrade):
        //  - httpd_uri.c 310-327: an upgrade's handshake is answered and ws_handshake_done set,
        //    then this handler is still called, with GET (5.4 the same; 6.1 returns before it).
        //  - httpd_parse.c 665 and 749-776: frames on an upgraded connection come here with
        //    method 0 (HTTP_DELETE), never GET.
        //  - httpd_ws.c 519-528: httpd_ws_get_fd_info is WEBSOCKET once the handshake is done.
        // So a GET on a connection that is not a WebSocket is a plain request: send the web UI
        // page (doc/WebUI.md). It used to get no answer at all.
        bool upgraded = httpd_ws_get_fd_info(req->handle, httpd_req_to_sockfd(req)) ==
                        HTTPD_WS_CLIENT_WEBSOCKET;
        if (web_ui_route(true, upgraded) == WEB_UI_ROUTE_PAGE) return web_ui_send_page(req);
        ESP_LOGD(TAG, "This was the handshake.");
        return ESP_OK;
    }

    httpd_ws_frame_t ws_pkt;
    uint8_t* buf = NULL;
    memset(&ws_pkt, 0, sizeof(httpd_ws_frame_t));
    ws_pkt.type = HTTPD_WS_TYPE_TEXT;

    // Calculate frame length:
    esp_err_t ret = httpd_ws_recv_frame(req, &ws_pkt, 0);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "httpd_ws_recv_frame failed to get frame len: %s", esp_err_to_name(ret));
        return ret;
    }

    ESP_LOGD(TAG, "Got frame, length: %d", ws_pkt.len);
    if (ws_pkt.len > WS_MAX_INBOUND_FRAME) {
        // The payload is still unread on the socket, so the session cannot continue: say why,
        // then let httpd close it (a handler error closes the session).
        ESP_LOGW(
            TAG, "Inbound frame of %u bytes exceeds %u, closing session", (unsigned)ws_pkt.len,
            (unsigned)WS_MAX_INBOUND_FRAME
        );
        static const char too_large[] =
            "{\"error\":\"Frame too large\",\"code\":\"frame_too_large\"}";
        httpd_ws_frame_t err_pkt = {
            .final = true,
            .type = HTTPD_WS_TYPE_TEXT,
            .payload = (uint8_t*)too_large,
            .len = sizeof(too_large) - 1,
        };
        httpd_ws_send_frame(req, &err_pkt);
        return ESP_FAIL;
    }

    if (ws_pkt.len) {
        buf = calloc(1, ws_pkt.len + 1);
        if (buf == NULL) {
            ESP_LOGE(TAG, "Failed to calloc memory for buf");
            return ESP_ERR_NO_MEM;
        }

        // Actually receive frame:
        ws_pkt.payload = buf;
        ret = httpd_ws_recv_frame(req, &ws_pkt, ws_pkt.len);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "httpd_ws_recv_frame failed with %d", ret);
            goto cleanup;
        }

        ESP_LOGI(TAG, "Got packet type 0x%02x", ws_pkt.type);
    }

    if (ws_pkt.type == HTTPD_WS_TYPE_CLOSE) {
        ESP_LOGI(TAG, "Client requesting CLOSE");
    } else if (ws_pkt.type == HTTPD_WS_TYPE_PING) {
        ESP_LOGI(TAG, "Received PING message");
    } else if (ws_pkt.type == HTTPD_WS_TYPE_PONG) {
        ESP_LOGI(TAG, "Received PONG message");
    } else if (ws_pkt.type == HTTPD_WS_TYPE_TEXT) {
        _log_payload("data", (const char*)ws_pkt.payload, ws_pkt.len);
        httpd_ws_frame_t resp_pkt;
        memset(&resp_pkt, 0, sizeof(httpd_ws_frame_t));
        resp_pkt.type = HTTPD_WS_TYPE_TEXT;
        resp_pkt.final = true;

        // The parser recurses once per level of nesting and would overflow this task's stack long
        // before its own limit of 1000 levels, so a deeply nested frame is refused unparsed.
        bool too_deep =
            json_scan_depth((const char*)ws_pkt.payload, ws_pkt.len) > WS_MAX_JSON_DEPTH;
        cJSON* command = too_deep ? NULL : cJSON_Parse((char*)ws_pkt.payload);
        cJSON* response = cJSON_CreateObject();

        if (response == NULL) {
            // Nowhere to put a result: run nothing, and say so below.
        } else if (too_deep) {
            websocket_add_error(response, "JSON nested too deeply", "nesting_too_deep");
        } else if (command == NULL) {
            const char* where = cJSON_GetErrorPtr();
            websocket_add_error(response, where ? where : "Invalid JSON", "parse_error");
        } else {
            if (req->sess_ctx == NULL) {
                ESP_LOGE(TAG, "Request session context was NULL!");
            } else {
                ((websocket_client_t*)req->sess_ctx)->last_command_ms =
                    esp_timer_get_time() / 1000;
                websocket_run_commands(command, response, (websocket_client_t*)req->sess_ctx);
            }
        }

        if (response == NULL || cJSON_GetArraySize(response) > 0) {
            // Without the memory to build or print the reply (the larger ones need a few KB), say
            // so instead of sending nothing. The commands have run by now; only their results are
            // lost (doc/WebSocket.md, Memory).
            static const char no_memory[] = "{\"error\":\"Out of memory\",\"code\":\"no_memory\"}";
            char* text = response != NULL ? json_print_compact(response) : NULL;
            if (text == NULL) ESP_LOGE(TAG, "Out of memory printing a reply");

            resp_pkt.payload = (uint8_t*)(text != NULL ? text : no_memory);
            resp_pkt.len = strlen((const char*)resp_pkt.payload);

            _log_payload("Transmitting response", (const char*)resp_pkt.payload, resp_pkt.len);
            ret = httpd_ws_send_frame(req, &resp_pkt);
            cJSON_free(text);
        }

        if (command != NULL) cJSON_Delete(command);

        cJSON_Delete(response);

        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "Failed to send frame: %s", esp_err_to_name(ret));
        }
    }

cleanup:
    if (buf != NULL) free(buf);
    return ret;
}

esp_err_t websocket_connect_to_bridge(const char* address, int port) {
    return ESP_FAIL;
}
/* ---- Closing every session before a restart (api/system.c) ---- */

// Set on the httpd task once the sessions are closed.
static volatile bool _close_all_done = false;
// The server the closing job runs on.
static httpd_handle_t _server_for_close = NULL;

static void _close_all_done_work(void* arg) {
    _close_all_done = true;
}

static void _close_all_work(void* arg) {
    // A close frame first, if the socket takes it at once (1012: the server restarts), then the
    // session is closed, which sends the TCP FIN: the client sees the connection end at once,
    // instead of after a TCP timeout. Never waits for a peer.
    static const uint8_t close_frame[] = { 0x80 | HTTPD_WS_TYPE_CLOSE, 2, 0x03, 0xF4 };
    websocket_client_t* client = NULL;
    list_foreach(_client_list, client) {
        if (!_is_websocket(client)) continue;
        httpd_socket_send(
            client->server, client->fd, (const char*)close_frame, sizeof(close_frame), MSG_DONTWAIT
        );
        httpd_sess_trigger_close(client->server, client->fd);
    }
    // Queued behind the closes (httpd_sess_trigger_close queues each one as work), so it runs
    // after them.
    if (httpd_queue_work(_server_for_close, _close_all_done_work, NULL) != ESP_OK) {
        _close_all_done = true;
    }
}

bool websocket_close_all(uint32_t timeout_ms) {
    _lock();
    httpd_handle_t server = _server;
    _unlock();
    if (server == NULL) return true;

    _server_for_close = server;
    _close_all_done = false;
    if (httpd_queue_work(server, _close_all_work, NULL) != ESP_OK) return false;

    int64_t until_us = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    while (!_close_all_done) {
        if (esp_timer_get_time() >= until_us) return false;
        vTaskDelay(pdMS_TO_TICKS(10) > 0 ? pdMS_TO_TICKS(10) : 1);
    }
    return true;
}
