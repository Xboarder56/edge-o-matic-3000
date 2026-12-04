#include "ui/toast.h"
#include "eom-hal.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "ui/graphics.h"
#include "ui/ui.h"
#include "util/i18n.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static const char* TAG = "ui:toast";

#define UI_TOAST_LINE_WIDTH 20

// Which toast is shown and which wait (util/toast_state.h). Toasts are posted from the UI task,
// the plugin task, the web server and the console, and drawn by the UI task, so every access is
// under _lock. Text is formatted inside the lock, straight into its place; nothing else runs
// under it (close callbacks and the display transfer are outside).
static toast_state_t toast;
static SemaphoreHandle_t _lock = NULL;

// Created on first use: toasts are posted before ui_init() (a missing config file, early in boot).
// Two tasks getting here at once each make one and the loser deletes its own. _lock is written
// once and read with atomic loads, so the check needs no lock of its own.
static SemaphoreHandle_t toast_mutex(void) {
    SemaphoreHandle_t lock = __atomic_load_n(&_lock, __ATOMIC_ACQUIRE);
    if (lock != NULL) return lock;

    static portMUX_TYPE create_lock = portMUX_INITIALIZER_UNLOCKED;
    SemaphoreHandle_t made = xSemaphoreCreateMutex();

    portENTER_CRITICAL(&create_lock);
    lock = _lock;
    if (lock == NULL) {
        lock = made;
        made = NULL;
        __atomic_store_n(&_lock, lock, __ATOMIC_RELEASE);
    }
    portEXIT_CRITICAL(&create_lock);

    if (made != NULL) vSemaphoreDelete(made);
    return lock;
}

// Returns what toast_unlock() gives back. With no memory for the mutex (not expected: it is made
// early in boot) that is NULL and toasts go on unlocked, as they always were.
static SemaphoreHandle_t toast_lock(void) {
    SemaphoreHandle_t lock = toast_mutex();
    if (lock != NULL) xSemaphoreTake(lock, portMAX_DELAY);
    return lock;
}

static void toast_unlock(SemaphoreHandle_t held) {
    if (held != NULL) xSemaphoreGive(held);
}

// A toast belongs to the task that posts it.
static const void* toast_owner(void) {
    return xTaskGetCurrentTaskHandle();
}

// Formats and posts a toast for the calling task.
static toast_place_t toast_post(bool blocking, const char* fmt, va_list args) {
    va_list measure;
    va_copy(measure, args);
    int len = vsnprintf(NULL, 0, fmt, measure);
    va_end(measure);

    if (len < 0) len = 0;
    if (len > TOAST_MAX - 1) len = TOAST_MAX - 1;

    char* buf = NULL;

    SemaphoreHandle_t held = toast_lock();
    toast_place_t place = toast_state_post(&toast, toast_owner(), blocking, len, NULL, &buf);
    if (buf != NULL) vsnprintf(buf, len + 1, fmt, args);
    toast_unlock(held);

    if (place == TOAST_DROPPED) ESP_LOGW(TAG, "Toast dropped: too many waiting, or no memory");
    return place;
}

void ui_toast(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    toast_place_t place = toast_post(false, fmt, args);
    va_end(args);

    ESP_LOGD(TAG, "Toast posted, non-blocking%s", place == TOAST_WAITING ? " (waiting)" : "");
}

void ui_toast_multiline(const char* msg) {
    char* buf = NULL;

    SemaphoreHandle_t held = toast_lock();
    toast_state_post(&toast, toast_owner(), false, 0, msg, &buf);
    toast_unlock(held);
}

void ui_toast_append(const char* fmt, ...) {
    char buf[TOAST_MAX + 1] = { 0 };

    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, TOAST_MAX, fmt, args);
    va_end(args);

    SemaphoreHandle_t held = toast_lock();
    toast_place_t place = toast_state_append(&toast, toast_owner(), buf);
    toast_unlock(held);

    if (place != TOAST_SHOWN) return;
    ui_toast_render();
    ui_send_buffer();
}

