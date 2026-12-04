#ifndef __util__arousal_limit_h
#define __util__arousal_limit_h

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The limit that edging decisions use: the saved Arousal Limit (sensitivity_threshold) plus the
 * session offset a plugin sets with set_arousal_threshold_offset(), and how far down that offset
 * may bring it. Plain arithmetic, so the native tests can run it (test_arousal_limit.c).
 */

// The lowest limit there has ever been, whatever the settings.
#define AROUSAL_LIMIT_MIN 10

// Range of arousal_limit_floor_percent; 0 is off.
#define AROUSAL_LIMIT_FLOOR_PERCENT_MAX 100

/**
 * The lowest value the limit in use can take: `floor_percent` percent of the saved limit, and
 * never less than AROUSAL_LIMIT_MIN. With floor_percent 0 (or less) it is AROUSAL_LIMIT_MIN, as
 * it was before the setting existed. Values above 100 count as 100.
 */
int arousal_limit_floor(int limit, int floor_percent);

/**
 * The limit in use: limit + offset, but not below arousal_limit_floor(). The floor only holds an
 * offset back from lowering the limit; an offset that raises it is not limited here.
 */
int arousal_limit_effective(int limit, int offset, int floor_percent);

#ifdef __cplusplus
}
#endif

#endif
