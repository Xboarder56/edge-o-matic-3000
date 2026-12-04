/**
 * Serving the web UI page (src/util/web_ui_http.c): which calls of the "/" handler get the page,
 * the entity tag from the gzip trailer, and If-None-Match.
 */
#include "../../src/util/web_ui_http.c"

#include <string.h>
#include <unity.h>

void test_web_ui_gzip_crc_is_read_from_the_trailer(void) {
    // gzip of "hello\n" (gzip -n): CRC-32 0x363a3020, size 6.
    static const uint8_t gz[] = { 0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03,
                                  0xcb, 0x48, 0xcd, 0xc9, 0xc9, 0xe7, 0x02, 0x00, 0x20, 0x30,
                                  0x3a, 0x36, 0x06, 0x00, 0x00, 0x00 };
    uint32_t crc = 0;
    TEST_ASSERT_TRUE(web_ui_gzip_crc32(gz, sizeof(gz), &crc));
    TEST_ASSERT_EQUAL_HEX32(0x363a3020, crc);
}

void test_web_ui_gzip_crc_refuses_what_is_not_gzip(void) {
    static const uint8_t short_gz[17] = { 0x1f, 0x8b, 0x08 };
    static const uint8_t not_gz[20] = { '<', 'h', 't', 'm', 'l', '>' };
    static const uint8_t not_deflate[20] = { 0x1f, 0x8b, 0x07 };
    uint32_t crc = 0x12345678;
    TEST_ASSERT_FALSE(web_ui_gzip_crc32(NULL, 20, &crc));
    TEST_ASSERT_FALSE(web_ui_gzip_crc32(short_gz, sizeof(short_gz), &crc));
    TEST_ASSERT_FALSE(web_ui_gzip_crc32(not_gz, sizeof(not_gz), &crc));
    TEST_ASSERT_FALSE(web_ui_gzip_crc32(not_deflate, sizeof(not_deflate), &crc));
    TEST_ASSERT_EQUAL_HEX32(0x12345678, crc); // untouched
}

void test_web_ui_etag_format(void) {
    char out[WEB_UI_ETAG_MAX];
    TEST_ASSERT_TRUE(web_ui_etag(out, sizeof(out), "2.1.1-dev.15+ui.abc1234", 0x0000beefu));
    TEST_ASSERT_EQUAL_STRING("\"2.1.1-dev.15+ui.abc1234-0000beef\"", out);
    TEST_ASSERT_TRUE(web_ui_etag(out, sizeof(out), "", 0xffffffffu));
    TEST_ASSERT_EQUAL_STRING("\"-ffffffff\"", out);
    TEST_ASSERT_TRUE(web_ui_etag(out, sizeof(out), NULL, 1));
    TEST_ASSERT_EQUAL_STRING("\"-00000001\"", out);
}

void test_web_ui_etag_is_always_a_valid_header(void) {
    char out[WEB_UI_ETAG_MAX];
    // A quote, a space, a control character and a byte that is not ASCII each become '_'.
    TEST_ASSERT_TRUE(web_ui_etag(out, sizeof(out), "a\"b c\x01\xc3\xa9", 0x10));
    TEST_ASSERT_EQUAL_STRING("\"a_b_c___-00000010\"", out);
    // A version over 31 characters is cut there.
    TEST_ASSERT_TRUE(web_ui_etag(out, sizeof(out), "0123456789012345678901234567890123456789", 0));
    TEST_ASSERT_EQUAL_STRING("\"0123456789012345678901234567890-00000000\"", out);
    TEST_ASSERT_TRUE(strlen(out) < WEB_UI_ETAG_MAX);
}

void test_web_ui_etag_needs_room(void) {
    char out[16] = "x";
    // "1.0" needs 3 + 12 = 15 bytes.
    TEST_ASSERT_TRUE(web_ui_etag(out, 15, "1.0", 0xabcdef01u));
    TEST_ASSERT_EQUAL_STRING("\"1.0-abcdef01\"", out);
    strcpy(out, "x");
    TEST_ASSERT_FALSE(web_ui_etag(out, 14, "1.0", 0xabcdef01u));
    TEST_ASSERT_EQUAL_STRING("", out);
    TEST_ASSERT_FALSE(web_ui_etag(NULL, 14, "1.0", 0));
    TEST_ASSERT_FALSE(web_ui_etag(out, 0, "1.0", 0));
}

