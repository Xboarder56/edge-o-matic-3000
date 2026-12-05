#include "ui/ui.h"
#include "assets.h"
#include "config.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "orgasm_control.h"
#include "system/sd_display_bus.h"
#include "ui/control_lock.h"
#include "ui/graphics.h"
#include "ui/screenshot.h"
#include "ui/toast.h"
#include "util/i18n.h"
#include <string.h>

static const char* TAG = "UI";

static volatile struct ui_state {
    const ui_page_t* current_page;
    void* current_page_arg;

    const ui_menu_t* menu_history[UI_MENU_HISTORY_DEPTH];
    void* menu_arg_history[UI_MENU_HISTORY_DEPTH];
    size_t menu_idx_history[UI_MENU_HISTORY_DEPTH];
    size_t menu_history_depth;

    const ui_input_t* current_input;
    void* current_input_arg;

    ui_render_flag_t force_rerender;
    uint64_t last_input_ms;

    enum {
        UI_ACTIVE,
        UI_IDLE,
        UI_SCREENSAVER,
    } idle_state;
} UI;

static uint8_t _initialized = 0;

/**
 * A contrast change goes over the bus the SD card shares, like a frame: while the recording's
 * writer has the bus it is kept and sent by ui_tick as soon as the bus is free, so the main loop
 * never waits for the card (system/sd_display_bus.h). -1: none waiting.
 */
static int16_t contrast_pending = -1;

static void send_contrast(void) {
    if (contrast_pending < 0 || !sd_display_bus_try_lock_for_display()) return;
    u8g2_SetContrast(eom_hal_get_display_ptr(), (uint8_t)contrast_pending);
    sd_display_bus_unlock_display();
    contrast_pending = -1;
}

static void set_contrast(uint8_t value) {
    contrast_pending = value;
    send_contrast();
}

static void fade_cancel(void);

void ui_reset_idle_timer(void) {
    UI.last_input_ms = esp_timer_get_time() / 1000UL;

    if (UI.idle_state != UI_ACTIVE) {
        // The buffer holds the fade, the black screen or the screensaver: draw the screen anew.
        if (UI.idle_state == UI_SCREENSAVER) UI.force_rerender = RENDER;
        fade_cancel();
        set_contrast(255);
        UI.idle_state = UI_ACTIVE;
        ui_tick();
    }
}

/**
 * The MID button on the Edging Stats page is the motor stop. A toast eats every button press, so
 * this lets that one press through while a toast is up: if MID would reach the page (no input and
 * no menu open), it stops the motor exactly as the page does. Blocking (non-dismissable) toasts
 * included: stop must always work, and stopping cannot disturb the operation behind the toast.
 * Matches the page by pointer because it is the only page with a stop button.
 *
 * @return 1 if the motor was stopped.
 */
/**
 * MID is the motor stop: the Edging Stats page with no input and no menu open (a toast may be up).
 */
static bool is_stop_button(eom_hal_button_t button) {
    if (button != EOM_HAL_BUTTON_MID) return false;
    if (UI.current_input != NULL || UI.menu_history[UI.menu_history_depth] != NULL) return false;
    return UI.current_page == &PAGE_EDGING_STATS;
}

static int handle_toast_stop_button(eom_hal_button_t button, eom_hal_button_event_t event) {
    if (event != EOM_HAL_BUTTON_PRESS || !is_stop_button(button)) return 0;

    orgasm_control_set_output_mode(OC_MANUAL_CONTROL);
    orgasm_control_set_motor_speed(0x00);
    return 1;
}

