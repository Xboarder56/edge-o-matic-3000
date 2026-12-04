#ifndef __menus__common_h
#define __menus__common_h

#ifdef __cplusplus
extern "C" {
#endif

#include "ui/input.h"
#include <stdbool.h>

void on_config_save(int value, int final, UI_INPUT_ARG_TYPE arg);

// Before stopping Bluetooth (Networking menu, Check for Updates): disconnects any connected
// accessories, showing "Disconnecting accessories..." meanwhile. Returns whether none is left. If
// one would not disconnect, it has shown a toast saying so; the caller must then leave Bluetooth
// on. Blocks the main task while waiting (up to 10 s), so the control loop does not run.
bool menu_disconnect_accessories(void);

#ifdef __cplusplus
}
#endif

#endif
