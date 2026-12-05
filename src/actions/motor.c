#include "actions/motor.h"
#include "esp_log.h"
#include "orgasm_control.h"

#define PERM_MOTOR_READ "motor:read"
#define PERM_MOTOR_WRITE "motor:write"

static const char* TAG = "actions:motor";

static const char* _mode_str(orgasm_output_mode_t mode) {
    switch (mode) {
    case OC_MANUAL_CONTROL: return "manual";
    case OC_AUTOMAITC_CONTROL: return "automatic";
    case OC_PLUGIN_CONTROL: return "plugin";
    default: return "unknown";
    }
}

/**
 * Read the current commanded motor speed.
 *
 * @plugin get_motor_speed
 * @module motor
 * @returns int Current motor speed (0-255)
 */
static int
host_get_motor_speed(mta_plugin_t* plugin, mta_scope_t* scope, mta_arg_t* args, uint8_t arg_count) {
    (void)args;
    if (arg_count != 0) {
        return mta_raise(
            plugin,
            MTA_RT_ERR_ARG_COUNT_MISMATCH,
            "get_motor_speed: expected no args, got %d",
            arg_count
        );
    }

    ESP_LOGD(TAG, "Getting current commanded motor speed");

    return mta_return_int(plugin, scope, (int32_t)orgasm_control_get_motor_speed());
}

/**
 * Read the current output mode.
 *
 * @plugin get_output_mode
 * @module motor
 * @returns string "manual", "automatic", or "plugin"
 */
static int
host_get_output_mode(mta_plugin_t* plugin, mta_scope_t* scope, mta_arg_t* args, uint8_t arg_count) {
    (void)args;
    if (arg_count != 0) {
        return mta_raise(
            plugin,
            MTA_RT_ERR_ARG_COUNT_MISMATCH,
            "get_output_mode: expected no args, got %d",
            arg_count
        );
    }

    ESP_LOGD(TAG, "Getting current output mode");

    return mta_return_string(plugin, scope, _mode_str(orgasm_control_get_output_mode()));
}

/**
 * Claim exclusive plugin control of the motor. While held, the firmware's
 * built-in auto-edging state machine stands down and set_motor_speed()
 * becomes effective. Does nothing while a user stop holds (WebSocket "stop", until the user
 * sets a mode or speed or uses the device's buttons or knob): get_output_mode() still says
 * "manual".
 *
 * @plugin request_motor_control
 * @module motor
 * @returns void
 */
static int host_request_motor_control(
    mta_plugin_t* plugin, mta_scope_t* scope, mta_arg_t* args, uint8_t arg_count
) {
    (void)args;
    if (arg_count != 0) {
        return mta_raise(
            plugin,
            MTA_RT_ERR_ARG_COUNT_MISMATCH,
            "request_motor_control: expected no args, got %d",
            arg_count
        );
    }

    ESP_LOGD(TAG, "Requesting exclusive plugin control of the motor");

    // Refused quietly while the user stop holds: no error, so that a plugin that asks on every
    // tick puts no message on the screen. The first refusal is logged.
    (void)orgasm_control_request_plugin_control();
    return mta_return_void(plugin, scope);
}

/**
 * Release plugin motor control, returning the device to manual mode.
 *
 * @plugin release_motor_control
 * @module motor
 * @returns void
 */
static int host_release_motor_control(
    mta_plugin_t* plugin, mta_scope_t* scope, mta_arg_t* args, uint8_t arg_count
) {
    (void)args;
    if (arg_count != 0) {
        return mta_raise(
            plugin,
            MTA_RT_ERR_ARG_COUNT_MISMATCH,
            "release_motor_control: expected no args, got %d",
            arg_count
        );
    }

    ESP_LOGD(TAG, "Releasing plugin control of the motor");

    orgasm_control_release_plugin_control();
    return mta_return_void(plugin, scope);
}

/**
 * Switch the device to automatic edging, for example to start another round after a plugin
 * held motor control. Releases plugin control and restarts the selected vibration mode from
 * its start speed. Refused while a firmware update is in progress, and while a user stop holds
 * (WebSocket "stop", until the user sets a mode or speed or uses the device's buttons or knob).
 *
 * @plugin start_automatic_control
 * @module motor
 * @returns int 1 if the device is now in automatic mode, 0 if refused
 */
static int host_start_automatic_control(
    mta_plugin_t* plugin, mta_scope_t* scope, mta_arg_t* args, uint8_t arg_count
) {
    (void)args;
    if (arg_count != 0) {
        return mta_raise(
            plugin,
            MTA_RT_ERR_ARG_COUNT_MISMATCH,
            "start_automatic_control: expected no args, got %d",
            arg_count
        );
    }

    ESP_LOGD(TAG, "Starting automatic control");

    return mta_return_int(plugin, scope, orgasm_control_start_automatic_control() ? 1 : 0);
}

/**
 * Directly set the motor speed. Only takes effect while this plugin holds
 * motor control via request_motor_control(). Does nothing, with no error, while a user stop
 * holds (WebSocket "stop").
 *
 * @plugin set_motor_speed
 * @module motor
 * @arg speed:int Motor speed, clamped to 0-255
 * @returns void
 */
static int
host_set_motor_speed(mta_plugin_t* plugin, mta_scope_t* scope, mta_arg_t* args, uint8_t arg_count) {
    static const mta_arg_spec_t specs[] = {
        { "speed", MTA_KIND_INT },
    };

    mta_argv_t v[1];
    int ret = mta_read_args(plugin, scope, args, arg_count, specs, 1, v, "set_motor_speed");
    if (ret != 0) return ret;

    // A user stop took control away: refused quietly (logged once) rather than raised, since a
    // raise puts a message on the screen on every call, and a message eats the button presses
    // that would end the stop.
    if (!orgasm_control_plugin_allowed("set_motor_speed")) return mta_return_void(plugin, scope);

    if (!orgasm_control_is_plugin_control()) {
        return mta_raise(
            plugin,
            MTA_RT_ERR_HOST_DISPATCH_FAILED,
            "set_motor_speed: plugin does not hold motor control (call request_motor_control first)"
        );
    }

    ESP_LOGD(TAG, "Setting motor speed to: %d", v[0].val.i);

    int speed = v[0].val.i;
    if (speed < 0) speed = 0;
    if (speed > 255) speed = 255;

    (void)orgasm_control_set_motor_speed_direct((uint8_t)speed);
    return mta_return_void(plugin, scope);
}

void action_motor_init(void) {
    mta_register_system_function("get_motor_speed", host_get_motor_speed, PERM_MOTOR_READ);
    mta_register_system_function("get_output_mode", host_get_output_mode, PERM_MOTOR_READ);
    mta_register_system_function(
        "request_motor_control", host_request_motor_control, PERM_MOTOR_WRITE
    );
    mta_register_system_function(
        "release_motor_control", host_release_motor_control, PERM_MOTOR_WRITE
    );
    mta_register_system_function("set_motor_speed", host_set_motor_speed, PERM_MOTOR_WRITE);
    mta_register_system_function(
        "start_automatic_control", host_start_automatic_control, PERM_MOTOR_WRITE
    );
}
