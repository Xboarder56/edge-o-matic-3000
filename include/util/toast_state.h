#ifndef __util__toast_state_h
#define __util__toast_state_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * Which toast is on screen and which are waiting (src/ui/toast.c holds the lock, formats the text
 * and draws; this part is plain data so the native tests can run it: test_toast_state.c).
 *
 * Toasts are posted from several tasks (UI, plugins, web server, console). Each toast belongs to
 * the task that posted it, the "owner", and a task has at most one toast, shown or waiting:
 *
 *  - A task that posts again replaces its own toast, as posting always did. Appending text,
 *    setting progress or a close callback, and clearing act on the task's own toast only.
 *  - A toast from another task never replaces the one on screen. It waits, in order of arrival,
 *    and is shown when the one on screen is dismissed or cleared. So a refusal or warning stays
 *    until the user has dismissed it, whatever other tasks post meanwhile.
 *  - One exception keeps an operation in progress visible: a blocking toast ("Connecting...")
 *    takes the screen from another task's dismissable toast. That toast is not lost; it goes to
 *    the head of the waiting line and comes back afterwards.
 *
 * A toast is dropped only when TOAST_WAITING_MAX other tasks are already waiting, or when there
 * is no memory to keep its text.
 */

#define TOAST_MAX 256

// Toasts that can wait behind the one on screen: one per task that posts them.
#define TOAST_WAITING_MAX 4

typedef void (*toast_close_cb_t)(void*);

typedef struct {
    char* text;                // heap copy; NULL for a multiline toast
    const char* multiline_msg; // caller's buffer (ui_toast_multiline)
    const void* owner;
    int8_t progress;
    uint8_t blocking;
    toast_close_cb_t on_close;
    void* on_close_arg;
} toast_waiting_t;

typedef struct {
    // The toast on screen. Active while multiline_msg is set or str is not empty.
    char str[TOAST_MAX + 1];
    const char* multiline_msg;
    int8_t progress;
    uint8_t blocking;
    toast_close_cb_t on_close;
    void* on_close_arg;
    int start_line;
    int text_lines;
    const void* owner;

    toast_waiting_t waiting[TOAST_WAITING_MAX];
    uint8_t waiting_count;
} toast_state_t;

typedef enum {
    TOAST_SHOWN,   // on screen
    TOAST_WAITING, // behind another task's toast
    TOAST_DROPPED, // nowhere: no room, no memory, or (for changes) the task has no toast
} toast_place_t;

bool toast_state_active(const toast_state_t* t);

/**
 * A task posts a toast: text of `len` characters (at most TOAST_MAX - 1), or a multiline message
 * that is not copied. For text, *buf receives where to write it, len + 1 bytes, already holding
 * an empty string; NULL otherwise.
 */
toast_place_t toast_state_post(
    toast_state_t* t, const void* owner, bool blocking, size_t len, const char* multiline_msg,
    char** buf
);

/**
 * Adds a line break and `text` to the task's toast. A task without a toast gets a new one that
 * starts with the line break, which is what appending to "no toast" always gave.
 */
toast_place_t toast_state_append(toast_state_t* t, const void* owner, const char* text);

/** Progress (0..100) of the task's toast. */
toast_place_t toast_state_set_progress(toast_state_t* t, const void* owner, int8_t progress);

/** Close callback of the task's toast (run when the user dismisses it). */
toast_place_t toast_state_on_close(
    toast_state_t* t, const void* owner, toast_close_cb_t cb, void* arg
);

/**
 * Removes the task's own toast, without running its close callback. If it was on screen the next
 * waiting toast is shown. Another task's toast is left alone. Returns whether the screen changed.
 */
bool toast_state_clear(toast_state_t* t, const void* owner);

/**
 * The user dismisses the toast on screen, whoever owns it; the next waiting one is shown. Its
 * close callback is returned for the caller to run (outside its lock). Returns false if no toast
 * was on screen.
 */
bool toast_state_dismiss(toast_state_t* t, toast_close_cb_t* cb, void** arg);

typedef void (*toast_wrap_cb_t)(const char* start, size_t len, size_t line, void* arg);

/**
 * Word-wraps `text` to lines of about `col` characters, breaking after a space or hyphen, or in
 * the middle of a word that is longer than a line. Calls cb (may be NULL) once per line with its
 * start, its length and its number; returns the number of lines.
 *
 * No line is longer than col + 1 characters: the first line and a line after a line break hold
 * up to col, a line continued from a wrap up to col + 1 (as the toast has always been laid out).
 */
size_t toast_wrap(size_t col, const char* text, toast_wrap_cb_t cb, void* cb_arg);

#ifdef __cplusplus
}
#endif

#endif
