/**
 * The browser UI (doc/WebUI.md): one gzipped HTML page with its JS, CSS and SVG inlined, built
 * from web/ui by bin/pio/web_ui.py on every firmware build and embedded in the app image.
 *
 * - A plain GET / gets it (websocket_handler calls web_ui_send_page; there is no route of its
 *   own), straight from flash, a slice at a time: no heap buffer, whatever its size.
 * - Heap: lwIP copies the page into its send queue, and the Wi-Fi driver copies each segment
 *   again until it is on air. With Nagle's algorithm on for the page's connection
 *   (_coalesce_writes) that is 11-15 KB, held for the 0.1-0.3 s of the send.
 * - The entity tag is the firmware version and the CRC-32 the gzip trailer holds, so a browser
 *   revalidates (Cache-Control: no-cache) and gets 304 until the page changes.
 * - Every response here closes its connection: the server has four sockets, and a browser keeps
 *   an idle connection open for minutes. The page then needs one, for its WebSocket.
 * - Development aid: /sdcard/www/index.html.gz, if present at boot (web_ui_init), is served
 *   instead, but only while the card is free (no session, no recording, no update), as for logGet.
 *   It is read on the httpd task without the display-bus lock (system/sd_display_bus.h). A file
 *   added later needs a restart; without the file a page load never touches the card.
 * - Bounded: while the server sends the page it runs no WebSocket command from any client, a
 *   `stop` included. Every write first waits, for at most the time left before the deadline
 *   (WEB_UI_DEADLINE_MS), until lwIP has room for all of it (_tx_wait); a client that reads
 *   slowly or not at all is cut off at the deadline. See WEB_UI_DEADLINE_MS for the worst case.
 *
 * Runs on the httpd task, like every WebSocket command: nothing here touches the control loop.
 */
#include "system/web_ui.h"

#include "config.h"
#include "data_logger.h"
#include "eom-hal.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lwip/opt.h"
#include "lwip/sockets.h"
#include "orgasm_control.h"
#include "update_mode.h"
#include "util/fs.h"
#include "util/web_ui_http.h"
#include "version.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/stat.h>

static const char* TAG = "web_ui";

// web/ui/build/index.html.gz, embedded by src/CMakeLists.txt (EMBED_FILES).
extern const uint8_t _web_ui_page_start[] asm("_binary_index_html_gz_start");
extern const uint8_t _web_ui_page_end[] asm("_binary_index_html_gz_end");

// Bytes handed to the network per write. The data stays in flash; see the top of the file.
// _tx_wait guarantees room for one whole write only: a slice, or the response head (under
// WEB_UI_HEAD_MAX), must fit within TCP_SNDLOWAT, the free send buffer that select()'s "writable"
// stands for (lwIP opt.h: 2881 bytes with our 5760-byte buffer and 1440-byte MSS). With use_ssl a
// TLS record adds under 100 bytes.
#define WEB_UI_SLICE 2048
#define WEB_UI_HEAD_MAX 320
_Static_assert(
    WEB_UI_SLICE + 256 <= TCP_SNDLOWAT && WEB_UI_HEAD_MAX <= WEB_UI_SLICE,
    "a write must fit in the send buffer that select() reports as writable"
);

// Most time one page load may hold the server. While it sends the page, the server runs no
// WebSocket command from any client (a stop included), so a phone on a weak link, a client that
// stops reading, or several loads in a row must not hold it long. The page is about 30 KB: well
// under a second on any working link (0.1-0.3 s measured). Each write waits in select() for at
// most the time left (to the 10 ms tick), and once select() reports room the write does not block
// (WEB_UI_SLICE), so a load ends within this time plus the copying of one slice. The one
// exception is lwIP failing to allocate a segment (ERR_MEM, the heap exhausted): that write then
// waits in lwIP until WEB_UI_SEND_TIMEOUT_MS, which lwIP checks on an ACK or on its 1 s poll, so
// at most about 1.5 s more; the same bounds the FIN (_done) in that case.
#define WEB_UI_DEADLINE_MS 2000

// SO_SNDTIMEO for the page's connection, in place of the server's 3 s (http_server.c): the
// backstop above. lwIP also uses it as the close timeout when the FIN cannot be queued.
#define WEB_UI_SEND_TIMEOUT_MS 500

#define WEB_UI_SD_FILE "www/index.html.gz"
#define WEB_UI_SD_PIECE 1024

static char _etag[WEB_UI_ETAG_MAX] = "";

// /sdcard/www/index.html.gz was there at boot (web_ui_init).
static bool _sd_page_present = false;

static int64_t _now_ms(void) {
    return esp_timer_get_time() / 1000;
}

static int64_t _tx_now(void* ctx) {
    (void)ctx;
    return _now_ms();
}

