/**
 * JSON checks done without parsing (src/util/json_scan.c): the nesting depth of a WebSocket frame,
 * measured before the parser sees it, and the well-formedness check of a chunked upload.
 */
#include "../../src/util/json_scan.c"

#include <stdio.h>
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

void test_json_check_numbers_follow_the_grammar(void) {
    static const char* const good[] = {
        "0", "-0", "7", "-7", "10", "1234567890", "0.5", "-0.5", "12.25", "1e5", "1E5", "1e+5",
        "1e-5", "0e0", "1.5e10", "-1.5E-10", "0.0", "123456789012345678901234567890",
    };
    static const char* const bad[] = {
        "-", "+1", ".5", "1.", "01", "-01", "1e", "1e+", "1e-", "1.e5", "1.5.5", "1e5e5", "--1",
        "1-", "1+1", "0x10", "1e5.5", "e5", "-e5", "1 2", "1..2", "-.5", "00", "1E", "0.e1",
    };
    char text[96];
    for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
        TEST_ASSERT_TRUE_MESSAGE(valid(good[i]), good[i]);
        snprintf(text, sizeof(text), "{\"n\":[%s,%s]}", good[i], good[i]);
        TEST_ASSERT_TRUE_MESSAGE(valid(text), text);
    }
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        TEST_ASSERT_FALSE_MESSAGE(valid(bad[i]), bad[i]);
        snprintf(text, sizeof(text), "{\"n\":[%s,1]}", bad[i]);
        TEST_ASSERT_FALSE_MESSAGE(valid(text), text);
        snprintf(text, sizeof(text), "{\"n\":%s}", bad[i]);
        TEST_ASSERT_FALSE_MESSAGE(valid(text), text);
    }
}

void test_json_check_numbers_no_longer_than_the_parser_reads(void) {
    // cJSON reads 63 characters of a number; the rest of a longer one would not parse.
    char text[80];
    memset(text, '1', 63);
    text[63] = '\0';
    TEST_ASSERT_TRUE(valid(text));
    memset(text, '1', 64);
    text[64] = '\0';
    TEST_ASSERT_FALSE(valid(text));
    strcpy(text, "[0.");
    memset(text + 3, '3', 61);
    strcpy(text + 64, "]"); // "0." and 61 digits: 63 characters
    TEST_ASSERT_TRUE(valid(text));
    memset(text + 3, '3', 62);
    strcpy(text + 65, "]");
    TEST_ASSERT_FALSE(valid(text));
}

void test_json_check_surrogate_pairs_must_be_whole(void) {
    TEST_ASSERT_TRUE(valid("\"\\uD83D\\uDE00\""));
    TEST_ASSERT_TRUE(valid("{\"\\ud83d\\ude00\":\"\\uD800\\uDC00 and \\uDBFF\\uDFFF\"}"));
    TEST_ASSERT_TRUE(valid("\"\\uD7FF\\uE000\\uFFFF\\u0001\""));
    // The parser would end the string at \u0000 and hide the rest from whoever reads it.
    TEST_ASSERT_FALSE(valid("\"a\\u0000b\""));
    TEST_ASSERT_FALSE(valid("{\"name\\u0000x\":1}"));
    // The first half alone, the second half alone, the wrong order, something in between.
    TEST_ASSERT_FALSE(valid("\"\\uD83D\""));
    TEST_ASSERT_FALSE(valid("\"\\uD83D x\""));
    TEST_ASSERT_FALSE(valid("\"\\uDE00\""));
    TEST_ASSERT_FALSE(valid("\"\\uDE00\\uD83D\""));
    TEST_ASSERT_FALSE(valid("\"\\uD83D\\n\\uDE00\""));
    TEST_ASSERT_FALSE(valid("\"\\uD83D\\uD83D\\uDE00\""));
    TEST_ASSERT_FALSE(valid("\"\\uD83D\\u0041\""));
    TEST_ASSERT_FALSE(valid("{\"\\uD83D\":1}"));
}

// The text through a checker that copies out "version" and "name", in pieces of `piece` bytes.
static char got_version[12], got_name[40];
static json_capture_t got[2];

static bool capture_in_pieces(const char* text, size_t piece) {
    json_check_t check;
    got[0] = (json_capture_t){ .key = "version", .out = got_version, .out_size = sizeof(got_version) };
    got[1] = (json_capture_t){ .key = "name", .out = got_name, .out_size = sizeof(got_name) };
    strcpy(got_version, "stale");
    strcpy(got_name, "stale");
    json_check_init(&check, 16, true);
    json_check_capture(&check, got, 2);
    size_t len = strlen(text);
    for (size_t i = 0; i < len; i += piece) {
        size_t n = len - i < piece ? len - i : piece;
        if (!json_check_feed(&check, text + i, n)) return false;
    }
    return json_check_complete(&check);
}

