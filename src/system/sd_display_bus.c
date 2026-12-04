#include "system/sd_display_bus.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static StaticSemaphore_t lock_buffer;
static SemaphoreHandle_t lock = NULL;

void sd_display_bus_init(void) {
    if (lock == NULL) lock = xSemaphoreCreateMutexStatic(&lock_buffer);
}

void sd_display_bus_lock_for_card(void) {
    if (lock != NULL) xSemaphoreTake(lock, portMAX_DELAY);
}

void sd_display_bus_unlock_card(void) {
    if (lock != NULL) xSemaphoreGive(lock);
}

bool sd_display_bus_try_lock_for_display(void) {
    // Not taken with a wait, so the writer (lowest priority) never inherits the main loop's.
    return lock == NULL || xSemaphoreTake(lock, 0) == pdTRUE;
}

void sd_display_bus_unlock_display(void) {
    if (lock != NULL) xSemaphoreGive(lock);
}