/**
 * Waits until the connection's send buffer has room for one write of ours (WEB_UI_SLICE), for at
 * most timeout_ms. lwIP marks a TCP socket writable only while more than TCP_SNDLOWAT bytes of
 * its send buffer are free (api_msg.c: NETCONN_EVT_SENDMINUS after each write that leaves less,
 * NETCONN_EVT_SENDPLUS from sent_tcp and poll_tcp once there is more), so the write that follows
 * is queued at once. select() wakes on an ACK, an error, or the timeout.
 */
static int _tx_wait(void* ctx, int64_t timeout_ms) {
    int fd = httpd_req_to_sockfd((httpd_req_t*)ctx);
    fd_set wr, ex;
    FD_ZERO(&wr);
    FD_ZERO(&ex);
    FD_SET(fd, &wr);
    FD_SET(fd, &ex);
    struct timeval tv = {.tv_sec = timeout_ms / 1000, .tv_usec = (timeout_ms % 1000) * 1000};
    int n = select(fd + 1, NULL, &wr, &ex, &tv);
    if (n == 0) return 0;
    if (n < 0 || FD_ISSET(fd, &ex) || !FD_ISSET(fd, &wr)) return -1;
    return 1;
}

/**
 * One write through the server's own send function (httpd_send), so that with use_ssl it goes
 * through TLS. Called only after _tx_wait.
 */
static int _tx_send(void* ctx, const uint8_t* buf, size_t len) {
    return httpd_send((httpd_req_t*)ctx, (const char*)buf, len);
}

/** Sends buf, bounded by the deadline (util/web_ui_http.h, web_ui_send_all). */
static esp_err_t _send(httpd_req_t* req, const void* buf, size_t len, int64_t deadline_ms) {
    web_ui_tx_t tx = {
        .ctx = req, .now_ms = _tx_now, .wait_writable = _tx_wait, .send = _tx_send
    };
    switch (web_ui_send_all(&tx, buf, len, WEB_UI_SLICE, deadline_ms)) {
    case WEB_UI_TX_OK: return ESP_OK;
    case WEB_UI_TX_TIMEOUT: return ESP_ERR_TIMEOUT;
    default: return ESP_FAIL;
    }
}

/** The status line and headers (util/web_ui_http.h, web_ui_response_head). */
static esp_err_t _send_head(
    httpd_req_t* req, bool not_modified, const char* cache_control, const char* etag,
    size_t content_length, int64_t deadline_ms
) {
    char head[WEB_UI_HEAD_MAX];
    size_t n = web_ui_response_head(
        head, sizeof(head), not_modified, cache_control, etag, content_length
    );
    if (n == 0) return ESP_ERR_INVALID_SIZE;
    return _send(req, head, n, deadline_ms);
}

/**
 * Close the connection once the response has gone out. esp_http_server would keep it open for the
 * next request (it does not act on its own "Connection: close" header). Shutting down our sending
 * side queues a FIN behind the response; the browser reads it all, closes its side, and the server
 * drops the session at once. (httpd_sess_trigger_close is not used: its close is queued behind
 * pending broadcasts, by which time the slot may hold the page's new WebSocket.)
 */
static esp_err_t _done(httpd_req_t* req) {
    shutdown(httpd_req_to_sockfd(req), SHUT_WR);
    return ESP_OK;
}

static const char* _page_etag(void) {
    if (_etag[0] == '\0') {
        uint32_t crc = 0;
        size_t len = _web_ui_page_end - _web_ui_page_start;
        if (!web_ui_gzip_crc32(_web_ui_page_start, len, &crc) ||
            !web_ui_etag(_etag, sizeof(_etag), EOM_VERSION, crc)) {
            _etag[0] = '\0';
        }
    }
    return _etag;
}

/**
 * True if the request's If-None-Match names our page. Read before the response starts: the
 * request's headers are gone after the first chunk.
 */
static bool _not_modified(httpd_req_t* req, const char* etag) {
    char value[WEB_UI_IF_NONE_MATCH_MAX + 1];
    size_t len = httpd_req_get_hdr_value_len(req, "If-None-Match");
    if (etag[0] == '\0' || len == 0 || len > WEB_UI_IF_NONE_MATCH_MAX) return false;
    if (httpd_req_get_hdr_value_str(req, "If-None-Match", value, sizeof(value)) != ESP_OK) {
        return false;
    }
    return web_ui_etag_matches(value, etag);
}

static esp_err_t _send_builtin(httpd_req_t* req, int64_t deadline_ms) {
    size_t len = _web_ui_page_end - _web_ui_page_start;
    const char* etag = _page_etag();

    if (_not_modified(req, etag)) {
        return _send_head(req, true, "no-cache", etag, 0, deadline_ms);
    }
    esp_err_t err = _send_head(req, false, "no-cache", etag, len, deadline_ms);
    if (err != ESP_OK) return err;
    return _send(req, _web_ui_page_start, len, deadline_ms);
}

/**
 * The card is used here only when the development page was there at boot and nothing else needs
 * the card, as for logGet (src/api/fsutils.c).
 */