void ui_toast_set_progress(int current, int total) {
    if (total == 0) {
        SemaphoreHandle_t held = toast_lock();
        toast_state_set_progress(&toast, toast_owner(), 0);
        toast_unlock(held);
        return;
    }

    int pct = (current * 100) / total;

    if (pct > 100) {
        pct = 100;
    } else if (pct < 0) {
        pct = 0;
    }

    SemaphoreHandle_t held = toast_lock();
    int8_t before = toast.progress; // of the toast on screen; used only if that is the caller's
    toast_place_t place = toast_state_set_progress(&toast, toast_owner(), (int8_t)pct);
    toast_unlock(held);

    // Draw at once, but only when the bar moves.
    if (place == TOAST_SHOWN && pct != before) {
        ESP_LOGD(TAG, "Progress updated: %d%%", pct);
        ui_toast_render();
        ui_send_buffer();
    }
}

void ui_toast_blocking(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    toast_place_t place = toast_post(true, fmt, args);
    va_end(args);

    // Behind another task's blocking toast it is drawn when that one ends.
    if (place != TOAST_SHOWN) return;
    ui_toast_render();
    ui_send_buffer();
}

void ui_toast_clear(void) {
    ESP_LOGD(TAG, "Toast clear.");

    SemaphoreHandle_t held = toast_lock();
    toast_state_clear(&toast, toast_owner());
    toast_unlock(held);
}

void ui_toast_dismiss(void) {
    toast_close_cb_t cb = NULL;
    void* arg = NULL;

    SemaphoreHandle_t held = toast_lock();
    bool dismissed = toast_state_dismiss(&toast, &cb, &arg);
    toast_unlock(held);

    if (dismissed && cb != NULL) {
        ESP_LOGD(TAG, "Toast closing: running its handler.");
        cb(arg);
    }
}

ui_render_flag_t ui_toast_scroll(int delta) {
    SemaphoreHandle_t held = toast_lock();
    int old = toast.start_line;
    toast.start_line += delta;

    if (toast.start_line > toast.text_lines - 4) toast.start_line = toast.text_lines - 4;
    if (toast.start_line < 0) toast.start_line = 0;

    ui_render_flag_t flag = toast.start_line == old ? NORENDER : RENDER;
    toast_unlock(held);
    return flag;
}

void ui_toast_on_close(void (*cb)(void*), void* arg) {
    ESP_LOGD(TAG, "Toast on close register!");

    SemaphoreHandle_t held = toast_lock();
    toast_state_on_close(&toast, toast_owner(), cb, arg);
    toast_unlock(held);
}

void ui_toast_handle_close(void) {
    SemaphoreHandle_t held = toast_lock();
    toast_close_cb_t cb = toast_state_active(&toast) ? toast.on_close : NULL;
    void* arg = toast.on_close_arg;
    toast_unlock(held);

    if (cb != NULL) {
        ESP_LOGD(TAG, "Toast closing soon!");
        cb(arg);
    } else {
        ESP_LOGD(TAG, "No on close handler.");
    }
}

void ui_toast_draw_frame(
    u8g2_t* d, uint8_t margin, uint8_t start_x, uint8_t start_y, uint8_t height
) {
    u8g2_SetDrawColor(d, 0);

    // Clear Border
    for (int y = 0; y < EOM_DISPLAY_HEIGHT; y++) {
        for (int x = 0; x < EOM_DISPLAY_WIDTH; x++) {
            if ((x + y) % 2 == 0) {
                u8g2_DrawPixel(d, x, y);
            }
        }
    }

    u8g2_DrawBox(d, start_x, start_y, EOM_DISPLAY_WIDTH - (start_x * 2), height);

    u8g2_SetDrawColor(d, 1);

    u8g2_DrawFrame(
        d,
        start_x + margin,
        start_y + margin,
        EOM_DISPLAY_WIDTH - (start_x * 2) - (margin * 2),
        height - (margin * 2)
    );
}

typedef void (*text_wrap_cb_t)(const char* start, size_t len, size_t line, void* arg);

static size_t text_wrap(size_t col, const char* text, text_wrap_cb_t cb, void* cb_arg) {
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

                ptr = space;
                line = ptr;
            } else {
                if (cb != NULL) cb(line, ptr - line, text_lines, cb_arg);
            }

            i = 0;
            text_lines++;
        } else if (*ptr == ' ' || *ptr == '-') {
            space = ptr + 1;
        }
    }

    if (*line != '\0' && cb != NULL) cb(line, strlen(line), text_lines, cb_arg);

    return text_lines + 1;
}

