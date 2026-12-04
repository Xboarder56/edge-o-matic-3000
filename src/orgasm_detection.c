#include "orgasm_detection.h"
#include "config.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "orgasm_control.h"
#include "system/event_manager.h"
#include "util/relax_gate.h"
#include <math.h>
#include <string.h>

static const char* TAG = "orgasm_detection";

// How long the pressure must have been steady before a stale baseline is re-seeded. Contractions
// of one orgasm can pause; a pause shorter than this never ends the DETECTED state. If
// od_recovery_ms plus one second is longer, that applies instead.
#define OD_AUTO_REZERO_QUIET_MS 10000UL

// A gap between two readings longer than this starts the steady run again. It has to be shorter
// than a contraction, so that a blocked main loop cannot hide one, and longer than any ordinary
// control tick (about 30 ms at the default update_frequency_hz).
#define OD_STEADY_MAX_GAP_MS 150UL

// Ring buffer for peak timestamps and amplitudes
#define PEAK_RING_SIZE 8

typedef struct {
    unsigned long timestamp_ms;
    uint16_t amplitude; // peak-to-trough excursion
} peak_record_t;

static struct {
    orgasm_detect_state_t state;

    // Baseline tracking (slow EMA, ~5 s time constant)
    float baseline;
    bool baseline_initialized;

    // Sustained phase timing
    unsigned long sustained_start_ms;
    unsigned long last_above_threshold_ms;

    // Last time the detector was in a state that is not watched for a stale baseline, or the
    // pressure was back at the baseline.
    unsigned long last_near_baseline_ms;

    // Steady run: the lowest and highest reading since the pressure last moved by a contraction's
    // worth, when that run began, and the time of the latest reading.
    uint16_t steady_min;
    uint16_t steady_max;
    unsigned long steady_start_ms;
    unsigned long steady_last_ms;

    // Peak detection (simple 3-sample comparator)
    uint16_t prev_pressure[3]; // [oldest, mid, newest]
    uint8_t prev_count;        // how many samples we've collected
    uint16_t peak_trough;      // running local minimum for peak amplitude calc

    // Rhythmic peak ring buffer
    peak_record_t peaks[PEAK_RING_SIZE];
    uint8_t peak_write_idx;
    uint8_t peak_count; // total peaks detected in current episode
    // Lowest pressure above the baseline since the last counted peak (od_relax_gate).
    long relax_lowest;

    // Detection result
    bool last_was_rhythmic;
    unsigned long detected_at_ms;

    // Last computed interval for logging
    uint16_t last_interval_ms;
} det;

// ---- Internal helpers

static unsigned long _now_ms(void) {
    return (unsigned long)(esp_timer_get_time() / 1000UL);
}

/**
 * @brief Update the slow EMA baseline tracker.
 *
 * Time constant is 250 control ticks of the releases up to 2.1.0 (written there as "5 seconds at
 * 50 Hz"), which is about 7 seconds (250 x OC_LEGACY_TICK_S). For a tick of tick_s seconds:
 *   alpha = 1 - exp(-(tick_s / OC_LEGACY_TICK_S) / 250)
 * 
 * Parts of this algorithm were derived from the Mercury chamber position tracking. Support will not
 * be provided to try and understand this, the full documentation is internal.
 */
static void _update_baseline(uint16_t pressure) {
    if (!det.baseline_initialized) {
        det.baseline = (float)pressure;
        det.baseline_initialized = true;
        return;
    }

    float tau_ticks = 5.0f * 50.0f;
    float alpha =
        1.0f - expf(-(orgasm_control_get_tick_seconds() / OC_LEGACY_TICK_S) / tau_ticks);

    // Only track baseline downward or during IDLE — don't chase sustained clenches upward.
    if (det.state == OD_STATE_IDLE) {
        det.baseline = det.baseline + alpha * ((float)pressure - det.baseline);
    } else {
        // During active detection, only let baseline drift downward (or very slowly up).
        if (pressure < det.baseline) {
            det.baseline = det.baseline + alpha * ((float)pressure - det.baseline);
        }
    }
}

/**
 * @brief Simple 3-sample peak detector. Returns true if prev_pressure[1] is a local maximum
 *        above the minimum amplitude threshold.
 */
