/**
 * The row format of SD-card recordings (src/util/recording_csv.c): the rows must stay exactly as
 * existing tools read them, and marks must only add names to the events column.
 */
#include "../../src/util/recording_csv.c"

#include <string.h>
#include <unity.h>

static const recording_sample_t SAMPLE = {
    .elapsed_ms = 123456,
    .baseline = 2931,
    .sustained_ms = 1200,
    .sensitivity_threshold = 285,
    .pressure = 2950,
    .avg_pressure = 2948,
    .arousal = 301,
    .last_interval_ms = 812,
    .markers = 0,
    .motor_speed = 225,
    .detect_state = 2,
    .peak_count = 3,
    .detect_mode = 'R',
};

// What `write` puts into a file, as a string.
static const char* written(int (*write)(FILE*, const recording_sample_t*), uint16_t markers) {
    static char buf[256];
    recording_sample_t sample = SAMPLE;
    sample.markers = markers;

    FILE* f = tmpfile();
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_GREATER_OR_EQUAL(0, write(f, &sample));
    long len = ftell(f);
    TEST_ASSERT_TRUE(len >= 0 && len < (long)sizeof(buf));
    rewind(f);
    TEST_ASSERT_EQUAL_size_t((size_t)len, fread(buf, 1, (size_t)len, f));
    buf[len] = '\0';
    fclose(f);
    return buf;
}

static const char* row(uint16_t markers) {
    return written(recording_csv_write_row, markers);
}

void test_header_is_unchanged(void) {
    TEST_ASSERT_EQUAL_STRING(
        "millis,pressure,avg_pressure,arousal,motor_speed,sensitivity_threshold,detect_state,"
        "detect_mode_used,baseline,sustained_ms,peak_count,last_interval_ms,events\n",
        RECORDING_CSV_HEADER
    );
}

void test_row_without_events(void) {
    TEST_ASSERT_EQUAL_STRING("123456,2950,2948,301,225,285,2,R,2931,1200,3,812,\n", row(0));
}

void test_row_has_as_many_columns_as_the_header(void) {
    size_t header_commas = 0, row_commas = 0;
    for (const char* c = RECORDING_CSV_HEADER; *c; c++) header_commas += *c == ',';
    for (const char* c = row(0xFFFF); *c; c++) row_commas += *c == ',';
    TEST_ASSERT_EQUAL_size_t(header_commas, row_commas);
}

void test_serial_line_is_the_readings_columns(void) {
    TEST_ASSERT_EQUAL_STRING(
        "2948,301,225,285,2,R,2931,1200,3,812", written(recording_csv_write_readings, 0xFFFF)
    );
}

void test_event_names(void) {
    TEST_ASSERT_EQUAL_STRING("123456,2950,2948,301,225,285,2,R,2931,1200,3,812,edge\n", row(REC_MARK_EDGE));
    TEST_ASSERT_EQUAL_STRING(
        "123456,2950,2948,301,225,285,2,R,2931,1200,3,812,orgasm|denial\n",
        row(REC_MARK_ORGASM | REC_MARK_DENIAL)
    );
    TEST_ASSERT_EQUAL_STRING(
        "123456,2950,2948,301,225,285,2,R,2931,1200,3,812,"
        "edge|orgasm|denial|permit|mode_manual|mode_auto|mode_plugin\n",
        row(0x7F)
    );
}

void test_user_mark_bits(void) {
    // Out of range: no bit, so nothing can be written.
    TEST_ASSERT_EQUAL_UINT16(0, recording_csv_user_mark(0));
    TEST_ASSERT_EQUAL_UINT16(0, recording_csv_user_mark(10));
    TEST_ASSERT_EQUAL_UINT16(0, recording_csv_user_mark(-1));
    TEST_ASSERT_EQUAL_UINT16(0, recording_csv_user_mark(255));

    uint16_t all = 0;
    for (int id = REC_USER_MARK_MIN; id <= REC_USER_MARK_MAX; id++) {
        uint16_t bit = recording_csv_user_mark(id);
        // One bit each, none shared with another mark or with an event.
        TEST_ASSERT_NOT_EQUAL(0, bit);
        TEST_ASSERT_EQUAL_UINT16(0, bit & (bit - 1));
        TEST_ASSERT_EQUAL_UINT16(0, bit & all);
        TEST_ASSERT_EQUAL_UINT16(0, bit & 0x7F);
        all |= bit;
    }
    TEST_ASSERT_EQUAL_UINT16(0xFF80, all);
}

void test_user_mark_names(void) {
    char expected[96];
    for (int id = REC_USER_MARK_MIN; id <= REC_USER_MARK_MAX; id++) {
        snprintf(
            expected, sizeof(expected), "123456,2950,2948,301,225,285,2,R,2931,1200,3,812,mark%d\n",
            id
        );
        TEST_ASSERT_EQUAL_STRING(expected, row(recording_csv_user_mark(id)));
    }
}

void test_marks_follow_events_in_one_row(void) {
    TEST_ASSERT_EQUAL_STRING(
        "123456,2950,2948,301,225,285,2,R,2931,1200,3,812,denial|mark1\n",
        row(REC_MARK_DENIAL | recording_csv_user_mark(1))
    );
    TEST_ASSERT_EQUAL_STRING(
        "123456,2950,2948,301,225,285,2,R,2931,1200,3,812,mode_auto|mark2|mark9\n",
        row(REC_MARK_MODE_AUTO | recording_csv_user_mark(9) | recording_csv_user_mark(2))
    );
}

// A recording started on request opens at the top of a control step whose time was taken
// before: the first row was 4294967264 (-32) on the device (2026-12-04).
void test_elapsed_of_a_step_older_than_the_start_is_zero(void) {
    unsigned long start = 10032;
    TEST_ASSERT_EQUAL_UINT32(0, recording_csv_elapsed_ms(&start, 10000));
    TEST_ASSERT_EQUAL_UINT32(10000, start);
    TEST_ASSERT_EQUAL_UINT32(30, recording_csv_elapsed_ms(&start, 10030));
    TEST_ASSERT_EQUAL_UINT32(60, recording_csv_elapsed_ms(&start, 10060));
}

void test_elapsed_counts_from_the_start(void) {
    unsigned long start = 5000;
    TEST_ASSERT_EQUAL_UINT32(19, recording_csv_elapsed_ms(&start, 5019));
    TEST_ASSERT_EQUAL_UINT32(5000, start);
}

void test_elapsed_across_the_millis_wrap(void) {
    unsigned long start = 0xFFFFFFF0UL;
    TEST_ASSERT_EQUAL_UINT32(0x20, recording_csv_elapsed_ms(&start, 0x10));
    TEST_ASSERT_EQUAL_UINT32(0xFFFFFFF0UL, start);
    TEST_ASSERT_EQUAL_UINT32(0, recording_csv_elapsed_ms(&start, 0xFFFFFFE0UL));
    TEST_ASSERT_EQUAL_UINT32(0xFFFFFFE0UL, start);
}
