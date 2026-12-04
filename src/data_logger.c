#include "data_logger.h"
#include "api/broadcast.h"
#include "config.h"
#include "eom-hal.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "orgasm_control.h"
#include "orgasm_detection.h"
#include "system/event_manager.h"
#include "ui/toast.h"
#include "ui/ui.h"
#include "update_mode.h"
#include "util/auto_record.h"
#include "util/i18n.h"
#include "util/record_request.h"
#include "util/recording_csv.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const char* TAG = "data_logger";

enum { SAVE_INTERVAL_MS = 15000, SAMPLES_PER_BLOCK = 32 };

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

typedef struct sample_block {
    struct sample_block* next;
    size_t count;
    recording_sample_t samples[SAMPLES_PER_BLOCK];
} sample_block_t;

static struct {
    unsigned long last_save_ms;
    sample_block_t* first;
    sample_block_t* last;
    unsigned long recording_start_ms;
    FILE* logfile;
} logger_state;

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

static bool buffer_sample(const recording_sample_t* sample) {
    if (!logger_state.last || logger_state.last->count == SAMPLES_PER_BLOCK) {
        sample_block_t* block = calloc(1, sizeof(*block));
        if (!block) return false;
        if (logger_state.last) {
            logger_state.last->next = block;
        } else {
            logger_state.first = block;
        }
        logger_state.last = block;
    }
    logger_state.last->samples[logger_state.last->count++] = *sample;
    return true;
}

static bool save_recording(void) {
    FILE* file = logger_state.logfile;
    bool ok = !ferror(file);
    while (logger_state.first) {
        sample_block_t* block = logger_state.first;
        for (size_t i = 0; ok && i < block->count; ++i) {
            ok = recording_csv_write_row(file, &block->samples[i]) >= 0;
        }
        logger_state.first = block->next;
        free(block);
    }
    logger_state.last = NULL;
    return ok && fflush(file) == 0 && fsync(fileno(file)) == 0;
}

// quiet: no message unless the recording could not be saved completely.
static bool close_recording(bool ok, bool quiet) {
    portENTER_CRITICAL(&marker_lock);
    marks_open = false;
    portEXIT_CRITICAL(&marker_lock);
    if (fclose(logger_state.logfile) != 0) ok = false;
    logger_state.logfile = NULL;
    // After the close: until then the file is not to be read by anyone else.
    portENTER_CRITICAL(&marker_lock);
    recording_name[0] = '\0';
    portEXIT_CRITICAL(&marker_lock);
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

void data_logger_init(void) {
    logger_state.logfile = NULL;
    logger_state.recording_start_ms = 0;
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
    if (logger_state.logfile) {
        data_logger_stop_recording();
    }
    auto_record_closed(&auto_record);

    if (!quiet) ui_toast_blocking("%s", _("Preapring recording..."));

    time_t now;
    struct tm timeinfo;
    char filename_date[32];
    time(&now);

    if (!localtime_r(&now, &timeinfo)) {
        ESP_LOGE(TAG, "Failed to obtain time");
        sniprintf(filename_date, 32, "%lld", (esp_timer_get_time() / 1000UL));
    } else {
        strftime(filename_date, 32, "%Y%m%d-%H%M%S", &timeinfo);
    }

    char* logfile_name = NULL;
    asiprintf(&logfile_name, "%s/log-%s.csv", eom_hal_get_sd_mount_point(), filename_date);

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
    logger_state.logfile = fopen(logfile_name, "w+");

    if (!logger_state.logfile) {
        ESP_LOGE(TAG, "Couldn't open logfile to save! (%s)", logfile_name);
        ui_toast("%s", _("Error opening logfile!"));
        portENTER_CRITICAL(&marker_lock);
        recording_name[0] = '\0';
        portEXIT_CRITICAL(&marker_lock);
    } else {
        logger_state.recording_start_ms = (esp_timer_get_time() / 1000UL);
        logger_state.last_save_ms = logger_state.recording_start_ms;

        fputs(RECORDING_CSV_HEADER, logger_state.logfile);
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
    if (!logger_state.logfile) return true;
    if (!quiet) ui_toast_blocking("%s", _("Stopping..."));
    ESP_LOGI(TAG, "Closing logfile.");
    return close_recording(save_recording(), quiet);
}

bool data_logger_finish_recording(void) {
    return finish_recording(false);
}

void data_logger_stop_recording(void) {
    data_logger_finish_recording();
}

bool data_logger_is_recording(void) {
    return logger_state.logfile != NULL;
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
        logger_state.logfile != NULL
    );

    if (action == AUTO_RECORD_START) {
        start_recording(true);
        auto_record_started(&auto_record, logger_state.logfile != NULL);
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
        if (logger_state.logfile) {
            // Already recording.
        } else if (!sd_present()) {
            result = RECORD_RESULT_NO_SD;
        } else {
            start_recording(true);
            if (!logger_state.logfile) result = RECORD_RESULT_OPEN_FAILED;
        }
    } else if (logger_state.logfile && !finish_recording(true)) {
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
    if (!logger_state.logfile && !Config.classic_serial) return;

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
    if (!logger_state.logfile) return;

    sample.elapsed_ms = tick_ms - logger_state.recording_start_ms;
    sample.pressure = orgasm_control_get_last_pressure();
    sample.markers = take_markers();
    if (!buffer_sample(&sample)) {
        ESP_LOGE(TAG, "Out of memory buffering recording");
        save_recording();
        close_recording(false, false);
        return;
    }

    if (tick_ms - logger_state.last_save_ms >= SAVE_INTERVAL_MS) {
        logger_state.last_save_ms = tick_ms;
        if (!save_recording()) close_recording(false, false);
    }
}
