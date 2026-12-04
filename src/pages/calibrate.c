/**
 * Calibration and rig check: the screens. The measuring is in util/calibrate.c, the readings and
 * the motor in calibration.c. This page only shows the state and passes on the buttons.
 *
 * Buttons:
 * - BACK always leaves, on every screen, and changes nothing. Leaving goes back to Edging
 *   Settings, where the page was opened from.
 * - The motor starts only for a click of the right-hand button (RUN) on the motor check screen,
 *   and the limit changes only for a click of the right-hand button (APPLY) on the result
 *   screen. Both count only if the button went down while that screen was showing, so a press
 *   that began on the screen before does nothing.
 * - While the motor runs, any button going down stops it at once, also while a message is on
 *   screen (ui.c calls calibrate_page_stop_if_running() before the message takes the press).
 * - The knob does nothing here (on the main screen it would set the motor speed), except to
 *   scroll the result.
 */
#include "calibration.h"
#include "config.h"
#include "eom-hal.h"
#include "esp_timer.h"
#include "menus/index.h"
#include "orgasm_control.h"
#include "orgasm_detection.h"
#include "pages/calibrate.h"
#include "ui/graphics.h"
#include "ui/page.h"
#include "ui/toast.h"
#include "ui/ui.h"
#include "util/i18n.h"
#include <stdio.h>
#include <string.h>

// Text area between the status bar and the button labels: five lines of the small font, 25
// characters each.
#define LINE_Y0 10
#define LINE_PITCH 9
#define LINES_VISIBLE 5
#define LINE_CHARS 26
#define RESULT_LINES_MAX 10
#define REFRESH_MS 100UL

static struct {
    // Screen at which each button last went down (BACK, MID, OK, MENU).
    calibrate_phase_t down_phase[4];
    calibrate_phase_t shown_phase;
    unsigned long last_render_ms;
    int scroll;
    int result_lines;
} page;

static unsigned long now_ms(void) {
    return (unsigned long)(esp_timer_get_time() / 1000);
}

static int button_index(eom_hal_button_t button) {
    switch (button) {
    case EOM_HAL_BUTTON_BACK: return 0;
    case EOM_HAL_BUTTON_MID: return 1;
    case EOM_HAL_BUTTON_OK: return 2;
    default: return 3;
    }
}

static void leave(bool applied) {
    // Closing this page stops the calibration (on_close).
    ui_open_page(&PAGE_EDGING_STATS, NULL);
    edging_settings_menu_return(applied);
}

static void on_open(void* arg) {
    memset(&page, 0, sizeof(page));
    calibration_open();
}

static void on_close(void* arg) {
    calibration_close();
}

static ui_render_flag_t on_loop(void* arg) {
    const calibrate_t* c = calibration_state();
    unsigned long now = now_ms();

    if (c->phase != page.shown_phase) {
        page.shown_phase = c->phase;
        page.scroll = 0;
        page.last_render_ms = now;
        return RENDER;
    }

    bool live = c->phase == CALIBRATE_REST || c->phase == CALIBRATE_SQUEEZE ||
                c->phase == CALIBRATE_MOTOR_RUN;
    if (live && now - page.last_render_ms >= REFRESH_MS) {
        page.last_render_ms = now;
        return RENDER;
    }
    return NORENDER;
}

static void draw_line(u8g2_t* d, int row, const char* text) {
    u8g2_DrawUTF8(d, 0, LINE_Y0 + row * LINE_PITCH, text);
}

static void draw_progress(u8g2_t* d, int row, unsigned long remaining_ms, unsigned long total_ms) {
    const int width = EOM_DISPLAY_WIDTH;
    int y = LINE_Y0 + row * LINE_PITCH;
    unsigned long done = remaining_ms >= total_ms ? 0 : total_ms - remaining_ms;
    u8g2_DrawFrame(d, 0, y, width, 7);
    int fill = (int)((unsigned long)(width - 2) * done / total_ms);
    if (fill > 0) u8g2_DrawBox(d, 1, y + 1, fill, 5);
}

