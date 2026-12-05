#include "api/index.h"
#include "eom-hal.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "orgasm_control.h"
#include "system/websocket_handler.h"

static const char* TAG = "api/edging";

static command_err_t
cmd_edging_set_mode(cJSON* command, cJSON* response, websocket_client_t* client) {
    if (!cJSON_IsString(command) || command->valuestring == NULL) return CMD_ARG_ERR;

    const char* mode_str = command->valuestring;
    orgasm_output_mode_t mode = orgasm_control_str_to_output_mode(mode_str);

    ESP_LOGI(TAG, "orgasm_control_str_to_output_mode(%s) = %d", mode_str, mode);

    // Legacy compatibility fallback:
    if (mode == _OC_MODE_ERROR) {
        if (!strcasecmp("automatic", mode_str)) {
            mode = OC_AUTOMAITC_CONTROL;
        } else if (!strcasecmp("manual", mode_str)) {
            mode = OC_MANUAL_CONTROL;
        }
    }

    if (mode != _OC_MODE_ERROR) {
        // Automatic or plugin control ends a stop (doc: "stop"); manual keeps it.
        orgasm_control_user_input(STOP_INPUT_SET_MODE, mode);
        orgasm_control_set_output_mode(mode);
        cJSON_AddStringToObject(response, "mode", orgasm_control_get_output_mode_str());
        return CMD_OK;
    } else {
        return CMD_ARG_ERR;
    }
}

static const websocket_command_t cmd_edging_set_mode_s = {
    .command = "setMode",
    .func = &cmd_edging_set_mode,
};

static command_err_t
cmd_edging_set_motor(cJSON* command, cJSON* response, websocket_client_t* client) {
    if (!cJSON_IsNumber(command)) return CMD_ARG_ERR;

    int speed = command->valueint;
    if (speed < 0) speed = 0;
    if (speed > 255) speed = 255;

    // A speed above 0 ends a stop (doc: "stop"); 0 keeps it.
    orgasm_control_user_input(STOP_INPUT_SET_MOTOR, speed);

    if (orgasm_control_get_output_mode() != OC_MANUAL_CONTROL) {
        orgasm_control_set_output_mode(OC_MANUAL_CONTROL);
        cJSON_AddStringToObject(response, "mode", orgasm_control_get_output_mode_str());
    }

    orgasm_control_set_motor_speed((uint8_t)speed);
    cJSON_AddNumberToObject(response, "speed", speed);
    return CMD_OK;
}

static const websocket_command_t cmd_edging_set_motor_s = {
    .command = "setMotor",
    .func = &cmd_edging_set_motor,
};

/**
 * {"stop": true} (any value; {"stop": {}} carries a nonce): stop everything, at once. Manual mode,
 * motor 0, the vibration mode stopped, and plugins kept from taking the motor until a user action
 * (orgasm_control_stop; doc/WebSocket.md, "stop"). The recording carries on.
 *
 * Never waits: no card, no recording writer, no settings save, no lock the control task or a
 * plugin holds, no plugin code. It also runs during a firmware update (.during_update), where it
 * changes nothing that is not already stopped. Replies with the state it left: mode, motor and
 * stopLatched, and millis (the device time, as in readings): a reading made later that has
 * stopLatched false shows the hold was ended after this stop (the web page's STOP uses it).
 */
static command_err_t cmd_edging_stop(cJSON* command, cJSON* response, websocket_client_t* client) {
    (void)command;
    (void)client;
    orgasm_control_stop();
    cJSON_AddStringToObject(response, "mode", orgasm_control_get_output_mode_str());
    cJSON_AddNumberToObject(response, "motor", eom_hal_get_motor_speed());
    cJSON_AddBoolToObject(response, "stopLatched", orgasm_control_stop_latched());
    // After the latch: a reading whose millis is later than this was made after the stop.
    cJSON_AddNumberToObject(response, "millis", esp_timer_get_time() / 1000);
    return CMD_OK;
}

static const websocket_command_t cmd_edging_stop_s = {
    .command = "stop",
    .func = &cmd_edging_stop,
    .during_update = true,
};

void api_register_edging(void) {
    websocket_register_command(&cmd_edging_set_mode_s);
    websocket_register_command(&cmd_edging_set_motor_s);
    websocket_register_command(&cmd_edging_stop_s);
}