static void expect_capture(const char* text, const char* version, const char* name) {
    for (size_t piece = 1; piece <= 9; piece++) {
        TEST_ASSERT_TRUE_MESSAGE(capture_in_pieces(text, piece), text);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(version, got_version, text);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(name, got_name, text);
        // An empty value was found too; whatever was found is what was copied.
        if (version[0] != '\0') TEST_ASSERT_TRUE_MESSAGE(got[0].found, text);
    }
}

void test_json_check_copies_top_level_strings(void) {
    expect_capture("{\"name\":\"stop-test\",\"version\":\"0.1.0\"}", "0.1.0", "stop-test");
    expect_capture(" {\n \"version\" : \"2.0.0-rc.1\" ,\n \"type\":\"feature\"} ", "2.0.0-rc.1", "");
    expect_capture("{}", "", "");
    expect_capture("{\"versions\":\"2\",\"versio\":\"3\",\"ersion\":\"4\"}", "", "");
    // Letter case is ignored, as cJSON_GetObjectItem() ignores it.
    expect_capture("{\"Version\":\"1\",\"NAME\":\"n\",\"version\":\"2\"}", "1", "n");
    // As long as the buffer allows (11 characters and the terminator), and no longer.
    expect_capture("{\"version\":\"12345678901\"}", "12345678901", "");
    expect_capture("{\"version\":\"123456789012\"}", "", "");
    expect_capture("{\"version\":\"\",\"name\":\"x\"}", "", "x");
}

void test_json_check_copies_only_plain_top_level_string_values(void) {
    // Not a string.
    expect_capture("{\"version\":3,\"name\":null}", "", "");
    expect_capture("{\"version\":[\"1.0\"],\"name\":{\"name\":\"inner\"}}", "", "");
    // Deeper members of the same name are not the plugin's.
    expect_capture(
        "{\"config\":{\"version\":\"9.9\",\"name\":\"inner\"},\"list\":[{\"version\":\"8\"}],"
        "\"version\":\"1.2.3\"}",
        "1.2.3", ""
    );
    // A value that follows another key is not taken for this one's.
    expect_capture("{\"version\":7,\"other\":\"text\",\"name\":true,\"z\":\"y\"}", "", "");
    // Escapes: such a value is left out rather than copied wrong. A name is compared as the
    // parser reads it, so one spelled with escapes is still the name.
    expect_capture("{\"version\":\"1\\n2\",\"name\":\"a\\u0041\"}", "", "");
    expect_capture("{\"versio\\u006e\":\"1.0\",\"\\u004Eame\":\"ok\"}", "1.0", "ok");
    expect_capture("{\"\\u0076ersion\":7,\"version\":\"2.0\"}", "", "");
    expect_capture("{\"vers\\/ion\":\"1\",\"nam\\u00e9\":\"2\",\"nam\\u0100e\":\"3\"}", "", "");
    // The first member of a name wins, as it does for the parser, even if it is not a string.
    expect_capture("{\"version\":\"1.0\",\"version\":\"2.0\"}", "1.0", "");
    expect_capture("{\"name\":{\"a\":1},\"version\":7,\"name\":\"late\",\"version\":\"2.0\"}", "", "");
    expect_capture("{\"version\":\"1\\t0\",\"version\":\"2.0\"}", "", "");
    // A key far longer than any wanted one.
    expect_capture("{\"version_of_something_else_entirely\":\"5\",\"name\":\"n\"}", "", "n");
}

void test_json_check_capture_survives_broken_input(void) {
    TEST_ASSERT_FALSE(capture_in_pieces("{\"version\":\"1.0", 3));
    TEST_ASSERT_FALSE(capture_in_pieces("[\"version\",\"1.0\"]", 3)); // an object is required
    TEST_ASSERT_EQUAL_STRING("", got_version);

    // Without anything to copy out, and with a buffer of no size at all.
    json_check_t check;
    json_capture_t none = { .key = "version", .out = NULL, .out_size = 0 };
    json_check_init(&check, 8, true);
    json_check_capture(&check, &none, 1);
    TEST_ASSERT_TRUE(json_check_feed(&check, "{\"version\":\"1.0\"}", 17));
    TEST_ASSERT_TRUE(json_check_complete(&check));
    TEST_ASSERT_FALSE(none.found);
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
