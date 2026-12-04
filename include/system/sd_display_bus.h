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
 * screen skips an update (and sends it at the next one) instead of waiting while the writer has it.
 *
 * Other users of the card (menus, settings, WebSocket file commands) do not take it: they are not
 * periodic, and most run on the main loop itself.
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
