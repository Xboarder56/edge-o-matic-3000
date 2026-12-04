#include "ui/graphics.h"
#include "eom-hal.h"

#include "assets/icons.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "ui/ui.h"
#include <math.h>

static const char* TAG = "ui:graphcis";

// todo: perhaps this may get moved to its own file, ui/icons.h
static struct status_icon {
    int8_t index;
    const ui_icon_def_t* icon;
} icon_states[] = { {
                        .icon = &SD_ICON,
                        .index = -1,
                    },
                    {
                        .icon = &WIFI_ICON,
                        .index = -1,
                    },
                    {
                        .icon = &BT_ICON,
                        .index = -1,
                    },
                    {
                        .icon = &UPDATE_ICON,
                        .index = -1,
                    },
                    {
                        .icon = &RECORD_ICON,
                        .index = -1,
                    },
                    {
                        .icon = &PLUGIN_ICON,
                        .index = -1,
                    } };

uint8_t ui_draw_str_center(u8g2_t* d, uint8_t cx, uint8_t y, const char* str) {
    u8g2_uint_t width = u8g2_GetUTF8Width(d, str);
    u8g2_DrawUTF8(d, cx - (width / 2), y, str);
    return width;
}

uint8_t ui_draw_str_right(u8g2_t* d, uint8_t rx, uint8_t y, const char* str) {
    u8g2_uint_t width = u8g2_GetUTF8Width(d, str);
    u8g2_DrawUTF8(d, rx - (width), y, str);
    return width;
}

void ui_draw_shaded_rect(u8g2_t* d, uint8_t x, uint8_t y, uint8_t w, uint8_t h, uint8_t color) {
    u8g2_SetDrawColor(d, color);

    for (int i = 0; i < w; i++) {
        for (int j = 0; j < h; j++) {
            if ((i + j) % 2 == 0) u8g2_DrawPixel(d, x + i, y + j);
        }
    }
}

void ui_draw_pattern_fill(
    u8g2_t* d, uint8_t x, uint8_t y, uint8_t w, uint8_t h, uint8_t color, uint8_t pattern_mod
) {
    u8g2_SetDrawColor(d, color);

    for (int i = 0; i < w; i++) {
        for (int j = 0; j < h; j++) {
            if ((i + j) % pattern_mod == 0) u8g2_DrawPixel(d, x + i, y + j);
        }
    }
}

void ui_draw_scrollbar(u8g2_t* d, size_t index, size_t count, size_t window_size) {
    const int title_bar_height = 10;
    const int button_height = 9;
    const int track_height = EOM_DISPLAY_HEIGHT - title_bar_height - button_height - 1;

    int bar_height = track_height / window_size;
    int offset_top = count > 1 ? (track_height - bar_height) * index / (count - 1) : 0;

    u8g2_SetDrawColor(d, 0);
    u8g2_DrawBox(d, EOM_DISPLAY_WIDTH - 3, title_bar_height, 3, track_height + 1);
    u8g2_SetDrawColor(d, 1);
    u8g2_DrawBox(d, EOM_DISPLAY_WIDTH - 2, title_bar_height + 1 + offset_top, 2, bar_height);
}

void ui_draw_button_labels(
    u8g2_t* d, const char* left_str, const char* mid_str, const char* right_str
) {
    u8g2_SetDrawColor(d, 0);
    u8g2_DrawBox(
        d,
        (EOM_DISPLAY_WIDTH / 3) * 0,
        EOM_DISPLAY_HEIGHT - UI_BUTTON_HEIGHT - 1,
        (EOM_DISPLAY_WIDTH),
        UI_BUTTON_HEIGHT + 1
    );
    u8g2_SetDrawColor(d, 1);
    u8g2_DrawBox(
        d,
        (EOM_DISPLAY_WIDTH / 3) * 0,
        EOM_DISPLAY_HEIGHT - UI_BUTTON_HEIGHT,
        (EOM_DISPLAY_WIDTH / 3),
        UI_BUTTON_HEIGHT
    );
    u8g2_DrawBox(
        d,
        ((EOM_DISPLAY_WIDTH / 3) * 1) + 1,
        EOM_DISPLAY_HEIGHT - UI_BUTTON_HEIGHT,
        (EOM_DISPLAY_WIDTH / 3),
        UI_BUTTON_HEIGHT
    );
    u8g2_DrawBox(
        d,
        ((EOM_DISPLAY_WIDTH / 3) * 2) + 2,
        EOM_DISPLAY_HEIGHT - UI_BUTTON_HEIGHT,
        (EOM_DISPLAY_WIDTH / 3),
        UI_BUTTON_HEIGHT
    );

    u8g2_SetDrawColor(d, 0);
    u8g2_SetFontPosBaseline(d);
    u8g2_SetFont(d, UI_FONT_SMALL);

    if (left_str != NULL)
        ui_draw_str_center(d, ((EOM_DISPLAY_WIDTH / 6) * 1) + 0, EOM_DISPLAY_HEIGHT - 1, left_str);
    if (mid_str != NULL)
        ui_draw_str_center(d, ((EOM_DISPLAY_WIDTH / 6) * 3) + 1, EOM_DISPLAY_HEIGHT - 1, mid_str);
    if (right_str != NULL)
        ui_draw_str_center(d, ((EOM_DISPLAY_WIDTH / 6) * 5) + 2, EOM_DISPLAY_HEIGHT - 1, right_str);
}

/**
 * @brief I'm not 100% sure this is how I want to handle this, but here we are.
 *
 * @param d
 * @param btnmsk
 */