static bool _detect_peak(uint16_t* out_amplitude) {
    if (det.prev_count < 3) return false;

    uint16_t a = det.prev_pressure[0];
    uint16_t b = det.prev_pressure[1]; // candidate peak
    uint16_t c = det.prev_pressure[2];

    if (b > a && b >= c) {
        // Local maximum found. Compute amplitude as peak - trough.
        uint16_t amplitude = (b > det.peak_trough) ? (b - det.peak_trough) : 0;

        if (amplitude >= (uint16_t)Config.od_peak_min_amplitude) {
            *out_amplitude = amplitude;
            det.peak_trough = c; // reset trough for next peak
            return true;
        }
    }

    // Track trough (running minimum since last peak)
    if (c < det.peak_trough) {
        det.peak_trough = c;
    }

    return false;
}

/**
 * @brief Record a detected peak into the ring buffer.
 */
static void _record_peak(unsigned long timestamp_ms, uint16_t amplitude) {
    det.peaks[det.peak_write_idx].timestamp_ms = timestamp_ms;
    det.peaks[det.peak_write_idx].amplitude = amplitude;
    det.peak_write_idx = (det.peak_write_idx + 1) % PEAK_RING_SIZE;
    det.peak_count++;
    relax_gate_reset(&det.relax_lowest);
}

/**
 * @brief A peak found by _detect_peak() that the relaxation rule (od_relax_gate) does not count:
 * the pressure has not come back near the baseline since the last counted peak.
 */
static bool _relax_skip(void) {
    return relax_gate_skip(
        Config.od_relax_gate, Config.od_relax_gate_counts, det.peak_count, det.relax_lowest
    );
}

/**
 * @brief Check if the last N peaks form a rhythmic pattern within the configured interval bounds.
 * @param min_consecutive  Minimum consecutive peaks that must be in rhythm.
 * @return true if rhythmic pattern detected.
 */
static bool _check_rhythmic(int min_consecutive) {
    if (det.peak_count < (uint8_t)min_consecutive) return false;

    // Walk backward through the ring buffer checking intervals.
    int consecutive = 0;
    float sum_interval = 0;
    float sum_sq_interval = 0;

    int count = det.peak_count < PEAK_RING_SIZE ? det.peak_count : PEAK_RING_SIZE;
    if (count < min_consecutive) return false;

    for (int i = 0; i < count - 1; i++) {
        int idx_newer = (det.peak_write_idx - 1 - i + PEAK_RING_SIZE) % PEAK_RING_SIZE;
        int idx_older = (det.peak_write_idx - 2 - i + PEAK_RING_SIZE) % PEAK_RING_SIZE;

        unsigned long newer = det.peaks[idx_newer].timestamp_ms;
        unsigned long older = det.peaks[idx_older].timestamp_ms;

        if (newer <= older) break; // corrupted or wrapped data

        unsigned long interval = newer - older;
        det.last_interval_ms = (uint16_t)(interval > 0xFFFF ? 0xFFFF : interval);

        if (interval < (unsigned long)Config.od_rhythmic_interval_min_ms ||
            interval > (unsigned long)Config.od_rhythmic_interval_max_ms) {
            break; // out of expected cadence range
        }

        consecutive++;
        sum_interval += (float)interval;
        sum_sq_interval += (float)interval * (float)interval;
    }

    if (consecutive < min_consecutive - 1) return false; // need N peaks = N-1 intervals

    // Check interval variance
    float n = (float)consecutive;
    float mean = sum_interval / n;
    float variance = (sum_sq_interval / n) - (mean * mean);
    float std_dev = sqrtf(variance > 0 ? variance : 0);

    return std_dev <= (float)Config.od_rhythmic_interval_variance_ms;
}

/**
 * @brief Reset detection state to IDLE.
 */
static void _reset_to_idle(void) {
    det.state = OD_STATE_IDLE;
    det.peak_count = 0;
    det.peak_write_idx = 0;
    det.peak_trough = 0xFFFF;
    det.last_interval_ms = 0;
    det.sustained_start_ms = 0;
    det.last_above_threshold_ms = 0;
    memset(det.peaks, 0, sizeof(det.peaks));
    relax_gate_reset(&det.relax_lowest);
}

// ---- Public API

void orgasm_detection_init(void) {
    memset(&det, 0, sizeof(det));
    det.peak_trough = 0xFFFF;
    det.steady_min = 0xFFFF;
    det.baseline_initialized = false;
    relax_gate_reset(&det.relax_lowest);
    ESP_LOGI(TAG, "Orgasm detection initialized (mode=%d)", Config.od_mode);
}

