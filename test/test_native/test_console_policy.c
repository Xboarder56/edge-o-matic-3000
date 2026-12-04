/**
 * What the WebSocket "serialCmd" may run of the console (src/util/console_policy.c).
 */
#include "../../src/util/console_policy.c"

#include <stdio.h>
#include <string.h>
#include <unity.h>

// The line split at spaces, checked as the console's words.
static console_verdict_t check_line(const char* line) {
    static char copy[256];
    char* argv[16];
    int argc = 0;
    snprintf(copy, sizeof(copy), "%s", line);
    for (char* word = strtok(copy, " "); word != NULL && argc < 16; word = strtok(NULL, " ")) {
        argv[argc++] = word;
    }
    return console_policy_check(argc, argv);
}

void test_console_policy_allows_the_read_only_commands(void) {
    static const char* const lines[] = {
        "help", "help ls", "echo", "echo one two three four five", "pwd", "ls", "ls plugins",
        "ls /plugins/smart-lock", "cat config.json", "cat /plugins/stop-test/plugin.json",
        "system tasklist", "system time", "config list", "config get od_mode",
        // The console ignores letter case in command names.
        "HELP", "System TaskList", "Config Get wifi_ssid", "LS",
        // Dots that are not "..".
        "cat .hidden", "ls ./plugins", "cat a..b", "cat ...", "ls plugins/.../x",
    };
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
        TEST_ASSERT_EQUAL_MESSAGE(CONSOLE_ALLOWED, check_line(lines[i]), lines[i]);
    }
}

void test_console_policy_refuses_every_other_command(void) {
    static const char* const lines[] = {
        // Every command the console registers that changes something, with and without arguments.
        "cd", "cd plugins", "mkdir x", "mkdir -p a/b", "rm config.json", "rm -r plugins",
        "fget config.json", "fput config.json", "load app.mpk", "run", "run script.txt",
        "config", "config set wifi_ssid x", "config save", "config save other.json",
        "config load other.json", "config s wifi_on false", "system", "system restart",
        "system color 255 0 0", "system color #ff0000", "system screenshot",
        // The I2C bus, in every form.
        "bus", "bus scan", "bus read 80 1", "bus write 80 1 2 3", "bus writestr 80 text",
        "scan", "read 80 1", "write 80 1", "writestr 80 x",
        // Subcommands as top-level words, and the other way round.
        "tasklist", "time", "get od_mode", "list", "restart", "set a b", "system ls",
        "config tasklist", "system get x", "config time",
        // One-letter aliases of the console.
        "?", "e hello", "c p", "c g od_mode", "config p", "config g od_mode", "system t",
        "system s", ". script.txt", ". plugins",
        // Other modes and unknown words.
        "tscode", "T1", "external enable", "reboot", "sudo ls", "ls;rm",
    };
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
        TEST_ASSERT_EQUAL_MESSAGE(CONSOLE_REFUSE_COMMAND, check_line(lines[i]), lines[i]);
    }
}

void test_console_policy_refuses_wrong_arguments(void) {
    static const char* const lines[] = {
        "pwd x", "help ls cat", "ls a b", "cat", "cat a b", "cat -b", "cat -x file",
        "cat -b a b", "cat -b config.json", "cat -", "ls -l", "ls -r plugins", "ls -b",
        "system tasklist now", "system time utc", "config list all", "config get",
        "config get a b",
    };
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
        TEST_ASSERT_EQUAL_MESSAGE(CONSOLE_REFUSE_ARGS, check_line(lines[i]), lines[i]);
    }
}

void test_console_policy_refuses_output_to_a_file(void) {
    static const char* const lines[] = {
        "echo x > config.json", "echo x >> config.json", "config list > plugins/x.json",
        "ls > out.txt", "> x", "help >x", "system tasklist >> log.txt", "cat a > b",
        "echo a >b", "echo >", "pwd >>",
    };
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
        TEST_ASSERT_EQUAL_MESSAGE(CONSOLE_REFUSE_REDIRECT, check_line(lines[i]), lines[i]);
    }
    // A '>' inside a word is only text.
    TEST_ASSERT_EQUAL(CONSOLE_ALLOWED, check_line("echo a>b 1>2"));
}

void test_console_policy_keeps_paths_on_the_card(void) {
    static const char* const lines[] = {
        "ls ..", "ls ../", "ls ../dev", "cat ../dev/uart/0", "cat /../dev/uart/0",
        "cat plugins/../../dev/uart/0", "ls plugins/..", "ls ..\\dev",
        "cat plugins\\..\\..\\x", "cat a/../b", "ls /..", "cat ../config.json",
    };
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
        TEST_ASSERT_EQUAL_MESSAGE(CONSOLE_REFUSE_PATH, check_line(lines[i]), lines[i]);
    }
}

