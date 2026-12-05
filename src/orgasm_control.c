#include "orgasm_control.h"
#include "accessory_driver.h"
#include "config.h"
#include "data_logger.h"
#include "eom-hal.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "orgasm_detection.h"
#include "system/event_manager.h"
#include "system/websocket_handler.h"
#include "ui/control_lock.h"
#include "ui/ui.h"
#include "update_mode.h"
#include "util/arousal_limit.h"
#include "util/control_report.h"
#include "util/i18n.h"
#include "util/running_average.h"
#include "util/stop_latch.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static const char* TAG = "orgasm_control";

static const char* orgasm_output_mode_str[] = {
    "MANUAL_CONTROL",
    "AUTOMAITC_CONTROL",
    "PLUGIN_CONTROL",
};

// Highest arousal value. Additions stop here instead of wrapping around to zero.
#define OC_AROUSAL_MAX 65535.0f

// Longest time a single control tick may stand for. A tick normally covers 20 to 30 ms. When the
// main loop was blocked (menu, toast, SD card write), the tick after it counts as this long at
// most, so arousal is held and the motor ramp does not jump, as it always has been. With a low
// update_frequency_hz every tick is long, so the limit is never less than two update periods.
#define OC_TICK_MAX_S 0.100f

// arousal_decay_rate is the percentage of arousal retained over this many control ticks of the
// releases up to 2.1.0 (see OC_LEGACY_TICK_S). It is the constant the decay has always used; the
// setting's meaning is unchanged.
#define OC_DECAY_RATE_STEPS 50.0f

static struct {
    unsigned long last_update_ms;
    int64_t last_update_us;
    // Seconds the current control tick stands for (0 on the very first tick).
    float tick_s;
    // The pressure averaging window. Only the control task (orgasm_control_updateArousal) reads,
    // replaces or frees it; other tasks read pressure_average instead.
    running_average_t* average;
    // The pressure_smoothing value the window was last sized for (or tried and failed).
    uint8_t average_size;
    // The latest average, set once per tick. A 16-bit aligned store: other tasks (httpd, plugins,
    // UI) read it at any time without seeing half an update.
    volatile uint16_t pressure_average;
    uint16_t last_value;
    uint16_t pressure_value;
    uint16_t peak_start;
    // The accumulator. A float, so a tick of any length can be applied to it.
    float arousal_exact;
    // arousal_exact rounded: the value the display, plugins, accessories and logs see, and the
    // one compared against the threshold.
    uint16_t arousal;
    uint8_t update_flag;
    // False until the first pressure reading has been taken.
    bool primed;
    // peak_start with its fraction, for the optional slow creep (arousal_drift_follow_s).
    float trough_exact;
} arousal_state;

typedef enum {
    OC_STATE_RUNNING,
    OC_STATE_COOLDOWN,
    OC_STATE_RESUMING,
} oc_control_state_t;

static struct {
    orgasm_output_mode_t output_mode;
    vibration_mode_t vibration_mode;
    uint8_t control_motor;
    uint8_t prev_control_motor;
    float motor_speed;
    oc_control_state_t control_state;
    unsigned long cooldown_start_ms;
    unsigned long resume_start_ms;
    unsigned long cooldown_jitter_ms;
} output_state;

// The latest sample as published for readers on other tasks, see orgasm_control_get_sample_info().
static portMUX_TYPE sample_lock = portMUX_INITIALIZER_UNLOCKED;
static orgasm_control_sample_info_t sample_info = { .ctl = "resuming" };

// See orgasm_control_get_denial_reason(). Written and read on the control task; a read from
// another task sees one pointer or the other.
static const char* volatile denial_reason;

/*
 * The user stop (WebSocket "stop"; doc/WebSocket.md). orgasm_control_stop() can run on any task
 * and never waits: it latches, then stops the motor at once with plain stores and one motor write.
 * The control task finishes the job at its next step (_apply_stop): the vibration mode is
 * stopped, the accessories and plugins are told, and from then on every step checks the latch.
 *
 * stop_lock guards stop_latch only, for a few instructions; nothing else is done under it.
 * stop_latched mirrors stop_latch.latched for the motor write in _set_speed, read without the
 * lock (an aligned bool).
 */
static portMUX_TYPE stop_lock = portMUX_INITIALIZER_UNLOCKED;
static stop_latch_t stop_latch = STOP_LATCH_INIT;
static volatile bool stop_latched;
// The last stop (stop_latch.seq) the control task has applied. Control task only.
static uint32_t stop_applied_seq;

