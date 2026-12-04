#include "data_logger.h"
#include "api/broadcast.h"
#include "config.h"
#include "eom-hal.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "orgasm_control.h"
#include "orgasm_detection.h"
#include "system/event_manager.h"
#include "system/sd_display_bus.h"
#include "ui/toast.h"
#include "ui/ui.h"
#include "update_mode.h"
#include "util/auto_record.h"
#include "util/i18n.h"
#include "util/record_request.h"
#include "util/recording_csv.h"
#include "util/sample_ring.h"
#include "util/transfer.h"
#include "util/wall_clock.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static const char* TAG = "data_logger";

enum {
    // How often the writer makes the card's copy complete (fflush and fsync), as before.
    SAVE_INTERVAL_MS = 15000,
    // Rows waiting for the writer: 128 * 32 bytes = 4 KB, taken while a recording runs. That is
    // 1.3 s at the highest control rate (100 Hz), 3.8 s at the usual 34 rows/s: several times the
    // longest card stall measured (220 ms for the fsync).
    WRITER_RING_ROWS = 128,
    // The writer wakes this often and writes what has come in.
    WRITER_WAKE_MS = 200,
    // fprintf (integers only) and the FAT/SD-over-SPI write path. recordingStop reports the
    // margin measured on the device (writerStackFree).
    WRITER_STACK_BYTES = 4096,
    // Longest a stop waits for the writer to save and close. A card that takes longer is
    // abandoned to the writer, which still closes the file and frees its memory when it can.
    WRITER_STOP_TIMEOUT_MS = 5000,
};

// Markers for the CSV `events` column of the next row (REC_MARK_* and user marks, see
// util/recording_csv.h). EVT_MODE_SET can be dispatched from the WebSocket and plugin tasks, and
// user marks arrive from the WebSocket task.
static portMUX_TYPE marker_lock = portMUX_INITIALIZER_UNLOCKED;
static uint16_t pending_markers;
static int last_mode = -1;
// Under marker_lock: a recording is open and takes user marks.
static bool marks_open;
// Under marker_lock: the open recording's file name, "" when none is open.
static char recording_name[48];

// The control task's side. Only the control task (main loop) changes it.
static struct {
    unsigned long recording_start_ms;
    // A recording is open: rows go to the writer. Read from other tasks by
    // data_logger_is_recording().
    volatile bool active;
} logger_state;

/**
 * The writer task of the open recording: it owns the file from the start until it closes it, and
 * is the only one that writes to it. The control task only pushes rows into the ring. The writer
 * holds sd_display_bus while it uses the card, so a slow card never holds up the main loop.
 *
 * `task` is non-NULL from the start until the writer has closed the file and freed the ring
 * (under marker_lock). The control task sets `file` and `ring` before the writer starts.
 */
static struct {
    TaskHandle_t task;
    FILE* file;
    sample_ring_t ring;
    // Set by the control task after its last push, then the writer is woken.
    bool stop;
    // Under marker_lock, set by the writer: a write to the card failed.
    bool failed;
    // Under marker_lock, set by the writer when it ends: every row reached the card and the
    // file closed.
    bool saved;
    // Under marker_lock: least free stack the last writer had, in bytes.
    uint32_t stack_free;
} writer;

// Under marker_lock: rows lost because the writer fell behind, in the last closed recording.
static uint32_t last_dropped;

// Under marker_lock: start and stop requests from other tasks (data_logger_request).
static record_request_t record_request = RECORD_REQUEST_INIT;

// record_auto_sessions: whether the current recording was started by it, and its post-roll.
static auto_record_t auto_record = AUTO_RECORD_INIT;

static uint16_t mode_marker(int mode) {
    switch (mode) {
    case OC_MANUAL_CONTROL: return REC_MARK_MODE_MANUAL;
    case OC_AUTOMAITC_CONTROL: return REC_MARK_MODE_AUTO;
    case OC_PLUGIN_CONTROL: return REC_MARK_MODE_PLUGIN;
    default: return 0;
    }
}