void ui_draw_button_disable(u8g2_t* d, uint8_t btnmsk) {
    uint8_t i = 0;
    for (uint8_t i = 0; i < 3; i++) {
        if (!(btnmsk & (4 >> i))) continue;

        ui_draw_shaded_rect(
            d,
            ((EOM_DISPLAY_WIDTH / 3) * i) + i,
            EOM_DISPLAY_HEIGHT - UI_BUTTON_HEIGHT,
            (EOM_DISPLAY_WIDTH / 3),
            UI_BUTTON_HEIGHT,
            0
        );
    }
}

void ui_draw_icon(u8g2_t* d, uint8_t idx, const unsigned char* bmp) {
    u8g2_SetDrawColor(d, 1);
    u8g2_DrawBitmap(d, EOM_DISPLAY_WIDTH - (10 * idx) - 8, 0, 1, 8, bmp);
}

bool ui_record_blink_on(void) {
    return (esp_timer_get_time() / 1000 / UI_RECORD_BLINK_MS) % 2 == 0;
}

uint8_t ui_draw_record_tag(u8g2_t* d, uint8_t x, uint8_t y, bool filled) {
    // Clear a margin first, so that a long title next to it cannot run into the letters.
    u8g2_SetDrawColor(d, 0);
    u8g2_DrawBox(d, x > 0 ? x - 1 : 0, y, UI_RECORD_TAG_WIDTH + 1, 8);
    u8g2_SetDrawColor(d, 1);
    if (filled) u8g2_DrawBox(d, x, y, UI_RECORD_TAG_WIDTH, 8);
    u8g2_SetFont(d, UI_FONT_SMALL);
    u8g2_SetFontPosBaseline(d);
    u8g2_SetDrawColor(d, filled ? 0 : 1);
    u8g2_SetFontMode(d, 1);
    u8g2_DrawStr(d, x + 2, y + 7, "REC");
    u8g2_SetFontMode(d, 0);
    u8g2_SetDrawColor(d, 1);
    u8g2_SetFontPosTop(d);
    return UI_RECORD_TAG_WIDTH;
}

/**
 * The status icons, from the right edge. A running recording is not one of the 8-pixel icons but
 * a "REC" tag that alternates between inverted and plain text (UI_RECORD_BLINK_MS): the small camera
 * icon looked like its neighbours and was missed (2026-12-04). Screens that redraw only on input
 * (menus) show it in whichever form it had when drawn.
 */
void ui_draw_icons(u8g2_t* d) {
    int right = EOM_DISPLAY_WIDTH; // right edge of the next icon

    for (size_t i = 0; i < _UI_ICON_MAX; i++) {
        struct status_icon* icon = &icon_states[i];
        if (icon->index <= -1 || icon->index >= icon->icon->icon_state_cnt) continue;
        if (i == UI_ICON_RECORD) {
            right -= UI_RECORD_TAG_WIDTH;
            if (right < 0) break;
            ui_draw_record_tag(d, (uint8_t)right, 0, ui_record_blink_on());
            right -= 2;
        } else {
            right -= 8;
            if (right < 0) break;
            u8g2_SetDrawColor(d, 1);
            u8g2_DrawBitmap(d, right, 0, 1, 8, icon->icon->icon_data[icon->index]);
            right -= 2;
        }
    }
}

bool ui_icon_is_set(ui_icon_t icon) {
    return icon < _UI_ICON_MAX && icon_states[icon].index > -1;
}

void ui_set_icon(ui_icon_t icon, int8_t state) {
    if (icon >= _UI_ICON_MAX) return;
    if (icon_states[icon].index != state) {
        icon_states[icon].index = state;
        ui_redraw_all();
    }
}

void ui_draw_status(u8g2_t* d, const char* status) {
    u8g2_SetDrawColor(d, 1);
    u8g2_SetFontPosTop(d);
    u8g2_SetFont(d, UI_FONT_SMALL);
    u8g2_DrawUTF8(d, 0, 0, status);
    ui_draw_icons(d);
}

void ui_draw_bar_graph(u8g2_t* d, uint8_t y, const char label, float value, float max) {
    uint8_t x = 0;
    uint8_t width = EOM_DISPLAY_WIDTH;
    uint8_t fill_width = max > 0 ? floor((value / max) * (width - 9)) : width - 9;

    u8g2_SetDrawColor(d, 1);

    // Draw label
    u8g2_SetFontPosTop(d);
    u8g2_SetFont(d, UI_FONT_DEFAULT);
    u8g2_DrawGlyph(d, x, y, label);

    // Draw Rect
    u8g2_DrawFrame(d, x + 7, y, width - 7, 9);

    if (value > 0) {
        u8g2_DrawBox(d, x + 8, y + 1, fill_width, 7);
    }
}

void ui_draw_shaded_bar_graph(
    u8g2_t* d, uint8_t y, const char label, float value, float max, float shade_max
) {
    uint8_t x = 0;
    uint8_t width = EOM_DISPLAY_WIDTH;
    uint8_t fill_width = width - 9;
    uint8_t shade_width = max > 0 ? floor((shade_max / max) * fill_width) : fill_width;

    ui_draw_bar_graph(d, y, label, value, max);

    if (shade_max > 0) {
        ui_draw_shaded_rect(d, x + shade_width + 8, y + 2, fill_width - shade_width - 1, 5, 1);
    }
}

void ui_draw_shaded_bar_graph_with_peak(
    u8g2_t* d, uint8_t y, const char label, float value, float max, float shade_max, float peak_val
) {
    uint8_t x = 0;
    uint8_t width = EOM_DISPLAY_WIDTH;
    uint8_t fill_width = width - 9;
    uint8_t peak_width = max > 0 ? floor((peak_val / max) * fill_width) : fill_width;

    ui_draw_shaded_bar_graph(d, y, label, value, max, shade_max);

    if (peak_val > 0) {
        u8g2_DrawVLine(d, x + peak_width + 8, y + 1, 7);
    }
}