void test_web_ui_if_none_match_single_and_weak(void) {
    const char* tag = "\"2.1.1-0000beef\"";
    TEST_ASSERT_TRUE(web_ui_etag_matches("\"2.1.1-0000beef\"", tag));
    TEST_ASSERT_TRUE(web_ui_etag_matches("W/\"2.1.1-0000beef\"", tag));
    TEST_ASSERT_TRUE(web_ui_etag_matches("  \"2.1.1-0000beef\"  ", tag));
    TEST_ASSERT_FALSE(web_ui_etag_matches("\"2.1.1-0000beee\"", tag));
    TEST_ASSERT_FALSE(web_ui_etag_matches("\"2.1.1-0000bee\"", tag));
    TEST_ASSERT_FALSE(web_ui_etag_matches("\"2.1.1-0000beef0\"", tag));
    TEST_ASSERT_FALSE(web_ui_etag_matches("2.1.1-0000beef", tag)); // not quoted
    TEST_ASSERT_FALSE(web_ui_etag_matches("w/\"2.1.1-0000beef\"", tag)); // W/ is case-sensitive
}

void test_web_ui_if_none_match_lists_and_star(void) {
    const char* tag = "\"v-00000001\"";
    TEST_ASSERT_TRUE(web_ui_etag_matches("\"a\", \"v-00000001\"", tag));
    TEST_ASSERT_TRUE(web_ui_etag_matches("\"a\",W/\"v-00000001\",\"b\"", tag));
    TEST_ASSERT_TRUE(web_ui_etag_matches("\"a,b\", \"v-00000001\"", tag)); // a comma inside a tag
    TEST_ASSERT_TRUE(web_ui_etag_matches("garbage, \"v-00000001\"", tag));
    TEST_ASSERT_FALSE(web_ui_etag_matches("\"a\", \"b\"", tag));
    TEST_ASSERT_TRUE(web_ui_etag_matches("*", tag));
    TEST_ASSERT_TRUE(web_ui_etag_matches(" * ", tag));
    TEST_ASSERT_TRUE(web_ui_etag_matches("\"a\", *", tag));
    TEST_ASSERT_FALSE(web_ui_etag_matches("*x", tag));
}

void test_web_ui_if_none_match_odd_input(void) {
    const char* tag = "\"v-00000001\"";
    TEST_ASSERT_FALSE(web_ui_etag_matches(NULL, tag));
    TEST_ASSERT_FALSE(web_ui_etag_matches("", tag));
    TEST_ASSERT_FALSE(web_ui_etag_matches(" , ,, ", tag));
    TEST_ASSERT_FALSE(web_ui_etag_matches("\"v-00000001", tag)); // unterminated
    TEST_ASSERT_FALSE(web_ui_etag_matches("W/", tag));
    TEST_ASSERT_FALSE(web_ui_etag_matches("\"\"", tag));
    TEST_ASSERT_FALSE(web_ui_etag_matches("\"v-00000001\"", NULL));
    TEST_ASSERT_FALSE(web_ui_etag_matches("\"v-00000001\"", "v-00000001")); // ours unquoted
    TEST_ASSERT_FALSE(web_ui_etag_matches("\"\"", "\""));
    // An empty tag of ours matches only an empty quoted member.
    TEST_ASSERT_TRUE(web_ui_etag_matches("\"x\", \"\"", "\"\""));
}

// Only a GET on a connection that is not a WebSocket gets the page. A GET on an upgraded connection
// is the handshake (ESP-IDF 4.4/5.x call the handler after answering it): it must get nothing more,
// or the page's bytes would go down the new WebSocket. Frames never come with GET.
void test_web_ui_route_plain_get_gets_the_page(void) {
    TEST_ASSERT_EQUAL(WEB_UI_ROUTE_PAGE, web_ui_route(true, false));
}

void test_web_ui_route_handshake_and_frames_do_not(void) {
    TEST_ASSERT_EQUAL(WEB_UI_ROUTE_HANDSHAKE, web_ui_route(true, true));
    TEST_ASSERT_EQUAL(WEB_UI_ROUTE_FRAME, web_ui_route(false, true));
    TEST_ASSERT_EQUAL(WEB_UI_ROUTE_FRAME, web_ui_route(false, false));
}