static void add_markers(uint16_t markers) {
    portENTER_CRITICAL(&marker_lock);
    pending_markers |= markers;
    portEXIT_CRITICAL(&marker_lock);
}

static uint16_t take_markers(void) {
    portENTER_CRITICAL(&marker_lock);
    uint16_t markers = pending_markers;
    pending_markers = 0;
    portEXIT_CRITICAL(&marker_lock);
    return markers;
}

static void on_event(
    const char* event, EVENT_HANDLER_ARG_TYPE arg_ptr, int arg, EVENT_HANDLER_ARG_TYPE handler_arg
) {
    uint16_t marker = 0;
    if (!strcmp(event, EVT_EDGE_START)) {
        marker = REC_MARK_EDGE;
    } else if (!strcmp(event, EVT_ORGASM_START)) {
        marker = REC_MARK_ORGASM;
    } else if (!strcmp(event, EVT_ORGASM_DENIAL)) {
        marker = REC_MARK_DENIAL;
    } else if (!strcmp(event, EVT_ORGASM_PERMIT)) {
        marker = REC_MARK_PERMIT;
    } else if (!strcmp(event, EVT_MODE_SET)) {
        // set_output_mode() dispatches even when the mode does not change.
        portENTER_CRITICAL(&marker_lock);
        bool changed = arg != last_mode;
        last_mode = arg;
        portEXIT_CRITICAL(&marker_lock);
        if (changed) marker = mode_marker(arg);
    }
    if (marker) add_markers(marker);
}

static void writer_task(void* arg) {
    bool ok = true;
    int64_t last_sync_us = esp_timer_get_time();

    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(WRITER_WAKE_MS));
        // Before the rows are taken: every row the control task pushed before it set stop is
        // then in the ring.
        bool stopping = __atomic_load_n(&writer.stop, __ATOMIC_ACQUIRE);

        sd_display_bus_lock_for_card();
        sample_ring_write_csv(&writer.ring, writer.file, &ok);
        int64_t now_us = esp_timer_get_time();
        if (stopping || now_us - last_sync_us >= SAVE_INTERVAL_MS * 1000LL) {
            last_sync_us = now_us;
            if (ok) ok = fflush(writer.file) == 0 && fsync(fileno(writer.file)) == 0;
        }
        if (stopping && fclose(writer.file) != 0) ok = false;
        sd_display_bus_unlock_card();

        if (!ok) {
            portENTER_CRITICAL(&marker_lock);
            writer.failed = true;
            portEXIT_CRITICAL(&marker_lock);
        }
        if (stopping) break;
    }

    free(writer.ring.rows);
    uint32_t stack_free = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
    portENTER_CRITICAL(&marker_lock);
    writer.saved = ok;
    writer.stack_free = stack_free;
    // After the close: until then the file is not to be read by anyone else.
    recording_name[0] = '\0';
    writer.task = NULL;
    portEXIT_CRITICAL(&marker_lock);
    vTaskDelete(NULL);
}

static bool writer_running(void) {
    portENTER_CRITICAL(&marker_lock);
    bool running = writer.task != NULL;
    portEXIT_CRITICAL(&marker_lock);
    return running;
}

// On the control task: wait for the writer to end. False if it still runs.
static bool writer_wait(uint32_t timeout_ms) {
    TickType_t begin = xTaskGetTickCount();
    while (writer_running()) {
        if (xTaskGetTickCount() - begin >= pdMS_TO_TICKS(timeout_ms)) return false;
        vTaskDelay(1);
    }
    return true;
}

