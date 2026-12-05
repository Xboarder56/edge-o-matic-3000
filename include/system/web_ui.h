#ifndef __system__web_ui_h
#define __system__web_ui_h

/**
 * The browser UI (doc/WebUI.md): one gzipped page built from web/ui and embedded in the app image,
 * served at "/" to a plain GET (websocket_handler decides; util/web_ui_http.h, web_ui_route).
 * Everything it shows and does goes over the WebSocket at the same address.
 */

#include "esp_err.h"
#include "esp_http_server.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * At boot, after the card is mounted and before the web server starts: looks once for the
 * development page on the card (/sdcard/www/index.html.gz). Without it, page loads never touch
 * the card; one added later is used after a restart.
 */
void web_ui_init(void);

/**
 * Answers a plain GET / with the page (gzip, ETag, 304 when unchanged) and closes the connection.
 */
esp_err_t web_ui_send_page(httpd_req_t* req);

#ifdef __cplusplus
}
#endif

#endif
