
#include "accessory_driver.h"
#include "api/broadcast.h"
#include "bluetooth_manager.h"
#include "calibration.h"
#include "config.h"
#include "config_defs.h"
#include "console.h"
#include "drivers/plugin_driver.h"
#include "eom-hal.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "orgasm_control.h"
#include "system/websocket_handler.h"
#include "polyfill.h"
#include "actions/http.h"
#include "system/action_manager.h"
#include "system/diagnostics.h"
#include "data_logger.h"
#include "system/event_manager.h"
#include "system/http_server.h"
#include "system/web_ui.h"
#include "ui/toast.h"
#include "ui/ui.h"
#include "update_mode.h"
#include "util/i18n.h"
#include "version.h"
#include "wasm_runtime.h"
#include "wifi_manager.h"
#include <esp_bt.h>
#include <esp_heap_caps.h>
#include <esp_https_ota.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <pthread.h>
#include <time.h>

static const char* TAG = "main";

// Static buffers for FreeRTOS tasks
#define MAIN_TASK_STACK_SIZE (8 * 1024)
#define PLUGIN_TASK_STACK_SIZE (4 * 1024)

// Free internal heap required before starting Bluetooth. Measured on 2.1.0-rc.5 with three
// plugins: the BLE controller + NimBLE host take about 38 KB, and the rest of the system needs
// roughly 12 KB left over to keep running (web server sessions, plugin requests).
#define BT_MIN_FREE_HEAP BLUETOOTH_MIN_FREE_HEAP

static StackType_t main_task_stack[MAIN_TASK_STACK_SIZE / sizeof(StackType_t)];
static StaticTask_t main_task_tcb;

static StackType_t plugin_task_stack[PLUGIN_TASK_STACK_SIZE / sizeof(StackType_t)];
static StaticTask_t plugin_task_tcb;

static void print_boot_banner(void) {
    const esp_partition_t* running = esp_ota_get_running_partition();
    size_t free_now = esp_get_free_heap_size();
    esp_chip_info_t chip_info;
    esp_chip_info(&chip_info);

    printf("\n\n**** MAUS-TEC EDGE-O-MATIC 3000 ****\n\n");
    printf(
        "EOM-FW %s   (IDF %s) (HAL %s)\n", EOM_VERSION, esp_get_idf_version(), eom_hal_get_version()
    );
    printf("BUILD %s %s   PART %s\n", __DATE__, __TIME__, running ? running->label : "?");
    printf("%u BYTES FREE\n\n", (unsigned)free_now);
}

static void print_memory_diagnostics(uint32_t heap_at_start) {
    size_t free_now = esp_get_free_heap_size();
    size_t min_ever = esp_get_minimum_free_heap_size();
    size_t free_internal = esp_get_free_internal_heap_size();
    size_t largest_block = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
    long delta = (long)free_now - (long)heap_at_start;

    printf(
        "MEM: free=%u min=%u internal=%u largest=%u delta=%ld\n",
        (unsigned)free_now,
        (unsigned)min_ever,
        (unsigned)free_internal,
        (unsigned)largest_block,
        delta
    );
}

void storage_init() {
    long long int cardSize = eom_hal_get_sd_size_bytes();

    if (cardSize == -1) {
        ui_set_icon(UI_ICON_SD, -1);
        config_load_default(&Config);
        return;
    }

    ui_set_icon(UI_ICON_SD, SD_ICON_PRESENT);
    printf("SD Card Size: %llu MB\n", cardSize / 1000000ULL);

    config_init();
}

static void orgasm_task(void* args) {
    // for (;;) {
    orgasm_control_tick();

    // vTaskDelay(1);
    // }
}

static void hal_task(void* args) {
    // for (;;) {
    eom_hal_tick();

    // vTaskDelay(1);
    // }
}

static void ui_task(void* args) {
    // for (;;) {
    ui_tick();
    // UI.tick();
    // Page::DoLoop();

    // vTaskDelay(1);
    // }
}

