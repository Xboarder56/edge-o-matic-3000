/**
 * Holding back WebSocket readings (src/util/ws_backpressure.c): which frames are dropped, and when a
 * client that cannot take them counts as stalled.
 */
#include "../../src/util/ws_backpressure.c"

#include <unity.h>

void test_ws_readings_sent_when_heap_and_socket_allow(void) {
    TEST_ASSERT_EQUAL(WS_READINGS_SEND, ws_readings_verdict(50000, true));
    TEST_ASSERT_EQUAL(WS_READINGS_SEND, ws_readings_verdict(WS_READINGS_MIN_FREE_HEAP, true));
}

void test_ws_readings_dropped_below_the_heap_floor(void) {
    TEST_ASSERT_EQUAL(
        WS_READINGS_DROP_LOW_HEAP, ws_readings_verdict(WS_READINGS_MIN_FREE_HEAP - 1, true)
    );
    TEST_ASSERT_EQUAL(WS_READINGS_DROP_LOW_HEAP, ws_readings_verdict(0, true));
    // The heap floor wins over a backed-up socket: both are drops, the reason is the heap.
    TEST_ASSERT_EQUAL(WS_READINGS_DROP_LOW_HEAP, ws_readings_verdict(5900, false));
}

void test_ws_readings_dropped_while_the_socket_is_backed_up(void) {
    TEST_ASSERT_EQUAL(WS_READINGS_DROP_BACKLOG, ws_readings_verdict(50000, false));
    TEST_ASSERT_EQUAL(WS_READINGS_DROP_BACKLOG, ws_readings_verdict(WS_READINGS_MIN_FREE_HEAP, false));
}

void test_ws_heap_floor_sits_between_backlog_and_normal_use(void) {
    // Above one client's backlog bound (8 segments of about 1.5 KB) and below the 32 KB devices with
    // plugins and Bluetooth have run at, so normal streaming is never stopped by it.
    TEST_ASSERT_TRUE(WS_READINGS_MIN_FREE_HEAP > 8 * 1536);
    TEST_ASSERT_TRUE(WS_READINGS_MIN_FREE_HEAP < 32 * 1024);
}

void test_ws_stall_starts_on_the_first_miss_and_expires_at_the_timeout(void) {
    int64_t since = 0;
    TEST_ASSERT_FALSE(ws_stall_expired(&since, 1000, 5000));
    TEST_ASSERT_EQUAL_INT64(1000, since);
    TEST_ASSERT_FALSE(ws_stall_expired(&since, 5999, 5000));
    TEST_ASSERT_EQUAL_INT64(1000, since); // later misses do not restart the clock
    TEST_ASSERT_TRUE(ws_stall_expired(&since, 6000, 5000));
    TEST_ASSERT_TRUE(ws_stall_expired(&since, 90000, 5000));
}

void test_ws_stall_clock_restarts_after_a_frame_goes_out(void) {
    int64_t since = 0;
    ws_stall_expired(&since, 1000, 5000);
    since = 0; // what a whole frame sent does
    TEST_ASSERT_FALSE(ws_stall_expired(&since, 7000, 5000));
    TEST_ASSERT_EQUAL_INT64(7000, since);
    TEST_ASSERT_FALSE(ws_stall_expired(&since, 11999, 5000));
    TEST_ASSERT_TRUE(ws_stall_expired(&since, 12000, 5000));
}
