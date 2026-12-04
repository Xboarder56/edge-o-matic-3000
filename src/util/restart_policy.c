#include "util/restart_policy.h"

restart_policy_t restart_policy_check(bool pending, bool manual_mode, int motor_speed) {
    // An accepted restart happens whatever comes after it; a second request only hears so.
    if (pending) return RESTART_POLICY_PENDING;
    // As pluginInstall, logGet and serialCmd: not while a session may be running.
    if (!manual_mode || motor_speed > 0) return RESTART_POLICY_SESSION_ACTIVE;
    return RESTART_POLICY_GO;
}

restart_recheck_t restart_policy_recheck(bool manual_mode, int motor_speed, bool updating) {
    // The update first: it stops the motor and ends the session itself.
    if (updating) return RESTART_RECHECK_UPDATE;
    // The first check's rule; that this restart is pending is no reason to go ahead.
    if (restart_policy_check(false, manual_mode, motor_speed) == RESTART_POLICY_SESSION_ACTIVE) {
        return RESTART_RECHECK_SESSION_ACTIVE;
    }
    return RESTART_RECHECK_GO;
}
