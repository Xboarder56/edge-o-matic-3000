#include "assets/config_help.h"
#include "calibration.h"
#include "config.h"
#include "esp_log.h"
#include "menus/index.h"
#include "orgasm_control.h"
#include "ui/menu.h"
#include "ui/page.h"
#include "ui/toast.h"
#include "ui/ui.h"
#include "util/arousal_limit.h"
#include "util/i18n.h"
#include "util/unit_str.h"
#include <math.h>

static const char* TAG = "eding_settings_menu";

void on_config_save(int value, int final, UI_INPUT_ARG_TYPE arg);

void on_vibrate_select(const ui_input_select_option_t* option, int final, UI_INPUT_ARG_TYPE arg) {
    vibration_mode_t mode = (vibration_mode_t)option->ival;
    if (final) Config.vibration_mode = mode;
    on_config_save(mode, final, arg);
}

static const ui_input_select_option_t vibration_modes[] = {
    {
        .label = "Depletion",
        .ival = Depletion,
        .value = NULL,
    },
    {
        .label = "Enhancement",
        .ival = Enhancement,
        .value = NULL,
    },
    {
        .label = "Ramp / Stop",
        .ival = RampStop,
        .value = NULL,
    },
};

static const ui_input_select_t VIBRATION_MODE_INPUT = {
    SelectInputValues(
        "Vibration Mode",
        &Config.vibration_mode,
        &vibration_modes,
        sizeof(vibration_modes) / sizeof(vibration_modes[0]),
        on_vibrate_select
    ),
    .input.help = VIBRATION_MODE_HELP,
};

static const ui_input_byte_t MOTOR_MAX_SPEED_INPUT = {
    ByteInputValues("Motor Max Speed", &Config.motor_max_speed, UNIT_PERCENT, on_config_save),
    .input.help = MOTOR_MAX_SPEED_HELP
};

static const ui_input_numeric_t MOTOR_RAMP_TIME_INPUT = {
    UnsignedInputValues("Motor Ramp Time", &Config.motor_ramp_time_s, UNIT_SECONDS, on_config_save),
    .max = 255,
    .step = 5,
    .input.help = MOTOR_RAMP_TIME_S_HELP
};

static const ui_input_byte_t MOTOR_MIN_SPEED_INPUT = {
    ByteInputValues("Motor Min Speed", &Config.motor_min_speed, UNIT_PERCENT, on_config_save),
    .input.help = MOTOR_MIN_SPEED_HELP
};

static const ui_input_numeric_t COOLDOWN_DELAY_INPUT = {
    UnsignedInputValues(
        "Cooldown Delay", &Config.cooldown_delay_ms, UNIT_MILLISECONDS, on_config_save
    ),
    .max = 60000,
    .step = 100,
    .input.help = COOLDOWN_DELAY_MS_HELP
};

static const ui_input_numeric_t COOLDOWN_RANDOM_INPUT = {
    UnsignedInputValues(
        "Cooldown Jitter", &Config.cooldown_random_ms, UNIT_MILLISECONDS, on_config_save
    ),
    .max = 60000,
    .step = 100,
    .input.help = COOLDOWN_RANDOM_MS_HELP
};

static const ui_input_numeric_t AROUSAL_HOLDOFF_INPUT = {
    UnsignedInputValues(
        "Arousal Hold-Off", &Config.arousal_holdoff_ms, UNIT_MILLISECONDS, on_config_save
    ),
    .max = 30000,
    .step = 100,
    .input.help = AROUSAL_HOLDOFF_MS_HELP
};

static const ui_input_numeric_t AROUSAL_LIMIT_INPUT = {
    UnsignedInputValues("Arousal Limit", &Config.sensitivity_threshold, "", on_config_save),
    .max = OC_AROUSAL_LIMIT_MENU_MAX,
    .input.help = SENSITIVITY_THRESHOLD_HELP
};

static const ui_input_toggle_t AROUSAL_EARLY_STOP_INPUT = {
    ToggleInputValues("Early Stop", &Config.arousal_early_stop, on_config_save),
    .input.help = AROUSAL_EARLY_STOP_HELP,
};

// How far a plugin's session offset may lower the limit (util/arousal_limit.h). 0 is off.
static const ui_input_numeric_t AROUSAL_LIMIT_FLOOR_INPUT = {
    UnsignedInputValues(
        "Limit Floor", &Config.arousal_limit_floor_percent, UNIT_PERCENT, on_config_save
    ),
    .max = AROUSAL_LIMIT_FLOOR_PERCENT_MAX,
    .step = 5,
    .input.help = AROUSAL_LIMIT_FLOOR_PERCENT_HELP
};