static void handle_button(eom_hal_button_t button, eom_hal_button_event_t event) {
    ui_render_flag_t rf = PASS;
    ui_reset_idle_timer();
    u8g2_t* display = eom_hal_get_display_ptr();

    // All button input is suppressed while locked; only the BACK+OK
    // escape-hatch combo (polled continuously in control_lock_tick()) or a
    // power cycle can get out.
    if (control_lock_is_locked()) return;

    // Someone is at the device: any press but STOP ends a stop from a client, so plugins may take
    // the motor again (doc/WebSocket.md, "stop"). Every event of the press, before anything acts
    // on it.
    orgasm_control_user_input(is_stop_button(button) ? STOP_INPUT_STOP_BUTTON : STOP_INPUT_BUTTON, 0);

    // Handle Screenshots / Debug Control (Menu + Other)
    if (event == EOM_HAL_BUTTON_HOLD) {
        uint8_t down = eom_hal_get_button_state() & (~button);

        if (down) { // Multi-Button Combo
            if (button == EOM_HAL_BUTTON_MENU) {
                if (down == EOM_HAL_BUTTON_BACK) {
                    ui_screenshot_save(NULL);
                    ui_toast("%s", _("Screenshot saved."));
                }
            }

            return;
        }
    }

    // Handle Toast Clearing. Other buttons only dismiss the toast; forwarding them could
    // trigger menu items unexpectedly. The motor stops are the exception: they act first, and
    // the toast is then handled as for any other press (a click still dismisses a dismissable
    // toast; a blocking toast stays).
    if (ui_toast_is_active()) {
        if (handle_toast_stop_button(button, event)) UI.force_rerender = 1;

        // Calibrate's motor check: any button going down stops it, as on the page itself.
        if (event == EOM_HAL_BUTTON_DOWN && calibrate_page_stop_if_running(button)) {
            UI.force_rerender = 1;
        }

        if (ui_toast_is_dismissable() && event == EOM_HAL_BUTTON_PRESS) {
            ui_toast_dismiss();
            UI.force_rerender = 1;
        }

        return;
    }

    // Forward to active UI
    if (UI.current_input != NULL) {
        const ui_input_t* i = UI.current_input;
        void* arg = UI.current_input_arg;
        rf = ui_input_handle_button(i, button, event, arg);
    }

    else if (UI.menu_history[UI.menu_history_depth] != NULL) {
        const ui_menu_t* m = UI.menu_history[UI.menu_history_depth];
        void* arg = UI.menu_arg_history[UI.menu_history_depth];
        rf = ui_menu_handle_button(m, button, event, arg);
    }

    else if (UI.current_page != NULL) {
        const ui_page_t* p = UI.current_page;
        void* arg = UI.current_page_arg;
        rf = ui_page_handle_button(p, button, event, arg);
    }

    if (rf == RENDER) {
        UI.force_rerender = 1;
    }
}

static void handle_encoder(int delta) {
    ui_render_flag_t rf = PASS;
    ui_reset_idle_timer();

    if (control_lock_is_locked()) return;

    orgasm_control_user_input(STOP_INPUT_KNOB, delta);

    // Toasts always eat encoder...
    if (ui_toast_is_active()) {
        if (ui_toast_scroll(delta) == RENDER) {
            UI.force_rerender = 1;
        }

        return;
    }

    if (UI.current_input != NULL) {
        const ui_input_t* i = UI.current_input;
        void* arg = UI.current_input_arg;
        rf = ui_input_handle_encoder(i, delta, arg);
    }

    else if (UI.menu_history[UI.menu_history_depth] != NULL) {
        const ui_menu_t* m = UI.menu_history[UI.menu_history_depth];
        void* arg = UI.menu_arg_history[UI.menu_history_depth];
        rf = ui_menu_handle_encoder(m, delta, arg);
    }

    else if (UI.current_page != NULL) {
        const ui_page_t* p = UI.current_page;
        void* arg = UI.current_page_arg;
        rf = ui_page_handle_encoder(p, delta, arg);
    }

    if (rf == RENDER) UI.force_rerender = 1;
}

void ui_init(void) {
    if (_initialized) return;

    // We can't simply memset here since that's, apparently, not volatile safe.
    UI.current_page = NULL;
    UI.current_page_arg = NULL;
    UI.menu_history_depth = 0;
    UI.current_input = NULL;
    UI.force_rerender = 0;
    UI.last_input_ms = esp_timer_get_time() / 1000UL;
    UI.idle_state = UI_ACTIVE;

    for (int i = 0; i < UI_MENU_HISTORY_DEPTH; i++) {
        UI.menu_history[i] = NULL;
        UI.menu_arg_history[i] = NULL;
    }

    eom_hal_register_button_handler(handle_button);
    eom_hal_register_encoder_handler(handle_encoder);
    control_lock_init();
    _initialized = true;
}

void ui_open_page(const ui_page_t* p, void* arg) {
    ui_page_handle_close(UI.current_page, UI.current_page_arg);

    UI.current_page = p;
    UI.current_page_arg = arg;

    if (p != NULL) {
        ui_page_handle_open(p, arg);
        UI.force_rerender = RENDER;
    }
}

