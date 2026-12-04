/**
 * Which toast is shown and which wait (src/util/toast_state.c). The tests play src/ui/toast.c:
 * they post for pretend tasks, write the text where they are told to, and dismiss as the user.
 */
#include "../../src/util/toast_state.c"

#include <stdio.h>
#include <unity.h>

static toast_state_t ts;
static int task_ui, task_plugin, task_web, task_console, task_e, task_f; // owners, by address

#define UI (&task_ui)
#define PLUGIN (&task_plugin)
#define WEB (&task_web)
#define CONSOLE (&task_console)

static int closed_count;
static void* closed_arg;

static void on_closed(void* arg) {
    closed_count++;
    closed_arg = arg;
}

static void drain(void);

static void reset(void) {
    drain();
    ts = (toast_state_t){ 0 };
    closed_count = 0;
    closed_arg = NULL;
}

// ui_toast() / ui_toast_blocking()
static toast_place_t post(const void* owner, bool blocking, const char* text) {
    char* buf = NULL;
    size_t len = strlen(text);
    if (len > TOAST_MAX - 1) len = TOAST_MAX - 1;
    toast_place_t place = toast_state_post(&ts, owner, blocking, len, NULL, &buf);
    if (buf != NULL) snprintf(buf, len + 1, "%s", text);
    return place;
}

// The user presses a button on a dismissable toast (ui_toast_dismiss()).
static bool dismiss(void) {
    toast_close_cb_t cb;
    void* arg;
    if (!toast_state_dismiss(&ts, &cb, &arg)) return false;
    if (cb != NULL) cb(arg);
    return true;
}

// Dismiss everything so no text stays allocated between tests.
static void drain(void) {
    toast_close_cb_t cb;
    void* arg;
    while (toast_state_dismiss(&ts, &cb, &arg)) {
    }
}

void test_toast_same_task_replaces_its_toast(void) {
    reset();
    TEST_ASSERT_FALSE(toast_state_active(&ts));
    TEST_ASSERT_EQUAL(TOAST_SHOWN, post(UI, true, "Connecting..."));
    TEST_ASSERT_EQUAL_UINT8(1, ts.blocking);
    TEST_ASSERT_EQUAL(TOAST_SHOWN, post(UI, false, "Connected!"));
    TEST_ASSERT_EQUAL_STRING("Connected!", ts.str);
    TEST_ASSERT_EQUAL_UINT8(0, ts.blocking);
    TEST_ASSERT_EQUAL_INT8(-1, ts.progress);
    TEST_ASSERT_EQUAL_UINT8(0, ts.waiting_count);
}

// The finding: a plugin's toast used to overwrite a refusal before it was read.
void test_toast_other_task_does_not_overwrite_a_refusal(void) {
    reset();
    post(UI, false, "Couldn't turn Bluetooth off. Try again.");
    TEST_ASSERT_EQUAL(TOAST_WAITING, post(PLUGIN, false, "Session saved"));
    TEST_ASSERT_EQUAL_STRING("Couldn't turn Bluetooth off. Try again.", ts.str);

    TEST_ASSERT_TRUE(dismiss());
    TEST_ASSERT_EQUAL_STRING("Session saved", ts.str);
    TEST_ASSERT_EQUAL_PTR(PLUGIN, ts.owner);
    TEST_ASSERT_TRUE(dismiss());
    TEST_ASSERT_FALSE(toast_state_active(&ts));
    TEST_ASSERT_FALSE(dismiss());
}

// And the other way round: UI feedback does not wipe a plugin's message.
void test_toast_ui_does_not_overwrite_a_plugin_message(void) {
    reset();
    post(PLUGIN, false, "Locked for 10 min");
    TEST_ASSERT_EQUAL(TOAST_WAITING, post(UI, false, "Recording stopped."));
    TEST_ASSERT_EQUAL_STRING("Locked for 10 min", ts.str);
    dismiss();
    TEST_ASSERT_EQUAL_STRING("Recording stopped.", ts.str);
}