static int seconds_left(unsigned long remaining_ms) {
    return (int)((remaining_ms + 999) / 1000);
}

static const char* failure_text(const calibrate_t* c, char* second, size_t second_len) {
    second[0] = '\0';
    switch (c->failure) {
    case CALIBRATE_FAIL_NO_READINGS: return _("No pressure readings.");
    case CALIBRATE_FAIL_NO_SQUEEZE:
        snprintf(second, second_len, _("Needed a rise of %d."), c->squeeze_rise);
        return _("No squeeze seen in 15 s.");
    case CALIBRATE_FAIL_NOT_RELEASED: return _("Squeeze was not let go.");
    case CALIBRATE_FAIL_NOT_MANUAL: return _("Manual mode only.");
    case CALIBRATE_FAIL_MOTOR_ON: return _("Motor must stay off.");
    case CALIBRATE_FAIL_UPDATING: return _("An update is running.");
    case CALIBRATE_FAIL_NO_MEMORY: return _("Not enough memory.");
    default: return "";
    }
}

static const char* detector_text(int state) {
    switch (state) {
    case OD_STATE_IDLE: return _("idle");
    case OD_STATE_SUSTAINED: return _("clench");
    case OD_STATE_RHYTHMIC: return _("rhythmic");
    case OD_STATE_DETECTED: return _("detected");
    default: return "?";
    }
}

// The result as a list of lines; the knob scrolls it. Warnings come straight after the limit so
// that they are on screen without scrolling.
static int result_lines(const calibrate_t* c, char lines[][LINE_CHARS]) {
    const calibrate_result_t* r = &c->result;
    int detector = calibration_detector_at_rest();
    int n = 0;

    snprintf(lines[n++], LINE_CHARS, _("Suggested limit %d"), r->suggested);
    snprintf(lines[n++], LINE_CHARS, _("Limit now %d"), orgasm_control_get_arousal_threshold());
    if (r->near_ceiling) snprintf(lines[n++], LINE_CHARS, "%s", _("! Sensor near its top"));
    if (r->noise_high) snprintf(lines[n++], LINE_CHARS, "%s", _("! Noise high for limit"));
    if (detector > OD_STATE_IDLE) {
        snprintf(lines[n++], LINE_CHARS, "%s", _("! Detector not idle"));
    }
    snprintf(lines[n++], LINE_CHARS, _("Squeeze %d  Rest %d"), r->squeeze, r->rest);
    if (r->noise_motor >= 0) {
        snprintf(lines[n++], LINE_CHARS, _("Noise %d  Motor %d"), r->noise_rest, r->noise_motor);
    } else {
        snprintf(lines[n++], LINE_CHARS, _("Noise %d  Motor: -"), r->noise_rest);
    }
    snprintf(lines[n++], LINE_CHARS, _("Headroom %d"), r->headroom);
    snprintf(lines[n++], LINE_CHARS, _("Detector: %s"), detector_text(detector));
    return n;
}

