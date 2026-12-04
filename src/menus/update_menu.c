#include "accessory_driver.h"
#include "config.h"
#include "bluetooth_manager.h"
#include "data_logger.h"
#include "menus/common.h"
#include "orgasm_control.h"
#include "system/event_manager.h"
#include "update_mode.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ui/toast.h"
#include "ui/ui.h"
#include "update_manager.h"
#include "util/i18n.h"
#include <string.h>

static const char* TAG = "update_menu";
// Bluetooth was stopped for this update session and is started again when the menu closes.
static bool bt_paused;

static void on_update_progress(um_progress_event_t evt, int current, int total, void* arg) {
    (void)arg;
    switch (evt) {
    case UM_PROG_PREFLIGHT_DONE: {
        ui_toast_blocking("%s", _("Installing..."));
        break;
    }

    case UM_PROG_PAYLOAD_DATA: {
        ui_toast_set_progress(current, total);
        break;
    }

    case UM_PROG_PAYLOAD_DONE: {
        ui_toast_blocking("%s", _("Verifying..."));
        break;
    }

    default: return;
    }
}

static void on_install(const ui_menu_t* m, const ui_menu_item_t* item, UI_MENU_ARG_TYPE arg) {
    if (!update_mode_active()) return;
    ui_toast_blocking("%s", _("Preparing..."));
    esp_err_t err;
    if (item->arg) {
        err = update_manager_update_from_storage(item->arg, on_update_progress, NULL);
    } else {
        err = update_manager_update_from_web(on_update_progress, NULL);
    }
    if (err != ESP_OK) {
        ui_toast(_("Failed: %s\nRetry or BACK to resume."), esp_err_to_name(err));
        return;
    }

    ui_toast_blocking("%s", _("Update successful.\nRestarting..."));
    // Within the wait that was here already: a settings save still running ends first, and no
    // other starts and is cut short by the restart.
    TickType_t begin = xTaskGetTickCount();
    config_flush_for_restart(3000);
    TickType_t spent = xTaskGetTickCount() - begin;
    if (spent < pdMS_TO_TICKS(3000)) vTaskDelay(pdMS_TO_TICKS(3000) - spent);
    esp_restart();
}

static void on_local_update_found(const um_update_info_t* info, void* arg) {
    ui_menu_t* m = (ui_menu_t*)arg;
    char label[UI_MENU_TITLE_MAX] = "SD: ";
    strlcat(label, info->version, UI_MENU_TITLE_MAX);

    char* path = strdup(info->path);
    if (!path) {
        ESP_LOGE(TAG, "Unable to allocate SD update path");
        return;
    }
    ui_menu_item_t* item = ui_menu_add_item(m, label, on_install, path);
    if (!item) {
        free(path);
        return;
    }
    item->freer = free;
}

static void prepare_update(const ui_menu_t* m, const ui_menu_item_t* item, UI_MENU_ARG_TYPE arg) {
    // Disconnecting accessories below blocks this task, so the control loop does not run
    // meanwhile: stop the motor and edging first, but only if there is anything to wait for, so a
    // refused update does not end a session for nothing.
    if (bluetooth_manager_has_connections()) {
        orgasm_control_set_motor_speed(0);
        orgasm_control_set_output_mode(OC_MANUAL_CONTROL);
    }

    // Some BLE drivers run independent patterns. There is no shared stop/ack command, so
    // disconnect them; losing the link is what stops them. Each plugin's disconnect handler runs
    // on the plugin task, so this must finish before update mode pauses it. Pairing starts from
    // the main UI, so no new connection can start inside this menu. One that won't disconnect:
    // refuse (the helper says so), since Bluetooth must stop for the update.
    if (!menu_disconnect_accessories()) return;
    // update_mode_enter() waits up to 2 s for background work (a WebSocket command, the plugin
    // task, a restart) and the buttons are not read meanwhile: nothing may be running then. A
    // refused update ("Device busy") so ends a session too; the user chose the update.
    orgasm_control_set_motor_speed(0);
    orgasm_control_set_output_mode(OC_MANUAL_CONTROL);
    if (!update_mode_enter()) {
        ui_toast("%s", _("Device busy. Try again."));
        return;
    }

    // Again now that update mode is on: it refuses any new motor start from here on.
    orgasm_control_set_motor_speed(0);
    orgasm_control_set_output_mode(OC_MANUAL_CONTROL);
    if (!accessory_driver_halt()) {
        ui_toast("%s", _("Accessory stop failed. Retry or BACK to resume."));
        return;
    }
    // The stop returns at once and the file is saved behind it: the update waits until it is
    // closed, without holding up the main loop. "Recording stopped." replaces this message when
    // it is; selecting the item again then goes on (update mode is entered again, and leaving
    // the menu leaves it, as after the accessory refusal above).
    data_logger_stop_recording();
    if (data_logger_file_open()) {
        ui_toast("%s", _("Saving recording.\nRetry when stopped,\nor BACK to resume."));
        return;
    }

    // HTTPS needs more memory than is free while Bluetooth runs alongside plugins. No accessory
    // is connected (checked above), so stop Bluetooth for the update and start it again on close.
    // If it still won't stop (deinit refuses while a connection is up), the check below may run
    // out of memory, as it did before Bluetooth was paused here.
    if (bluetooth_manager_is_running()) {
        ui_toast_blocking("%s", _("Pausing Bluetooth..."));
        bt_paused = bluetooth_manager_deinit();
    }
    ui_menu_clear(m);

    um_update_status_t online_status = UM_UPDATE_NOT_CHECKED;
    um_update_status_t local_status = UM_UPDATE_NOT_CHECKED;

    ui_toast_blocking("%s", _("Checking for updates..."));
    online_status = update_manager_check_online_updates();

    if (online_status == UM_UPDATE_AVAILABLE) {
        ui_menu_add_item(m, _("Update via Internet"), on_install, NULL);
    }

    local_status = update_manager_list_local_updates(on_local_update_found, (void*)m);

    if (online_status != UM_UPDATE_AVAILABLE && local_status != UM_UPDATE_AVAILABLE) {
        ui_toast("%s", _("No updates found."));
        return;
    }

    ui_toast_clear();
}

static void on_open(const ui_menu_t* m, UI_MENU_ARG_TYPE arg) {
    // Selecting it first stops the motor and accessories and saves a recording (prepare_update).
    ui_menu_add_item(m, _("Check for Updates"), prepare_update, NULL);
}

static void on_close(const ui_menu_t* m, UI_MENU_ARG_TYPE arg) {
    if (!update_mode_active()) return;
    update_mode_leave();
    if (bt_paused) {
        bt_paused = false;
        if (!bluetooth_manager_start()) ui_toast("%s", _("Bluetooth off:\nlow memory."));
    }
    // Update mode pauses plugin event delivery, so plugins may have missed mode changes while it
    // was on (prepare_update() switches to manual before and again after entering it; a plugin
    // tracking a session, or smart-lock ending a game, would act on stale state). Send the
    // current mode now.
    event_manager_dispatch(EVT_MODE_SET, NULL, orgasm_control_get_output_mode());
}

DYNAMIC_MENU_BASE(UPDATE_MENU, "Update", on_open, .on_close = on_close);
