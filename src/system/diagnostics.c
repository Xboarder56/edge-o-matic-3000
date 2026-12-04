#include "system/diagnostics.h"

#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "util/control_gap.h"
#include "util/reset_reason.h"

// uxTaskGetStackHighWaterMark() counts bytes only where a stack word is a byte, as on ESP-IDF.
_Static_assert(sizeof(StackType_t) == 1, "stack high-water marks are reported in bytes");

// reset_reason_name() knows these by number; fail the build if ESP-IDF numbers them otherwise.
_Static_assert(ESP_RST_UNKNOWN == 0 && ESP_RST_POWERON == 1 && ESP_RST_EXT == 2, "reset reasons");
_Static_assert(ESP_RST_SW == 3 && ESP_RST_PANIC == 4 && ESP_RST_INT_WDT == 5, "reset reasons");
_Static_assert(ESP_RST_TASK_WDT == 6 && ESP_RST_WDT == 7 && ESP_RST_DEEPSLEEP == 8, "reset reasons");
_Static_assert(ESP_RST_BROWNOUT == 9 && ESP_RST_SDIO == 10, "reset reasons");

const char* diagnostics_reset_reason(void) {
    // Read once at start-up by ESP-IDF; this only returns the stored value.
    return reset_reason_name((int)esp_reset_reason());
}

// Written by the main control task, read and reset by the WebSocket task.
static control_gap_t control_gap = CONTROL_GAP_INIT;
static portMUX_TYPE control_gap_lock = portMUX_INITIALIZER_UNLOCKED;

void diagnostics_control_step(uint32_t sample_ms) {
    // Only this task writes last_ms, so it may read it without the lock.
    if (control_gap.started && sample_ms == control_gap.last_ms) return;
    portENTER_CRITICAL(&control_gap_lock);
    control_gap_step(&control_gap, sample_ms);
    portEXIT_CRITICAL(&control_gap_lock);
}

void diagnostics_control_gap(uint32_t* max_gap_ms, uint32_t* max_at_ms) {
    portENTER_CRITICAL(&control_gap_lock);
    *max_gap_ms = control_gap.max_gap_ms;
    *max_at_ms = control_gap.max_at_ms;
    portEXIT_CRITICAL(&control_gap_lock);
}

void diagnostics_control_gap_reset(void) {
    portENTER_CRITICAL(&control_gap_lock);
    control_gap_reset(&control_gap);
    portEXIT_CRITICAL(&control_gap_lock);
}

// Both tasks are static and never deleted, so a handle stays good once set.
static TaskHandle_t volatile main_task_handle = NULL;
static TaskHandle_t volatile plugin_task_handle = NULL;

void diagnostics_set_tasks(void* main_task, void* plugin_task) {
    main_task_handle = (TaskHandle_t)main_task;
    plugin_task_handle = (TaskHandle_t)plugin_task;
}

static int32_t _free_stack(TaskHandle_t task) {
    return task == NULL ? -1 : (int32_t)uxTaskGetStackHighWaterMark(task);
}

void diagnostics_stacks(int32_t* main_bytes, int32_t* plugin_bytes, int32_t* current_bytes) {
    *main_bytes = _free_stack(main_task_handle);
    *plugin_bytes = _free_stack(plugin_task_handle);
    *current_bytes = (int32_t)uxTaskGetStackHighWaterMark(NULL);
}
