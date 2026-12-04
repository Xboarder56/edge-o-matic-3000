#include "util/record_request.h"

uint32_t record_request_post(record_request_t* rr, record_request_action_t action) {
    rr->action = action;
    // Number 0 is never used, so that a fresh record_request_t has no request done.
    if (++rr->posted == 0) ++rr->posted;
    return rr->posted;
}

record_request_action_t record_request_take(record_request_t* rr) {
    record_request_action_t action = rr->action;
    if (action != RECORD_REQUEST_NONE) {
        rr->action = RECORD_REQUEST_NONE;
        rr->taken = rr->posted;
    }
    return action;
}

void record_request_report(record_request_t* rr, record_result_t result) {
    rr->result = result;
    rr->done = rr->taken;
}

bool record_request_withdraw(record_request_t* rr, uint32_t id) {
    if (rr->action == RECORD_REQUEST_NONE || rr->posted != id) return false;
    rr->action = RECORD_REQUEST_NONE;
    return true;
}

bool record_request_done(const record_request_t* rr, uint32_t id, record_result_t* result) {
    // Wrap-safe "done >= id". A request replaced before it was taken is done when the one that
    // replaced it is.
    if (rr->done == 0 || (int32_t)(rr->done - id) < 0) return false;
    if (result) *result = rr->result;
    return true;
}