static void loop_task(void* args) {
    // for (;;) {
    static long lastStatusTick = 0;
    static long lastTick = 0;
    static long lastMemoryTick = 0;
    static uint32_t heap_at_start = 0;

    if (heap_at_start == 0) {
        heap_at_start = esp_get_free_heap_size();
    }

    // Periodically send out WiFi status:
    if (millis() - lastStatusTick > 1000 * 10) {
        lastStatusTick = millis();
        api_broadcast_network_status();

        // Update Icons
        if (wifi_manager_get_status() == WIFI_MANAGER_CONNECTED) {
            int8_t rssi = wifi_manager_get_rssi();
            ui_set_icon(UI_ICON_WIFI, WIFI_ICON_STRONG_SIGNAL);
        } else {
            ui_set_icon(UI_ICON_WIFI, WIFI_ICON_DISCONNECTED);
        }
    }

    if (millis() - lastTick > 1000 / 15) {
        ESP_LOGD(
            TAG,
            "%%heap=%d, min=%d, internal=%d",
            esp_get_free_heap_size(),
            esp_get_minimum_free_heap_size(),
            esp_get_free_internal_heap_size()
        );

        lastTick = millis();
    }

    // One readings frame per new control-loop sample while anyone is subscribed; the WebSocket
    // layer paces each client to the rate it asked for (default ~15 Hz).
    static unsigned long last_sample_ms = 0;
    unsigned long sample_ms = orgasm_control_get_last_update_ms();
    if (sample_ms != last_sample_ms) {
        last_sample_ms = sample_ms;
        if (websocket_readings_wanted()) api_broadcast_readings();
    }

    // Periodically print memory diagnostics
    if (millis() - lastMemoryTick > 5000) {
        lastMemoryTick = millis();
        print_memory_diagnostics(heap_at_start);
    }

    // Tick and see if we need to save config:
    config_enqueue_save(-1);

    // Feature plugins (ble_driver plugins get "tick" from plugin_driver_tick() instead).
    event_manager_dispatch(EVT_TICK, NULL, millis());

    // Deliver a finished plugin HTTP request made by a feature plugin.
    action_http_poll(false);

    vTaskDelay(1);
    // }
}

static void plugin_task(void* args) {
    while (true) {
        if (update_mode_try_work()) {
            plugin_driver_tick();
            update_mode_end_work();
        }
        vTaskDelay(1);
    }
}

static bool boot_pending_verification(void) {
    const esp_partition_t* configured = esp_ota_get_boot_partition();
    const esp_partition_t* running = esp_ota_get_running_partition();

    if (!running) {
        ESP_LOGE(TAG, "Could not identify running firmware");
        return false;
    }

    if (configured && configured != running) {
        ESP_LOGW(
            TAG,
            "Configured OTA boot partition at offset 0x%08" PRIx32
            ", but running from offset 0x%08" PRIx32,
            configured->address,
            running->address
        );
        ESP_LOGW(
            TAG,
            "(This can happen if either the OTA boot data or preferred boot image become corrupted "
            "somehow.)"
        );
    }

    ESP_LOGD(
        TAG,
        "Running partition type %d subtype %d (offset 0x%08" PRIx32 ")",
        running->type,
        running->subtype,
        running->address
    );

    esp_ota_img_states_t state;
    esp_err_t err = esp_ota_get_state_partition(running, &state);
    // Factory and directly flashed images may have no OTA state.
    if (err != ESP_OK && err != ESP_ERR_NOT_FOUND && err != ESP_ERR_NOT_SUPPORTED) {
        ESP_LOGW(TAG, "Cannot read OTA image state: %s", esp_err_to_name(err));
    }
    return err == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY;
}

static void main_task(void* args) {
    ui_open_page(&PAGE_EDGING_STATS, NULL);
    ui_reset_idle_timer();
    orgasm_control_set_output_mode(OC_MANUAL_CONTROL);

    bool pending = boot_pending_verification();
    TickType_t previous_loop = xTaskGetTickCount();
    TickType_t healthy_since = previous_loop;
    uint32_t stops_seen = orgasm_control_stop_count();

    for (;;) {
        if (update_mode_active()) {
            vTaskDelay(1);
        } else {
            loop_task(NULL);
        }
        hal_task(NULL);
        ui_task(NULL);
        // A stop from a client ends Calibrate's motor check as the device's STOP does (the
        // motor is already off: the stop wrote 0 at once).
        uint32_t stops = orgasm_control_stop_count();
        if (stops != stops_seen) {
            stops_seen = stops;
            calibration_stop_motor();
        }
        // Before the update check: it also ends a motor check when an update starts.
        calibration_tick();
        // A menu callback can enter update mode during ui_task.
        if (update_mode_active()) {
            // The control step does not run, but a recording stopped by the Update menu is still
            // being saved: "Recording stopped." replaces its "Saving recording" message.
            data_logger_closing_poll();
            if (pending) healthy_since = previous_loop = xTaskGetTickCount();
            continue;
        }
        orgasm_task(NULL);
        // The longest pause between control steps, for getState (controlGapMaxMs).
        diagnostics_control_step((uint32_t)orgasm_control_get_last_update_ms());

        if (pending) {
            TickType_t now = xTaskGetTickCount();
            // Time blocked inside a menu or plugin does not demonstrate a responsive main loop.
            if (now - previous_loop > pdMS_TO_TICKS(1000)) healthy_since = now;
            previous_loop = now;
            if (now - healthy_since >= pdMS_TO_TICKS(30000)) {
                esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
                if (err == ESP_OK) {
                    pending = false;
                    ESP_LOGI(TAG, "Updated firmware confirmed after 30 seconds of main-loop activity");
                    ui_toast("%s\n%s", _("Update complete."), EOM_VERSION);
                } else {
                    ESP_LOGE(TAG, "Unable to confirm updated firmware: %s", esp_err_to_name(err));
                    healthy_since = now;
                }
            }
        }
    }
}

