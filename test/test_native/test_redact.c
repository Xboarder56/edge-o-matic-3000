/**
 * Keeping the Wi-Fi password out of text that leaves the device (src/util/redact.c): the output
 * of console commands run over the network, and the serial log.
 */
#include "../../src/util/redact.c"

#include <string.h>
#include <unity.h>

static char buf[512];

static const char* console(const char* text, const char* key, bool truncated) {
    strcpy(buf, text);
    size_t len = redact_console_output(buf, key, truncated);
    TEST_ASSERT_EQUAL_size_t(strlen(buf), len);
    TEST_ASSERT_TRUE(len <= strlen(text));
    return buf;
}

void test_redact_config_get_prints_stars(void) {
    TEST_ASSERT_EQUAL_STRING("********\n", console("hunter2hunter2\n", "hunter2hunter2", false));
}

void test_redact_every_occurrence(void) {
    TEST_ASSERT_EQUAL_STRING(
        "a ******** b ******** c", console("a s3cretpass b s3cretpass c", "s3cretpass", false)
    );
    // Back to back, and at both ends.
    TEST_ASSERT_EQUAL_STRING("****************", console("abcdefghabcdefgh", "abcdefgh", false));
}

void test_redact_short_password_gets_as_many_stars_as_it_had(void) {
    TEST_ASSERT_EQUAL_STRING("key: ***\n", console("key: abc\n", "abc", false));
}

void test_redact_without_a_password_changes_nothing(void) {
    TEST_ASSERT_EQUAL_STRING("Directory contents\n", console("Directory contents\n", "", false));
    TEST_ASSERT_EQUAL_STRING("Directory contents\n", console("Directory contents\n", NULL, false));
}

void test_redact_config_list_hides_the_member_whatever_it_holds(void) {
    // The value shown is an older password, not the current one: still hidden.
    TEST_ASSERT_EQUAL_STRING(
        "{\n\t\"wifi_ssid\":\t\"home\",\n\t\"wifi_key\":\t\"********\",\n\t\"wifi_on\":\ttrue\n}",
        console(
            "{\n\t\"wifi_ssid\":\t\"home\",\n\t\"wifi_key\":\t\"an older password\",\n\t\"wifi_on\":"
            "\ttrue\n}",
            "current-password", false
        )
    );
    TEST_ASSERT_EQUAL_STRING(
        "{\"WiFi_Key\" : \"********\"}", console("{\"WiFi_Key\" : \"0123456789\"}", "x", false)
    );
}

void test_redact_member_with_escaped_quotes(void) {
    // In JSON the password pa"ss\word is written pa\"ss\\word; the plain search cannot find it.
    TEST_ASSERT_EQUAL_STRING(
        "{\"wifi_key\":\"********\",\"wifi_on\":true}",
        console("{\"wifi_key\":\"pa\\\"ss\\\\word\",\"wifi_on\":true}", "pa\"ss\\word", false)
    );
}

void test_redact_member_cut_off_by_the_size_limit(void) {
    TEST_ASSERT_EQUAL_STRING(
        "{\"wifi_key\":\"********", console("{\"wifi_key\":\"hunter2hunt", "hunter2hunter2", true)
    );
    TEST_ASSERT_EQUAL_STRING("{\"wifi_key\":\"", console("{\"wifi_key\":\"", "hunter2hunter2", true));
    TEST_ASSERT_EQUAL_STRING("{\"wifi_key\":", console("{\"wifi_key\":", "hunter2hunter2", true));
}

void test_redact_other_members_are_left_alone(void) {
    const char* text = "{\"wifi_ssid\":\"home\",\"my_wifi_key\":\"x\",\"wifi_key\":12,\"k\":\"v\"}";
    TEST_ASSERT_EQUAL_STRING(text, console(text, "", false));
}

void test_redact_password_cut_off_by_the_size_limit(void) {
    // The output ended in the middle of the password: the beginning must not be left behind.
    TEST_ASSERT_EQUAL_STRING("key: ", console("key: hunter2hu", "hunter2hunter2", true));
    TEST_ASSERT_EQUAL_STRING("key: ", console("key: h", "hunter2hunter2", true));
    // Not cut off: the same ending is ordinary text.
    TEST_ASSERT_EQUAL_STRING("oh", console("oh", "hunter2hunter2", false));
    // The whole password at the end is replaced, not cut.
    TEST_ASSERT_EQUAL_STRING("key: ********", console("key: hunter2hunter2", "hunter2hunter2", true));
}

void test_redact_mentions_secret_in_any_form(void) {
    TEST_ASSERT_TRUE(redact_mentions_secret("{\"configSet\":{\"wifi_key\":\"x\"}}"));
    TEST_ASSERT_TRUE(redact_mentions_secret("{\"serialCmd\":{\"cmd\":\"config set wifi_key x\"}}"));
    TEST_ASSERT_TRUE(redact_mentions_secret("{\"serialCmd\":{\"cmd\":\"c s WIFI_KEY x\"}}"));
    TEST_ASSERT_TRUE(redact_mentions_secret("Wifi_Key"));
    // Escaped letters: the parser reads these as "wifi_key", so any \u escape counts.
    TEST_ASSERT_TRUE(redact_mentions_secret("{\"configSet\":{\"wifi\\u005fkey\":\"x\"}}"));
    TEST_ASSERT_TRUE(redact_mentions_secret("{\"configSet\":{\"\\u0077ifi_key\":\"x\"}}"));
    TEST_ASSERT_TRUE(redact_mentions_secret("\\u"));
    // Other escapes cannot spell a letter of the name.
    TEST_ASSERT_FALSE(redact_mentions_secret("{\"configSet\":{\"bt_display_name\":\"a\\\"b\"}}"));
    TEST_ASSERT_FALSE(redact_mentions_secret("{\"configSet\":{\"wifi_ssid\":\"home\"}}"));
    TEST_ASSERT_FALSE(redact_mentions_secret("wifi_ke"));
    TEST_ASSERT_FALSE(redact_mentions_secret(""));
    TEST_ASSERT_FALSE(redact_mentions_secret(NULL));
}