// Hand the open file to a new writer task. False if it cannot start; the file is then closed.
static bool writer_start(FILE* file) {
    recording_sample_t* rows = malloc(WRITER_RING_ROWS * sizeof(*rows));
    if (!rows) {
        fclose(file);
        return false;
    }
    writer.file = file;
    sample_ring_init(&writer.ring, rows, WRITER_RING_ROWS);
    writer.stop = false;
    portENTER_CRITICAL(&marker_lock);
    writer.failed = false;
    writer.saved = false;
    portEXIT_CRITICAL(&marker_lock);

    TaskHandle_t task = NULL;
    // Lowest priority, either core: it runs only when the main loop (priority 1) and the network
    // tasks leave time, and then mostly waits for the card. The main loop sleeps a tick in every
    // pass, so there is always time; the ring covers the gaps.
    if (xTaskCreatePinnedToCore(
            writer_task, "RECWRITER", WRITER_STACK_BYTES, NULL, tskIDLE_PRIORITY, &task,
            tskNO_AFFINITY
        ) != pdPASS) {
        free(rows);
        fclose(file);
        return false;
    }
    // The handle is stored before the task can run, but writer.task is read under the lock.
    portENTER_CRITICAL(&marker_lock);
    writer.task = task;
    portEXIT_CRITICAL(&marker_lock);
    return true;
}

// Stop the writer: it writes what is left, saves, closes the file and ends. True if all of it
// reached the card.
static bool writer_stop(void) {
    portENTER_CRITICAL(&marker_lock);
    TaskHandle_t task = writer.task;
    portEXIT_CRITICAL(&marker_lock);
    if (task == NULL) return true;

    // After the last push, so the writer sees every row.
    __atomic_store_n(&writer.stop, true, __ATOMIC_RELEASE);
    xTaskNotifyGive(task);
    bool ended = writer_wait(WRITER_STOP_TIMEOUT_MS);

    portENTER_CRITICAL(&marker_lock);
    bool saved = ended && writer.saved;
    uint32_t dropped = last_dropped = sample_ring_dropped(&writer.ring);
    uint32_t stack_free = writer.stack_free;
    portEXIT_CRITICAL(&marker_lock);

    if (!ended) ESP_LOGE(TAG, "The card did not finish saving the recording in time");
    if (dropped) ESP_LOGW(TAG, "%u rows dropped: the card fell behind", (unsigned)dropped);
    if (ended) ESP_LOGI(TAG, "Writer stack: %u bytes never used", (unsigned)stack_free);
    return saved;
}

// quiet: no message unless the recording could not be saved completely.
static bool close_recording(bool quiet) {
    portENTER_CRITICAL(&marker_lock);
    marks_open = false;
    portEXIT_CRITICAL(&marker_lock);
    logger_state.active = false;
    bool ok = writer_stop();
    auto_record_closed(&auto_record);
    ui_set_icon(UI_ICON_RECORD, -1);
    if (ok) {
        if (!quiet) ui_toast("%s", _("Recording stopped."));
    } else {
        ESP_LOGE(TAG, "Failed to save complete recording");
        ui_toast("%s", _("Recording save error!"));
    }
    return ok;
}

// This start's number, counted in NVS: recordings made before the clock is set are named by it.
static uint32_t boot_number = 0;

static void count_boot(void) {
    nvs_handle_t nvs;
    if (nvs_open("eom_boot", NVS_READWRITE, &nvs) != ESP_OK) return;
    uint32_t boots = 0;
    nvs_get_u32(nvs, "boots", &boots);
    boot_number = boots + 1;
    if (nvs_set_u32(nvs, "boots", boot_number) != ESP_OK || nvs_commit(nvs) != ESP_OK) {
        ESP_LOGW(TAG, "Could not count this start");
    }
    nvs_close(nvs);
}

void data_logger_init(void) {
    count_boot();
    logger_state.active = false;
    logger_state.recording_start_ms = 0;
    sd_display_bus_init();
    last_mode = orgasm_control_get_output_mode();

    event_manager_register_handler(EVT_EDGE_START, on_event, NULL);
    event_manager_register_handler(EVT_ORGASM_START, on_event, NULL);
    event_manager_register_handler(EVT_ORGASM_DENIAL, on_event, NULL);
    event_manager_register_handler(EVT_ORGASM_PERMIT, on_event, NULL);
    event_manager_register_handler(EVT_MODE_SET, on_event, NULL);
}