#define update_check(variable, value)                                                              \
    {                                                                                              \
        if (variable != (value)) {                                                                 \
            ESP_LOGD(TAG, "updated: %s = %s", #variable, #value);                                  \
            variable = value;                                                                      \
            arousal_state.update_flag = ocTRUE;                                                    \
        }                                                                                          \
    }

/**
 * @brief Simplified method to set speed, which also handles broadcasting the event.
 * @param speed
 */
static uint8_t last_speed;

/**
 * @brief Store a new arousal value, limited to 0..OC_AROUSAL_MAX, and flag a change of the
 *        rounded value.
 */
static void _set_arousal(float value) {
    // Also catches NaN. Values this small are a decay that has finished.
    if (!(value >= 0.01f)) value = 0.0f;
    if (value > OC_AROUSAL_MAX) value = OC_AROUSAL_MAX;

    arousal_state.arousal_exact = value;

    uint16_t rounded = (uint16_t)(value + 0.5f);
    if (rounded != arousal_state.arousal) {
        arousal_state.arousal = rounded;
        arousal_state.update_flag = ocTRUE;
    }
}

float orgasm_control_get_tick_seconds(void) {
    return arousal_state.tick_s;
}

static void _set_speed(uint8_t speed) {
    // The latch holds the motor at 0, whatever this step worked out.
    if (stop_latched) speed = 0;
    if (speed == last_speed) return;
    last_speed = speed;

    eom_hal_set_motor_speed(speed);
    if (speed != 0 && stop_latched) {
        // A stop landed between the check above and the write: it has written 0 already, and
        // this write must not outlast it. The control task finishes the stop at its next step.
        last_speed = 0;
        speed = 0;
        eom_hal_set_motor_speed(0);
    }
    // update_flag makes the stats page redraw. Don't force a full UI redraw here: in automatic
    // mode the speed changes nearly every tick, and that would repaint menus at the tick rate.
    arousal_state.update_flag = ocTRUE;
    event_manager_dispatch(EVT_SPEED_CHANGE, NULL, speed);
}

void orgasm_control_init(void) {
    output_state.output_mode = OC_MANUAL_CONTROL;
    output_state.vibration_mode = Config.vibration_mode;
    output_state.control_state = OC_STATE_RESUMING;
    output_state.resume_start_ms = esp_timer_get_time() / 1000UL;
    output_state.cooldown_start_ms = 0;
    output_state.cooldown_jitter_ms = 0;

    arousal_state.average_size = Config.pressure_smoothing;
    running_average_init(&arousal_state.average, arousal_state.average_size);
    arousal_state.pressure_average = 0;
    arousal_state.primed = false;
    arousal_state.last_update_us = 0;
    arousal_state.tick_s = 0.0f;

    orgasm_detection_init();
}

// Rename to get_vibration_mode_controller();
static const vibration_mode_controller_t* orgasm_control_getVibrationMode() {
    switch (Config.vibration_mode) {
    case Enhancement: return &EnhancementController;

    default:
    case Depletion: return &DepletionController;

    case Pattern: return &PatternController;

    case RampStop: return &RampStopController;
    }
}

// Smallest rise that counts: a tenth of the limit unless a fixed gate is configured.
static long _peak_min_amplitude(void) {
    int fixed_gate = Config.arousal_peak_min_amplitude;
    return fixed_gate > 0 ? fixed_gate : orgasm_control_get_effective_threshold() / 10;
}

/**
 * arousal_early_stop: a squeeze adds its height to arousal only when the pressure turns down
 * again, so a squeeze that takes arousal over the limit stops the motor at its peak. This says
 * the same thing while the squeeze is still rising: its rise so far, added now, would take
 * arousal over the limit. The rise is measured exactly as the peak logic in
 * orgasm_control_updateArousal() will measure it (last_value - peak_start, counted only from the
 * gate upward), so it never counts a rise that the peak logic would ignore if the pressure turned
 * down at this step.
 *
 * Read-only: the stored arousal, the display and the event arguments do not change.
 */
static bool _rising_squeeze_over_limit(void) {
    long rise = (long)arousal_state.last_value - (long)arousal_state.peak_start;
    if (rise <= 0 || rise < _peak_min_amplitude()) return false;
    return (long)arousal_state.arousal + rise > (long)orgasm_control_get_effective_threshold();
}

/**
 * The test that stops the motor (RUNNING) and keeps it stopped (COOLDOWN).
 *
 * arousal_early_stop only ever adds a reason: this is the test of every release so far, OR the
 * rising squeeze. With the setting off it is the old test. With it on, and the same state, the
 * motor is stopped at every step at which the old test stops it.
 *
 * The same test must serve both states. With the rising squeeze counted only for the stop, a
 * slow squeeze stopped the motor, the cooldown ran out while the squeeze was still rising (stored
 * arousal still below the limit), the motor restarted, and the squeeze then peaked inside the
 * hold-off: several denials for one squeeze, and the motor on at the peak, where the old test
 * has it off.
 */
static control_over_t _over_limit_reason(void) {
    if (arousal_state.arousal > orgasm_control_get_effective_threshold()) return CONTROL_OVER_LIMIT;
    if (Config.arousal_early_stop && _rising_squeeze_over_limit()) return CONTROL_OVER_EARLY_STOP;
    return CONTROL_OVER_NONE;
}

static bool _over_limit(void) {
    return _over_limit_reason() != CONTROL_OVER_NONE;
}

/**
 * Resize the pressure averaging window when pressure_smoothing has changed, so a change from
 * the console, WebSocket configSet or a plugin applies on the next tick instead of after a restart.
 *
 * Runs on the control task only, which is the only code that touches arousal_state.average:
 * other tasks read arousal_state.pressure_average, so freeing the old window here cannot leave
 * anyone reading freed memory. Not called from an ISR.
 *
 * The new window is filled with the current average, so the average carries on from where it
 * was instead of dropping to 0 or jumping to the latest reading (with "Use average values" on, a
 * jump would look like a peak). If the new window cannot be allocated the old one stays in use;
 * this is logged once per value and tried again when the value next changes.
 */
static void _apply_pressure_smoothing(void) {
    // Read once: another task can change it at any moment. configSet stores a value before it is
    // range-checked, so 0 can arrive; it keeps the current window until the checked value lands.
    uint8_t size = Config.pressure_smoothing;
    if (size == arousal_state.average_size || size < 1) return;
    arousal_state.average_size = size;

    running_average_t* next = NULL;
    running_average_init(&next, size);
    if (next == NULL) {
        ESP_LOGW(
            TAG,
            "pressure_smoothing %u: not enough memory, keeping %u",
            (unsigned)size,
            arousal_state.average != NULL ? (unsigned)arousal_state.average->window : 0U
        );
        return;
    }

    if (arousal_state.primed) {
        uint16_t avg = arousal_state.average != NULL
                           ? running_avergae_get_average(arousal_state.average)
                           : arousal_state.pressure_value;
        for (size_t i = 0; i < next->window; i++) {
            running_average_add_value(next, avg);
        }
    }

    running_average_t* old = arousal_state.average;
    arousal_state.average = next;
    running_average_dispose(old);
    ESP_LOGI(TAG, "pressure_smoothing now %u", (unsigned)size);
}

/**
 * Main orgasm detection / edging algorithm happens here.
 * This runs once per control tick. Everything that is a rate (decay, ramps, filters) uses the
 * measured tick length, so the result does not depend on how often the tick runs.
 */
static void orgasm_control_updateArousal() {
    // Decay stale arousal value.
    //
    // Up to 2.1.0 this ran once per control tick on a whole-number arousal: multiply by
    // (rate/100)^(1/50) and round down. Rounding down removes a whole number of points per tick,
    // never less than one, so the tail of every decay is a straight line of about 35 points per
    // second whatever the rate. Tuned devices depend on that shape. It is reproduced here: work
    // out what one such tick would remove from the whole-number part, exactly as before, then
    // remove that in proportion to the time that really passed (OC_LEGACY_TICK_S per old tick).
    float decay_rate = Config.arousal_decay_rate;
    if (decay_rate < 1) decay_rate = 1;
    if (decay_rate > 99) decay_rate = 99;
    if (Config.arousal_decay_mode == 1) {
        // Optional: plain exponential, the setting is the percentage retained per second.
        _set_arousal(
            arousal_state.arousal_exact * powf(decay_rate / 100.0f, arousal_state.tick_s)
        );
    } else {
        float step_factor = expf(logf(decay_rate / 100.0f) / OC_DECAY_RATE_STEPS);
        float whole = floorf(arousal_state.arousal_exact);
        float step_loss = whole - floorf(whole * step_factor);
        if (step_loss < 1.0f) step_loss = 1.0f; // a remainder below one point still drains away
        _set_arousal(
            arousal_state.arousal_exact - step_loss * (arousal_state.tick_s / OC_LEGACY_TICK_S)
        );
    }

    // Acquire new pressure and take average:
    arousal_state.pressure_value = eom_hal_get_pressure_reading();
    _apply_pressure_smoothing();
    if (!arousal_state.primed && arousal_state.average != NULL) {
        // Fill the averaging window with the first reading so the average does not climb from zero.
        for (size_t i = 1; i < arousal_state.average->window; i++) {
            running_average_add_value(arousal_state.average, arousal_state.pressure_value);
        }
    }
    running_average_add_value(arousal_state.average, arousal_state.pressure_value);
    arousal_state.pressure_average = running_avergae_get_average(arousal_state.average);
    long p_avg = arousal_state.pressure_average;
    long p_check = Config.use_average_values ? p_avg : arousal_state.pressure_value;

    if (!arousal_state.primed) {
        // Start the peak tracker at the first reading. Starting it at zero counted power-on as
        // one peak as tall as the resting pressure.
        arousal_state.last_value = p_check;
        arousal_state.peak_start = p_check;
        arousal_state.primed = true;
    }

    // Optional: let the low point creep up toward the current pressure, so that a slow upward
    // drift of the resting pressure is not counted as a series of peaks. Each setting is read
    // once: another task can change it between two reads.
    int drift_follow_s = Config.arousal_drift_follow_s;
    if (drift_follow_s > 0) {
        if (fabsf((float)arousal_state.peak_start - arousal_state.trough_exact) > 1.0f) {
            arousal_state.trough_exact = (float)arousal_state.peak_start; // the peak logic moved it
        }
        if ((float)p_check > arousal_state.trough_exact) {
            arousal_state.trough_exact +=
                ((float)p_check - arousal_state.trough_exact) *
                (1.0f - expf(-arousal_state.tick_s / (float)drift_follow_s));
            arousal_state.peak_start = (uint16_t)arousal_state.trough_exact;
        }
    }

    long peak_min_amplitude = _peak_min_amplitude();

    // Increment arousal
    if (p_check < arousal_state.last_value) {                      // falling edge of peak
        if (arousal_state.last_value > arousal_state.peak_start) { // first tick past peak?
            if (arousal_state.last_value - arousal_state.peak_start >= peak_min_amplitude) { // big peak

                _set_arousal(
                    arousal_state.arousal_exact +
                    (float)(arousal_state.last_value - arousal_state.peak_start)
                );

                arousal_state.peak_start = p_check;
            }
        }

        if (p_check < arousal_state.peak_start) {
            // run this value down to a new minimum after a peak detected.
            arousal_state.peak_start = p_check;
        }
    }

    arousal_state.last_value = p_check;

    // Update accessories:
    if (arousal_state.update_flag) {
        event_manager_dispatch(EVT_AROUSAL_CHANGE, NULL, arousal_state.arousal);
        // websocket_driver_broadcast_arousal(arousal_state.arousal);

        // Update LED for Arousal Color
        if (output_state.output_mode == OC_AUTOMAITC_CONTROL) {
            float arousal_perc = orgasm_control_get_arousal_percent() * 255.0f;
            if (arousal_perc > 255.0f) arousal_perc = 255.0f;
            eom_hal_set_encoder_rgb(arousal_perc, 255 - arousal_perc, 0);
        }
    }
}

static void orgasm_control_updateMotorSpeed() {
    if (!output_state.control_motor) {
        _set_speed(eom_hal_get_motor_speed());
        return;
    }

    if (output_state.output_mode == OC_PLUGIN_CONTROL) {
        // A plugin owns motor_speed directly via set_motor_speed(); the
        // automatic edging state machine stands down entirely.
        uint8_t speed = orgasm_control_get_motor_speed();
        _set_speed(speed);
        return;
    }

    const vibration_mode_controller_t* controller = orgasm_control_getVibrationMode();
    controller->tick(output_state.motor_speed, arousal_state.arousal);

    unsigned long now_ms = esp_timer_get_time() / 1000UL;

    switch (output_state.control_state) {
    case OC_STATE_RUNNING: {
        // Motor is on, arousal detection active.
        float next_speed = controller->increment();
        update_check(output_state.motor_speed, next_speed);

        if (output_state.motor_speed > Config.motor_max_speed) {
            output_state.motor_speed = Config.motor_max_speed;
        }

        // Detect arousal threshold breach (guard: hold-off must have elapsed). The reason is
        // kept for the denial event; the test is _over_limit().
        control_over_t over = _over_limit_reason();
        if (over != CONTROL_OVER_NONE &&
            output_state.motor_speed > 0 &&
            (now_ms - output_state.resume_start_ms) >= (unsigned long)Config.arousal_holdoff_ms) {
            float edge_response = controller->on_edge();

            if (edge_response <= 0) {
                // Denial: transition RUNNING -> COOLDOWN
                output_state.control_state = OC_STATE_COOLDOWN;
                output_state.cooldown_start_ms = now_ms;
                output_state.cooldown_jitter_ms =
                    (Config.cooldown_random_ms > 0)
                        ? (unsigned long)(random() % Config.cooldown_random_ms)
                        : 0;
                controller->stop();
                output_state.motor_speed = 0;
                arousal_state.update_flag = ocTRUE;
                // Handlers get the arguments they always got; one that wants the reason asks.
                denial_reason = control_over_name(over);
                event_manager_dispatch(EVT_ORGASM_DENIAL, NULL, arousal_state.arousal);
                denial_reason = NULL;
                ESP_LOGD(
                    TAG, "RUNNING -> COOLDOWN (jitter: %lu ms)", output_state.cooldown_jitter_ms
                );
            } else {
                // Permit: stay running at the returned speed
                output_state.motor_speed = edge_response;
                arousal_state.update_flag = ocTRUE;
                event_manager_dispatch(EVT_ORGASM_PERMIT, NULL, arousal_state.arousal);
            }
        }
        break;
    }

    case OC_STATE_COOLDOWN: {
        // Motor is off, waiting for cooldown to expire.
        output_state.motor_speed = 0;

        // Anti-twitch: reset cooldown timer on arousal spike
        if (_over_limit()) {
            output_state.cooldown_start_ms = now_ms;
        }

        // Check if cooldown period has elapsed
        unsigned long cooldown_total =
            (unsigned long)Config.cooldown_delay_ms + output_state.cooldown_jitter_ms;
        if ((now_ms - output_state.cooldown_start_ms) >= cooldown_total) {
            // Transition COOLDOWN -> RESUMING
            output_state.control_state = OC_STATE_RESUMING;
            output_state.resume_start_ms = now_ms;
            output_state.motor_speed = controller->start();
            ESP_LOGD(TAG, "COOLDOWN -> RESUMING");
        }
        break;
    }

    case OC_STATE_RESUMING: {
        // Motor restarting, hold-off timer active.
        float next_speed = controller->increment();
        update_check(output_state.motor_speed, next_speed);

        if (output_state.motor_speed > Config.motor_max_speed) {
            output_state.motor_speed = Config.motor_max_speed;
        }

        // Check if hold-off period has elapsed
        if ((now_ms - output_state.resume_start_ms) >= (unsigned long)Config.arousal_holdoff_ms) {
            output_state.control_state = OC_STATE_RUNNING;
            ESP_LOGD(TAG, "RESUMING -> RUNNING");
        }
        break;
    }

    default:
        // recover from corrupted state
        output_state.control_state = OC_STATE_RESUMING;
        output_state.resume_start_ms = now_ms;
        break;
    }

    // Control motor if we are not manually doing so.
    if (output_state.control_motor) {
        uint8_t speed = orgasm_control_get_motor_speed();
        _set_speed(speed);
    }
}

orgasm_output_mode_t orgasm_control_get_output_mode(void) {
    return output_state.output_mode;
}

const char* orgasm_control_get_output_mode_str(void) {
    if (output_state.output_mode < _OC_MODE_MAX) {
        return orgasm_output_mode_str[output_state.output_mode];
    } else {
        return "";
    }
}

orgasm_output_mode_t orgasm_control_str_to_output_mode(const char* str) {
    for (int i = 0; i < _OC_MODE_MAX; i++) {
        if (!strcasecmp(str, orgasm_output_mode_str[i])) {
            return (orgasm_output_mode_t)i;
        }
    }

    return -1;
}

/**
 * @deprecated Recording functions now delegate to data_logger module.
 * Use data_logger_start_recording(), data_logger_stop_recording(),
 * and data_logger_is_recording() directly.
 */

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"

void orgasm_control_start_recording() {
    data_logger_start_recording();
}

void orgasm_control_stop_recording() {
    data_logger_stop_recording();
}

oc_bool_t orgasm_control_is_recording() {
    return (oc_bool_t)data_logger_is_recording();
}

#pragma GCC diagnostic pop

/**
 * End of a control sample: set its time and publish what readers on other tasks may ask for,
 * as one step.
 */
static void _publish_sample(unsigned long sample_ms) {
    // Read once each: the WebSocket and plugin tasks can change the mode at any moment.
    oc_control_state_t state = output_state.control_state;
    bool automatic = output_state.output_mode == OC_AUTOMAITC_CONTROL;
    int threshold = orgasm_control_get_effective_threshold();
    const char* ctl = control_state_name((int)state);
    uint32_t left_ms = 0;

    if (automatic && state == OC_STATE_COOLDOWN) {
        left_ms = control_cooldown_left_ms(
            output_state.cooldown_start_ms, Config.cooldown_delay_ms,
            output_state.cooldown_jitter_ms, sample_ms
        );
    }

    portENTER_CRITICAL(&sample_lock);
    arousal_state.last_update_ms = sample_ms;
    sample_info.seq++;
    sample_info.sample_ms = sample_ms;
    sample_info.threshold = threshold;
    sample_info.trough = arousal_state.peak_start;
    sample_info.ctl = ctl;
    sample_info.ctl_left_ms = left_ms;
    portEXIT_CRITICAL(&sample_lock);
}

void orgasm_control_get_sample_info(orgasm_control_sample_info_t* info) {
    portENTER_CRITICAL(&sample_lock);
    *info = sample_info;
    portEXIT_CRITICAL(&sample_lock);
}

const char* orgasm_control_get_denial_reason(void) {
    return denial_reason;
}

static void _apply_stop(void);

void orgasm_control_tick() {
    // First, and on every pass of the main loop (not only when a step is due): a stop that
    // arrived since the last pass, or anything that moved away from it while it is latched.
    _apply_stop();

    // Read the setting once. Another task can change it at any moment (configSet stores a value
    // before it is range-checked), and a 0 arriving between a check and the division below
    // would crash the device.
    int update_hz = Config.update_frequency_hz;
    if (update_hz <= 0) return;

    int64_t now_us = esp_timer_get_time();
    unsigned long millis = now_us / 1000UL;
    unsigned long update_frequency_ms = 1000UL / (unsigned long)update_hz;

    if (millis - arousal_state.last_update_ms > update_frequency_ms) {
        // Time since the previous tick, in seconds. The first tick has no previous tick and
        // counts as zero. See OC_TICK_MAX_S for the upper limit.
        float tick_s = 0.0f;
        if (arousal_state.last_update_us != 0) {
            tick_s = (float)(now_us - arousal_state.last_update_us) / 1000000.0f;
            if (tick_s < 0.0f) tick_s = 0.0f;
            float tick_max_s = 2.0f / (float)update_hz;
            if (tick_max_s < OC_TICK_MAX_S) tick_max_s = OC_TICK_MAX_S;
            if (tick_s > tick_max_s) tick_s = tick_max_s;
        }
        arousal_state.tick_s = tick_s;
        arousal_state.last_update_us = now_us;

        orgasm_control_updateArousal();
        orgasm_control_updateMotorSpeed();

        // Orgasm detection — runs after arousal and motor updates
        long p_check_for_det = Config.use_average_values ? orgasm_control_get_average_pressure()
                                                         : arousal_state.pressure_value;
        orgasm_detection_tick((uint16_t)p_check_for_det, arousal_state.arousal);

        // Clench arousal boost: add to arousal while in sustained/rhythmic phase
        if (Config.od_clench_arousal_boost) {
            orgasm_detect_state_t od_state = orgasm_detection_get_state();
            if (od_state == OD_STATE_SUSTAINED || od_state == OD_STATE_RHYTHMIC) {
                // The setting is points per tick of the length the loop has always run at.
                _set_arousal(
                    arousal_state.arousal_exact + (float)Config.od_clench_arousal_boost_amount *
                                                      (arousal_state.tick_s / OC_LEGACY_TICK_S)
                );
                arousal_state.update_flag = ocTRUE;
            }
        }

        _publish_sample(millis);

        // Data logging (CSV + serial) handled by data_logger module
        data_logger_tick(arousal_state.last_update_ms);
    }
}

unsigned long orgasm_control_get_last_update_ms(void) {
    return arousal_state.last_update_ms;
}

oc_bool_t orgasm_control_updated() {
    return arousal_state.update_flag;
}

void orgasm_control_clear_update_flag(void) {
    arousal_state.update_flag = ocFALSE;
}

/**
 * Returns a normalized motor speed from 0..255
 * @return normalized motor speed byte
 */
uint8_t orgasm_control_get_motor_speed() {
    if (output_state.motor_speed < 0) return 0;
    if (output_state.motor_speed > 255)
        return 255;
    else
        return (uint8_t)floor(output_state.motor_speed);
}

float orgasm_control_get_motor_speed_percent() {
    return (float)orgasm_control_get_motor_speed() / 255.0f;
}

uint16_t orgasm_control_get_arousal() {
    return arousal_state.arousal;
}

float orgasm_control_get_arousal_percent() {
    return (float)arousal_state.arousal / orgasm_control_get_effective_threshold();
}

void orgasm_control_increment_arousal_threshold(int threshold) {
    int current = Config.sensitivity_threshold;
    // 64-bit: long is 32 bits on this target, and a plugin can pass any int.
    int64_t next = (int64_t)current + threshold;
    if (threshold > 0) {
        // The knob had no upper end: a long turn could set a limit arousal never reaches, so the
        // motor never stopped. Stop where the menu stops, without lowering a higher value that was
        // set on purpose in the config file or over the API.
        int cap = current > OC_AROUSAL_LIMIT_MENU_MAX ? current : OC_AROUSAL_LIMIT_MENU_MAX;
        if (next > cap) next = cap;
    }
    if (next < 10) next = 10;
    orgasm_control_set_arousal_threshold((int)next);
}

void orgasm_control_set_arousal_threshold(int threshold) {
    // Sensitivity threshold of 0 prevents horrible issues from happening.
    // It also prevents confusing the customers, which is a big win I'd say.
    // The top matches the config file limit (arousal is a 16-bit value).
    if (threshold > 65535) threshold = 65535;
    Config.sensitivity_threshold = threshold >= 10 ? threshold : 10;
    config_enqueue_save(300);
}

int orgasm_control_get_arousal_threshold(void) {
    return Config.sensitivity_threshold;
}

// Written by the plugin task, read by the main task; an aligned int store is atomic here.
static volatile int threshold_offset;

// Arousal Limit + the plugin's offset, held at arousal_limit_floor_percent of the Arousal Limit
// (off by default) and never below 10.
int orgasm_control_get_effective_threshold(void) {
    return arousal_limit_effective(
        Config.sensitivity_threshold, threshold_offset, Config.arousal_limit_floor_percent
    );
}

void orgasm_control_set_threshold_offset(int offset) {
    threshold_offset = offset;
    arousal_state.update_flag = ocTRUE;
}

int orgasm_control_get_threshold_offset(void) {
    return threshold_offset;
}

/**
 * A plugin asks for motor control, automatic mode or a speed: false while the user stop is
 * latched. The first refusal after a stop is logged; the others are not, so a plugin that keeps
 * asking (smart-lock on every tick) fills neither the log nor the screen.
 */
bool orgasm_control_plugin_allowed(const char* what) {
    portENTER_CRITICAL(&stop_lock);
    stop_plugin_t verdict = stop_latch_plugin(&stop_latch);
    portEXIT_CRITICAL(&stop_lock);

    if (verdict == STOP_PLUGIN_ALLOWED) return true;
    if (verdict == STOP_PLUGIN_REFUSED_LOG) {
        ESP_LOGW(TAG, "Stopped by the user: plugin %s refused until a user action", what);
    }
    return false;
}

bool orgasm_control_start_automatic_control(void) {
    if (!orgasm_control_plugin_allowed("start_automatic_control")) return false;
    orgasm_control_set_output_mode(OC_AUTOMAITC_CONTROL);
    return output_state.output_mode == OC_AUTOMAITC_CONTROL;
}

uint16_t orgasm_control_get_last_pressure() {
    return arousal_state.pressure_value;
}

uint16_t orgasm_control_get_average_pressure() {
    // Never the window itself: the control task can replace and free it at any time.
    return arousal_state.pressure_average;
}

void orgasm_control_control_motor(orgasm_output_mode_t control) {
    orgasm_control_set_output_mode(control);
}

bool orgasm_control_request_plugin_control(void) {
    if (!orgasm_control_plugin_allowed("request_motor_control")) return false;
    orgasm_control_set_output_mode(OC_PLUGIN_CONTROL);
    return true;
}

void orgasm_control_release_plugin_control(void) {
    orgasm_control_set_output_mode(OC_MANUAL_CONTROL);
}

oc_bool_t orgasm_control_is_plugin_control(void) {
    return output_state.output_mode == OC_PLUGIN_CONTROL ? ocTRUE : ocFALSE;
}

void orgasm_control_set_motor_speed(uint8_t speed) {
    if (update_mode_active()) {
        if (speed) return;
        last_speed = 0;
    }
    output_state.motor_speed = speed;
    eom_hal_set_motor_speed(speed);
    arousal_state.update_flag = ocTRUE;
    ui_redraw_all();
}

bool orgasm_control_set_motor_speed_direct(uint8_t speed) {
    if (!orgasm_control_plugin_allowed("set_motor_speed")) return false;
    if (speed && update_mode_active()) return true;
    output_state.motor_speed = speed;
    return true;
}

void orgasm_control_set_output_mode(orgasm_output_mode_t mode) {
    if (mode != OC_MANUAL_CONTROL && update_mode_active()) return;
    orgasm_output_mode_t old = output_state.output_mode;
    output_state.output_mode = mode;
    output_state.control_motor = mode != OC_MANUAL_CONTROL;

    // Entering automatic (from manual or plugin control) restarts the vibration mode, so edging
    // never resumes with a stale cooldown or ramp left over from before a plugin took control.
    if ((old == OC_MANUAL_CONTROL && mode != OC_MANUAL_CONTROL) ||
        (old == OC_PLUGIN_CONTROL && mode == OC_AUTOMAITC_CONTROL)) {
        const vibration_mode_controller_t* controller = orgasm_control_getVibrationMode();
        output_state.motor_speed =
            (mode == OC_PLUGIN_CONTROL) ? eom_hal_get_motor_speed() : controller->start();
        output_state.control_state = OC_STATE_RESUMING;
        output_state.resume_start_ms = esp_timer_get_time() / 1000UL;
    } else if (old != OC_MANUAL_CONTROL && mode == OC_MANUAL_CONTROL) {
        const vibration_mode_controller_t* controller = orgasm_control_getVibrationMode();
        controller->stop();
        output_state.motor_speed = eom_hal_get_motor_speed();
    }
    // A session ends when control returns to manual.
    if (mode == OC_MANUAL_CONTROL) threshold_offset = 0;

    eom_hal_set_encoder_rgb(
        (mode + 1) & 0x04 ? 0xFF : 0x00,
        (mode + 1) & 0x02 ? 0xFF : 0x00,
        (mode + 1) & 0x01 ? 0xFF : 0x00
    );

    arousal_state.update_flag = ocTRUE;
    ui_redraw_all();
    event_manager_dispatch(EVT_MODE_SET, NULL, mode);
}

void orgasm_control_refresh_led(void) {
    orgasm_output_mode_t mode = output_state.output_mode;

    if (mode == OC_AUTOMAITC_CONTROL) {
        // The arousal colour, as updateArousal sets it on every change of arousal.
        float arousal_perc = orgasm_control_get_arousal_percent() * 255.0f;
        if (arousal_perc > 255.0f) arousal_perc = 255.0f;
        eom_hal_set_encoder_rgb(arousal_perc, 255 - arousal_perc, 0);
    } else {
        // The mode colour, as set_output_mode sets it.
        eom_hal_set_encoder_rgb(
            (mode + 1) & 0x04 ? 0xFF : 0x00,
            (mode + 1) & 0x02 ? 0xFF : 0x00,
            (mode + 1) & 0x01 ? 0xFF : 0x00
        );
    }
}

void orgasm_control_pause_control() {
    output_state.prev_control_motor = output_state.control_motor;
    output_state.control_motor = OC_MANUAL_CONTROL;
}

void orgasm_control_resume_control() {
    output_state.control_motor = output_state.prev_control_motor;
}

/*
 * ---- User stop (WebSocket "stop") ----
 */

void orgasm_control_stop(void) {
    // Latch first: from here on _set_speed writes only 0 and plugins are refused.
    portENTER_CRITICAL(&stop_lock);
    stop_latch_engage(&stop_latch);
    stop_latched = true;
    portEXIT_CRITICAL(&stop_lock);

    // What the device's STOP button does (manual mode, motor 0), with plain stores only: no
    // events (plugin handlers run on the caller's task), no UI, no bus, no lock that the control
    // task or a plugin can hold. control_motor first, so a control step under way that has not
    // reached its own motor write yet takes the manual path. The control task does the rest
    // (_apply_stop). Allowed during a firmware update: it only lowers the outputs.
    output_state.control_motor = OC_MANUAL_CONTROL;
    output_state.prev_control_motor = OC_MANUAL_CONTROL;
    output_state.output_mode = OC_MANUAL_CONTROL;
    output_state.motor_speed = 0;
    eom_hal_set_motor_speed(0);
    arousal_state.update_flag = ocTRUE;
}

bool orgasm_control_stop_latched(void) {
    return stop_latched;
}

uint32_t orgasm_control_stop_count(void) {
    portENTER_CRITICAL(&stop_lock);
    uint32_t seq = stop_latch.seq;
    portEXIT_CRITICAL(&stop_lock);
    return seq;
}

void orgasm_control_user_input(stop_input_t input, int value) {
    // Only the device's own inputs can be locked out.
    bool locked = (input == STOP_INPUT_BUTTON || input == STOP_INPUT_KNOB) &&
                  control_lock_is_locked();

    portENTER_CRITICAL(&stop_lock);
    bool cleared = stop_latch_input(&stop_latch, input, value, locked);
    if (cleared) stop_latched = false;
    portEXIT_CRITICAL(&stop_lock);

    if (cleared) ESP_LOGI(TAG, "Stop latch cleared by %s", stop_input_name(input));
}

/**
 * The control task's part of a stop, at the start of every pass of the main loop. Runs when a
 * stop arrived since the last pass, and also when anything has moved away from the stop while it
 * is latched (a plugin call that raced the stop, a control step whose motor write raced it): the
 * latch is put back within one pass.
 *
 * Does what orgasm_control_set_output_mode(OC_MANUAL_CONTROL) and the STOP button do, whatever
 * the mode was: the vibration mode (ramp, pattern, edging) is stopped, the motor written 0, and
 * EVT_SPEED_CHANGE 0 (accessories, Bluetooth driver plugins) and EVT_MODE_SET sent, here on the
 * control task. The recording carries on. If a user action ended the stop before this pass, the
 * effects that would undo it are left out (see the first branch).
 */
static void _apply_stop(void) {
    portENTER_CRITICAL(&stop_lock);
    uint32_t seq = stop_latch.seq;
    bool latched = stop_latch.latched;
    portEXIT_CRITICAL(&stop_lock);

    bool fresh = seq != stop_applied_seq;
    if (fresh && !latched) {
        // A user action cleared the latch before this pass (stop, then a button, the knob,
        // setMotor 100 or setMode automatic at once): what the user did last stands. The stop
        // itself wrote manual mode and motor 0; its other effects are applied here, once, as far
        // as they do not undo that action. The motor is not written: in manual mode the control
        // step passes the device's speed (0, or what the user set since) to the accessories.
        stop_applied_seq = seq;
        // The stop ended the session, before whatever the user did next.
        threshold_offset = 0;
        if (output_state.output_mode == OC_MANUAL_CONTROL) {
            // Still manual (a button, the knob, setMotor). After setMode automatic or plugin
            // control, set_output_mode has started the new mode and sent its own EVT_MODE_SET;
            // stopping the vibration mode now would undo it.
            orgasm_control_getVibrationMode()->stop();
        }
        orgasm_control_refresh_led();
        arousal_state.update_flag = ocTRUE;
        ui_redraw_all();
        ESP_LOGI(TAG, "Stop applied (stop %u), already ended by a user action", (unsigned)seq);
        if (output_state.output_mode == OC_MANUAL_CONTROL) {
            event_manager_dispatch(EVT_MODE_SET, NULL, OC_MANUAL_CONTROL);
        }
        return;
    }
    bool drifted = latched && (output_state.output_mode != OC_MANUAL_CONTROL ||
                               output_state.control_motor != OC_MANUAL_CONTROL ||
                               output_state.motor_speed != 0 || eom_hal_get_motor_speed() != 0);
    if (!fresh && !drifted) return;
    stop_applied_seq = seq;

    if (drifted) ESP_LOGW(TAG, "Stop latched: putting back manual mode and motor 0");

    orgasm_control_getVibrationMode()->stop();
    output_state.control_motor = OC_MANUAL_CONTROL;
    output_state.prev_control_motor = OC_MANUAL_CONTROL;
    output_state.output_mode = OC_MANUAL_CONTROL;
    output_state.motor_speed = 0;
    // A session ends when control returns to manual (as set_output_mode does).
    threshold_offset = 0;

    eom_hal_set_motor_speed(0);
    // Tell the accessories even if the last speed they were sent was already 0.
    last_speed = 1;
    _set_speed(0);

    orgasm_control_refresh_led();
    arousal_state.update_flag = ocTRUE;
    ui_redraw_all();
    if (fresh) {
        ESP_LOGI(TAG, "Stop applied (stop %u)", (unsigned)seq);
        event_manager_dispatch(EVT_MODE_SET, NULL, OC_MANUAL_CONTROL);
    }
}