static void on_render(u8g2_t* d, void* arg) {
    const calibrate_t* c = calibration_state();
    unsigned long now = now_ms();
    char text[LINE_CHARS];

    ui_draw_status(d, _("Calibrate Limit"));

    switch (c->phase) {
    case CALIBRATE_READY:
        ui_draw_button_labels(d, _("BACK"), NULL, _("START"));
        ui_draw_button_disable(d, 0b010);
        break;
    case CALIBRATE_MOTOR_ASK:
        ui_draw_button_labels(d, _("BACK"), _("SKIP"), _("RUN"));
        break;
    case CALIBRATE_MOTOR_RUN:
        ui_draw_button_labels(d, _("STOP"), _("STOP"), _("STOP"));
        break;
    case CALIBRATE_RESULT:
        ui_draw_button_labels(d, _("BACK"), NULL, _("APPLY"));
        ui_draw_button_disable(d, 0b010);
        break;
    case CALIBRATE_FAILED:
        ui_draw_button_labels(d, _("BACK"), NULL, _("OK"));
        ui_draw_button_disable(d, 0b010);
        break;
    default:
        ui_draw_button_labels(d, _("BACK"), NULL, NULL);
        ui_draw_button_disable(d, 0b011);
        break;
    }

    u8g2_SetDrawColor(d, 1);
    u8g2_SetFont(d, UI_FONT_SMALL);
    u8g2_SetFontPosTop(d);

    switch (c->phase) {
    case CALIBRATE_READY:
        draw_line(d, 0, _("Wear it as in a session."));
        draw_line(d, 1, _("Stay relaxed. First 8 s"));
        draw_line(d, 2, _("at rest, then 3 squeezes."));
        draw_line(d, 3, _("The motor stays off"));
        draw_line(d, 4, _("unless you say so."));
        break;

    case CALIBRATE_REST: {
        unsigned long left = calibrate_remaining_ms(c, now);
        draw_line(d, 0, _("1/3 Rest"));
        draw_line(d, 1, _("Stay relaxed, do not"));
        draw_line(d, 2, _("squeeze."));
        draw_progress(d, 3, left, CALIBRATE_REST_MS);
        snprintf(
            text, sizeof(text), _("Pressure %d   %d s"), (int)orgasm_control_get_last_pressure(),
            seconds_left(left)
        );
        draw_line(d, 4, text);
        break;
    }

    case CALIBRATE_SQUEEZE: {
        snprintf(
            text, sizeof(text), _("2/3 Squeeze %d of %d"), c->squeeze_count + 1,
            CALIBRATE_SQUEEZES
        );
        draw_line(d, 0, text);
        draw_line(d, 1, _("Squeeze firmly, then"));
        draw_line(d, 2, _("let go."));
        snprintf(text, sizeof(text), _("Rise %d (needs %d)"), c->rise_now, c->squeeze_rise);
        draw_line(d, 3, text);
        if (c->squeeze_count == 1) {
            snprintf(text, sizeof(text), _("Seen: %d"), c->heights[0]);
        } else if (c->squeeze_count == 2) {
            snprintf(text, sizeof(text), _("Seen: %d %d"), c->heights[0], c->heights[1]);
        } else {
            snprintf(
                text, sizeof(text), _("Time left %d s"),
                seconds_left(calibrate_remaining_ms(c, now))
            );
        }
        draw_line(d, 4, text);
        break;
    }

    case CALIBRATE_MOTOR_ASK:
        draw_line(d, 0, _("3/3 Motor check"));
        draw_line(d, 1, _("RUN turns the motor on"));
        snprintf(
            text, sizeof(text), _("for 3 s at %d%%, to"),
            (int)(calibration_motor_speed() * 100 / 255)
        );
        draw_line(d, 2, text);
        draw_line(d, 3, _("measure its noise."));
        draw_line(d, 4, _("Any button stops it."));
        break;

    case CALIBRATE_MOTOR_RUN: {
        unsigned long left = calibrate_remaining_ms(c, now);
        draw_line(d, 0, _("3/3 Motor check"));
        snprintf(text, sizeof(text), _("Motor running: %d s"), seconds_left(left));
        draw_line(d, 1, text);
        draw_progress(d, 2, left, CALIBRATE_MOTOR_MS);
        draw_line(d, 4, _("Any button stops it."));
        break;
    }

    case CALIBRATE_RESULT: {
        char lines[RESULT_LINES_MAX][LINE_CHARS];
        int n = result_lines(c, lines);
        page.result_lines = n;
        int max_scroll = n > LINES_VISIBLE ? n - LINES_VISIBLE : 0;
        if (page.scroll > max_scroll) page.scroll = max_scroll;
        for (int row = 0; row < LINES_VISIBLE && page.scroll + row < n; row++) {
            draw_line(d, row, lines[page.scroll + row]);
        }
        if (max_scroll > 0) ui_draw_scrollbar(d, page.scroll, max_scroll + 1, max_scroll + 1);
        break;
    }

    case CALIBRATE_FAILED: {
        char second[LINE_CHARS];
        draw_line(d, 0, _("Calibration stopped."));
        draw_line(d, 1, failure_text(c, second, sizeof(second)));
        draw_line(d, 2, second);
        draw_line(d, 4, _("Nothing was changed."));
        break;
    }

    default: break;
    }
}