// quiet: no messages unless it fails. A message stays on screen until a button is pressed and
// takes that press, which would be the first knob mark of an automatically recorded session
// (record_knob_marks). The record icon shows that a recording is running.
static void start_recording(bool quiet) {
    if (logger_state.active) {
        data_logger_stop_recording();
    }
    auto_record_closed(&auto_record);

    // A writer that a slow card kept from closing in time still has its file open.
    if (!writer_wait(WRITER_STOP_TIMEOUT_MS)) {
        ESP_LOGE(TAG, "The last recording is still being saved");
        ui_toast("%s", _("Error opening logfile!"));
        return;
    }

    if (!quiet) ui_toast_blocking("%s", _("Preapring recording..."));

    // Named by the local time once the clock is set (SNTP or WebSocket setTime), before that by
    // the start's number and the seconds since it, never 1970. A name already on the card gets
    // "-1" to "-9": "w+" below would empty that file (the same second twice, the hour that
    // repeats when summer time ends, a clock set back).
    time_t now = time(NULL);
    struct tm timeinfo;
    const struct tm* local =
        wall_clock_epoch_valid((int64_t)now) && localtime_r(&now, &timeinfo) ? &timeinfo : NULL;
    uint32_t uptime_s = (uint32_t)(esp_timer_get_time() / 1000000);
    char* logfile_name = NULL;
    char name_buf[TRANSFER_LOG_NAME_MAX + 1];
    struct stat st;

    for (unsigned attempt = 0; attempt <= 9; attempt++) {
        free(logfile_name);
        logfile_name = NULL;
        if (!wall_clock_recording_name(
                name_buf, sizeof(name_buf), local, boot_number, uptime_s, attempt
            )) {
            break;
        }
        asiprintf(&logfile_name, "%s/%s", eom_hal_get_sd_mount_point(), name_buf);
        if (logfile_name == NULL || stat(logfile_name, &st) != 0) break;
    }
    if (logfile_name != NULL && stat(logfile_name, &st) == 0) {
        ESP_LOGE(TAG, "Every name for this recording is taken: %s", logfile_name);
        free(logfile_name);
        logfile_name = NULL;
    }

    if (!logfile_name) {
        ESP_LOGE(TAG, "Logfile filename buffer issues.");
        ui_toast("%s", _("Error opening logfile!"));
        return;
    }

    ESP_LOGI(TAG, "Opening logfile: %s", logfile_name);
    // Named before it is opened, so that nobody else reads a file this is about to write.
    const char* name = strrchr(logfile_name, '/');
    portENTER_CRITICAL(&marker_lock);
    strlcpy(recording_name, name ? name + 1 : logfile_name, sizeof(recording_name));
    portEXIT_CRITICAL(&marker_lock);
    FILE* file = fopen(logfile_name, "w+");
    bool header_ok = file != NULL && fputs(RECORDING_CSV_HEADER, file) >= 0;

    if (file != NULL && (!header_ok || !writer_start(file))) {
        // writer_start() closes the file when it cannot start.
        if (!header_ok) fclose(file);
        remove(logfile_name);
        file = NULL;
    }

    if (!file) {
        ESP_LOGE(TAG, "Couldn't open logfile to save! (%s)", logfile_name);
        ui_toast("%s", _("Error opening logfile!"));
        portENTER_CRITICAL(&marker_lock);
        recording_name[0] = '\0';
        portEXIT_CRITICAL(&marker_lock);
    } else {
        logger_state.recording_start_ms = (esp_timer_get_time() / 1000UL);
        logger_state.active = true;

        // Drop markers from before this recording; the first row names the current mode.
        uint16_t first_marker = mode_marker(orgasm_control_get_output_mode());
        portENTER_CRITICAL(&marker_lock);
        pending_markers = first_marker;
        marks_open = true;
        portEXIT_CRITICAL(&marker_lock);

        ui_set_icon(UI_ICON_RECORD, RECORD_ICON_RECORDING);
        char* fntok = basename(logfile_name);
        if (!quiet) ui_toast(_("Recording started:\n%s"), fntok);
    }

    free(logfile_name);
}

