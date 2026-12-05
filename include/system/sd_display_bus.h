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
 * Settings saves take it too: every save runs on the settings saver's task (CFGSAVE,
 * system/config_saver.h; config_save_to_sd), never on the main loop.
 *
 * Other users of the card do not take it, because they are not periodic: menus run on the main
 * loop itself, and on the HTTP server task the WebSocket file commands (logList, logGet,
 * pluginInstall, pluginRemove) and the web page's development override (system/web_ui.c: only if
 * /sdcard/www/index.html.gz was there at boot; otherwise page loads never touch the card). While
 * one of those uses the card, a screen update on the main loop can still wait for the bus inside
 * the HAL. The HTTP server task must not take this lock: it would then wait on the recording
 * writer, and every client's commands, a stop included, with it.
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
