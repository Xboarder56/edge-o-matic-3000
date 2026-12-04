#ifndef __system__config_saver_h
#define __system__config_saver_h

#ifdef __cplusplus
extern "C" {
#endif

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

/**
 * Writes the settings file on a task of its own ("CFGSAVE", lowest priority, started for each
 * save and ended after it), so that no caller
 * waits for the SD card: not the control loop (menus, the arousal threshold knob, the main loop),
 * not the WebSocket task (configSet, setTime, configSave) and not the plugin task
 * (set_system_config). A save on the control loop paused it for about 100 ms (measured,
 * 2026-12-04).
 *
 * config_enqueue_save() (config_defs.c) asks for a save; the task waits out the delay (a later
 * request replaces it, so a burst of changes is one save), writes the file with
 * config_saver_write(), and saves again if a change came in while it wrote. The control loop
 * sends the config_changed event afterwards (config_saver_take_changed), since plugins receive
 * events on the task that sends them.
 */

/**
 * A setting changed: save in delay_ms (0: as soon as the task runs). Never waits. Starts the task
 * if it is not running; it ends when no save is left.
 */
void config_saver_request(uint32_t delay_ms);

/**
 * The control loop, every pass: if the task could not be started (low memory), try again, at
 * most once a second.
 */
void config_saver_poll(void);

/**
 * Save now although nothing changed (configSave) and wait for that save, at most timeout_ms.
 * Returns ESP_ERR_TIMEOUT if it did not end in time (it goes on), else the save's own result.
 * Not on the control loop.
 */
esp_err_t config_saver_save_and_wait(uint32_t timeout_ms);

/**
 * Run a save that is waiting for its delay now and wait until no save is waiting or running, at
 * most timeout_ms. True if none is. For a restart; not on the control loop.
 */
bool config_saver_flush(uint32_t timeout_ms);

/** A save waits for its delay or runs now. */
bool config_saver_busy(void);

/** The control loop: true once after each save that followed a change (then send the event). */
bool config_saver_take_changed(void);

/**
 * Supplied by config_defs.c (and by the host harness): write the settings file. changed: a
 * setting changed since the last save (tell the WebSocket clients). Runs on the saver's task.
 */
esp_err_t config_saver_write(bool changed);

#ifdef __cplusplus
}
#endif

#endif