void data_logger_start_recording(void) {
    start_recording(false);
}

// quiet: the end of a post-roll. It comes minutes after the session, when nobody expects a
// message, and a message takes the next button press (which may be the stop button) and holds
// the knob until then. The record icon going out shows it.
static bool finish_recording(bool quiet) {
    auto_record_closed(&auto_record);
    if (!logger_state.active) return true;
    if (!quiet) ui_toast_blocking("%s", _("Stopping..."));
    ESP_LOGI(TAG, "Closing logfile.");
    return close_recording(quiet);
}

bool data_logger_finish_recording(void) {
    return finish_recording(false);
}

void data_logger_stop_recording(void) {
    data_logger_finish_recording();
}

bool data_logger_is_recording(void) {
    // Also while a writer that a slow card kept from closing in time still has the file open.
    return logger_state.active || writer_running();
}

uint32_t data_logger_get_dropped(void) {
    portENTER_CRITICAL(&marker_lock);
    uint32_t dropped = last_dropped;
    portEXIT_CRITICAL(&marker_lock);
    // The open recording's own count. The ring is valid while a recording is open.
    if (logger_state.active) dropped = sample_ring_dropped(&writer.ring);
    return dropped;
}

uint32_t data_logger_get_writer_stack_free(void) {
    portENTER_CRITICAL(&marker_lock);
    uint32_t stack_free = writer.stack_free;
    portEXIT_CRITICAL(&marker_lock);
    return stack_free;
}

bool data_logger_get_recording_name(char* out, size_t size) {
    if (size == 0) return false;
    portENTER_CRITICAL(&marker_lock);
    bool fits = recording_name[0] != '\0' && strlen(recording_name) < size;
    if (fits) strcpy(out, recording_name);
    portEXIT_CRITICAL(&marker_lock);
    if (!fits) out[0] = '\0';
    return fits;
}

bool data_logger_mark(uint8_t id) {
    uint16_t marker = recording_csv_user_mark(id);
    if (!marker) return false;

    // The check and the store are one step, so a mark is never left over for a later recording.
    // A mark accepted between the last row of a recording and its close is not written.
    portENTER_CRITICAL(&marker_lock);
    bool recording = marks_open;
    if (recording) pending_markers |= marker;
    portEXIT_CRITICAL(&marker_lock);

    api_broadcast_mark(id, recording);
    return recording;
}

/**
 * record_auto_sessions (rules in util/auto_record.h). This runs on the control task, from
 * data_logger_tick, because the logger has no lock: mode changes also come from the WebSocket and
 * plugin tasks.
 */
static void auto_record_tick(unsigned long tick_ms) {
    auto_record_action_t action = auto_record_step(
        &auto_record, orgasm_control_get_output_mode(), tick_ms, Config.record_auto_sessions,
        logger_state.active
    );

    if (action == AUTO_RECORD_START) {
        start_recording(true);
        auto_record_started(&auto_record, logger_state.active);
    } else if (action == AUTO_RECORD_FINISH) {
        finish_recording(true);
    }
}

static bool sd_present(void) {
    return eom_hal_get_sd_size_bytes() > 0;
}

/**
 * Carry out a start or stop that another task asked for (data_logger_request). Quiet, like the
 * automatic start and finish: a message would take the next button press, and the client that
 * asked gets the result. A start while a recording is open, or a stop while none is, changes
 * nothing.
 */
