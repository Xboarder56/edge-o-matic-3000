#ifndef __util__relax_gate_h
#define __util__relax_gate_h

#ifdef __cplusplus
extern "C" {
#endif

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>

/**
 * The relaxation rule of the orgasm detector (od_relax_gate, off by default): a contraction counts
 * on the rhythmic path only if the pressure came back below baseline + od_relax_gate_counts since
 * the contraction counted before it ("complete relaxation between contractions"). The first one of
 * an episode always counts. Header only: the native tests use it as it is.
 *
 * The detector keeps `lowest`, the lowest pressure above the baseline since the last counted peak:
 * relax_gate_reset() at the start of an episode and after each counted peak, relax_gate_track()
 * on every reading while it looks for peaks.
 */

#define RELAX_GATE_NONE LONG_MAX

static inline void relax_gate_reset(long* lowest) {
    *lowest = RELAX_GATE_NONE;
}

static inline void relax_gate_track(long* lowest, long above_baseline) {
    if (above_baseline < *lowest) *lowest = above_baseline;
}

/** Whether a peak found now is not counted. `counted`: peaks counted so far in this episode. */
static inline bool relax_gate_skip(bool on, long relax_counts, uint8_t counted, long lowest) {
    return on && counted > 0 && lowest > relax_counts;
}

#ifdef __cplusplus
}
#endif

#endif
