#include "data_logger.h"
#include "api/broadcast.h"
#include "config.h"
#include "eom-hal.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "orgasm_control.h"
#include "orgasm_detection.h"
#include "system/event_manager.h"
#include "ui/toast.h"
#include "ui/ui.h"
#include "util/i18n.h"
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
    // The current recording was started by record_auto_sessions, so the session end stops it.
    bool auto_started;
} logger_state;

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

static bool close_recording(bool ok) {
    portENTER_CRITICAL(&marker_lock);
    marks_open = false;
    portEXIT_CRITICAL(&marker_lock);
    if (fclose(logger_state.logfile) != 0) ok = false;
    logger_state.logfile = NULL;
    logger_state.auto_started = false;
    ui_set_icon(UI_ICON_RECORD, -1);
    if (ok) {
        ui_toast("%s", _("Recording stopped."));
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
    logger_state.auto_started = false;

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
    logger_state.logfile = fopen(logfile_name, "w+");

    if (!logger_state.logfile) {
        ESP_LOGE(TAG, "Couldn't open logfile to save! (%s)", logfile_name);
        ui_toast("%s", _("Error opening logfile!"));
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

bool data_logger_finish_recording(void) {
    logger_state.auto_started = false;
    if (!logger_state.logfile) return true;
    ui_toast_blocking("%s", _("Stopping..."));
    ESP_LOGI(TAG, "Closing logfile.");
    return close_recording(save_recording());
}

void data_logger_stop_recording(void) {
    data_logger_finish_recording();
}

bool data_logger_is_recording(void) {
    return logger_state.logfile != NULL;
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
 * record_auto_sessions: start a recording when automatic mode starts from manual, and stop it on
 * the return to manual, but only a recording started this way. Plugin control alone never starts
 * one (a plugin may take control briefly, for a pulse), but a session that moves between
 * automatic and plugin control keeps its recording. This runs on the control task, from
 * data_logger_tick, because the logger has no lock: mode changes also come from the WebSocket and
 * plugin tasks. Acts only on a change of mode, so a missing SD card gives one error toast per
 * session, not one per tick.
 */
static void auto_record_tick(void) {
    static int session_mode = -1;
    int mode = orgasm_control_get_output_mode();
    if (session_mode < 0) {
        // First tick after boot: a session already running is not a session start.
        session_mode = mode;
        return;
    }
    int prev = session_mode;
    session_mode = mode;
    if (mode == prev) return;

    if (prev == OC_MANUAL_CONTROL && mode == OC_AUTOMAITC_CONTROL) {
        if (Config.record_auto_sessions && !logger_state.logfile) {
            start_recording(true);
            logger_state.auto_started = (logger_state.logfile != NULL);
        }
    } else if (mode == OC_MANUAL_CONTROL) {
        if (logger_state.auto_started) data_logger_finish_recording();
    }
}

void data_logger_tick(unsigned long tick_ms) {
    auto_record_tick();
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
        close_recording(false);
        return;
    }

    if (tick_ms - logger_state.last_save_ms >= SAVE_INTERVAL_MS) {
        logger_state.last_save_ms = tick_ms;
        if (!save_recording()) close_recording(false);
    }
}
