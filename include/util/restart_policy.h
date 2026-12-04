#ifndef __util__restart_policy_h
#define __util__restart_policy_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>

/**
 * Whether the WebSocket `restart` command may restart the device now. Kept apart from
 * src/api/system.c so that it has no device dependencies and is covered by the native tests
 * (test/test_native/test_restart_policy.c).
 */
typedef enum {
    // Restart: reply, then restart a moment later.
    RESTART_POLICY_GO,
    // A restart is already on its way: reply as for the first one, start nothing more.
    RESTART_POLICY_PENDING,
    // Automatic or plugin mode runs or the motor is on: refused with session_active.
    RESTART_POLICY_SESSION_ACTIVE,
} restart_policy_t;

/**
 * @param pending     a restart was accepted already and has not happened yet
 * @param manual_mode the run mode is manual (not automatic, not plugin)
 * @param motor_speed the motor's speed now, 0 off
 */
restart_policy_t restart_policy_check(bool pending, bool manual_mode, int motor_speed);

/**
 * An accepted restart checks again before it goes ahead: after its first delay, after the wait
 * for a recording, after the settings save, and right before esp_restart(). In the time between,
 * another client, a plugin or the buttons may have started a session, or an update may have begun.
 */
typedef enum {
    RESTART_RECHECK_GO,
    // A session runs now: the restart is dropped.
    RESTART_RECHECK_SESSION_ACTIVE,
    // A firmware update began: dropped (the update restarts the device itself).
    RESTART_RECHECK_UPDATE,
} restart_recheck_t;

/**
 * @param manual_mode the run mode is manual (not automatic, not plugin)
 * @param motor_speed the motor's speed now, 0 off
 * @param updating    update mode is on (the Update menu has entered it)
 */
restart_recheck_t restart_policy_recheck(bool manual_mode, int motor_speed, bool updating);

#ifdef __cplusplus
}
#endif

#endif
