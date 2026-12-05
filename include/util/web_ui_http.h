#ifndef __util__web_ui_http_h
#define __util__web_ui_http_h

/**
 * The parts of serving the web UI page (src/system/web_ui.c) that need no ESP-IDF, so the native
 * tests can check them (test/test_native/test_web_ui_http.c).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Room for any entity tag web_ui_etag writes: two quotes, a 31-character version (the app
// descriptor's limit; longer ones are cut), a dash, 8 hex digits and the terminator.
#define WEB_UI_ETAG_MAX 48

// Longest If-None-Match value looked at; a longer one is treated as naming nothing.
#define WEB_UI_IF_NONE_MATCH_MAX 160

/**
 * What a call of websocket_handler is (src/system/websocket_handler.c), the one handler at "/".
 */
typedef enum {
    WEB_UI_ROUTE_FRAME,     // a WebSocket frame on an upgraded connection (method 0)
    WEB_UI_ROUTE_HANDSHAKE, // the GET that upgraded the connection: already answered by httpd
    WEB_UI_ROUTE_PAGE,      // a plain GET /: a browser opening the device's address
} web_ui_route_t;

/**
 * Tells the three apart. `is_get`: the request's method is GET. `is_websocket`: the connection
 * has completed the WebSocket handshake (httpd_ws_get_fd_info() == HTTPD_WS_CLIENT_WEBSOCKET).
 * ESP-IDF 4.4 and 5.x call the handler with GET right after they answer an upgrade (by then the
 * connection is a WebSocket); 6.x does not call it then. A GET on a connection that is not a
 * WebSocket is therefore always a plain request, on every version.
 */
web_ui_route_t web_ui_route(bool is_get, bool is_websocket);

/**
 * The CRC-32 a gzip file keeps in its trailer: that of the uncompressed bytes. It changes with
 * the page's content, so it makes the entity tag without hashing anything on the device.
 * @return false if `data` is not a gzip file (too short, or not starting with 1f 8b 08).
 */
bool web_ui_gzip_crc32(const uint8_t* data, size_t len, uint32_t* crc);

/**
 * Writes the page's entity tag, quotes included: "<version>-<crc as 8 hex digits>". A character
 * an entity tag cannot hold (a quote, a space, a control character, anything not ASCII) is written
 * as '_', and a version longer than 31 characters is cut, so the header is always valid.
 * @return false, with `out` empty, if `out` has no room (it needs at most WEB_UI_ETAG_MAX bytes).
 */
bool web_ui_etag(char* out, size_t out_len, const char* version, uint32_t crc);

/**
 * True if an If-None-Match header value names `etag` (as web_ui_etag writes it, with quotes):
 * any member of a comma-separated list, compared weakly (a W/ prefix is ignored), or "*". A member
 * that is not a quoted tag is skipped. NULL or empty names nothing.
 */
bool web_ui_etag_matches(const char* if_none_match, const char* etag);

/**
 * Writes the page's response head: status line and headers, ending in the empty line.
 * - Not modified: "304 Not Modified", Cache-Control, the ETag, Connection: close; no body.
 * - Otherwise: "200 OK", text/html in gzip, Content-Length `content_length`, Cache-Control, the
 *   ETag (left out if NULL or empty), Connection: close.
 * `cache_control` is "no-cache" for the built-in page, "no-store" for the card's.
 * @return its length, or 0 (with `out` empty) if `out` has no room.
 */
size_t web_ui_response_head(
    char* out, size_t out_len, bool not_modified, const char* cache_control, const char* etag,
    size_t content_length
);

/**
 * How the page's bytes reach the network: web_ui_send_all's view of a connection, so the native
 * tests can run it against a simulated peer.
 */
typedef struct {
    void* ctx;
    // Milliseconds on a monotonic clock.
    int64_t (*now_ms)(void* ctx);
    // Waits, for at most timeout_ms (> 0), until a write of up to `slice` bytes will not block.
    // 1: it will; 0: the time ran out; < 0: the connection failed.
    int (*wait_writable)(void* ctx, int64_t timeout_ms);
    // Writes up to len bytes: the number taken (> 0), or < 0 on an error.
    int (*send)(void* ctx, const uint8_t* buf, size_t len);
} web_ui_tx_t;

typedef enum {
    WEB_UI_TX_OK,
    WEB_UI_TX_TIMEOUT,
    WEB_UI_TX_FAIL,
} web_ui_tx_result_t;

/**
 * Sends all of buf, at most `slice` bytes per write, each write only after wait_writable allowed
 * it, never once `deadline_ms` has passed. A write taking nothing (0) counts as a failure.
 */
web_ui_tx_result_t web_ui_send_all(
    const web_ui_tx_t* tx, const uint8_t* buf, size_t len, size_t slice, int64_t deadline_ms
);

#ifdef __cplusplus
}
#endif

#endif
