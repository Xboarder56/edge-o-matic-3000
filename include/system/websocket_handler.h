#ifndef __websocket_handler_h
#define __websocket_handler_h

#include "cJSON.h"
#include "console.h"
#include "esp_err.h"
#include "esp_http_server.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct websocket_client {
    httpd_handle_t server;
    int fd;
    int broadcast_flags;
    int64_t stall_since_ms;
    // Readings rate for this client (WS_BROADCAST_READINGS): minimum spacing between readings
    // frames and when the next one is due (esp_timer ms). Only touched on the httpd task.
    uint16_t readings_interval_ms;
    int64_t readings_next_ms;
    // Readings frames that were due to this client but not sent: its send queue was backed up or
    // full, or free heap was below WS_READINGS_MIN_FREE_HEAP (getState readingsDropped).
    uint32_t readings_dropped;
    // For clientList (2.1.1): a number no other connection since power-on has had, the peer's
    // address ("" if unknown) and port, and when it connected and last sent a text frame
    // (esp_timer ms, 0 for never).
    uint32_t id;
    char peer[46];
    uint16_t port;
    int64_t connected_ms;
    int64_t last_command_ms;
};

typedef struct websocket_client websocket_client_t;

typedef int websocket_client_handle_t;
typedef command_err_t (*websocket_command_func_t)(cJSON* command, cJSON* response,
                                                  websocket_client_t* client);

struct websocket_command {
    const char* command;
    websocket_command_func_t func;
    // Runs during a firmware update too (every other command then answers "busy"). Only for a
    // command that never touches what the update uses: "stop".
    bool during_update;
};

typedef struct websocket_command websocket_command_t;

enum {
    // Broadcast sensor readings and arousal levels:
    WS_BROADCAST_READINGS = (1 << 0),

    // Broadcast system info, including periodic SD and WiFi updates:
    WS_BROADCAST_SYSTEM = (1 << 1),

    // Broadcast device events as they happen (orgasm_denial, orgasm_permit, orgasm_start,
    // mode_set). Opt-in via {"streamEvents": true}.
    WS_BROADCAST_EVENTS = (1 << 2),
};

// Default readings rate for {"streamReadings": true} (unchanged since 1.x: ~15 Hz).
#define WS_READINGS_DEFAULT_HZ 15
// Highest rate a client may request. The effective rate is also limited by the control loop,
// which produces one new sample per tick (~33 Hz on current firmware).
#define WS_READINGS_MAX_HZ 50

// Largest inbound text frame accepted. Larger frames get an error and the session is closed
// (the unread payload would otherwise desynchronize the stream).
#define WS_MAX_INBOUND_FRAME 4096

// Deepest nesting of objects and arrays accepted in an inbound frame; deeper ones get the error
// code "nesting_too_deep". Commands need two levels. Each level costs the JSON parser 128 bytes of
// the HTTP server task's 4 KB stack, so the parser's own limit (1000) is far too high here.
#define WS_MAX_JSON_DEPTH 8

esp_err_t websocket_handler(httpd_req_t* req);

/**
 * Subscribe a client to readings at interval_ms spacing, or unsubscribe (enable false).
 * Call on the httpd task (command handlers run there).
 */
void websocket_client_set_readings(websocket_client_t* client, bool enable, uint16_t interval_ms);

// True while at least one client is subscribed to readings, no readings frame is still queued and
// free heap is at or above WS_READINGS_MIN_FREE_HEAP. Call once per control sample from the main
// loop: a sample it turns down while someone is subscribed is counted (websocket_readings_skipped).
bool websocket_readings_wanted(void);

// Control samples for which no readings frame was built or queued although a client was
// subscribed (heap below the floor, or the previous frame still waiting), since power-on.
uint32_t websocket_readings_skipped(void);

// WebSocket connections open now (plain HTTP sessions are not counted), and how many of them are
// subscribed to readings. Call on the httpd task.
int websocket_client_count(void);
int websocket_readings_subscriber_count(void);

/**
 * Append one object per WebSocket connection to `array`, `self` marked "you": true. Call on the
 * httpd task (command handlers run there): the client list is only ever touched on it.
 * @return false if memory ran out; `array` may then hold some of the entries.
 */
bool websocket_add_client_list(cJSON* array, const websocket_client_t* self);

// Add an error message and a stable machine-readable code to a command response.
void websocket_add_error(cJSON* response, const char* message, const char* code);

// Server lifecycle hooks (called by http_server) so broadcasts are only queued on a running server.
void websocket_server_started(httpd_handle_t server);
void websocket_server_stopping(void);

/**
 * Before a restart: send every WebSocket client a close frame (1012, the server restarts) and
 * close its session, on the httpd task. Not on the httpd task itself. Waits at most timeout_ms for
 * that to be done; true if it was (or no server runs).
 */
bool websocket_close_all(uint32_t timeout_ms);
esp_err_t websocket_open_fd(httpd_handle_t hd, int sockfd);
void websocket_close_fd(httpd_handle_t hd, int sockfd);

void websocket_register_command(const websocket_command_t* command);
void websocket_run_command(const char* command, cJSON* data, cJSON* response,
                           websocket_client_t* client);
void websocket_run_commands(cJSON* commands, cJSON* response, websocket_client_t* client);

// Broadcast update triggers:
esp_err_t websocket_broadcast(cJSON* root, int broadcast_flags);

esp_err_t websocket_connect_to_bridge(const char* address, int port);

#ifdef __cplusplus
}
#endif

#endif