void test_console_policy_empty_and_odd_input(void) {
    char* none[] = { NULL };
    char empty[] = "";
    char* blank[] = { empty };
    char ls[] = "ls";
    char* hole[] = { ls, NULL };
    TEST_ASSERT_EQUAL(CONSOLE_REFUSE_EMPTY, console_policy_check(0, none));
    TEST_ASSERT_EQUAL(CONSOLE_REFUSE_EMPTY, console_policy_check(1, none));
    TEST_ASSERT_EQUAL(CONSOLE_REFUSE_EMPTY, console_policy_check(1, blank));
    TEST_ASSERT_EQUAL(CONSOLE_REFUSE_EMPTY, console_policy_check(-1, blank));
    TEST_ASSERT_EQUAL(CONSOLE_REFUSE_EMPTY, console_policy_check(1, NULL));
    TEST_ASSERT_EQUAL(CONSOLE_REFUSE_ARGS, console_policy_check(2, hole));

    TEST_ASSERT_NULL(console_policy_reason(CONSOLE_ALLOWED));
    for (int v = CONSOLE_REFUSE_EMPTY; v <= CONSOLE_REFUSE_PATH; v++) {
        TEST_ASSERT_NOT_NULL(console_policy_reason((console_verdict_t)v));
    }
}

// The list sent to a client with a refusal names exactly the commands of the table.
void test_console_policy_list_matches_the_table(void) {
    char list[sizeof(CONSOLE_POLICY_ALLOWED)];
    strcpy(list, CONSOLE_POLICY_ALLOWED);

    size_t entries = 0;
    for (char* entry = list; entry != NULL;) {
        char* comma = strstr(entry, ", ");
        if (comma != NULL) *comma = '\0';

        // Allowed as it is, or with the one argument it needs.
        char line[64];
        snprintf(line, sizeof(line), "%s", entry);
        if (check_line(line) != CONSOLE_ALLOWED) {
            snprintf(line, sizeof(line), "%s x", entry);
            TEST_ASSERT_EQUAL_MESSAGE(CONSOLE_ALLOWED, check_line(line), entry);
        }

        size_t i = entries;
        TEST_ASSERT_TRUE_MESSAGE(i < sizeof(ALLOWED) / sizeof(ALLOWED[0]), entry);
        snprintf(
            line, sizeof(line), "%s%s%s", ALLOWED[i].command,
            ALLOWED[i].subcommand != NULL ? " " : "",
            ALLOWED[i].subcommand != NULL ? ALLOWED[i].subcommand : ""
        );
        TEST_ASSERT_EQUAL_STRING(line, entry);

        entries++;
        entry = comma != NULL ? comma + 2 : NULL;
    }
    TEST_ASSERT_EQUAL_size_t(sizeof(ALLOWED) / sizeof(ALLOWED[0]), entries);
}

void test_console_policy_names_the_file_of_cat(void) {
    char cat[] = "cat", file[] = "config.json", ls[] = "ls", up[] = "CAT", pwd[] = "pwd";
    char* plain[] = { cat, file };
    char* list[] = { ls, file };
    char* upper[] = { up, file };
    char* bare[] = { cat };
    char* other[] = { pwd };
    TEST_ASSERT_EQUAL_STRING("config.json", console_policy_file_arg(2, plain));
    TEST_ASSERT_EQUAL_STRING("config.json", console_policy_file_arg(2, upper));
    TEST_ASSERT_NULL(console_policy_file_arg(2, list));
    TEST_ASSERT_NULL(console_policy_file_arg(1, bare));
    TEST_ASSERT_NULL(console_policy_file_arg(0, NULL));

    TEST_ASSERT_TRUE(console_policy_uses_card(2, plain));
    TEST_ASSERT_TRUE(console_policy_uses_card(2, upper));
    TEST_ASSERT_TRUE(console_policy_uses_card(2, list));
    TEST_ASSERT_TRUE(console_policy_uses_card(1, list));
    TEST_ASSERT_FALSE(console_policy_uses_card(1, other));
    TEST_ASSERT_FALSE(console_policy_uses_card(0, NULL));
}

void test_console_policy_refuses_the_history_file(void) {
    static const char* const lines[] = {
        "cat history.txt", "CAT HISTORY.TXT", "cat /history.txt", "cat ./History.Txt",
        "cat plugins/history.txt", "cat history.txt.", "cat history.txt..", "cat \\history.txt",
        "cat history.txt/", "cat history.txt/.", "cat history.txt\\.", "cat ./history.txt/",
        "cat history.txt//", "cat history.txt/./", "cat /history.txt\\",
    };
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
        TEST_ASSERT_EQUAL_MESSAGE(CONSOLE_REFUSE_FILE, check_line(lines[i]), lines[i]);
    }
    TEST_ASSERT_EQUAL(CONSOLE_ALLOWED, check_line("cat history.txt.bak"));
    TEST_ASSERT_EQUAL(CONSOLE_ALLOWED, check_line("cat history.tx"));
    TEST_ASSERT_EQUAL(CONSOLE_ALLOWED, check_line("cat myhistory.txt"));
    TEST_ASSERT_EQUAL(CONSOLE_ALLOWED, check_line("ls history.txt"));
    TEST_ASSERT_EQUAL(CONSOLE_ALLOWED, check_line("cat history.txt/x"));
    TEST_ASSERT_NOT_NULL(console_policy_reason(CONSOLE_REFUSE_FILE));
}