void orgasm_detection_tick(uint16_t pressure, uint16_t arousal) {
    unsigned long now = _now_ms();

    // Always update baseline
    _update_baseline(pressure);

    // Shift pressure history
    det.prev_pressure[0] = det.prev_pressure[1];
    det.prev_pressure[1] = det.prev_pressure[2];
    det.prev_pressure[2] = pressure;
    if (det.prev_count < 3) det.prev_count++;

    // Follow the steady run. "Steady" means the pressure has moved by less than one contraction
    // (od_peak_min_amplitude), and never by more than half of od_sustained_threshold whatever that
    // setting is. The run starts again when the pressure leaves that band, and after a gap in the
    // readings (a blocked main loop), because a contraction in the gap would not have been seen.
    int steady_limit = Config.od_peak_min_amplitude;
    if (steady_limit > Config.od_sustained_threshold / 2) {
        steady_limit = Config.od_sustained_threshold / 2;
    }
    // A gap is a pause in the readings of more than OD_STEADY_MAX_GAP_MS. Where
    // update_frequency_hz is set so low that ordinary readings are further apart than that, it is
    // a pause of more than one and a half update periods.
    unsigned long max_gap_ms = OD_STEADY_MAX_GAP_MS;
    int update_hz = Config.update_frequency_hz;
    if (update_hz > 0 && 1500UL / (unsigned long)update_hz > max_gap_ms) {
        max_gap_ms = 1500UL / (unsigned long)update_hz;
    }
    if (pressure < det.steady_min) det.steady_min = pressure;
    if (pressure > det.steady_max) det.steady_max = pressure;
    if ((int)det.steady_max - (int)det.steady_min >= steady_limit ||
        (now - det.steady_last_ms) > max_gap_ms) {
        det.steady_min = pressure;
        det.steady_max = pressure;
        det.steady_start_ms = now;
    }
    det.steady_last_ms = now;

    // Pressure relative to baseline
    long pressure_above_baseline = (long)pressure - (long)det.baseline;

    // Arousal gate: check if arousal is high enough to arm detection
    bool arousal_gate_met = true;
    if (Config.od_arousal_gate_percent > 0) {
        int gate_level =
            (orgasm_control_get_effective_threshold() * Config.od_arousal_gate_percent) / 100;
        arousal_gate_met = (arousal >= (uint16_t)gate_level);
    }

    orgasm_detect_mode_t mode = (orgasm_detect_mode_t)Config.od_mode;

    // Stale baseline release.
    //
    // Outside IDLE the baseline only follows the pressure downward, and the only way out of
    // DETECTED is for the pressure to come back near that baseline. When the resting pressure
    // itself has moved up (the plug was inflated or re-seated, the user changed posture), that
    // never happens and the detector reports nothing more for the rest of the session. A muscle
    // contraction relaxes again; a new resting level does not. So when the detector has been in
    // DETECTED with the pressure away from the baseline for od_auto_rezero_ms, and the pressure is
    // steady, take the current resting level as the new baseline and return to IDLE. Nothing
    // changes before that time has passed, and nothing changes before an orgasm has been
    // reported. od_auto_rezero_ms 0 (the default) switches this off.
    //
    // The pressure must be steady because an orgasm can last longer than od_auto_rezero_ms. A
    // baseline set between two contractions would make each further contraction look like the
    // start of a new event, and a second orgasm would be reported. While the pressure still
    // swings, the timer keeps running and the re-seed follows once the pressure has been steady
    // for OD_AUTO_REZERO_QUIET_MS. Contractions that resume after a longer pause than that are
    // reported as a new event (extra edge starts, and a second orgasm start if they form a regular
    // series again); no fixed time can rule that out, which is why this is off unless
    // od_auto_rezero_ms is set.
    //
    // With od_auto_rezero_before_orgasm the same release also applies to SUSTAINED and RHYTHMIC. That
    // stops a stale SUSTAINED state from reporting an orgasm the next time arousal reaches the
    // gate, but a stale SUSTAINED state also keeps listening for rhythmic contractions without
    // the dropout rule, so a few detections that depend on that are lost.
    //
    // The new baseline is the lowest reading of the steady run, not the latest reading.
    bool near_baseline = (pressure_above_baseline < Config.od_sustained_threshold / 2);
    // The timer restarts only well inside the recovery range. If it restarted anywhere in that
    // range, a resting level at the edge of it would restart the timer on every noisy reading
    // without ever staying inside for od_recovery_ms, and the detector would stay stuck.
    bool timer_restart = (pressure_above_baseline < Config.od_sustained_threshold / 4);
    bool watched = Config.od_auto_rezero_before_orgasm ? (det.state != OD_STATE_IDLE)
                                                   : (det.state == OD_STATE_DETECTED);
    int rezero_ms = Config.od_auto_rezero_ms;
    if (!watched || timer_restart) {
        det.last_near_baseline_ms = now;
    } else if (rezero_ms > 0 &&
               (now - det.last_near_baseline_ms) > (unsigned long)rezero_ms) {
        // Never shorter than the normal recovery plus a second: where the normal recovery rule
        // applies, it decides first.
        unsigned long quiet_ms = OD_AUTO_REZERO_QUIET_MS;
        if (Config.od_recovery_ms > 0 &&
            (unsigned long)Config.od_recovery_ms + 1000UL > quiet_ms) {
            quiet_ms = (unsigned long)Config.od_recovery_ms + 1000UL;
        }
        if ((now - det.steady_start_ms) >= quiet_ms) {
            det.baseline = (float)det.steady_min;
            ESP_LOGI(
                TAG, "Detector stuck for %d ms, re-zeroed at %.0f", rezero_ms, det.baseline
            );
            _reset_to_idle();
            det.last_near_baseline_ms = now;
            return;
        }
    }

    switch (det.state) {
    case OD_STATE_IDLE: {
        if (pressure_above_baseline >= Config.od_sustained_threshold && arousal_gate_met) {
            det.state = OD_STATE_SUSTAINED;
            det.sustained_start_ms = now;
            det.last_above_threshold_ms = now;
            det.peak_count = 0;
            det.peak_write_idx = 0;
            det.peak_trough = pressure; // init trough to current value
            det.last_interval_ms = 0;
            memset(det.peaks, 0, sizeof(det.peaks));
            relax_gate_reset(&det.relax_lowest);
            ESP_LOGD(TAG, "IDLE -> SUSTAINED (pressure=%d, baseline=%.0f)", pressure, det.baseline);
            if (Config.od_detection_armed) {
                event_manager_dispatch(EVT_EDGE_START, NULL, arousal);
            }
        }
        break;
    }

    case OD_STATE_SUSTAINED: {
        // Check for dropout: pressure fell below threshold for too long
        if (pressure_above_baseline >= Config.od_sustained_threshold) {
            det.last_above_threshold_ms = now;
        } else if ((now - det.last_above_threshold_ms) > (unsigned long)Config.od_sustained_dropout_ms) {
            ESP_LOGD(TAG, "SUSTAINED -> IDLE (dropout)");
            _reset_to_idle();
            break;
        }

        // Detect peaks for rhythmic analysis
        relax_gate_track(&det.relax_lowest, pressure_above_baseline);
        uint16_t peak_amplitude = 0;
        if (_detect_peak(&peak_amplitude) && !_relax_skip()) {
            _record_peak(now, peak_amplitude);
            ESP_LOGD(TAG, "Peak #%d detected (amplitude=%d)", det.peak_count, peak_amplitude);

            // Check for rhythmic pattern
            if (mode != OD_MODE_SUSTAINED) {
                if (_check_rhythmic(3)) {
                    det.state = OD_STATE_RHYTHMIC;
                    ESP_LOGD(TAG, "SUSTAINED -> RHYTHMIC");
                    break;
                }
            }
        }

        // Sustained-only fallback (AUTO or SUSTAINED mode)
        if (mode != OD_MODE_RHYTHMIC) {
            unsigned long sustained_ms = now - det.sustained_start_ms;
            if (sustained_ms >= (unsigned long)Config.od_sustained_fallback_ms) {
                // Check arousal gate is still met
                if (arousal_gate_met) {
                    det.state = OD_STATE_DETECTED;
                    det.last_was_rhythmic = false;
                    det.detected_at_ms = now;
                    ESP_LOGI(
                        TAG, "SUSTAINED -> DETECTED (sustained fallback, %lu ms)", sustained_ms
                    );
                    if (Config.od_detection_armed) {
                        event_manager_dispatch(EVT_ORGASM_START, NULL, arousal);
                    }
                }
            }
        }

        // Clench arousal boost
        if (Config.od_clench_arousal_boost) {
            // The boost is applied by the caller (orgasm_control) reading our state.
            // We just stay in SUSTAINED — the caller checks our state each tick.
            // We should evaluate if it would make sense to pull this logic into here,
            // but this entire file was a mess to rewrite.
        }

        break;
    }

    case OD_STATE_RHYTHMIC: {
        // Continue detecting peaks
        relax_gate_track(&det.relax_lowest, pressure_above_baseline);
        uint16_t peak_amplitude = 0;
        if (_detect_peak(&peak_amplitude) && !_relax_skip()) {
            _record_peak(now, peak_amplitude);
            ESP_LOGD(TAG, "Rhythmic peak #%d (amplitude=%d)", det.peak_count, peak_amplitude);
        }

        // Check if we've lost rhythmic pattern
        if (det.peak_count > 0) {
            int last_peak_idx = (det.peak_write_idx - 1 + PEAK_RING_SIZE) % PEAK_RING_SIZE;
            unsigned long since_last_peak = now - det.peaks[last_peak_idx].timestamp_ms;

            if (since_last_peak > (unsigned long)Config.od_rhythmic_timeout_ms) {
                // Lost rhythmic pattern — fall back to SUSTAINED, not IDLE
                det.state = OD_STATE_SUSTAINED;
                ESP_LOGD(TAG, "RHYTHMIC -> SUSTAINED (timeout %lu ms)", since_last_peak);
                break;
            }
        }

        // Check for confirmed rhythmic orgasm
        if (det.peak_count >= (uint8_t)Config.od_rhythmic_min_peaks) {
            if (_check_rhythmic(Config.od_rhythmic_min_peaks)) {
                // Halved arousal gate for rhythmic detection — we're more confident
                bool rhythmic_gate_met = true;
                if (Config.od_arousal_gate_percent > 0) {
                    int gate_level =
                        (orgasm_control_get_effective_threshold() * Config.od_arousal_gate_percent) /
                        200;
                    rhythmic_gate_met = (arousal >= (uint16_t)gate_level);
                }

                if (rhythmic_gate_met) {
                    det.state = OD_STATE_DETECTED;
                    det.last_was_rhythmic = true;
                    det.detected_at_ms = now;
                    ESP_LOGI(
                        TAG,
                        "RHYTHMIC -> DETECTED (%d peaks, last_interval=%d ms)",
                        det.peak_count,
                        det.last_interval_ms
                    );
                    if (Config.od_detection_armed) {
                        event_manager_dispatch(EVT_ORGASM_START, NULL, arousal);
                    }
                }
            }
        }
        break;
    }

    case OD_STATE_DETECTED: {
        // Wait for pressure to return to baseline range for recovery_ms

        if (near_baseline) {
            if ((now - det.detected_at_ms) >= (unsigned long)Config.od_recovery_ms) {
                ESP_LOGD(TAG, "DETECTED -> IDLE (recovered)");
                _reset_to_idle();
            }
        } else {
            // Pressure still elevated — reset recovery timer
            det.detected_at_ms = now;
        }
        break;
    }

    default: _reset_to_idle(); break;
    }
}

orgasm_detect_state_t orgasm_detection_get_state(void) {
    return det.state;
}

const char* orgasm_detection_get_state_str(void) {
    switch (det.state) {
    case OD_STATE_IDLE: return "IDLE";
    case OD_STATE_SUSTAINED: return "SUSTAINED";
    case OD_STATE_RHYTHMIC: return "RHYTHMIC";
    case OD_STATE_DETECTED: return "DETECTED";
    default: return "UNKNOWN";
    }
}

uint8_t orgasm_detection_get_peak_count(void) {
    return det.peak_count;
}

long orgasm_detection_get_sustained_ms(void) {
    if (det.state == OD_STATE_IDLE || det.sustained_start_ms == 0) return 0;
    return (long)(_now_ms() - det.sustained_start_ms);
}

long orgasm_detection_get_baseline(void) {
    return (long)det.baseline;
}

uint16_t orgasm_detection_get_last_interval_ms(void) {
    return det.last_interval_ms;
}

bool orgasm_detection_last_was_rhythmic(void) {
    return det.last_was_rhythmic;
}