void test_toast_waiting_toasts_show_in_order_of_arrival(void) {
    reset();
    post(UI, false, "one");
    post(PLUGIN, false, "two");
    post(WEB, false, "three");
    post(CONSOLE, false, "four");
    TEST_ASSERT_EQUAL_UINT8(3, ts.waiting_count);

    const char* expected[] = { "one", "two", "three", "four" };
    for (int i = 0; i < 4; i++) {
        TEST_ASSERT_EQUAL_STRING(expected[i], ts.str);
        TEST_ASSERT_TRUE(dismiss());
    }
    TEST_ASSERT_FALSE(toast_state_active(&ts));
}

void test_toast_task_replaces_its_waiting_toast_in_place(void) {
    reset();
    post(UI, false, "shown");
    post(PLUGIN, false, "tick 1");
    post(WEB, false, "web");
    // A plugin that posts on every tick takes one place in the line, not all of them.
    for (int i = 0; i < 50; i++) TEST_ASSERT_EQUAL(TOAST_WAITING, post(PLUGIN, false, "tick n"));
    TEST_ASSERT_EQUAL_UINT8(2, ts.waiting_count);

    dismiss();
    TEST_ASSERT_EQUAL_STRING("tick n", ts.str); // kept its place ahead of "web"
    dismiss();
    TEST_ASSERT_EQUAL_STRING("web", ts.str);
}

void test_toast_blocking_goes_ahead_of_a_dismissable_toast_which_returns(void) {
    reset();
    post(PLUGIN, false, "Edge 3 of 5");
    toast_state_on_close(&ts, PLUGIN, on_closed, &task_plugin);

    TEST_ASSERT_EQUAL(TOAST_SHOWN, post(UI, true, "Installing..."));
    TEST_ASSERT_EQUAL_STRING("Installing...", ts.str);
    TEST_ASSERT_EQUAL_UINT8(1, ts.blocking);
    TEST_ASSERT_EQUAL_UINT8(1, ts.waiting_count);

    // The operation ends with a message the user dismisses; then the plugin's toast is back,
    // with its close handler.
    post(UI, false, "Update complete.");
    dismiss();
    TEST_ASSERT_EQUAL_STRING("Edge 3 of 5", ts.str);
    TEST_ASSERT_EQUAL_INT(0, closed_count);
    dismiss();
    TEST_ASSERT_EQUAL_INT(1, closed_count);
    TEST_ASSERT_EQUAL_PTR(&task_plugin, closed_arg);
}

void test_toast_blocking_does_not_displace_another_blocking_toast(void) {
    reset();
    post(UI, true, "Installing...");
    TEST_ASSERT_EQUAL(TOAST_WAITING, post(WEB, true, "Preparing recording..."));
    TEST_ASSERT_EQUAL_STRING("Installing...", ts.str);

    // The web task finishes its own sequence while waiting: one toast, the last one.
    TEST_ASSERT_EQUAL(TOAST_WAITING, post(WEB, false, "Recording started"));
    TEST_ASSERT_EQUAL_UINT8(1, ts.waiting_count);

    TEST_ASSERT_TRUE(toast_state_clear(&ts, UI));
    TEST_ASSERT_EQUAL_STRING("Recording started", ts.str);
    TEST_ASSERT_EQUAL_UINT8(0, ts.blocking);
}

void test_toast_clear_only_removes_the_callers_toast(void) {
    reset();
    post(PLUGIN, false, "plugin");
    post(UI, true, "Disconnecting accessories..."); // goes ahead; "plugin" waits
    TEST_ASSERT_EQUAL_STRING("Disconnecting accessories...", ts.str);

    // The web task clears: it has no toast, nothing changes.
    TEST_ASSERT_FALSE(toast_state_clear(&ts, WEB));
    TEST_ASSERT_EQUAL_STRING("Disconnecting accessories...", ts.str);

    // The UI clears its own; the plugin's comes back. A second clear from the UI leaves it.
    TEST_ASSERT_TRUE(toast_state_clear(&ts, UI));
    TEST_ASSERT_EQUAL_STRING("plugin", ts.str);
    TEST_ASSERT_FALSE(toast_state_clear(&ts, UI));
    TEST_ASSERT_EQUAL_STRING("plugin", ts.str);

    // A task clearing its waiting toast takes it out of the line.
    post(WEB, false, "web");
    TEST_ASSERT_EQUAL_UINT8(1, ts.waiting_count);
    TEST_ASSERT_FALSE(toast_state_clear(&ts, WEB));
    TEST_ASSERT_EQUAL_UINT8(0, ts.waiting_count);
    TEST_ASSERT_EQUAL_STRING("plugin", ts.str);
}

