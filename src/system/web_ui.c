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
 * - Development: /sdcard/www/index.html.gz, if present, is served instead, but only while the card
 *   is free (no session, no recording, no update), as for logGet.
 *
 * Runs on the httpd task, like every WebSocket command: nothing here touches the control loop.
 */
#include "system/web_ui.h"

#include "config.h"
#include "data_logger.h"
#include "eom-hal.h"
#include "esp_log.h"
#include "esp_timer.h"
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

static const char* TAG = "web_ui";

// web/ui/build/index.html.gz, embedded by src/CMakeLists.txt (EMBED_FILES).
extern const uint8_t _web_ui_page_start[] asm("_binary_index_html_gz_start");
extern const uint8_t _web_ui_page_end[] asm("_binary_index_html_gz_end");

// Bytes handed to the network per call. The data stays in flash; see the top of the file.
#define WEB_UI_SLICE 4096

// Most time one page may take. While the server sends it, it runs no WebSocket command from any
// client (a STOP included), so a phone on a weak link must not hold it long. The page is about
// 30 KB: well under a second on any working link.
#define WEB_UI_DEADLINE_MS 4000

#define WEB_UI_SD_FILE "www/index.html.gz"
#define WEB_UI_SD_PIECE 1024

static char _etag[WEB_UI_ETAG_MAX] = "";

static int64_t _now_ms(void) {
    return esp_timer_get_time() / 1000;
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
    const uint8_t* p = _web_ui_page_start;
    size_t left = _web_ui_page_end - _web_ui_page_start;
    const char* etag = _page_etag();

    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    if (etag[0] != '\0') httpd_resp_set_hdr(req, "ETag", etag);

    if (_not_modified(req, etag)) {
        httpd_resp_set_status(req, "304 Not Modified");
        return httpd_resp_send(req, NULL, 0);
    }

    while (left > 0) {
        if (_now_ms() > deadline_ms) return ESP_ERR_TIMEOUT;
        size_t n = left < WEB_UI_SLICE ? left : WEB_UI_SLICE;
        esp_err_t err = httpd_resp_send_chunk(req, (const char*)p, n);
        if (err != ESP_OK) return err;
        p += n;
        left -= n;
    }
    return httpd_resp_send_chunk(req, NULL, 0);
}

/**
 * The card is used here only when nothing else needs it, as for logGet (src/api/fsutils.c).
 */
static bool _card_free(void) {
    return !update_mode_active() && orgasm_control_get_output_mode() == OC_MANUAL_CONTROL &&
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

    uint8_t* buf = malloc(WEB_UI_SD_PIECE);
    size_t n = buf != NULL ? fread(buf, 1, WEB_UI_SD_PIECE, f) : 0;
    if (n < 2 || buf[0] != 0x1f || buf[1] != 0x8b) {
        if (buf != NULL) ESP_LOGW(TAG, "%s is not a gzip file; serving the built-in page", path);
        free(buf);
        fclose(f);
        return ESP_ERR_NOT_FOUND;
    }

    ESP_LOGI(TAG, "Serving the page from %s", path);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    esp_err_t err = ESP_OK;
    while (n > 0) {
        if (_now_ms() > deadline_ms) {
            err = ESP_ERR_TIMEOUT;
            break;
        }
        err = httpd_resp_send_chunk(req, (const char*)buf, n);
        if (err != ESP_OK) break;
        n = fread(buf, 1, WEB_UI_SD_PIECE, f);
    }
    if (err == ESP_OK && ferror(f)) err = ESP_FAIL;
    free(buf);
    fclose(f);
    return err == ESP_OK ? httpd_resp_send_chunk(req, NULL, 0) : err;
}

/**
 * Turn Nagle's algorithm back on for this connection; websocket_open_fd turns it off for every
 * one. Without it each small write of the chunked framing (the size line, the CRLF after each
 * slice) left as a segment of its own, and with TCP_OVERSIZE each segment is a full-MSS block
 * (about 1.5 KB) however little it carries: the send queue's 16 segments then held about 25 KB of
 * heap for a few bytes each (measured: the free heap fell by 26-28 KB per page). With Nagle the
 * segments are full and the 5.7 KB send buffer holds about 5 of them: 11-15 KB measured, the
 * queued segments plus the Wi-Fi driver's copies. The connection closes after the response, so
 * nothing else sees the change.
 */
static void _coalesce_writes(httpd_req_t* req) {
    int nodelay = 0;
    if (setsockopt(httpd_req_to_sockfd(req), IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay)) !=
        0) {
        ESP_LOGW(TAG, "Could not turn Nagle's algorithm on: %d", errno);
    }
}

esp_err_t web_ui_send_page(httpd_req_t* req) {
    int64_t deadline_ms = _now_ms() + WEB_UI_DEADLINE_MS;
    _coalesce_writes(req);

    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_set_hdr(req, "Connection", "close");

    esp_err_t err = _card_free() ? _send_sd(req, deadline_ms) : ESP_ERR_NOT_FOUND;
    if (err == ESP_ERR_NOT_FOUND) err = _send_builtin(req, deadline_ms);

    if (err != ESP_OK) {
        // A failed handler makes the server drop the connection: a half-sent page cannot go on.
        ESP_LOGW(TAG, "Sending the page failed: %s", esp_err_to_name(err));
        return ESP_FAIL;
    }
    return _done(req);
}
