#include "util/control_gap.h"

bool control_gap_step(control_gap_t* gap, uint32_t sample_ms) {
    if (!gap->started) {
        // Before the first control step the sample time is still 0.
        if (sample_ms == 0) return false;
        gap->started = true;
        gap->last_ms = sample_ms;
        return false;
    }
    if (sample_ms == gap->last_ms) return false;

    uint32_t gap_ms = sample_ms - gap->last_ms;
    gap->last_ms = sample_ms;
    if (gap_ms <= gap->max_gap_ms) return false;
    gap->max_gap_ms = gap_ms;
    gap->max_at_ms = sample_ms;
    return true;
}

void control_gap_reset(control_gap_t* gap) {
    gap->max_gap_ms = 0;
    gap->max_at_ms = 0;
}
