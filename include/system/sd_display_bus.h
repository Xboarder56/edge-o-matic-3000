#ifndef __system__sd_display_bus_h
#define __system__sd_display_bus_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>

/**
 * The OLED is on the SD card's SPI bus (eom-hal display.c: both on HSPI). The SD driver holds the
 * bus for the whole of each card command, the card's busy time included, which can be hundreds of
 * milliseconds; a screen update in that time waits for it, and with it the main loop and the
 * control step. So the recording's writer task holds this lock while it uses the card, and the
 * screen skips an update or a contrast change (and sends it at the next tick) instead of waiting
 * while the writer has it.
 *
 * Other users of the card do not take it, because they are not periodic: menus and settings run
 * on the main loop itself, and the WebSocket file commands (logList, logGet, pluginInstall,
 * pluginRemove) on the HTTP server task. While one of those uses the card, a screen update on the
 * main loop can still wait for the bus inside the HAL.
 */

void sd_display_bus_init(void);

/** The writer task, around its card I/O. Waits for a screen update in progress (about 1 ms). */
void sd_display_bus_lock_for_card(void);
void sd_display_bus_unlock_card(void);

/** The screen: true if it may use the bus now; then call sd_display_bus_unlock_display(). */
bool sd_display_bus_try_lock_for_display(void);
void sd_display_bus_unlock_display(void);

#ifdef __cplusplus
}
#endif

#endif
