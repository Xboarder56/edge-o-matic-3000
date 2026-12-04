#include "system/http_server.h"
#include "api/index.h"
#include "config.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_https_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "system/websocket_handler.h"
#include "util/fs.h"

#define DEFAULT_CACERT_PATH "cert.pem"
#define DEFAULT_PRVTKEY_PATH "key.pem"

static const char* TAG = "http_server";
static httpd_handle_t _server = NULL;

static const httpd_uri_t routes[] = { {
    .uri = "/",
    .method = HTTP_GET,
    .handler = &websocket_handler,
    .user_ctx = NULL,
    .is_websocket = true,
    // Let esp_http_server answer PING with PONG and CLOSE with CLOSE (RFC 6455). The handler
    // used to receive these frames and only log them, so clients that send keepalive pings
    // timed out and every close stalled until the client gave up.
    .handle_ws_control_frames = false,
} };

static void init_routes(httpd_handle_t server) {
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        httpd_uri_t route = routes[i];
        ESP_LOGI(TAG, "* Route: %s", route.uri);
        httpd_register_uri_handler(server, &route);
    }
}

static httpd_handle_t start_webserver(void) {
    esp_err_t err = ESP_OK;
    httpd_handle_t server = NULL;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();

    if (Config.websocket_port > 0) {
        config.server_port = Config.websocket_port;
    }

    // Needs CONFIG_LWIP_MAX_SOCKETS >= max_open_sockets + 3 (listen + control sockets); the rest
    // of the socket pool is left for outbound connections (OTA, HTTP client).
    config.max_open_sockets = 4;

    // The command handlers run on this task, some down the SD card's path (pluginRemove,
    // pluginInstall, logList, logGet) with log lines on top (a full vfprintf each:
    // NEWLIB_NANO_FORMAT is off). 4096 left 720 bytes after ws_contract --clients (measured,
    // 2026-12-04), most likely in pluginRemove (848-byte frame, now 96: its buffers are on the
    // heap) over a card stat. By the frame sizes (-fstack-usage), 6144 leaves about 3.5 KB on
    // that path and about 3.3 KB on logList's; an error logged from inside the card driver (a
    // further vfprintf, about 1 KB) still leaves about 2.2 KB. Costs 2 KB of heap, only while
    // Wi-Fi is on.
    config.stack_size = 6144;

    // When every slot is taken, drop the least recently used session instead of refusing new
    // clients. Stale sessions (peer vanished) otherwise lock everyone out.
    config.lru_purge_enable = true;

    // Bound how long a request handler may block on a slow peer (broadcasts never block).
    config.send_wait_timeout = 3;
    config.recv_wait_timeout = 5;

    // Open/Close callbacks
    config.open_fn = websocket_open_fd;
    config.close_fn = websocket_close_fd;

    if (!Config.use_ssl) {
        ESP_LOGI(TAG, "Starting server on port: %d", config.server_port);
        err = httpd_start(&server, &config);
    } else {
        ESP_LOGI(
            TAG,
            "Starting SSL server on port: %d (%d bytes free)",
            config.server_port,
            esp_get_free_heap_size()
        );

        httpd_ssl_config_t ssl_config = HTTPD_SSL_CONFIG_DEFAULT();

        // Take our server settings, but keep the task stack the TLS default asks for: a TLS
        // handshake does not fit the plain server's stack, which this assignment used to set.
        size_t ssl_stack_size = ssl_config.httpd.stack_size;
        ssl_config.httpd = config;

        if (ssl_config.httpd.stack_size < ssl_stack_size) {
            ssl_config.httpd.stack_size = ssl_stack_size;
        }

        char path[CONFIG_PATH_MAX];

        sniprintf(
            path,
            CONFIG_PATH_MAX,
            "%s/%s",
            fs_sd_root(),
            Config.ssl_cacert_path ? Config.ssl_cacert_path : DEFAULT_CACERT_PATH
        );

        ssl_config.cacert_len = fs_read_file(path, (char**)&ssl_config.cacert_pem);

        if (ssl_config.cacert_len <= 0) {
            ESP_LOGE(TAG, "Error reading CA Certificate.");
            return NULL;
        } else {
            ESP_LOGI(TAG, "%s", ssl_config.cacert_pem);
        }

        sniprintf(
            path,
            CONFIG_PATH_MAX,
            "%s/%s",
            fs_sd_root(),
            Config.ssl_prvtkey_path ? Config.ssl_prvtkey_path : DEFAULT_PRVTKEY_PATH
        );

        ssl_config.prvtkey_len = fs_read_file(path, (char**)&ssl_config.prvtkey_pem);

        if (ssl_config.prvtkey_len <= 0) {
            ESP_LOGE(TAG, "Error reading SSL Private Key.");
            free(ssl_config.cacert_pem);
            return NULL;
        } else {
            ESP_LOGI(TAG, "SSL private key loaded (%d bytes).", (int)ssl_config.prvtkey_len);
        }

        ESP_LOGI(TAG, "SSL Certificates provisioned. (%d bytes free)", esp_get_free_heap_size());
        err = httpd_ssl_start(&server, &ssl_config);

        free(ssl_config.cacert_pem);
        free(ssl_config.prvtkey_pem);
    }

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Error starting server: %s", esp_err_to_name(err));
        return NULL;
    }

    ESP_LOGI(TAG, "Server started, registering routes.");
    init_routes(server);
    websocket_server_started(server);

    return server;
}

static void stop_webserver(httpd_handle_t server) {
    if (server == NULL) return;
    websocket_server_stopping();
    httpd_stop(server);
}

/**
 * Register the API. The server itself is started and stopped by wifi_manager
 * (http_server_connect / http_server_disconnect), so no IP/Wi-Fi event handlers are registered
 * here: doing both started the server twice, and the second start failed to bind and aborted.
 */
esp_err_t http_server_init(void) {
    api_register_all();
    return ESP_OK;
}

esp_err_t http_server_connect(void) {
    if (_server != NULL) return ESP_OK;
    _server = start_webserver();
    if (_server == NULL) {
        return ESP_FAIL;
    }
    return ESP_OK;
}

void http_server_disconnect(void) {
    if (_server == NULL) return;
    stop_webserver(_server);
    _server = NULL;
}