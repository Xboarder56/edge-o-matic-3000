/**
 * JSON checks done without parsing (src/util/json_scan.c): the nesting depth of a WebSocket frame,
 * measured before the parser sees it, and the well-formedness check of a chunked upload.
 */
#include "../../src/util/json_scan.c"

#include <string.h>
#include <unity.h>

static int depth(const char* text) {
    return json_scan_depth(text, strlen(text));
}

void test_json_depth_of_ordinary_commands(void) {
    TEST_ASSERT_EQUAL(0, depth(""));
    TEST_ASSERT_EQUAL(0, depth("12"));
    TEST_ASSERT_EQUAL(1, depth("{\"streamReadings\":true}"));
    TEST_ASSERT_EQUAL(2, depth("{\"configSet\":{\"motor_max_speed\":255},\"info\":{\"nonce\":1}}"));
    TEST_ASSERT_EQUAL(3, depth("{\"a\":[{\"b\":1},{\"c\":2}]}"));
}

void test_json_depth_ignores_brackets_inside_strings(void) {
    TEST_ASSERT_EQUAL(1, depth("{\"cmd\":\"[[[[{{{{\"}"));
    // An escaped quote does not end the string; an escaped backslash does not escape the quote.
    TEST_ASSERT_EQUAL(1, depth("{\"cmd\":\"a\\\"[[[[\"}"));
    TEST_ASSERT_EQUAL(3, depth("{\"cmd\":\"a\\\\\",\"x\":[[1]]}"));
}

void test_json_depth_of_a_frame_full_of_brackets(void) {
    // The frame that would overflow the server task's stack: nothing but open brackets, up to the
    // frame limit of 4096 bytes.
    static char frame[4096 + 1];
    memset(frame, '[', 4096);
    TEST_ASSERT_EQUAL(4096, json_scan_depth(frame, 4096));
    memset(frame, '{', 4096);
    TEST_ASSERT_EQUAL(4096, json_scan_depth(frame, 4096));
}

void test_json_depth_counts_the_deepest_point_not_the_total(void) {
    TEST_ASSERT_EQUAL(2, depth("[[],[],[],[],[],[],[],[],[],[]]"));
    // Unbalanced closing brackets do not make room for more depth than there is.
    TEST_ASSERT_EQUAL(2, depth("]]]]{{"));
    // An unterminated string hides everything after it, as the parser would reject it anyway.
    TEST_ASSERT_EQUAL(1, depth("{\"a\":\"[[[["));
}

// One whole text through the checker in pieces of `piece` bytes.
static bool valid_in_pieces(const char* text, size_t piece, bool require_object) {
    json_check_t check;
    json_check_init(&check, JSON_CHECK_MAX_DEPTH, require_object);
    size_t len = strlen(text);
    for (size_t i = 0; i < len; i += piece) {
        size_t n = len - i < piece ? len - i : piece;
        if (!json_check_feed(&check, text + i, n)) return false;
    }
    return json_check_complete(&check);
}

// The answer must not depend on where the chunks are cut.
static bool valid(const char* text) {
    bool whole = valid_in_pieces(text, 4096, false);
    for (size_t piece = 1; piece <= 7; piece++) {
        TEST_ASSERT_EQUAL_MESSAGE(whole, valid_in_pieces(text, piece, false), text);
    }
    return whole;
}

void test_json_check_accepts_well_formed_json(void) {
    TEST_ASSERT_TRUE(valid("{}"));
    TEST_ASSERT_TRUE(valid("[]"));
    TEST_ASSERT_TRUE(valid("  {\"a\": 1, \"b\": [true, false, null], \"c\": {\"d\": \"e\"}}\r\n"));
    TEST_ASSERT_TRUE(valid("{\"s\":\"quote \\\" slash \\\\ \\/ \\b\\f\\n\\r\\t \\u00e9 \\uABCD\"}"));
    TEST_ASSERT_TRUE(valid("[1, -2, 3.5, 1e9, -1.5E-3, 0]"));
    TEST_ASSERT_TRUE(valid("\"text\""));
    TEST_ASSERT_TRUE(valid("42"));
    TEST_ASSERT_TRUE(valid("true"));
    TEST_ASSERT_TRUE(valid("[[[[[[[[[[1]]]]]]]]]]"));
    TEST_ASSERT_TRUE(valid("{\"brackets in a string\":\"}]{[\"}"));
    TEST_ASSERT_TRUE(valid("\xEF\xBB\xBF{\"bom\":1}"));
    TEST_ASSERT_TRUE(valid("{\"utf8\":\"\xC3\xA9\xE2\x82\xAC\"}"));
}

