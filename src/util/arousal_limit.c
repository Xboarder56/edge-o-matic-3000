#include "util/arousal_limit.h"
#include <stdint.h>

int arousal_limit_floor(int limit, int floor_percent) {
    if (floor_percent <= 0) return AROUSAL_LIMIT_MIN;
    if (floor_percent > AROUSAL_LIMIT_FLOOR_PERCENT_MAX) floor_percent = AROUSAL_LIMIT_FLOOR_PERCENT_MAX;

    // 64-bit: the limit is at most 65535 from the config file, but nothing here relies on that.
    int64_t floor = (int64_t)limit * floor_percent / 100;
    return floor > AROUSAL_LIMIT_MIN ? (int)floor : AROUSAL_LIMIT_MIN;
}

int arousal_limit_effective(int limit, int offset, int floor_percent) {
    // The sum as it has always been taken, in int, written so that an absurd offset wraps round
    // by definition instead of by accident. (A sum that wraps comes out negative and gives the
    // floor: the motor stops sooner, which is the harmless side.)
    int effective = (int)((unsigned)limit + (unsigned)offset);
    int floor = arousal_limit_floor(limit, floor_percent);
    return effective >= floor ? effective : floor;
}
