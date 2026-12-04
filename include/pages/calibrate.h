#ifndef __pages_calibrate_h
#define __pages_calibrate_h

#ifdef __cplusplus
extern "C" {
#endif

#include "eom-hal.h"
#include <stdbool.h>

/**
 * If the Calibrate motor check is running, stop the motor and end the check, exactly as a button
 * going down on the page does. Otherwise nothing.
 *
 * For ui.c: a message (toast) on screen takes every press, and the page would not see it. The
 * motor check promises that any button stops it, so ui.c calls this for every button going down
 * while a message shows. The motor runs only while the page is open (closing the page ends the
 * check), so no page check is needed.
 *
 * @param button The button that went down.
 * @return true if the motor check was running (and is now stopped).
 */
bool calibrate_page_stop_if_running(eom_hal_button_t button);

#ifdef __cplusplus
}
#endif

#endif
