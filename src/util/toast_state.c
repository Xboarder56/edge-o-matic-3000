#include "util/toast_state.h"
#include <stdlib.h>
#include <string.h>

bool toast_state_active(const toast_state_t* t) {
    return t->multiline_msg != NULL || t->str[0] != '\0';
}

static void reset_shown(toast_state_t* t) {
    t->str[0] = '\0';
    t->multiline_msg = NULL;
    t->blocking = 0;
    t->progress = -1;
    t->on_close = NULL;
    t->on_close_arg = NULL;
    t->start_line = 0;
    t->text_lines = 0;
    t->owner = NULL;
}

static int find_waiting(const toast_state_t* t, const void* owner) {
    for (uint8_t i = 0; i < t->waiting_count; i++) {
        if (t->waiting[i].owner == owner) return i;
    }

    return -1;
}

static void remove_waiting(toast_state_t* t, int index) {
    free(t->waiting[index].text);
    t->waiting_count--;
    memmove(
        &t->waiting[index], &t->waiting[index + 1],
        (t->waiting_count - index) * sizeof(t->waiting[0])
    );
}

// Nothing is on screen: show the toast that has waited longest.
static void show_next(toast_state_t* t) {
    // A waiting toast with no text shows nothing; go on to the one after it.
    while (!toast_state_active(t) && t->waiting_count != 0) {
        toast_waiting_t w = t->waiting[0];
        t->waiting[0].text = NULL; // w owns it now
        remove_waiting(t, 0);

        reset_shown(t);
        if (w.text != NULL) {
            strncpy(t->str, w.text, TOAST_MAX - 1);
            t->str[TOAST_MAX - 1] = '\0';
            free(w.text);
        }
        t->multiline_msg = w.multiline_msg;
        t->progress = w.progress;
        t->blocking = w.blocking;
        t->on_close = w.on_close;
        t->on_close_arg = w.on_close_arg;
        t->owner = w.owner;
    }
}

// Moves the toast on screen to the head of the waiting line. False (nothing changed) if there is
// no room or no memory for its text.
static bool shown_to_waiting(toast_state_t* t) {
    if (t->waiting_count >= TOAST_WAITING_MAX) return false;

    char* text = NULL;
    if (t->multiline_msg == NULL) {
        size_t len = strlen(t->str);
        text = malloc(len + 1);
        if (text == NULL) return false;
        memcpy(text, t->str, len + 1);
    }

    memmove(&t->waiting[1], &t->waiting[0], t->waiting_count * sizeof(t->waiting[0]));
    t->waiting_count++;
    t->waiting[0] = (toast_waiting_t){
        .text = text,
        .multiline_msg = t->multiline_msg,
        .owner = t->owner,
        .progress = t->progress,
        .blocking = t->blocking,
        .on_close = t->on_close,
        .on_close_arg = t->on_close_arg,
    };
    reset_shown(t);
    return true;
}

static toast_place_t show(
    toast_state_t* t, const void* owner, bool blocking, const char* multiline_msg, char** buf
) {
    reset_shown(t);
    t->owner = owner;
    t->blocking = blocking ? 1 : 0;
    t->multiline_msg = multiline_msg;
    if (multiline_msg == NULL) *buf = t->str;
    return TOAST_SHOWN;
}

toast_place_t toast_state_post(
    toast_state_t* t, const void* owner, bool blocking, size_t len, const char* multiline_msg,
    char** buf
) {
    *buf = NULL;
    if (len > TOAST_MAX - 1) len = TOAST_MAX - 1;

    bool active = toast_state_active(t);
    if (active && t->owner == owner) return show(t, owner, blocking, multiline_msg, buf);

    int own = find_waiting(t, owner);

    if (!active) {
        if (own >= 0) remove_waiting(t, own);
        return show(t, owner, blocking, multiline_msg, buf);
    }

    // Another task's toast is on screen. An operation in progress takes the screen from a toast
    // the user could dismiss; that toast waits at the head of the line.
    if (blocking && !t->blocking) {
        if (own >= 0) {
            remove_waiting(t, own);
            own = -1;
        }
        if (shown_to_waiting(t)) return show(t, owner, blocking, multiline_msg, buf);
    }

    char* text = NULL;
    if (multiline_msg == NULL) {
        text = malloc(len + 1);
        if (text == NULL) {
            if (own >= 0) remove_waiting(t, own);
            return TOAST_DROPPED;
        }
        text[0] = '\0';
    }

    toast_waiting_t* w;
    if (own >= 0) {
        // The task's waiting toast is replaced where it stands.
        w = &t->waiting[own];
        free(w->text);
    } else if (t->waiting_count < TOAST_WAITING_MAX) {
        w = &t->waiting[t->waiting_count++];
    } else {
        free(text);
        return TOAST_DROPPED;
    }

    *w = (toast_waiting_t){
        .text = text,
        .multiline_msg = multiline_msg,
        .owner = owner,
        .progress = -1,
        .blocking = blocking ? 1 : 0,
    };
    *buf = text;
    return TOAST_WAITING;
}

