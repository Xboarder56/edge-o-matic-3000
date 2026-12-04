#include "assets/config_help.h"
#include "bluetooth_manager.h"
#include "config.h"
#include "menus/common.h"
#include "menus/index.h"
#include "orgasm_control.h"
#include "ui/input.h"
#include "ui/menu.h"
#include "ui/toast.h"
#include "ui/ui.h"
#include "util/i18n.h"
#include "wifi_manager.h"
#include <stdio.h>

#define WIFI_TIMEOUT_TICKS 1000

static void on_wifi_state_save(int value, int final, UI_INPUT_ARG_TYPE arg) {
    if (!final) return;

    if (!value) {
        wifi_manager_deinit();
    } else {
        ui_toast_blocking("%s", _("Connecting..."));
        wifi_manager_init();
    }

    on_config_save(value, final, arg);
    ui_reenter_menu();
}

static void on_bluetooth_state_save(int value, int final, UI_INPUT_ARG_TYPE arg) {
    if (!final) return;

    if (!value) {
        // The toggle has already stored "off". Bluetooth is still on until deinit succeeds, so
        // say so meanwhile: a config save during the wait (a plugin can trigger one) must not
        // write "off" to the file if Bluetooth then stays on.
        Config.bt_on = true;

        // Disconnect accessories first. Losing the link is what stops an accessory that runs
        // patterns on its own: a plugin's disconnect handler runs only after the link is gone, so
        // it cannot write to the accessory any more. Bluetooth can only stop once no connection
        // is left (a plugin could still be calling NimBLE for one).
        if (bluetooth_manager_has_connections()) {
            // The wait blocks this task, so the UI and the control loop stop: stop the motor (the
            // knob can't be used meanwhile), and leave automatic or plugin control, in which
            // nothing would react to arousal and a denial could be missed.
            orgasm_control_set_motor_speed(0);
            if (orgasm_control_get_output_mode() != OC_MANUAL_CONTROL) {
                orgasm_control_set_output_mode(OC_MANUAL_CONTROL);
            }
        }
        bool stopped = menu_disconnect_accessories(); // shows why if not
        if (stopped && !bluetooth_manager_deinit()) {
            stopped = false;
            ui_toast("%s", _("Couldn't turn Bluetooth off. Try again."));
        }
        if (!stopped) {
            // Bluetooth stays on, and Config.bt_on says so; don't save.
            ui_reenter_menu();
            return;
        }
        Config.bt_on = false;
    } else if (!bluetooth_manager_start()) {
        ui_toast("%s", _("Bluetooth off:\nlow memory."));
    }

    on_config_save(value, final, arg);
    ui_reenter_menu();
}

static void
on_connection_status(const ui_menu_t* m, const ui_menu_item_t* item, UI_MENU_ARG_TYPE arg) {
    if (!Config.wifi_on) {
        ui_toast("%s", _("WiFi Not Enabled"));
    } else if (wifi_manager_get_status() == WIFI_MANAGER_CONNECTED) {
        ui_toast("%s\nIP: %s", _("WiFi Connected"), wifi_manager_get_local_ip());
    } else {
        ui_toast("%s", _("WiFi Not Connected"));
    }

    if (Config.bt_on) {
        ui_toast_append("%s", _("Bluetooth On"));
    }
}