void ui_open_input(const ui_input_t* i, void* arg) {
    ui_input_handle_close(UI.current_input, UI.current_input_arg);

    UI.current_input = i;
    UI.current_input_arg = arg;

    if (i != NULL) {
        ui_input_handle_open(i, arg);
        UI.force_rerender = RENDER;
    }
}

void ui_close_input(void) {
    if (UI.current_input == NULL) return;

    ui_input_handle_close(UI.current_input, UI.current_input_arg);
    UI.current_input = NULL;
    UI.current_input_arg = NULL;
    UI.force_rerender = RENDER;
}

void ui_open_menu(const ui_menu_t* menu, void* arg) {
    size_t new_idx = (UI.menu_history_depth + 1) % UI_MENU_HISTORY_DEPTH;
    size_t next_idx = (UI.menu_history_depth + 2) % UI_MENU_HISTORY_DEPTH;

    // Prevent infinite menu loops
    // todo - this throws away the arg pointer, which may not be what we want here since that could
    // lead to leaks, check how this is implemented. We may not call close until we go back or
    // dispose a menu. The problem, however, is that at a certain point a lower menu MAY hold onto
    // something a higher menu wants in an arg, so if we dispose it here, it'll break higher menus.
    UI.menu_arg_history[next_idx] = NULL;
    UI.menu_history[next_idx] = NULL;

    const ui_menu_t* current = UI.menu_history[UI.menu_history_depth];

    if (current != NULL) {
        UI.menu_idx_history[UI.menu_history_depth] = ui_menu_get_idx();
        ui_menu_handle_close(current, UI.menu_arg_history[UI.menu_history_depth]);
    }

    UI.menu_history[new_idx] = menu;
    UI.menu_arg_history[new_idx] = arg;
    UI.menu_idx_history[new_idx] = 0;
    UI.menu_history_depth = new_idx;
    UI.force_rerender = RENDER;

    ui_menu_handle_open(menu, arg);
}

void ui_reenter_menu(void) {
    const ui_menu_t* current = UI.menu_history[UI.menu_history_depth];

    if (current != NULL) {
        UI.menu_idx_history[UI.menu_history_depth] = 0;
        ui_menu_handle_close(current, UI.menu_arg_history[UI.menu_history_depth]);
        ui_menu_handle_open(current, UI.menu_arg_history[UI.menu_history_depth]);
    }
}

// this will automatically go back, if it needs to.
void ui_close_menu(void) {
    size_t new_idx = (UI.menu_history_depth - 1) % UI_MENU_HISTORY_DEPTH;

    const ui_menu_t* current = UI.menu_history[UI.menu_history_depth];

    if (current != NULL) {
        ui_menu_handle_close(current, UI.menu_arg_history[UI.menu_history_depth]);
    }

    UI.menu_history[UI.menu_history_depth] = NULL;
    UI.menu_arg_history[UI.menu_history_depth] = NULL;
    UI.menu_idx_history[UI.menu_history_depth] = 0;
    UI.menu_history_depth = new_idx;
    UI.force_rerender = RENDER;

    const ui_menu_t* menu = UI.menu_history[UI.menu_history_depth];

    if (menu != NULL) {
        ui_menu_handle_open(menu, UI.menu_arg_history[UI.menu_history_depth]);
        ui_menu_set_idx(UI.menu_idx_history[UI.menu_history_depth]);
    }
}

void ui_close_all_menu(void) {
    while (UI.menu_history[UI.menu_history_depth] != NULL) {
        ui_close_menu();
    }
}

void ui_close_all(void) {
    ui_close_input();
    ui_close_all_menu();
}

/**
 * Mersenne prime hash calculation to quickly detect if the buffer ever changed.
 */
static size_t calculate_hash(const uint8_t* buf, size_t len) {
    size_t hash = 2166136261U;
    for (int i = 0; i < len; i++) {
        hash = (127 * hash) + buf[i];
    }
    return hash;
}

// Hash of the frame on the screen.
static size_t last_hash = 0;
// A finished frame is waiting in the buffer because the bus was busy (send_frame).
static bool send_pending = false;

static size_t frame_hash(u8g2_t* display) {
    size_t bufsz = 8 * u8g2_GetBufferTileHeight(display) * u8g2_GetBufferTileWidth(display);
    return calculate_hash(u8g2_GetBufferPtr(display), bufsz);
}