void test_json_check_refuses_broken_json(void) {
    TEST_ASSERT_FALSE(valid(""));
    TEST_ASSERT_FALSE(valid("   "));
    TEST_ASSERT_FALSE(valid("{"));
    TEST_ASSERT_FALSE(valid("{\"a\":1"));
    TEST_ASSERT_FALSE(valid("{\"a\":1}}"));
    TEST_ASSERT_FALSE(valid("{\"a\":1} x"));
    TEST_ASSERT_FALSE(valid("{\"a\":1}{\"b\":2}"));
    TEST_ASSERT_FALSE(valid("{\"a\" 1}"));
    TEST_ASSERT_FALSE(valid("{\"a\":}"));
    TEST_ASSERT_FALSE(valid("{\"a\":1,}"));
    TEST_ASSERT_FALSE(valid("{,}"));
    TEST_ASSERT_FALSE(valid("{a:1}"));
    TEST_ASSERT_FALSE(valid("{1:2}"));
    TEST_ASSERT_FALSE(valid("[1,]"));
    TEST_ASSERT_FALSE(valid("[1 2]"));
    TEST_ASSERT_FALSE(valid("[1}"));
    TEST_ASSERT_FALSE(valid("{\"a\":[1}"));
    TEST_ASSERT_FALSE(valid("]"));
    TEST_ASSERT_FALSE(valid("{\"a\":\"unterminated}"));
    TEST_ASSERT_FALSE(valid("{\"a\":\"bad \\x escape\"}"));
    TEST_ASSERT_FALSE(valid("{\"a\":\"bad \\u12G4\"}"));
    TEST_ASSERT_FALSE(valid("{\"a\":tru}"));
    TEST_ASSERT_FALSE(valid("{\"a\":truth}"));
    TEST_ASSERT_FALSE(valid("{\"a\":nul}"));
    TEST_ASSERT_FALSE(valid("{\"a\":'single'}"));
    TEST_ASSERT_FALSE(valid("\xEF\xBB{\"half a bom\":1}"));
    TEST_ASSERT_FALSE(valid("<html>not json</html>"));
}

void test_json_check_can_require_an_object(void) {
    TEST_ASSERT_TRUE(valid_in_pieces(" {\"name\":\"x\"} ", 3, true));
    TEST_ASSERT_TRUE(valid_in_pieces("\xEF\xBB\xBF{}", 1, true));
    TEST_ASSERT_FALSE(valid_in_pieces("[{\"name\":\"x\"}]", 3, true));
    TEST_ASSERT_FALSE(valid_in_pieces("\"name\"", 3, true));
    TEST_ASSERT_FALSE(valid_in_pieces("12", 3, true));
}

void test_json_check_stops_at_its_depth_limit(void) {
    char text[2 * 70 + 1];
    for (int levels = 1; levels <= 70; levels++) {
        memset(text, '[', (size_t)levels);
        memset(text + levels, ']', (size_t)levels);
        text[2 * levels] = '\0';

        json_check_t check;
        json_check_init(&check, 200, false); // more than it can follow: taken as the maximum
        bool ok = json_check_feed(&check, text, strlen(text)) && json_check_complete(&check);
        TEST_ASSERT_EQUAL(levels <= JSON_CHECK_MAX_DEPTH, ok);

        json_check_init(&check, 5, false);
        ok = json_check_feed(&check, text, strlen(text)) && json_check_complete(&check);
        TEST_ASSERT_EQUAL(levels <= 5, ok);
    }
}

void test_json_check_tracks_objects_and_arrays_at_every_depth(void) {
    // Alternating kinds down to the limit: each closing bracket must match its own level.
    char text[6 * JSON_CHECK_MAX_DEPTH + 8]; // at most 5 characters to open a level, 1 to close
    size_t n = 0;
    for (int level = 0; level < JSON_CHECK_MAX_DEPTH; level++) {
        if (level % 2 == 0) {
            text[n++] = '[';
        } else {
            memcpy(text + n, "{\"k\":", 5);
            n += 5;
        }
    }
    text[n++] = '1';
    for (int level = JSON_CHECK_MAX_DEPTH - 1; level >= 0; level--) {
        text[n++] = level % 2 == 0 ? ']' : '}';
    }
    text[n] = '\0';
    TEST_ASSERT_TRUE(valid(text));

    // The same with the outermost closing bracket of the wrong kind.
    text[n - 1] = '}';
    TEST_ASSERT_FALSE(valid(text));
}

void test_json_check_stays_failed(void) {
    json_check_t check;
    json_check_init(&check, 8, false);
    TEST_ASSERT_FALSE(json_check_feed(&check, "{]", 2));
    TEST_ASSERT_FALSE(json_check_feed(&check, "{}", 2));
    TEST_ASSERT_FALSE(json_check_complete(&check));
}
