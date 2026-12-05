#include "eom_tscode_handler.h"
#include "eom-hal.h"
#include "orgasm_control.h"
#include "tscode_capabilities.h"
#include "ui/toast.h"
#include "version.h"

void eom_tscode_install(void) {
    tscode_device_vendor_details_t dev_info = {
        .vendor = "Maus-Tec Electronics",
        .device = "Edge-o-Matic 3000",
        .version = EOM_VERSION,
    };

    tscode_register_vendor_details(&dev_info);
}

tscode_command_response_t
eom_tscode_handler(tscode_command_t* cmd, char* response, size_t resp_len) {
    switch (cmd->type) {
    case TSCODE_VIBRATE_ON: {
        tscode_unit_t* speed = cmd->speed;

        if (speed != NULL) {
            uint8_t value = speed->value;

            if (speed->unit == TSCODE_UNIT_PERCENTAGE) {
                value = speed->value * 255;
            }

            // As setMotor: a speed above 0 ends a stop from a client.
            orgasm_control_user_input(STOP_INPUT_SET_MOTOR, value);
            orgasm_control_set_output_mode(OC_MANUAL_CONTROL);
            orgasm_control_set_motor_speed(value);
        }
        break;
    }

    case TSCODE_CONDITIONAL_STOP:
    case TSCODE_HALT_IMMEDIATE:
    case TSCODE_VIBRATE_OFF: {
        orgasm_control_set_output_mode(OC_MANUAL_CONTROL);
        orgasm_control_set_motor_speed(0);
        break;
    }

    case TSCODE_DISPLAY_MESSAGE: {
        if (cmd->str != NULL) {
            ui_toast("%s", cmd->str); // the text is data, not a format
        }
        break;
    }

    default:
        return TSCODE_RESPONSE_FAULT;
    }

    return TSCODE_RESPONSE_OK;
}