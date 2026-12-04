#include "calibration.h"
#include "config.h"
#include "orgasm_control.h"
#include "ui/input.h"
#include "ui/menu.h"
#include "ui/page.h"
#include "ui/toast.h"
#include "ui/ui.h"
#include "util/i18n.h"

#include "assets/config_help.h"

extern void edging_stats_page_reset_denial_count(void);
void on_config_save(int value, int final, UI_INPUT_ARG_TYPE arg);

static const ui_input_toggle_t RECORD_AUTO_SESSIONS_INPUT = {
    ToggleInputValues("Auto-Record Sessions", &Config.record_auto_sessions, on_config_save),
    .input.help = RECORD_AUTO_SESSIONS_HELP,
};

static const ui_input_toggle_t RECORD_KNOB_MARKS_INPUT = {
    ToggleInputValues("Knob Click Marks", &Config.record_knob_marks, on_config_save),
    .input.help = RECORD_KNOB_MARKS_HELP,
};

static void on_denial_mode_save(const ui_input_select_option_t* option, int final, UI_INPUT_ARG_TYPE arg) {
    if (final) {
        Config.denial_count_mode = option->ival;
        config_enqueue_save(0);
    }
}

static const ui_input_select_option_t denial_count_modes[] = {
    { .label = "Decimal",  .ival = DENIAL_COUNT_DECIMAL },
    { .label = "8-Bit",    .ival = DENIAL_COUNT_8BIT },
    { .label = "Hex",      .ival = DENIAL_COUNT_HEX },
};

static const ui_input_select_t DENIAL_COUNT_MODE_INPUT = {
    SelectInputValues(
        "Denial Display",
        &Config.denial_count_mode,
        &denial_count_modes,
        sizeof(denial_count_modes) / sizeof(denial_count_modes[0]),
        on_denial_mode_save
    ),
};

static void
on_start_recording(const ui_menu_t* m, const ui_menu_item_t* item, UI_MENU_ARG_TYPE arg) {
    orgasm_control_start_recording();
    ui_reenter_menu();
}

static void
on_stop_recording(const ui_menu_t* m, const ui_menu_item_t* item, UI_MENU_ARG_TYPE arg) {
    orgasm_control_stop_recording();
    ui_reenter_menu();
}

static void
on_reset_denial_count(const ui_menu_t* m, const ui_menu_item_t* item, UI_MENU_ARG_TYPE arg) {
    edging_stats_page_reset_denial_count();
    ui_toast("%s", _("Denial count reset."));
}

// Calibration measures the resting pressure, so it needs manual mode and the motor off. Say why
// if it cannot start, instead of opening a page that stops at once.
static void on_calibrate(const ui_menu_t* m, const ui_menu_item_t* item, UI_MENU_ARG_TYPE arg) {
    switch (calibration_blocked()) {
    case CALIBRATE_FAIL_NONE:
        ui_open_page(&PAGE_CALIBRATE, NULL);
        ui_close_all_menu();
        break;
    case CALIBRATE_FAIL_NOT_MANUAL:
        ui_toast("%s", _("Calibrate needs manual mode. Press STOP on the main screen first."));
        break;
    case CALIBRATE_FAIL_MOTOR_ON:
        ui_toast("%s", _("Calibrate needs the motor off. Press STOP on the main screen first."));
        break;
    default: ui_toast("%s", _("Calibrate cannot run now.")); break;
    }
}

static void on_open(const ui_menu_t* m, UI_MENU_ARG_TYPE arg) {
    ui_menu_add_page(m, &EDGING_CHART_PAGE);

    if (orgasm_control_is_recording()) {
        ui_menu_add_item(m, _("Stop Recording"), on_stop_recording, NULL);
    } else {
        ui_menu_add_item(m, _("Start Recording"), on_start_recording, NULL);
    }
    ui_menu_add_input(m, (ui_input_t*)&RECORD_AUTO_SESSIONS_INPUT);
    ui_menu_add_input(m, (ui_input_t*)&RECORD_KNOB_MARKS_INPUT);

    ui_menu_add_item(m, _("Calibrate"), on_calibrate, NULL);
    ui_menu_add_item(m, _("Reset Denial Count"), on_reset_denial_count, NULL);
    ui_menu_add_input(m, (ui_input_t*)&DENIAL_COUNT_MODE_INPUT);

#ifdef EOM_BETA
    ui_menu_add_item(m, _("Set Time Limit"), NULL, NULL);
    ui_menu_add_item(m, _("Set Edge Goal"), NULL, NULL);
#endif
}

DYNAMIC_MENU(EDGING_MODE_MENU, "Edging Menu", on_open);