#ifndef __broadcast_h
#define __broadcast_h

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void api_broadcast_config(void);
void api_broadcast_readings(void);
#include "cJSON.h"

// Fill a status object (shared by the broadcasts and getSDStatus/getWiFiStatus).
void api_add_storage_status(cJSON* root);
void api_add_network_status(cJSON* root);

void api_broadcast_storage_status(void);
void api_broadcast_network_status(void);
void api_broadcast_device_event(const char* name, const char* plugin, bool connected);
/** A plugin file put on the card by "pluginInstall", as a "plugin_installed" event. */
void api_broadcast_plugin_installed(const char* plugin, const char* version, uint32_t size);
/** A mark request (knob or "mark" command) as a "mark" event, for clients that record. */
void api_broadcast_mark(int id, bool recording);

/**
 * Forward device events (orgasm_denial, orgasm_permit, orgasm_start, mode_set) to clients that
 * subscribed with {"streamEvents": true}.
 */
void api_broadcast_events_init(void);

#ifdef __cplusplus
}
#endif

#endif
