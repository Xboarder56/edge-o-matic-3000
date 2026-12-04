#ifndef __util__auto_record_h
#define __util__auto_record_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>

/**
 * record_auto_sessions: when to start and finish a recording by itself. Kept apart from
 * data_logger.c so that it has no device dependencies and is covered by the native tests
 * (test/test_native/test_auto_record.c).
 *
 * - A recording starts when automatic mode starts from manual, if none is open.
 * - Plugin control alone never starts one (a plugin may take control briefly, for a pulse), but a
 *   session that moves between automatic and plugin control keeps its recording.
 * - On the return to manual the recording runs on for AUTO_RECORD_POST_ROLL_MS (the post-roll)
 *   and is then finished. If automatic mode starts again in that time, the same recording goes
 *   on and the next return to manual starts a new post-roll. Plugin control during the post-roll
 *   neither ends nor extends it.
 * - Only a recording started here is ever finished here. One started or stopped by hand is left
 *   alone, and stopping by hand always works.
 */

// What follows the stop button belongs to the session: an orgasm the session did not prevent can
// run for about two minutes.
#define AUTO_RECORD_POST_ROLL_MS 180000UL

typedef struct {
    // Mode at the previous step (orgasm_output_mode_t), -1 before the first step.
    int last_mode;
    // The open recording was started here.
    bool auto_started;
    // The session of that recording has ended and its post-roll is running.
    bool post_roll;
    unsigned long post_roll_start_ms;
} auto_record_t;

#define AUTO_RECORD_INIT                                                                           \
    { .last_mode = -1 }

typedef enum {
    AUTO_RECORD_NOTHING,
    // Start a recording, then report the result with auto_record_started().
    AUTO_RECORD_START,
    // Finish the recording that was started here.
    AUTO_RECORD_FINISH,
} auto_record_action_t;

/**
 * @brief Call once per control step. Acts on changes of mode and on the post-roll running out,
 *        so a missing SD card gives one failed start per session, not one per step.
 *
 * @param mode            Current output mode (orgasm_output_mode_t).
 * @param now_ms          Millisecond clock; may wrap.
 * @param enabled         The record_auto_sessions setting.
 * @param recording_open  A recording is open, however it was started.
 */
auto_record_action_t auto_record_step(
    auto_record_t* ar, int mode, unsigned long now_ms, bool enabled, bool recording_open
);

/** Result of the start that AUTO_RECORD_START asked for. */
void auto_record_started(auto_record_t* ar, bool ok);

/** The open recording was closed or replaced, by anyone: menu, error, or the finish asked here. */
void auto_record_closed(auto_record_t* ar);

#ifdef __cplusplus
}
#endif

#endif
