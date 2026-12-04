#include "system/config_saver.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char* TAG = "config_saver";

enum {
    // config_to_json and cJSON_Print, then fopen/fputs/fclose down the FAT and SD-over-SPI path,
    // then the configList broadcast. No fprintf of our own, but a card error logs (a full
    // vfprintf: NEWLIB_NANO_FORMAT is off) from inside sdspi, under the write: the recording
    // writer's figures (data_logger.c: 4096 left 1472 bytes with its own fprintf on the stack)
    // put this at about 3 KB at worst; 5120 leaves about 2 KB. Taken from the heap only while a
    // save waits or runs, like the writer's.
    SAVER_STACK_BYTES = 5120,
    // After the task could not be started (no memory): the next try, from config_saver_poll.
    SAVER_RETRY_US = 1000000,
};

// Everything below is under `lock`.
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
// The task exists (it was created and has not decided to end). Set by whoever creates it.
static bool alive;
// Its handle, once it runs; NULL before that and after it ends.
static TaskHandle_t task;
// A save is waiting for `due_us` (esp_timer time).
static bool pending;
static int64_t due_us;
// A save is being written now.
static bool running;
// config_saver_request calls, and how many of them the last save started covers.
static uint32_t changes, changes_saved;
// config_saver_save_and_wait calls, how many of them the last save finished covers, and its result.
static uint32_t tickets, tickets_done;
static esp_err_t last_result = ESP_OK;
// A save that followed a change has ended (config_saver_take_changed).
static bool changed_done;
// When the task could not be started: not again before this time.
static int64_t retry_us;

static void saver_task(void* arg);

// Start the task unless it runs. Not under the lock.
static void _start(void) {
    portENTER_CRITICAL(&lock);
    bool start = !alive;
    if (start) alive = true;
    TaskHandle_t notify = task;
    portEXIT_CRITICAL(&lock);

    if (!start) {
        // It reads the state again when woken; one starting reads it when it begins.
        if (notify != NULL) xTaskNotifyGive(notify);
        return;
    }
    // Lowest priority, either core, like the recording's writer: it runs whenever the control
    // loop (priority 1) sleeps, which it does every pass, and then mostly waits for the card.
    TaskHandle_t created = NULL;
    if (xTaskCreatePinnedToCore(
            saver_task, "CFGSAVE", SAVER_STACK_BYTES, NULL, tskIDLE_PRIORITY, &created,
            tskNO_AFFINITY
        ) != pdPASS) {
        portENTER_CRITICAL(&lock);
        alive = false;
        retry_us = esp_timer_get_time() + SAVER_RETRY_US;
        portEXIT_CRITICAL(&lock);
        ESP_LOGE(TAG, "Cannot start the settings save (low memory); trying again");
    }
}

static void saver_task(void* arg) {
    portENTER_CRITICAL(&lock);
    task = xTaskGetCurrentTaskHandle();
    portEXIT_CRITICAL(&lock);

    for (;;) {
        int64_t now = esp_timer_get_time();
        portENTER_CRITICAL(&lock);
        bool wait = pending && now < due_us;
        int64_t left_us = due_us - now;
        bool save = pending && !wait;
        uint32_t change = changes, ticket = tickets;
        bool changed = change != changes_saved;
        if (save) {
            pending = false;
            running = true;
            changes_saved = change;
        } else if (!pending) {
            // Nothing more to do: end. A request from now on starts a new task.
            alive = false;
            task = NULL;
        }
        portEXIT_CRITICAL(&lock);

        if (!save && !wait) break;
        if (wait) {
            // Woken early by a newer request, which may have moved the time.
            TickType_t ticks = pdMS_TO_TICKS((left_us + 999) / 1000);
            ulTaskNotifyTake(pdTRUE, ticks > 0 ? ticks : 1);
            continue;
        }

        int64_t start_us = esp_timer_get_time();
        esp_err_t err = config_saver_write(changed);
        ESP_LOGI(
            TAG, "Settings saved (%s) in %lld ms; stack: %u bytes never used",
            esp_err_to_name(err), (long long)((esp_timer_get_time() - start_us) / 1000),
            (unsigned)uxTaskGetStackHighWaterMark(NULL)
        );

        portENTER_CRITICAL(&lock);
        running = false;
        tickets_done = ticket;
        last_result = err;
        if (changed) changed_done = true;
        portEXIT_CRITICAL(&lock);
    }
    vTaskDelete(NULL);
}

static void _post(int64_t due, bool change, uint32_t* ticket) {
    portENTER_CRITICAL(&lock);
    if (change) changes++;
    if (ticket != NULL) *ticket = ++tickets;
    // A later change replaces the time of an earlier one, so a burst of changes is one save; a
    // save someone waits for (configSave) is never put off.
    bool waited_for = tickets_done != tickets;
    if (!pending || due < due_us || (change && !waited_for)) due_us = due;
    pending = true;
    portEXIT_CRITICAL(&lock);
    _start();
}

void config_saver_request(uint32_t delay_ms) {
    _post(esp_timer_get_time() + (int64_t)delay_ms * 1000, true, NULL);
}

void config_saver_poll(void) {
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&lock);
    bool retry = pending && !alive && now >= retry_us;
    portEXIT_CRITICAL(&lock);
    if (retry) _start();
}

static void _sleep_10ms(void) {
    TickType_t ticks = pdMS_TO_TICKS(10);
    vTaskDelay(ticks > 0 ? ticks : 1);
}

esp_err_t config_saver_save_and_wait(uint32_t timeout_ms) {
    int64_t begin = esp_timer_get_time();
    uint32_t ticket;
    _post(begin, false, &ticket);
    for (;;) {
        portENTER_CRITICAL(&lock);
        bool done = (int32_t)(tickets_done - ticket) >= 0;
        esp_err_t err = last_result;
        portEXIT_CRITICAL(&lock);
        if (done) return err;
        if (esp_timer_get_time() - begin >= (int64_t)timeout_ms * 1000) return ESP_ERR_TIMEOUT;
        _sleep_10ms();
    }
}

bool config_saver_flush(uint32_t timeout_ms) {
    int64_t begin = esp_timer_get_time();
    portENTER_CRITICAL(&lock);
    bool waiting = pending;
    if (waiting && due_us > begin) due_us = begin;
    portEXIT_CRITICAL(&lock);
    if (waiting) _start();

    for (;;) {
        portENTER_CRITICAL(&lock);
        bool idle = !pending && !running;
        portEXIT_CRITICAL(&lock);
        if (idle) return true;
        if (esp_timer_get_time() - begin >= (int64_t)timeout_ms * 1000) return false;
        _sleep_10ms();
    }
}

bool config_saver_busy(void) {
    portENTER_CRITICAL(&lock);
    bool busy = pending || running;
    portEXIT_CRITICAL(&lock);
    return busy;
}

bool config_saver_take_changed(void) {
    portENTER_CRITICAL(&lock);
    bool changed = changed_done;
    changed_done = false;
    portEXIT_CRITICAL(&lock);
    return changed;
}