/**
 * Send the buffer to the screen if it differs from what is shown. While the recording's writer
 * uses the SD card, which shares the bus, the frame is not sent but kept: ui_tick sends it as soon
 * as the bus is free, so the main loop never waits for the card (system/sd_display_bus.h).
 */
static void send_frame(u8g2_t* display) {
    size_t hash = frame_hash(display);
    if (hash == last_hash) {
        send_pending = false;
        return;
    }
    if (!sd_display_bus_try_lock_for_display()) {
        send_pending = true;
        return;
    }
    u8g2_SendBuffer(display);
    sd_display_bus_unlock_display();
    last_hash = hash;
    send_pending = false;
}

void ui_send_buffer(void) {
    // Render Common First
    ui_toast_render();
    send_frame(eom_hal_get_display_ptr());
}

static void render_screensaver_frame() {
    static const int pos_x_max = EOM_DISPLAY_WIDTH - 24;
    static const int pos_y_max = EOM_DISPLAY_HEIGHT - 24;
    static int16_t pos_x = 0;
    static int16_t pos_y = 0;
    static uint8_t direction = 0b11;
    static long last_frame_ms = 0;
    long millis = esp_timer_get_time() / 1000;
    u8g2_t* display = eom_hal_get_display_ptr();

    if (millis - last_frame_ms > (1000 / 20)) {
        last_frame_ms = millis;
        u8g2_ClearBuffer(display);
        pos_x += (direction & 1) ? 1 : -1;
        pos_y += (direction & 2) ? 1 : -1;

        if (pos_x >= pos_x_max || pos_x <= 0) {
            direction ^= 0b01;
        }

        if (pos_y >= pos_y_max || pos_y <= 0) {
            direction ^= 0b10;
        }

        int pressure_icon = orgasm_control_get_average_pressure() / 4095;

        u8g2_SetDrawColor(display, 1);
        u8g2_DrawBitmap(display, pos_x, pos_y, 24 / 8, 24, PLUG_ICON[pressure_icon % 4]);
        if (ui_icon_is_set(UI_ICON_RECORD)) {
            ui_draw_record_tag(
                display, EOM_DISPLAY_WIDTH - UI_RECORD_TAG_WIDTH, 0, ui_record_blink_on()
            );
        }
        ui_send_buffer();
    }
}

/**
 * The screen has timed out with the screensaver off: it stays black, except for the "REC" tag in
 * the top right corner while a recording runs, so that a recording is never invisible. Sends a
 * frame only when the tag changes (2 per second while recording, one when it ends).
 */
static int8_t screen_off_shown; // 0 black (as the fade leaves it), 1 tag inverted, 2 tag plain

static void render_screen_off_frame(void) {
    u8g2_t* display = eom_hal_get_display_ptr();
    int8_t want = 0;

    if (ui_icon_is_set(UI_ICON_RECORD)) want = ui_record_blink_on() ? 1 : 2;
    if (want == screen_off_shown) return;

    screen_off_shown = want;
    u8g2_ClearBuffer(display);
    if (want != 0) {
        ui_draw_record_tag(display, EOM_DISPLAY_WIDTH - UI_RECORD_TAG_WIDTH, 0, want == 1);
    }
    // Not ui_send_buffer: no toast here, the screen stayed black before this tag existed.
    send_frame(display);
}

/**
 * The screen-timeout fade: four ever darker patterns over the last frame, 100 ms apart. ui_tick
 * steps it, so the main loop never waits for it; frames go through send_frame's hold-back like
 * any other. `step` counts down from FADE_STEPS: a pattern at each step above 1, the end at 1.
 * 0: no fade.
 */
enum { FADE_STEPS = 5, FADE_STEP_MS = 100 };
static struct {
    uint8_t step;
    uint32_t next_ms;
} fade;

static void fade_start(uint32_t millis) {
    fade.step = FADE_STEPS;
    fade.next_ms = millis;
}

static void fade_cancel(void) {
    fade.step = 0;
}

// One step of the fade when it is due. True while it runs: nothing else is drawn meanwhile.
static bool fade_tick(uint32_t millis) {
    if (fade.step == 0) return false;
    if ((int32_t)(millis - fade.next_ms) < 0) return true;
    if (fade.step > 1) {
        ui_draw_pattern_fill(
            eom_hal_get_display_ptr(), 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, 0, fade.step - 1
        );
        ui_send_buffer();
    }
    fade.step--;
    fade.next_ms = millis + FADE_STEP_MS;
    if (fade.step != 0) return true;
    screen_off_shown = 0;
    return false;
}