void app_main() {
    TickType_t boot_tick = xTaskGetTickCount();
    uint32_t heap_at_start = esp_get_free_heap_size();

    // Parse version string first so all subsystems can use EOM_PARSED_VERSION.
    version_init();

    // The controller runs BLE only (NimBLE), so the memory reserved for Classic Bluetooth is never
    // used. Give it to the heap before plugins load. Must happen before the controller starts.
    size_t heap_before_release = esp_get_free_heap_size();
    esp_err_t bt_rel = esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT);
    ESP_LOGI(
        TAG,
        "Released Classic Bluetooth memory: %s (+%d bytes)",
        esp_err_to_name(bt_rel),
        (int)esp_get_free_heap_size() - (int)heap_before_release
    );

    // Initialize HAL and storage first
    eom_hal_init();
    storage_init();

    // Initialize core subsystems (networking initializes after SD plugin parsing below)
    console_init();
    ui_init();
    plugin_driver_init();
    orgasm_control_init();
    i18n_init();

    // Initialize accessory bus and action system
    accessory_driver_init();
    action_manager_init();
    data_logger_init();

    // Configure hardware from saved settings
    // Red = preboot
    eom_hal_set_sensor_sensitivity(Config.sensor_sensitivity);
    eom_hal_set_encoder_brightness(Config.led_brightness);
    eom_hal_set_encoder_rgb(255, 0, 0);

    // Show splash screen
    ui_open_page(&SPLASH_PAGE, NULL);

    // Load action plugins from SD card. This happens before Wi-Fi connects and Bluetooth starts:
    // parsing a plugin briefly needs several times its file size in free heap, and the network
    // stacks take most of the heap once they are up. Loading touches neither network; BLE
    // drivers bind later, when a device connects.
    action_manager_load_all_plugins();
    if (action_manager_get_plugin_count() > 0) {
        ui_set_icon(UI_ICON_PLUG, PLUGIN_ICON_ACTIVE);
    }

    // Boot sequence with status indication via LED colors
    // Green = prepare Networking
    vTaskDelayUntil(&boot_tick, 1000UL / portTICK_PERIOD_MS);
    eom_hal_set_encoder_rgb(0, 255, 0);

    ESP_LOGI(TAG, "Heap before Wi-Fi: free %u", esp_get_free_heap_size());
    wifi_manager_init();
    web_ui_init();
    http_server_init();

    // Connect to WiFi if enabled
    if (Config.wifi_on) {
        if (ESP_OK == wifi_manager_connect_to_ap(Config.wifi_ssid, Config.wifi_key)) {
            ui_set_icon(UI_ICON_WIFI, WIFI_ICON_WEAK_SIGNAL);
        } else {
            ui_set_icon(UI_ICON_WIFI, WIFI_ICON_DISCONNECTED);
        }
    }

    // Blue = loading plugins and drivers
    vTaskDelayUntil(&boot_tick, 1000UL / portTICK_PERIOD_MS);
    eom_hal_set_encoder_rgb(0, 0, 255);

    // Enable Bluetooth if configured
    if (Config.bt_on) {
        // NimBLE asserts (and the CPU halts on the boot screen) if it cannot allocate its
        // controller and buffer pools. When large plugins leave too little heap, skip Bluetooth
        // so the device still boots, and say why.
        size_t bt_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        size_t bt_largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        ESP_LOGI(TAG, "Heap before Bluetooth: free %u, largest block %u", bt_free, bt_largest);

        if (bt_free < BT_MIN_FREE_HEAP) {
            ESP_LOGE(
                TAG,
                "Not enough heap for Bluetooth (%u < %u). Remove a plugin from the SD card.",
                bt_free,
                (unsigned)BT_MIN_FREE_HEAP
            );
            ui_toast("%s", _("Bluetooth off:\nlow memory.\nRemove a plugin."));
            ui_set_icon(UI_ICON_BT, -1);
        } else {
            bluetooth_manager_init();
            ESP_LOGI(
                TAG,
                "Heap after Bluetooth: free %u",
                heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
            );
            ui_set_icon(UI_ICON_BT, BT_ICON_ACTIVE);
        }
    } else {
        ui_set_icon(UI_ICON_BT, -1);
    }

    // Boot complete - fade LED to off
    vTaskDelayUntil(&boot_tick, 1000UL / portTICK_PERIOD_MS);
    ui_fade_to(0x00);

    print_boot_banner();

    TaskHandle_t plugin_handle = xTaskCreateStatic(
        plugin_task,
        "PLUGIN",
        PLUGIN_TASK_STACK_SIZE / sizeof(StackType_t),
        NULL,
        tskIDLE_PRIORITY,
        plugin_task_stack,
        &plugin_task_tcb
    );

    TaskHandle_t main_handle = xTaskCreateStatic(
        main_task,
        "MAIN",
        MAIN_TASK_STACK_SIZE / sizeof(StackType_t),
        NULL,
        tskIDLE_PRIORITY + 1,
        main_task_stack,
        &main_task_tcb
    );

    diagnostics_set_tasks(main_handle, plugin_handle);

    // Initial memory diagnostics
    print_memory_diagnostics(heap_at_start);
    printf("READY.\n\n");
}