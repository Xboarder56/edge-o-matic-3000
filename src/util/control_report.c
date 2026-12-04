#include "util/control_report.h"
#include <stddef.h>

const char* control_over_name(control_over_t over) {
    switch (over) {
    case CONTROL_OVER_LIMIT: return "limit";
    case CONTROL_OVER_EARLY_STOP: return "earlyStop";
    default: return NULL;
    }
}

const char* control_state_name(int state) {
    switch (state) {
    case 0: return "running";
    case 1: return "cooldown";
    default: return "resuming";
    }
}

uint32_t control_cooldown_left_ms(
    unsigned long start_ms, long delay_ms, unsigned long jitter_ms, unsigned long now_ms
) {
    uint64_t total = (uint64_t)(delay_ms > 0 ? delay_ms : 0) + (uint32_t)jitter_ms;
    if (total > UINT32_MAX) total = UINT32_MAX;

    // Elapsed time on the 32-bit clock, right across its wrap-around. A start that is ahead of
    // `now` (see the header) comes out as a huge elapsed time: tell the two apart by which side
    // of half the clock's range it falls on.
    uint32_t elapsed = (uint32_t)now_ms - (uint32_t)start_ms;
    if (elapsed > UINT32_MAX / 2) return (uint32_t)total;

    return elapsed >= total ? 0 : (uint32_t)(total - elapsed);
}