static bool _card_free(void) {
    return _sd_page_present && !update_mode_active() &&
           orgasm_control_get_output_mode() == OC_MANUAL_CONTROL &&
           eom_hal_get_motor_speed() == 0 && !data_logger_file_open() &&
           eom_hal_get_sd_size_bytes() > 0;
}

/**
 * Send /sdcard/www/index.html.gz if it is there and is gzip.
 * @return ESP_ERR_NOT_FOUND if not, with nothing sent (the built-in page is used); otherwise the
 *         result of sending it.
 */
static esp_err_t _send_sd(httpd_req_t* req, int64_t deadline_ms) {
    char path[CONFIG_PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", fs_sd_root(), WEB_UI_SD_FILE);

    FILE* f = fopen(path, "rb");
    if (f == NULL) return ESP_ERR_NOT_FOUND;

    struct stat st;
    uint8_t* buf = malloc(WEB_UI_SD_PIECE);
    size_t n = 0;
    if (buf != NULL && fstat(fileno(f), &st) == 0 && st.st_size > 0) {
        n = fread(buf, 1, WEB_UI_SD_PIECE, f);
    }
    if (n < 2 || buf[0] != 0x1f || buf[1] != 0x8b) {
        if (buf != NULL) ESP_LOGW(TAG, "%s is not a gzip file; serving the built-in page", path);
        free(buf);
        fclose(f);
        return ESP_ERR_NOT_FOUND;
    }

    ESP_LOGI(TAG, "Serving the page from %s", path);
    size_t left = (size_t)st.st_size;
    esp_err_t err = _send_head(req, false, "no-store", NULL, left, deadline_ms);
    while (err == ESP_OK && left > 0) {
        if (n == 0) {
            // Shorter than its size said: the browser would wait for the rest.
            err = ESP_FAIL;
            break;
        }
        if (n > left) n = left;
        err = _send(req, buf, n, deadline_ms);
        left -= n;
        if (err == ESP_OK && left > 0) n = fread(buf, 1, WEB_UI_SD_PIECE, f);
    }
    free(buf);
    fclose(f);
    return err;
}

/**
 * Turn Nagle's algorithm back on for this connection; websocket_open_fd turns it off for every
 * one. Without it each small write (with the chunked framing used before 2.1.1-dev.15, the size
 * line and the CRLF after each slice) left as a segment of its own, and with TCP_OVERSIZE each segment is a full-MSS block
 * (about 1.5 KB) however little it carries: the send queue's 16 segments then held about 25 KB of
 * heap for a few bytes each (measured: the free heap fell by 26-28 KB per page). With Nagle the
 * segments are full and the 5.7 KB send buffer holds about 5 of them: 11-15 KB measured, the
 * queued segments plus the Wi-Fi driver's copies. The connection closes after the response, so
 * nothing else sees the change.
 *
 * Also shortens the connection's send timeout (WEB_UI_SEND_TIMEOUT_MS).
 */
static void _coalesce_writes(httpd_req_t* req) {
    int fd = httpd_req_to_sockfd(req);
    int nodelay = 0;
    if (setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay)) != 0) {
        ESP_LOGW(TAG, "Could not turn Nagle's algorithm on: %d", errno);
    }
    struct timeval tv = {
        .tv_sec = WEB_UI_SEND_TIMEOUT_MS / 1000, .tv_usec = (WEB_UI_SEND_TIMEOUT_MS % 1000) * 1000
    };
    if (setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) != 0) {
        ESP_LOGW(TAG, "Could not set the send timeout: %d", errno);
    }
}

void web_ui_init(void) {
    char path[CONFIG_PATH_MAX];
    struct stat st;
    snprintf(path, sizeof(path), "%s/%s", fs_sd_root(), WEB_UI_SD_FILE);
    _sd_page_present = eom_hal_get_sd_size_bytes() > 0 && stat(path, &st) == 0 &&
                       S_ISREG(st.st_mode) && st.st_size > 0;
    if (_sd_page_present) ESP_LOGI(TAG, "Development page found: %s", path);
}

esp_err_t web_ui_send_page(httpd_req_t* req) {
    int64_t deadline_ms = _now_ms() + WEB_UI_DEADLINE_MS;
    _coalesce_writes(req);

    // The response is written here, head included (web_ui_response_head), not with
    // httpd_resp_send_chunk: its httpd_send_all loops until every byte is out, each send blocking
    // up to the send timeout, so nothing could bound it.
    esp_err_t err = _card_free() ? _send_sd(req, deadline_ms) : ESP_ERR_NOT_FOUND;
    if (err == ESP_ERR_NOT_FOUND) err = _send_builtin(req, deadline_ms);

    if (err != ESP_OK) {
        // A failed handler makes the server drop the connection: a half-sent page cannot go on.
        ESP_LOGW(TAG, "Sending the page failed: %s", esp_err_to_name(err));
        return ESP_FAIL;
    }
    return _done(req);
}