static ui_render_flag_t
on_button(eom_hal_button_t button, eom_hal_button_event_t event, void* arg) {
    calibrate_phase_t phase = calibration_state()->phase;
    int idx = button_index(button);

    if (event == EOM_HAL_BUTTON_DOWN) {
        page.down_phase[idx] = phase;
        if (phase == CALIBRATE_MOTOR_RUN) {
            // Do not wait for the release.
            calibration_stop_motor();
            return RENDER;
        }
        return NORENDER;
    }

    // From here: PRESS (a click, on release) or HOLD (still down after half a second).
    if (phase == CALIBRATE_MOTOR_RUN) {
        // Reached when the button went down before the motor started (held through the RUN
        // click) or while a message was on screen and that message has gone by the release. A
        // press that goes down while a message shows has already stopped the motor
        // (calibrate_page_stop_if_running()).
        calibration_stop_motor();
        if (button == EOM_HAL_BUTTON_BACK) leave(false);
        return RENDER;
    }

    if (button == EOM_HAL_BUTTON_BACK) {
        leave(false);
        return RENDER;
    }

    if (event != EOM_HAL_BUTTON_PRESS) return NORENDER;
    bool began_here = page.down_phase[idx] == phase;

    switch (phase) {
    case CALIBRATE_READY:
        if (button == EOM_HAL_BUTTON_OK) calibration_begin();
        break;

    case CALIBRATE_MOTOR_ASK:
        if (button == EOM_HAL_BUTTON_MID) {
            calibration_answer_motor(false);
        } else if (button == EOM_HAL_BUTTON_OK && began_here) {
            calibration_answer_motor(true);
        }
        break;

    case CALIBRATE_RESULT:
        if (button == EOM_HAL_BUTTON_OK && began_here) {
            int limit = calibration_state()->result.suggested;
            if (calibration_apply()) {
                leave(true);
                ui_toast(_("Arousal Limit set to %d."), limit);
            }
        }
        break;

    case CALIBRATE_FAILED:
        if (button == EOM_HAL_BUTTON_OK) leave(false);
        break;

    default: break;
    }

    // Never PASS: the default action for the knob button would open the main menu over this page.
    return RENDER;
}

bool calibrate_page_stop_if_running(eom_hal_button_t button) {
    if (calibration_state()->phase != CALIBRATE_MOTOR_RUN) return false;

    // As on_button() for DOWN: the press belongs to the motor check, so its release cannot
    // count as a click on the result screen that follows (APPLY).
    page.down_phase[button_index(button)] = CALIBRATE_MOTOR_RUN;
    calibration_stop_motor();
    return true;
}

static ui_render_flag_t on_encoder(int delta, void* arg) {
    if (calibration_state()->phase != CALIBRATE_RESULT) return NORENDER;

    int max_scroll = page.result_lines > LINES_VISIBLE ? page.result_lines - LINES_VISIBLE : 0;
    int scroll = page.scroll + (delta > 0 ? 1 : -1);
    if (scroll < 0) scroll = 0;
    if (scroll > max_scroll) scroll = max_scroll;
    if (scroll == page.scroll) return NORENDER;
    page.scroll = scroll;
    return RENDER;
}

const struct ui_page PAGE_CALIBRATE = {
    .title = "Calibrate Limit",
    .on_open = on_open,
    .on_render = on_render,
    .on_loop = on_loop,
    .on_close = on_close,
    .on_button = on_button,
    .on_encoder = on_encoder,
};
