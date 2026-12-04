/**
 * Names of the reset reasons in getState (src/util/reset_reason.c).
 */
#include "../../src/util/reset_reason.c"

#include <unity.h>

void test_reset_reason_name(void) {
    TEST_ASSERT_EQUAL_STRING("unknown", reset_reason_name(0));
    TEST_ASSERT_EQUAL_STRING("poweron", reset_reason_name(1));
    TEST_ASSERT_EQUAL_STRING("ext", reset_reason_name(2));
    TEST_ASSERT_EQUAL_STRING("sw", reset_reason_name(3));
    TEST_ASSERT_EQUAL_STRING("panic", reset_reason_name(4));
    TEST_ASSERT_EQUAL_STRING("int_wdt", reset_reason_name(5));
    TEST_ASSERT_EQUAL_STRING("task_wdt", reset_reason_name(6));
    TEST_ASSERT_EQUAL_STRING("wdt", reset_reason_name(7));
    TEST_ASSERT_EQUAL_STRING("deepsleep", reset_reason_name(8));
    TEST_ASSERT_EQUAL_STRING("brownout", reset_reason_name(9));
    TEST_ASSERT_EQUAL_STRING("sdio", reset_reason_name(10));
    // A number a later ESP-IDF adds, or garbage: never NULL.
    TEST_ASSERT_EQUAL_STRING("unknown", reset_reason_name(11));
    TEST_ASSERT_EQUAL_STRING("unknown", reset_reason_name(-1));
    TEST_ASSERT_EQUAL_STRING("unknown", reset_reason_name(1000));
}
