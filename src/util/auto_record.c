#include "util/auto_record.h"
#include "orgasm_control.h"

auto_record_action_t auto_record_step(
    auto_record_t* ar, int mode, unsigned long now_ms, bool enabled, bool recording_open
) {
    // Nothing is open, so nothing here is ours. (The logger reports every close; this only keeps
    // a missed report from ever finishing a later recording.)
    if (!recording_open) auto_record_closed(ar);

    if (ar->last_mode < 0) {
        // First step after boot: a session already running is not a session start.
        ar->last_mode = mode;
        return AUTO_RECORD_NOTHING;
    }
    int prev = ar->last_mode;
    ar->last_mode = mode;

    if (mode != prev) {
        if (mode == OC_AUTOMAITC_CONTROL) {
            if (ar->post_roll) {
                // The session goes on in the same recording.
                ar->post_roll = false;
            } else if (prev == OC_MANUAL_CONTROL && enabled && !recording_open) {
                return AUTO_RECORD_START;
            }
        } else if (mode == OC_MANUAL_CONTROL && ar->auto_started && !ar->post_roll) {
            ar->post_roll = true;
            ar->post_roll_start_ms = now_ms;
        }
    }

    if (ar->post_roll && now_ms - ar->post_roll_start_ms >= AUTO_RECORD_POST_ROLL_MS) {
        return AUTO_RECORD_FINISH;
    }
    return AUTO_RECORD_NOTHING;
}

void auto_record_started(auto_record_t* ar, bool ok) {
    ar->auto_started = ok;
    ar->post_roll = false;
}

void auto_record_closed(auto_record_t* ar) {
    ar->auto_started = false;
    ar->post_roll = false;
}