static void
on_default_wifi_connect(const ui_menu_t* m, const ui_menu_item_t* item, UI_MENU_ARG_TYPE arg) {
    if (wifi_manager_get_status() == WIFI_MANAGER_CONNECTED) {
        wifi_manager_disconnect();
        ui_reenter_menu();
    } else {
        ui_toast_blocking(_("Connecting to %s..."), Config.wifi_ssid);
        esp_err_t err = wifi_manager_connect_to_ap(Config.wifi_ssid, Config.wifi_key);

        if (err == ESP_OK) {
            int ticks_wait = 0;

            while (wifi_manager_get_status() != WIFI_MANAGER_CONNECTED &&
                   ticks_wait < WIFI_TIMEOUT_TICKS) {
                vTaskDelay(1);
                ticks_wait++;
                if (ticks_wait % 10 == 0) ui_toast_append(".");
            }

            if (wifi_manager_get_status() != WIFI_MANAGER_CONNECTED) {
                err = ticks_wait >= WIFI_TIMEOUT_TICKS ? ESP_ERR_WIFI_TIMEOUT
                                                       : ESP_ERR_WIFI_NOT_CONNECT;
            }
        }

        if (err == ESP_OK) {
            ui_toast(_("Connected!"));
            ui_reenter_menu();
        } else {
            char* errstr = NULL;

            if (err == ESP_ERR_WIFI_TIMEOUT) {
                errstr = _("WiFi connection took too long, gave up.");
            } else if (err == ESP_ERR_WIFI_NOT_CONNECT) {
                errstr = _("WiFi connection unstable?");
            } else {
                errstr = esp_err_to_name(err);
            }

            ui_toast(_("Failed to connect:\n%s"), errstr);
        }
    }
}

const ui_input_toggle_t BLUETOOTH_ON_INPUT = {
    ToggleInputValues("Enable Bluetooth", &Config.bt_on, on_bluetooth_state_save),
    .input.help = BT_ON_HELP,
};

const ui_input_toggle_t WIFI_ON_INPUT = {
    ToggleInputValues("Enable WiFi", &Config.wifi_on, on_wifi_state_save),
    .input.help = WIFI_ON_HELP,
};

// Read-only console commands for WebSocket clients (serialCmd). This menu and config.json are
// the only ways to change it: configSet and plugins are refused (config_schema_is_local_only).
static const ui_input_toggle_t REMOTE_CONSOLE_INPUT = {
    ToggleInputValues("Remote Console", &Config.remote_console_enabled, on_config_save),
    .input.help = REMOTE_CONSOLE_ENABLED_HELP,
};

static void on_open(const ui_menu_t* m, UI_MENU_ARG_TYPE arg) {
    ui_menu_item_t* bt_item = ui_menu_add_input(m, (ui_input_t*)&BLUETOOTH_ON_INPUT);
    ui_menu_item_t* wifi_item = ui_menu_add_input(m, (ui_input_t*)&WIFI_ON_INPUT);

    if (Config.wifi_on) {
        if (!Config.force_bt_coex) {
            bt_item->on_select = NULL;
        }

        wifi_manager_status_t wifi_status = wifi_manager_get_status();

        if (Config.wifi_ssid[0] != '\0') {
            char label[UI_MENU_TITLE_MAX];

            if (wifi_status == WIFI_MANAGER_CONNECTED) {
                sniprintf(label, UI_MENU_TITLE_MAX, _("Disconnect from %s"), Config.wifi_ssid);
            } else {
                sniprintf(label, UI_MENU_TITLE_MAX, _("Connect to %s"), Config.wifi_ssid);
            }

            ui_menu_add_item(m, label, on_default_wifi_connect, NULL);
        }

        if (wifi_status != WIFI_MANAGER_CONNECTED) {
#ifdef EOM_BETA
            ui_menu_add_item(m, _("Scan for Networks"), NULL, NULL);
#endif
        } else {
#ifdef EOM_BETA
            ui_menu_add_item(m, _("Maus-Link Connect"), NULL, NULL);
#endif
        }
    }

    if (Config.bt_on) {
        if (!Config.force_bt_coex) {
            wifi_item->on_select = NULL;
        }

        ui_menu_add_menu(m, &BLUETOOTH_SCAN_MENU);
    }

    ui_menu_add_item(m, _("Connection Status"), on_connection_status, NULL);
    ui_menu_add_input(m, (ui_input_t*)&REMOTE_CONSOLE_INPUT);
    ui_menu_add_menu(m, &ACCESSORY_PORT_MENU);
    ui_menu_add_menu(m, &CONNECTED_ACCESSORIES_MENU);
}

DYNAMIC_MENU(NETWORKING_MENU, "Networking", on_open);