// Blocks for 400 ms: only for the end of the boot, before the control loop starts (main.c).
void ui_fade_to(uint8_t color) {
    u8g2_t* d = eom_hal_get_display_ptr();
    for (int i = 4; i > 0; i--) {
        ui_draw_pattern_fill(d, 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, 0, i);
        ui_send_buffer();
        vTaskDelay(100UL / portTICK_PERIOD_MS);
    }
}

void ui_tick(void) {
    int rendered = 0;
    u8g2_t* display = eom_hal_get_display_ptr();
    uint32_t millis = esp_timer_get_time() / 1000UL;

    // A frame held back while the SD card had the bus. The buffer still holds it: drawing only
    // happens below, and always ends with ui_send_buffer.
    if (send_pending) send_frame(display);
    send_contrast();

    // Runs unconditionally (locked or not) so the escape hatch can never
    // itself be locked out.
    control_lock_tick();

    // Check idle
    if (UI.idle_state == UI_ACTIVE && Config.screen_dim_seconds != 0 &&
        millis - UI.last_input_ms > ((uint32_t)Config.screen_dim_seconds * 1000UL)) {
        UI.idle_state = UI_IDLE;
        set_contrast(0);
    }

    if (UI.idle_state != UI_SCREENSAVER && Config.screen_timeout_seconds != 0 &&
        millis - UI.last_input_ms > ((uint32_t)Config.screen_timeout_seconds * 1000UL)) {
        UI.idle_state = UI_SCREENSAVER;
        set_contrast(0);
        fade_start(millis);
    }

    if (UI.idle_state == UI_SCREENSAVER) {
        if (fade_tick(millis)) return;
        if (Config.enable_screensaver == true) {
            render_screensaver_frame();
        } else {
            render_screen_off_frame();
        }
        return;
    }

    // Reset render conditions:
    u8g2_SetDrawColor(display, 1);
    u8g2_SetFont(display, UI_FONT_DEFAULT);

    if (UI.current_input != NULL) {
        const ui_input_t* i = UI.current_input;
        void* arg = UI.current_input_arg;

        ui_render_flag_t rf = ui_input_handle_loop(i, arg);
        if (UI.force_rerender == RENDER) rf = RENDER;

        if (!rendered) {
            if (rf == RENDER) {
                u8g2_ClearBuffer(display);

                if (UI.menu_history[UI.menu_history_depth] != NULL) {
                    ui_menu_handle_render(
                        UI.menu_history[UI.menu_history_depth],
                        display,
                        UI.menu_arg_history[UI.menu_history_depth]
                    );
                } else if (UI.current_page != NULL) {
                    ui_page_handle_render(UI.current_page, display, UI.current_page_arg);
                }

                ui_input_handle_render(i, display, arg);
                ui_send_buffer();
            }

            rendered = 1;
        }
    }

    if (UI.menu_history[UI.menu_history_depth] != NULL) {
        const ui_menu_t* m = UI.menu_history[UI.menu_history_depth];
        void* arg = UI.menu_arg_history[UI.menu_history_depth];

        ui_render_flag_t rf = ui_menu_handle_loop(m, arg);
        if (UI.force_rerender == RENDER) rf = RENDER;

        if (!rendered) {
            if (rf == RENDER) {
                u8g2_ClearBuffer(display);
                ui_menu_handle_render(m, display, arg);
                ui_send_buffer();
            }

            rendered = 1;
        }
    }

    if (UI.current_page != NULL) {
        const ui_page_t* p = UI.current_page;
        void* arg = UI.current_page_arg;

        // TODO: Swap pages to take an arg, not the current page.
        ui_render_flag_t rf = p->on_loop == NULL ? NORENDER : p->on_loop(arg);
        if (UI.force_rerender == RENDER) rf = RENDER;

        if (!rendered) {
            if (rf == RENDER && p->on_render != NULL) {
                u8g2_ClearBuffer(display);
                p->on_render(display, arg);
                ui_send_buffer();
            }

            rendered = 1;
        }
    }

    UI.force_rerender = NORENDER;
}

void ui_redraw_all(void) {
    UI.force_rerender = RENDER;
}