struct toast_line_cb_arg {
    u8g2_t* display;
    int x;
    int* y;
};

static void ui_toast_render_line(const char* start, size_t len, size_t i, void* arg) {
    static char line[UI_TOAST_LINE_WIDTH + 1];

    if (i - toast.start_line > 3 || i < toast.start_line) return;

    struct toast_line_cb_arg* cbarg = (struct toast_line_cb_arg*)arg;

    memcpy(line, start, len);
    line[len] = '\0';

    u8g2_DrawUTF8(cbarg->display, cbarg->x, *cbarg->y, line);
    *cbarg->y += 9;
}

// _lock held.
static void toast_render_locked(void) {
    // Line width = 18 char
    const int padding = 2;
    const int margin = 4;
    int start_x = 4;

    u8g2_t* display = eom_hal_get_display_ptr();

    u8g2_SetFont(display, UI_FONT_SMALL);
    u8g2_SetFontPosTop(display);

    const char* str = toast.multiline_msg == NULL ? toast.str : toast.multiline_msg;

    size_t total_lines = text_wrap(UI_TOAST_LINE_WIDTH, str, NULL, NULL);
    size_t text_lines = total_lines;

    if (toast.text_lines == 0) {
        toast.text_lines = total_lines;
    }

    ESP_LOGD(TAG, "Text Lines: %d", text_lines);
    if (text_lines > 4) text_lines = 4;

    // Calculate progress bar line:
    if (toast.progress != -1) {
        text_lines += 1;
    }

    // TODO: This is a clusterfuck of math, and on odd lined text is off-by-one
    int start_y =
        (EOM_DISPLAY_HEIGHT / 2) - (((7 + padding) * text_lines) / 2) - (padding / 2) - margin - 1;
    if (text_lines & 1) start_y -= 1; // <-- hack for that off-by-one

    int end_y = EOM_DISPLAY_HEIGHT - start_y;
    int text_start_y = start_y + margin + padding + 1;

    ui_toast_draw_frame(display, margin, start_x, start_y, (EOM_DISPLAY_HEIGHT - (start_y * 2)));

    struct toast_line_cb_arg cb_args = {
        .display = display,
        .x = start_x + margin + padding + 1,
        .y = &text_start_y,
    };

    text_wrap(UI_TOAST_LINE_WIDTH, str, ui_toast_render_line, &cb_args);

    if (toast.progress >= 0) {
        int progress_x = start_x + margin + padding + 5;
        int progress_y = text_start_y + 1;
        int bar_width = EOM_DISPLAY_WIDTH - (2 * progress_x);

        u8g2_DrawFrame(display, progress_x, progress_y, bar_width, 5);
        u8g2_DrawBox(display, progress_x, progress_y + 1, (bar_width * toast.progress) / 100, 3);
    }

    if (total_lines > text_lines) {
        ui_draw_scrollbar(display, toast.start_line, total_lines, text_lines);
    }

    if (!toast.blocking) {
        // render press-any-key message
        u8g2_SetDrawColor(display, 1);
        u8g2_DrawBox(display, 0, EOM_DISPLAY_HEIGHT - UI_BUTTON_HEIGHT, EOM_DISPLAY_WIDTH, 9);
        u8g2_SetDrawColor(display, 0);
        u8g2_SetFont(display, UI_FONT_SMALL);
        ui_draw_str_center(
            display,
            EOM_DISPLAY_WIDTH / 2,
            EOM_DISPLAY_HEIGHT - UI_BUTTON_HEIGHT,
            _("Press any key...")
        );
    }
}

void ui_toast_render(void) {
    // Drawn under the lock so the text can't change halfway through.
    SemaphoreHandle_t held = toast_lock();
    if (toast_state_active(&toast)) toast_render_locked();
    toast_unlock(held);
}

int ui_toast_is_active(void) {
    SemaphoreHandle_t held = toast_lock();
    int active = toast_state_active(&toast);
    toast_unlock(held);
    return active;
}

int ui_toast_is_dismissable(void) {
    SemaphoreHandle_t held = toast_lock();
    int dismissable = !(toast.blocking & 0x01);
    toast_unlock(held);
    return dismissable;
}

const char* ui_toast_get_str(void) {
    return toast.multiline_msg == NULL ? toast.str : toast.multiline_msg;
}
