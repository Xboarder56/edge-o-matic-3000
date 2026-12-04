/**
 * Start/stop requests from the WebSocket task to the control task (src/util/record_request.c).
 */
#include "../../src/util/record_request.c"

#include <unity.h>

static record_request_t rr;

static void rr_reset(void) {
    rr = (record_request_t)RECORD_REQUEST_INIT;
}

void test_rr_nothing_waits_at_first(void) {
    rr_reset();
    TEST_ASSERT_EQUAL(RECORD_REQUEST_NONE, record_request_take(&rr));
}

void test_rr_request_is_done_only_when_reported(void) {
    rr_reset();
    record_result_t result = RECORD_RESULT_OK;
    uint32_t id = record_request_post(&rr, RECORD_REQUEST_START);
    TEST_ASSERT_FALSE(record_request_done(&rr, id, &result));
    TEST_ASSERT_EQUAL(RECORD_REQUEST_START, record_request_take(&rr));
    TEST_ASSERT_FALSE(record_request_done(&rr, id, &result)); // taken, not yet carried out
    TEST_ASSERT_EQUAL(RECORD_REQUEST_NONE, record_request_take(&rr)); // taken once
    record_request_report(&rr, RECORD_RESULT_NO_SD);
    TEST_ASSERT_TRUE(record_request_done(&rr, id, &result));
    TEST_ASSERT_EQUAL(RECORD_RESULT_NO_SD, result);
}

void test_rr_last_word_counts(void) {
    rr_reset();
    record_result_t result;
    uint32_t start = record_request_post(&rr, RECORD_REQUEST_START);
    uint32_t stop = record_request_post(&rr, RECORD_REQUEST_STOP);
    TEST_ASSERT_EQUAL(RECORD_REQUEST_STOP, record_request_take(&rr));
    record_request_report(&rr, RECORD_RESULT_OK);
    // The replaced start is answered with the result of the stop that replaced it.
    TEST_ASSERT_TRUE(record_request_done(&rr, start, &result));
    TEST_ASSERT_TRUE(record_request_done(&rr, stop, &result));
}

void test_rr_request_posted_while_one_runs_waits_for_its_own_report(void) {
    rr_reset();
    record_result_t result;
    uint32_t first = record_request_post(&rr, RECORD_REQUEST_START);
    record_request_take(&rr);
    uint32_t second = record_request_post(&rr, RECORD_REQUEST_STOP);
    record_request_report(&rr, RECORD_RESULT_OPEN_FAILED);
    TEST_ASSERT_TRUE(record_request_done(&rr, first, &result));
    TEST_ASSERT_EQUAL(RECORD_RESULT_OPEN_FAILED, result);
    TEST_ASSERT_FALSE(record_request_done(&rr, second, &result));
    TEST_ASSERT_EQUAL(RECORD_REQUEST_STOP, record_request_take(&rr));
    record_request_report(&rr, RECORD_RESULT_OK);
    TEST_ASSERT_TRUE(record_request_done(&rr, second, &result));
    TEST_ASSERT_EQUAL(RECORD_RESULT_OK, result);
}

void test_rr_numbers_wrap_and_skip_zero(void) {
    rr_reset();
    record_result_t result;
    rr.posted = rr.taken = rr.done = UINT32_MAX - 1;
    uint32_t a = record_request_post(&rr, RECORD_REQUEST_START); // UINT32_MAX
    record_request_take(&rr);
    record_request_report(&rr, RECORD_RESULT_OK);
    uint32_t b = record_request_post(&rr, RECORD_REQUEST_STOP); // wraps past 0 to 1
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, a);
    TEST_ASSERT_EQUAL_UINT32(1, b);
    TEST_ASSERT_TRUE(record_request_done(&rr, a, &result));
    TEST_ASSERT_FALSE(record_request_done(&rr, b, &result));
    record_request_take(&rr);
    record_request_report(&rr, RECORD_RESULT_OK);
    TEST_ASSERT_TRUE(record_request_done(&rr, b, &result));
}

void test_rr_withdrawn_request_never_runs(void) {
    rr_reset();
    record_result_t result;
    uint32_t id = record_request_post(&rr, RECORD_REQUEST_START);
    TEST_ASSERT_TRUE(record_request_withdraw(&rr, id));
    TEST_ASSERT_EQUAL(RECORD_REQUEST_NONE, record_request_take(&rr));
    TEST_ASSERT_FALSE(record_request_done(&rr, id, &result));
    TEST_ASSERT_FALSE(record_request_withdraw(&rr, id)); // once
}

void test_rr_taken_request_cannot_be_withdrawn(void) {
    rr_reset();
    record_result_t result;
    uint32_t id = record_request_post(&rr, RECORD_REQUEST_STOP);
    TEST_ASSERT_EQUAL(RECORD_REQUEST_STOP, record_request_take(&rr));
    TEST_ASSERT_FALSE(record_request_withdraw(&rr, id));
    record_request_report(&rr, RECORD_RESULT_OK);
    TEST_ASSERT_TRUE(record_request_done(&rr, id, &result));
}

void test_rr_withdraw_leaves_a_later_request_alone(void) {
    rr_reset();
    uint32_t first = record_request_post(&rr, RECORD_REQUEST_START);
    uint32_t second = record_request_post(&rr, RECORD_REQUEST_STOP);
    // The first was replaced: the waiting request is the second requester's.
    TEST_ASSERT_FALSE(record_request_withdraw(&rr, first));
    TEST_ASSERT_EQUAL(RECORD_REQUEST_STOP, record_request_take(&rr));
    TEST_ASSERT_FALSE(record_request_withdraw(&rr, second));
}
