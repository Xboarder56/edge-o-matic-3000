#ifndef __util__stop_latch_h
#define __util__stop_latch_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>

/**
 * The user stop latch (WebSocket "stop", 2.1.1-dev.15): the rules only, kept apart from
 * orgasm_control.c so that the native tests cover them. orgasm_control.c holds the one instance
 * under a lock and applies the stop itself.
 *
 * After a stop the device is in manual mode with the motor at 0, and stays so against plugins:
 * a plugin that asks for motor control, starts automatic mode or sets a speed is refused until
 * the user does something that says otherwise (stop_latch_input). The latch lives in RAM only: a
 * restart starts without it, in manual mode with the motor off, as always.
 */

/** Where an action came from, for stop_latch_input. */
typedef enum {
    // A press of a device button that the screen acts on (any event of it), other than the STOP
    // button. Also a press that only dismisses a message or wakes the screen.
    STOP_INPUT_BUTTON,
    // The device's STOP: MID on the main screen, also under a message. A stop never clears it.
    STOP_INPUT_STOP_BUTTON,
    // A turn of the knob; value is the turn (encoder delta), and 0 clears nothing.
    STOP_INPUT_KNOB,
    // WebSocket setMode; value is the mode number (0 manual, 1 automatic, 2 plugin).
    STOP_INPUT_SET_MODE,
    // WebSocket setMotor, or a TS-code vibrate command on the serial console; value is the speed.
    STOP_INPUT_SET_MOTOR,
    // WebSocket configSet (or any other settings change from a client).
    STOP_INPUT_CONFIG,
    // WebSocket stop.
    STOP_INPUT_STOP,
} stop_input_t;

typedef struct {
    bool latched;
    // Counts stops since power-on; the control task compares it with the last one it applied.
    uint32_t seq;
    // A refused plugin call was logged during this stop (one line per stop, not per call).
    bool refusal_logged;
} stop_latch_t;

#define STOP_LATCH_INIT { false, 0, false }

/** A stop: latch (again) and count it. */
void stop_latch_engage(stop_latch_t* latch);

/**
 * True if `input` clears the latch:
 * - a device button press other than STOP, or a knob turn (a non-zero delta), unless the buttons
 *   are locked (the device then ignores them, so they say nothing);
 * - setMode to automatic or plugin control (setMode manual is a stop too: it keeps the latch);
 * - setMotor (or TS-code vibrate) with a speed above 0 (a speed of 0 keeps it).
 * Never: the STOP button, stop, a settings change (configSet: a client that saves its settings
 * regularly must not hand the motor back to a plugin).
 */
bool stop_latch_input_clears(stop_input_t input, int value, bool buttons_locked);

/** Apply an input to the latch. Returns true if it was latched and is now clear. */
bool stop_latch_input(stop_latch_t* latch, stop_input_t input, int value, bool buttons_locked);

typedef enum {
    STOP_PLUGIN_ALLOWED,
    STOP_PLUGIN_REFUSED,
    // Refused, and the first refusal since the stop: log it.
    STOP_PLUGIN_REFUSED_LOG,
} stop_plugin_t;

/** A plugin wants motor control, automatic mode or a speed. */
stop_plugin_t stop_latch_plugin(stop_latch_t* latch);

/** Name of an input for the log. */
const char* stop_input_name(stop_input_t input);

#ifdef __cplusplus
}
#endif

#endif