void test_toast_clear_does_not_run_the_close_handler(void) {
    reset();
    post(UI, false, "x");
    toast_state_on_close(&ts, UI, on_closed, NULL);
    toast_state_clear(&ts, UI);
    TEST_ASSERT_EQUAL_INT(0, closed_count);
    TEST_ASSERT_FALSE(toast_state_active(&ts));
}

void test_toast_append_and_progress_reach_the_callers_toast_only(void) {
    reset();
    post(UI, true, "Checking");
    TEST_ASSERT_EQUAL(TOAST_SHOWN, toast_state_append(&ts, UI, "."));
    TEST_ASSERT_EQUAL_STRING("Checking\n.", ts.str);
    TEST_ASSERT_EQUAL(TOAST_SHOWN, toast_state_set_progress(&ts, UI, 40));
    TEST_ASSERT_EQUAL_INT8(40, ts.progress);

    // The web task has a toast waiting behind it.
    post(WEB, true, "Saving");
    TEST_ASSERT_EQUAL(TOAST_WAITING, toast_state_append(&ts, WEB, "part 2"));
    TEST_ASSERT_EQUAL(TOAST_WAITING, toast_state_set_progress(&ts, WEB, 75));
    TEST_ASSERT_EQUAL(TOAST_WAITING, toast_state_on_close(&ts, WEB, on_closed, &task_web));
    TEST_ASSERT_EQUAL_STRING("Checking\n.", ts.str);
    TEST_ASSERT_EQUAL_INT8(40, ts.progress);

    // A task with no toast changes nothing by setting progress or a handler.
    TEST_ASSERT_EQUAL(TOAST_DROPPED, toast_state_set_progress(&ts, PLUGIN, 10));
    TEST_ASSERT_EQUAL(TOAST_DROPPED, toast_state_on_close(&ts, PLUGIN, on_closed, NULL));
    TEST_ASSERT_EQUAL_INT8(40, ts.progress);
    TEST_ASSERT_NULL(ts.on_close);

    toast_state_clear(&ts, UI);
    TEST_ASSERT_EQUAL_STRING("Saving\npart 2", ts.str);
    TEST_ASSERT_EQUAL_INT8(75, ts.progress);
    TEST_ASSERT_EQUAL_UINT8(1, ts.blocking);
    TEST_ASSERT_EQUAL_PTR(on_closed, ts.on_close);
}

void test_toast_append_without_a_toast_starts_one(void) {
    reset();
    // As before: appending to "no toast" shows the text after a line break.
    TEST_ASSERT_EQUAL(TOAST_SHOWN, toast_state_append(&ts, UI, "Bluetooth On"));
    TEST_ASSERT_EQUAL_STRING("\nBluetooth On", ts.str);
    TEST_ASSERT_EQUAL_PTR(UI, ts.owner);

    TEST_ASSERT_EQUAL(TOAST_WAITING, toast_state_append(&ts, WEB, "late"));
    dismiss();
    TEST_ASSERT_EQUAL_STRING("\nlate", ts.str);
}

