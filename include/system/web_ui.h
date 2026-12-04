#ifndef __system__web_ui_h
#define __system__web_ui_h

/**
 * The browser UI at GET /ui (doc/WebUI.md): one gzipped page built from web/ui and embedded in the
 * app image. Everything it shows and does goes over the WebSocket at /.
 */

#include "esp_err.h"
#include "esp_http_server.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Registers GET /ui on a server that has just started (one URI handler slot).
 */
esp_err_t web_ui_register(httpd_handle_t server);

/**
 * Answers a plain GET / (a browser opening the device's address; not a WebSocket upgrade, whose
 * handshake esp_http_server has answered before the handler runs) with a redirect to /ui.
 */
esp_err_t web_ui_redirect(httpd_req_t* req);

#ifdef __cplusplus
}
#endif

#endif
