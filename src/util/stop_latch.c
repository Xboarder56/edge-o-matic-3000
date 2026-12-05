#include "util/stop_latch.h"
#include <stddef.h>

void stop_latch_engage(stop_latch_t* latch) {
    latch->latched = true;
    latch->seq++;
    latch->refusal_logged = false;
}

bool stop_latch_input_clears(stop_input_t input, int value, bool buttons_locked) {
    switch (input) {
    case STOP_INPUT_BUTTON: return !buttons_locked;
    // value is the turn (encoder delta): a report of no movement is not the user.
    case STOP_INPUT_KNOB: return !buttons_locked && value != 0;
    case STOP_INPUT_SET_MODE: return value != 0;
    case STOP_INPUT_SET_MOTOR: return value > 0;
    case STOP_INPUT_STOP_BUTTON:
    case STOP_INPUT_CONFIG:
    case STOP_INPUT_STOP:
    default: return false;
    }
}

bool stop_latch_input(stop_latch_t* latch, stop_input_t input, int value, bool buttons_locked) {
    if (!latch->latched || !stop_latch_input_clears(input, value, buttons_locked)) return false;
    latch->latched = false;
    return true;
}

stop_plugin_t stop_latch_plugin(stop_latch_t* latch) {
    if (!latch->latched) return STOP_PLUGIN_ALLOWED;
    if (latch->refusal_logged) return STOP_PLUGIN_REFUSED;
    latch->refusal_logged = true;
    return STOP_PLUGIN_REFUSED_LOG;
}

const char* stop_input_name(stop_input_t input) {
    switch (input) {
    case STOP_INPUT_BUTTON: return "a button";
    case STOP_INPUT_STOP_BUTTON: return "the STOP button";
    case STOP_INPUT_KNOB: return "the knob";
    case STOP_INPUT_SET_MODE: return "setMode";
    case STOP_INPUT_SET_MOTOR: return "setMotor";
    case STOP_INPUT_CONFIG: return "a settings change";
    case STOP_INPUT_STOP: return "stop";
    default: return "?";
    }
}