void test_console_history_skips_the_wifi_key(void) {
    static const char* const skipped[] = {
        "config set wifi_key secret", "CONFIG SET WIFI_KEY secret", "c s wifi_key secret",
        "config get wifi_key",
    };
    for (size_t i = 0; i < sizeof(skipped) / sizeof(skipped[0]); i++) {
        char copy[64];
        char* argv[8];
        int argc = 0;
        snprintf(copy, sizeof(copy), "%s", skipped[i]);
        for (char* w = strtok(copy, " "); w != NULL && argc < 8; w = strtok(NULL, " ")) {
            argv[argc++] = w;
        }
        TEST_ASSERT_FALSE_MESSAGE(console_history_keeps(argc, argv), skipped[i]);
    }
    char cfg[] = "config", set[] = "set", ssid[] = "wifi_ssid", name[] = "home";
    char* kept[] = { cfg, set, ssid, name };
    TEST_ASSERT_TRUE(console_history_keeps(4, kept));
    TEST_ASSERT_TRUE(console_history_keeps(0, NULL));
}

void test_console_printable_keeps_text_and_line_ends(void) {
    for (int c = 0; c < 256; c++) {
        bool kept = (c >= 0x20 && c != 0x7F) || c == '\n' || c == '\r' || c == '\t';
        TEST_ASSERT_EQUAL_INT_MESSAGE(kept ? (char)c : '?', console_printable((char)c), "byte");
    }
}

void test_console_private_key_text_is_recognised(void) {
    TEST_ASSERT_TRUE(console_holds_private_key("-----BEGIN RSA PRIVATE KEY-----\nMIIE\n"));
    TEST_ASSERT_TRUE(console_holds_private_key("-----BEGIN PRIVATE KEY-----\nMIIE\n"));
    TEST_ASSERT_TRUE(console_holds_private_key("-----BEGIN EC PRIVATE KEY-----\nMHcC\n"));
    TEST_ASSERT_TRUE(console_holds_private_key("-----BEGIN ENCRYPTED PRIVATE KEY-----\n"));
    TEST_ASSERT_TRUE(console_holds_private_key(
        "-----BEGIN CERTIFICATE-----\nMIID\n-----END CERTIFICATE-----\n"
        "-----BEGIN PRIVATE KEY-----\nMIIE"
    ));

    TEST_ASSERT_FALSE(console_holds_private_key(NULL));
    TEST_ASSERT_FALSE(console_holds_private_key(""));
    TEST_ASSERT_FALSE(console_holds_private_key("-----BEGIN CERTIFICATE-----\nMIID\n"));
    TEST_ASSERT_FALSE(console_holds_private_key("-----BEGIN PUBLIC KEY-----\nMIIB\n"));
    TEST_ASSERT_FALSE(console_holds_private_key("{\"ssl_prvtkey_path\": \"key.pem\"}"));
    // Cut off inside the armour line by the output limit: no key material follows it.
    TEST_ASSERT_FALSE(console_holds_private_key("some text\n-----BEGIN RSA PRIVATE K"));
}

static void expect_sanitized(const char* in, const char* want) {
    char text[64];
    snprintf(text, sizeof(text), "%s", in);
    console_sanitize_utf8(text);
    TEST_ASSERT_EQUAL_STRING(want, text);
}

void test_console_sanitize_keeps_good_utf8(void) {
    expect_sanitized("", "");
    expect_sanitized("plain text\n\twith controls\x01", "plain text\n\twith controls\x01");
    expect_sanitized("caf\xC3\xA9 \xE2\x82\xAC \xF0\x9F\x98\x80!", "caf\xC3\xA9 \xE2\x82\xAC \xF0\x9F\x98\x80!");
    expect_sanitized("\xDF\xBF\xE0\xA0\x80\xEF\xBF\xBF\xF4\x8F\xBF\xBF", "\xDF\xBF\xE0\xA0\x80\xEF\xBF\xBF\xF4\x8F\xBF\xBF");
}

void test_console_sanitize_replaces_what_is_not_utf8(void) {
    expect_sanitized("\xFF", "?");
    expect_sanitized("a\x80z", "a?z");                 // a continuation byte alone
    expect_sanitized("a\xC3z", "a?z");                 // a first byte without its second
    expect_sanitized("cut \xE2\x82", "cut ??");        // cut off in the middle of a character
    expect_sanitized("cut \xF0\x9F\x98", "cut ???");
    expect_sanitized("\xC0\xAF", "??");                // overlong '/'
    expect_sanitized("\xE0\x80\xAF", "???");           // overlong
    expect_sanitized("\xED\xA0\x80", "???");           // a surrogate
    expect_sanitized("\xF4\x90\x80\x80", "????");      // above U+10FFFF
    expect_sanitized("\xF5\x80\x80\x80", "????");
    expect_sanitized("ok \xC3\xA9\xC3 end", "ok \xC3\xA9? end");
    expect_sanitized("\xC3", "?");
}