toast_place_t toast_state_append(toast_state_t* t, const void* owner, const char* text) {
    if (toast_state_active(t) && t->owner == owner) {
        // As strlcat(str, "\n", TOAST_MAX); strlcat(str, text, TOAST_MAX).
        size_t used = strlen(t->str);
        if (used < TOAST_MAX - 1) {
            t->str[used++] = '\n';
            size_t room = TOAST_MAX - 1 - used;
            size_t add = strlen(text);
            if (add > room) add = room;
            memcpy(t->str + used, text, add);
            t->str[used + add] = '\0';
        }
        return TOAST_SHOWN;
    }

    int own = find_waiting(t, owner);

    if (own >= 0) {
        toast_waiting_t* w = &t->waiting[own];
        if (w->text == NULL) return TOAST_WAITING; // multiline: not ours to extend

        size_t used = strlen(w->text);
        if (used >= TOAST_MAX - 1) return TOAST_WAITING;
        size_t add = strlen(text);
        if (add > TOAST_MAX - 2 - used) add = TOAST_MAX - 2 - used;

        char* grown = realloc(w->text, used + 1 + add + 1);
        if (grown == NULL) return TOAST_WAITING; // keeps what it had
        grown[used] = '\n';
        memcpy(grown + used + 1, text, add);
        grown[used + 1 + add] = '\0';
        w->text = grown;
        return TOAST_WAITING;
    }

    size_t add = strlen(text);
    if (add > TOAST_MAX - 2) add = TOAST_MAX - 2;

    char* buf = NULL;
    toast_place_t place = toast_state_post(t, owner, false, 1 + add, NULL, &buf);
    if (buf != NULL) {
        buf[0] = '\n';
        memcpy(buf + 1, text, add);
        buf[1 + add] = '\0';
    }
    return place;
}

toast_place_t toast_state_set_progress(toast_state_t* t, const void* owner, int8_t progress) {
    if (toast_state_active(t) && t->owner == owner) {
        t->progress = progress;
        return TOAST_SHOWN;
    }

    int own = find_waiting(t, owner);
    if (own < 0) return TOAST_DROPPED;
    t->waiting[own].progress = progress;
    return TOAST_WAITING;
}

toast_place_t toast_state_on_close(
    toast_state_t* t, const void* owner, toast_close_cb_t cb, void* arg
) {
    if (toast_state_active(t) && t->owner == owner) {
        t->on_close = cb;
        t->on_close_arg = arg;
        return TOAST_SHOWN;
    }

    int own = find_waiting(t, owner);
    if (own < 0) return TOAST_DROPPED;
    t->waiting[own].on_close = cb;
    t->waiting[own].on_close_arg = arg;
    return TOAST_WAITING;
}

bool toast_state_clear(toast_state_t* t, const void* owner) {
    if (toast_state_active(t)) {
        if (t->owner != owner) {
            int own = find_waiting(t, owner);
            if (own >= 0) remove_waiting(t, own);
            return false;
        }

        reset_shown(t);
        show_next(t);
        return true;
    }

    // Nothing on screen, so nothing waits either: leave the state as a clear always did.
    reset_shown(t);
    return false;
}

bool toast_state_dismiss(toast_state_t* t, toast_close_cb_t* cb, void** arg) {
    *cb = NULL;
    *arg = NULL;
    if (!toast_state_active(t)) return false;

    *cb = t->on_close;
    *arg = t->on_close_arg;
    reset_shown(t);
    show_next(t);
    return true;
}

size_t toast_wrap(size_t col, const char* text, toast_wrap_cb_t cb, void* cb_arg) {
    size_t text_lines = 0;
    size_t i = 0;
    const char* line = text;
    const char* space = text;

    for (const char* ptr = text; *ptr != '\0'; ptr++) {
        i++;

        if (*ptr == '\n') {
            if (cb != NULL) cb(line, ptr - line, text_lines, cb_arg);

            i = 0;
            text_lines++;
            line = ptr + 1;
            space = line;
        } else if (i > col) {
            if (space != line) {
                if (cb != NULL) cb(line, space - line, text_lines, cb_arg);

                // The next line starts at the break. Its first character is not counted (the
                // loop steps past it), which is why such a line can be col + 1 long.
                ptr = space;
                line = ptr;
                i = 0;
            } else {
                // A word longer than the line: cut it here and go on with the rest. (The line
                // start used to stay where it was, so every further line of the word was reported
                // from the word's beginning, longer each time, and overran the caller's buffer.)
                if (cb != NULL) cb(line, ptr - line, text_lines, cb_arg);

                if (*ptr == ' ') {
                    // The word ended exactly at the line's end: the next line starts after it.
                    line = ptr + 1;
                    i = 0;
                } else {
                    line = ptr;
                    i = 1; // this character is the first of the next line
                }
                space = line;
            }

            text_lines++;
        } else if (*ptr == ' ' || *ptr == '-') {
            space = ptr + 1;
        }
    }

    if (*line != '\0' && cb != NULL) cb(line, strlen(line), text_lines, cb_arg);

    return text_lines + 1;
}