// "Calibrate Limit" measures the resting pressure and the size of a squeeze and suggests an
// Arousal Limit (pages/calibrate.c). It needs manual mode and the motor off. The item is always
// listed, and says what is missing when it cannot start: the mode can change while this menu is
// open, and in manual mode the motor may be running, so the check has to be made here anyway.
static void on_calibrate(const ui_menu_t* m, const ui_menu_item_t* item, UI_MENU_ARG_TYPE arg) {
    switch (calibration_blocked()) {
    case CALIBRATE_FAIL_NONE:
        ui_open_page(&PAGE_CALIBRATE, NULL);
        ui_close_all_menu();
        break;
    case CALIBRATE_FAIL_NOT_MANUAL: ui_toast("%s", _("Switch to manual first.")); break;
    case CALIBRATE_FAIL_MOTOR_ON: ui_toast("%s", _("Turn the motor off first.")); break;
    default: ui_toast("%s", _("Cannot calibrate now.")); break;
    }
}

static size_t row_of(const ui_menu_t* m, const void* item_arg) {
    const ui_menu_item_t* item;
    for (size_t row = 0; (item = ui_menu_get_nth_item(m, row)) != NULL; row++) {
        if (item->arg == item_arg) return row;
    }
    return 0;
}

// The calibration page closed every menu when it opened. Put Main Menu > Edging Settings back,
// with the cursor on "Arousal Limit" (after APPLY, to look at the new value) or on "Calibrate
// Limit", so that BACK leads where it would have led.
void edging_settings_menu_return(bool on_arousal_limit) {
    ui_open_menu(&MAIN_MENU, NULL);
    ui_menu_set_idx(row_of(&MAIN_MENU, &EDGING_SETTINGS_MENU));
    ui_open_menu(&EDGING_SETTINGS_MENU, NULL);
    ui_menu_set_idx(row_of(
        &EDGING_SETTINGS_MENU,
        on_arousal_limit ? (const void*)&AROUSAL_LIMIT_INPUT : (const void*)&PAGE_CALIBRATE
    ));
}

static int get_sensor_reading(int sens, int final, UI_INPUT_ARG_TYPE arg) {
    static int last_setting = 0;

    if (sens != last_setting) {
        eom_hal_set_sensor_sensitivity((uint8_t)sens);
        last_setting = sens;
    }

    uint16_t reading = eom_hal_get_pressure_reading();
    return floor(255.0f * ((float)reading / EOM_HAL_PRESSURE_MAX));
}

// TODO: This no longer shows a secondary chart, but it could.
static const ui_input_byte_t SENSOR_SENSITIVITY_INPUT = {
    ByteInputValues("Sensor Sensitivity", &Config.sensor_sensitivity, "%", on_config_save),
    .input.help = SENSOR_SENSITIVITY_HELP,
    .chart_getter = get_sensor_reading
};

static void on_open(const ui_menu_t* m, UI_MENU_ARG_TYPE arg) {
    ui_menu_add_input(m, (ui_input_t*)&VIBRATION_MODE_INPUT);
    ui_menu_add_input(m, (ui_input_t*)&MOTOR_MAX_SPEED_INPUT);
    ui_menu_add_input(m, (ui_input_t*)&MOTOR_RAMP_TIME_INPUT);
    ui_menu_add_input(m, (ui_input_t*)&MOTOR_MIN_SPEED_INPUT);
    ui_menu_add_input(m, (ui_input_t*)&COOLDOWN_DELAY_INPUT);
    ui_menu_add_input(m, (ui_input_t*)&COOLDOWN_RANDOM_INPUT);
    ui_menu_add_input(m, (ui_input_t*)&AROUSAL_HOLDOFF_INPUT);
    ui_menu_add_input(m, (ui_input_t*)&AROUSAL_LIMIT_INPUT);
    // The page pointer only marks the row for edging_settings_menu_return().
    ui_menu_add_item(m, _("Calibrate Limit"), on_calibrate, (void*)&PAGE_CALIBRATE);
    ui_menu_add_input(m, (ui_input_t*)&AROUSAL_EARLY_STOP_INPUT);
    ui_menu_add_input(m, (ui_input_t*)&AROUSAL_LIMIT_FLOOR_INPUT);
    ui_menu_add_input(m, (ui_input_t*)&SENSOR_SENSITIVITY_INPUT);
}

DYNAMIC_MENU(EDGING_SETTINGS_MENU, "Edging Settings", on_open);