static void request_tick(void) {
    portENTER_CRITICAL(&marker_lock);
    record_request_action_t action = record_request_take(&record_request);
    portEXIT_CRITICAL(&marker_lock);
    if (action == RECORD_REQUEST_NONE) return;

    record_result_t result = RECORD_RESULT_OK;
    if (action == RECORD_REQUEST_START) {
        if (logger_state.active) {
            // Already recording.
        } else if (!sd_present()) {
            result = RECORD_RESULT_NO_SD;
        } else {
            start_recording(true);
            if (!logger_state.active) result = RECORD_RESULT_OPEN_FAILED;
        }
    } else if (logger_state.active && !finish_recording(true)) {
        result = RECORD_RESULT_SAVE_FAILED;
    }

    portENTER_CRITICAL(&marker_lock);
    record_request_report(&record_request, result);
    portEXIT_CRITICAL(&marker_lock);
}

data_logger_result_t data_logger_request(bool start, uint32_t timeout_ms) {
    if (start && !sd_present()) return DATA_LOGGER_NO_SD;

    portENTER_CRITICAL(&marker_lock);
    uint32_t id =
        record_request_post(&record_request, start ? RECORD_REQUEST_START : RECORD_REQUEST_STOP);
    portEXIT_CRITICAL(&marker_lock);

    TickType_t begin = xTaskGetTickCount();
    for (;;) {
        record_result_t result;
        portENTER_CRITICAL(&marker_lock);
        bool done = record_request_done(&record_request, id, &result);
        portEXIT_CRITICAL(&marker_lock);
        if (done) {
            switch (result) {
            case RECORD_RESULT_OK: return DATA_LOGGER_OK;
            case RECORD_RESULT_NO_SD: return DATA_LOGGER_NO_SD;
            case RECORD_RESULT_OPEN_FAILED: return DATA_LOGGER_OPEN_FAILED;
            case RECORD_RESULT_SAVE_FAILED: return DATA_LOGGER_SAVE_FAILED;
            }
            return DATA_LOGGER_OPEN_FAILED;
        }
        // An update that the control task starts waits for this command to end.
        if (update_mode_active() || xTaskGetTickCount() - begin >= pdMS_TO_TICKS(timeout_ms)) {
            return DATA_LOGGER_TIMEOUT;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

void data_logger_tick(unsigned long tick_ms) {
    request_tick();
    auto_record_tick(tick_ms);
    if (!logger_state.active && !Config.classic_serial) return;

    recording_sample_t sample = {
        .avg_pressure = orgasm_control_get_average_pressure(),
        .arousal = orgasm_control_get_arousal(),
        .motor_speed = eom_hal_get_motor_speed(),
        .sensitivity_threshold = orgasm_control_get_effective_threshold(),
        .detect_state = orgasm_detection_get_state(),
        .detect_mode = orgasm_detection_last_was_rhythmic() ? 'R' : 'S',
        .baseline = orgasm_detection_get_baseline(),
        .sustained_ms = orgasm_detection_get_sustained_ms(),
        .peak_count = orgasm_detection_get_peak_count(),
        .last_interval_ms = orgasm_detection_get_last_interval_ms(),
    };

    if (Config.classic_serial) {
        recording_csv_write_readings(stdout, &sample);
        fputc('\n', stdout);
    }
    if (!logger_state.active) return;

    portENTER_CRITICAL(&marker_lock);
    bool failed = writer.failed;
    portEXIT_CRITICAL(&marker_lock);
    if (failed) {
        ESP_LOGE(TAG, "Writing the recording failed");
        close_recording(false);
        return;
    }

    sample.elapsed_ms = recording_csv_elapsed_ms(&logger_state.recording_start_ms, tick_ms);
    sample.pressure = orgasm_control_get_last_pressure();
    sample.markers = take_markers();
    // A full ring drops this row; its events and marks go into the next one.
    if (!sample_ring_push(&writer.ring, &sample)) add_markers(sample.markers);
}
