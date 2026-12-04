#include <unity.h>

static int add(int a, int b) {
    return a + b;
}

void setUp(void) {
}
void tearDown(void) {
}

void test_add(void) {
    TEST_ASSERT_EQUAL_INT(3, add(1, 2));
}

// test_recording_csv.c
void test_header_is_unchanged(void);
void test_row_without_events(void);
void test_row_has_as_many_columns_as_the_header(void);
void test_serial_line_is_the_readings_columns(void);
void test_event_names(void);
void test_user_mark_bits(void);
void test_user_mark_names(void);
void test_marks_follow_events_in_one_row(void);

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_add);
    RUN_TEST(test_header_is_unchanged);
    RUN_TEST(test_row_without_events);
    RUN_TEST(test_row_has_as_many_columns_as_the_header);
    RUN_TEST(test_serial_line_is_the_readings_columns);
    RUN_TEST(test_event_names);
    RUN_TEST(test_user_mark_bits);
    RUN_TEST(test_user_mark_names);
    RUN_TEST(test_marks_follow_events_in_one_row);
    return UNITY_END();
}