void test_toast_text_is_cut_at_the_limit(void) {
    reset();
    char big[TOAST_MAX * 2];
    memset(big, 'x', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';

    post(UI, false, big);
    TEST_ASSERT_EQUAL_UINT(TOAST_MAX - 1, strlen(ts.str));
    toast_state_append(&ts, UI, big);
    TEST_ASSERT_EQUAL_UINT(TOAST_MAX - 1, strlen(ts.str));

    // The same limits while waiting, and after coming on screen.
    post(WEB, false, "w");
    toast_state_append(&ts, WEB, big);
    TEST_ASSERT_EQUAL_UINT(TOAST_MAX - 1, strlen(ts.waiting[0].text));
    toast_state_append(&ts, WEB, big);
    TEST_ASSERT_EQUAL_UINT(TOAST_MAX - 1, strlen(ts.waiting[0].text));
    dismiss();
    TEST_ASSERT_EQUAL_UINT(TOAST_MAX - 1, strlen(ts.str));
    TEST_ASSERT_EQUAL_CHAR('w', ts.str[0]);
    TEST_ASSERT_EQUAL_CHAR('\n', ts.str[1]);
}

void test_toast_multiline_waits_and_returns_like_any_other(void) {
    reset();
    static const char help[] = "A long help text that the caller keeps.";
    char* buf = NULL;

    TEST_ASSERT_EQUAL(TOAST_SHOWN, toast_state_post(&ts, UI, false, 0, help, &buf));
    TEST_ASSERT_NULL(buf);
    TEST_ASSERT_TRUE(toast_state_active(&ts));
    TEST_ASSERT_EQUAL_PTR(help, ts.multiline_msg);

    // Displaced by a blocking toast, then back, still pointing at the caller's text.
    post(WEB, true, "Preparing recording...");
    TEST_ASSERT_NULL(ts.multiline_msg);
    toast_state_clear(&ts, WEB);
    TEST_ASSERT_EQUAL_PTR(help, ts.multiline_msg);
    TEST_ASSERT_EQUAL_PTR(UI, ts.owner);

    TEST_ASSERT_EQUAL(TOAST_WAITING, toast_state_post(&ts, PLUGIN, false, 0, help, &buf));
    dismiss();
    TEST_ASSERT_EQUAL_PTR(help, ts.multiline_msg);
    TEST_ASSERT_EQUAL_PTR(PLUGIN, ts.owner);
}

void test_toast_line_is_bounded_and_the_shown_toast_survives_overflow(void) {
    reset();
    post(UI, false, "refusal");
    TEST_ASSERT_EQUAL(TOAST_WAITING, post(PLUGIN, false, "1"));
    TEST_ASSERT_EQUAL(TOAST_WAITING, post(WEB, false, "2"));
    TEST_ASSERT_EQUAL(TOAST_WAITING, post(CONSOLE, false, "3"));
    TEST_ASSERT_EQUAL(TOAST_WAITING, post(&task_e, false, "4"));
    TEST_ASSERT_EQUAL_UINT8(TOAST_WAITING_MAX, ts.waiting_count);

    // A sixth task: dropped, and it does not push anything out.
    TEST_ASSERT_EQUAL(TOAST_DROPPED, post(&task_f, false, "5"));
    // Nor can a blocking toast displace the shown one when the line is full.
    TEST_ASSERT_EQUAL(TOAST_DROPPED, post(&task_f, true, "6"));
    TEST_ASSERT_EQUAL_STRING("refusal", ts.str);

    const char* expected[] = { "refusal", "1", "2", "3", "4" };
    for (int i = 0; i < 5; i++) {
        TEST_ASSERT_EQUAL_STRING(expected[i], ts.str);
        dismiss();
    }
    TEST_ASSERT_FALSE(toast_state_active(&ts));
}

void test_toast_empty_waiting_toast_does_not_hold_up_the_line(void) {
    reset();
    post(UI, false, "shown");
    post(PLUGIN, false, "");
    post(WEB, false, "after");
    dismiss();
    TEST_ASSERT_EQUAL_STRING("after", ts.str);
}

void test_toast_dismiss_hands_back_the_close_handler_once(void) {
    reset();
    post(UI, false, "confirm?");
    toast_state_on_close(&ts, UI, on_closed, &task_ui);
    post(PLUGIN, false, "next");

    TEST_ASSERT_TRUE(dismiss());
    TEST_ASSERT_EQUAL_INT(1, closed_count);
    TEST_ASSERT_EQUAL_PTR(&task_ui, closed_arg);
    // The next toast has no handler of its own.
    TEST_ASSERT_EQUAL_STRING("next", ts.str);
    TEST_ASSERT_TRUE(dismiss());
    TEST_ASSERT_EQUAL_INT(1, closed_count);
}
