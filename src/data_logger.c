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
#include <errno.h>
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
    // The open (stat, fopen: FATFS keeps long names on the heap, CONFIG_FATFS_LFN_HEAP), then
    // fprintf (integers only) and the FAT/SD-over-SPI write path. 4096 left 1472 bytes unused on
    // a card that worked; a card error adds an ESP_LOGE (a second full vfprintf: NEWLIB_NANO_FORMAT
    // is off) inside sdspi, nested under the writer's own fprintf, so this has 2 KB more. Taken
    // from the heap only while a recording is open. recordingStop reports the margin measured on
    // the device (writerStackFree), getState the least since power-on (recordingWriterStackMin).
    WRITER_STACK_BYTES = 6144,
    // data_logger_request: how long a stop waits on the WebSocket task for the writer to finish
    // saving, at most, before it replies "saving", and a start for it to open the file before it
    // replies "starting". The control task never waits for the writer.
    WRITER_REPLY_WAIT_MS = 1000,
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
 * The writer task of the open recording: it chooses the file's name, opens it and writes the
 * header, then is the only one that writes to it, until it closes it. The control task only pushes
 * rows into the ring, from the start on: rows wait there while the file is being opened. The
 * writer holds sd_display_bus while it uses the card, so a slow, failing or missing card never
 * holds up the main loop.
 *
 * `task` is non-NULL from the start until the writer has closed the file (or found it could not
 * open it) and freed the ring (under marker_lock). The control task sets `ring` and `when` before
 * the writer starts. The writer frees the ring only after `stop`: until then the control task may
 * push into it, also after a failed open.
 */
static struct {
    TaskHandle_t task;
    sample_ring_t ring;
    // What names the file: the start's local time if the clock was set, else the start's number
    // and the seconds since it. Taken when the recording starts, not when the writer gets to it.
    struct {
        bool local_valid;
        struct tm local;
        uint32_t boot;
        uint32_t uptime_s;
    } when;
    // Set by the control task after its last push, then the writer is woken.
    bool stop;
    // Under marker_lock, set by the writer: a write to the card failed.
    bool failed;
    // Under marker_lock: number of this writer's recording (writer_seq when it started).
    uint32_t seq;
} writer;

// Under marker_lock, set by each writer once it has tried to open its file: the result, for the
// control task (opening_tick) and for whoever waits on a start (data_logger_request).
static struct {
    uint32_t seq; // number of the recording; 0 before the first
    bool ok;      // the file is open and has its header
    char name[48];
} last_open;

// Under marker_lock: least free stack any writer has had since power-on, in bytes; 0 before the
// first writer ran. Each writer updates it as it goes, so a writer stuck on the card still counts.
static uint32_t writer_stack_min;

// Under marker_lock: number of the last writer started, 0 before the first.
static uint32_t writer_seq;

// Under marker_lock, set by each writer as it ends. Kept apart from `writer`, which the next
// start resets, so that whoever waits on a stop reads the result of that recording.
static struct {
    uint32_t seq;        // number of the recording; 0 before the first closed
    bool saved;          // every row reached the card and the file closed
    bool opened;         // the file was opened; if not, nothing was written
    uint32_t stack_free; // least free stack the writer had, in bytes
} last_closed;

// Under marker_lock: rows lost because the writer fell behind, in the last stopped recording.
// Final at the stop: only the control task pushes rows, and it stops before it tells the writer.
static uint32_t last_dropped;

// The control task's side of a stop: the writer finishes on its own, and closing_tick reports
// its result (toast and log) when it has ended.
static struct {
    bool pending;
    uint32_t seq;
    // No message if it was saved.
    bool quiet;
    // The failure was shown already (a write failed while recording).
    bool failure_shown;
} closing;

// The control task's side of a start: the writer opens the file on its own, and opening_tick
// reports the result when it has.
static struct {
    bool pending;
    uint32_t seq;
    // No "Recording started" message.
    bool quiet;
} opening;

// Under marker_lock: start and stop requests from other tasks (data_logger_request).
static record_request_t record_request = RECORD_REQUEST_INIT;
// Under marker_lock, set with each report: what the request did, for data_logger_request.
static struct {
    char name[48];       // the recording it opened or stopped; "" if none
    uint32_t closed_seq; // the recording it stopped, 0 if none
    uint32_t opened_seq; // the recording it started, 0 if none
    uint32_t dropped;    // that recording's dropped rows
} request_out;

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

// On the writer: note how much stack it has never used, for data_logger_get_writer_stack_min.
static uint32_t note_stack(void) {
    uint32_t stack_free = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
    portENTER_CRITICAL(&marker_lock);
    if (writer_stack_min == 0 || stack_free < writer_stack_min) writer_stack_min = stack_free;
    portEXIT_CRITICAL(&marker_lock);
    return stack_free;
}

/**
 * On the writer, holding the bus: choose the name, open the file and write the header. NULL, with
 * the reason logged, if any of it fails.
 *
 * Named by the local time once the clock is set (SNTP or WebSocket setTime), before that by the
 * start's number and the seconds since it, never 1970. A name already on the card gets "-1" to
 * "-9": "w+" below would empty that file (the same second twice, the hour that repeats when summer
 * time ends, a clock set back).
 */
static FILE* writer_open(void) {
    const struct tm* local = writer.when.local_valid ? &writer.when.local : NULL;
    char* logfile_name = NULL;
    char name_buf[TRANSFER_LOG_NAME_MAX + 1];
    struct stat st;
    wall_clock_name_state_t state = WALL_CLOCK_NAME_TAKEN;

    for (unsigned attempt = 0; attempt <= 9; attempt++) {
        free(logfile_name);
        logfile_name = NULL;
        if (!wall_clock_recording_name(
                name_buf, sizeof(name_buf), local, writer.when.boot, writer.when.uptime_s, attempt
            )) {
            break;
        }
        asiprintf(&logfile_name, "%s/%s", eom_hal_get_sd_mount_point(), name_buf);
        if (logfile_name == NULL) break;
        // errno read at once: nothing in between may set it.
        int result = stat(logfile_name, &st);
        state = wall_clock_name_state(result, result != 0 ? errno : 0);
        if (state != WALL_CLOCK_NAME_TAKEN) break;
    }
    if (logfile_name != NULL && state != WALL_CLOCK_NAME_FREE) {
        if (state == WALL_CLOCK_NAME_TAKEN) {
            ESP_LOGE(TAG, "Every name for this recording is taken: %s", logfile_name);
        } else {
            ESP_LOGE(TAG, "Cannot tell whether %s is free: the card failed", logfile_name);
        }
        free(logfile_name);
        logfile_name = NULL;
    }
    if (!logfile_name) {
        ESP_LOGE(TAG, "Logfile filename buffer issues.");
        return NULL;
    }

    ESP_LOGI(TAG, "Opening logfile: %s", logfile_name);
    // Named before it is opened, so that nobody else reads a file this is about to write.
    const char* name = strrchr(logfile_name, '/');
    portENTER_CRITICAL(&marker_lock);
    strlcpy(recording_name, name ? name + 1 : logfile_name, sizeof(recording_name));
    portEXIT_CRITICAL(&marker_lock);

    FILE* file = fopen(logfile_name, "w+");
    if (file != NULL && fputs(RECORDING_CSV_HEADER, file) < 0) {
        fclose(file);
        remove(logfile_name);
        file = NULL;
    }
    if (!file) {
        ESP_LOGE(TAG, "Couldn't open logfile to save! (%s)", logfile_name);
        portENTER_CRITICAL(&marker_lock);
        recording_name[0] = '\0';
        portEXIT_CRITICAL(&marker_lock);
    }
    free(logfile_name);
    return file;
}

static void writer_task(void* arg) {
    sd_display_bus_lock_for_card();
    FILE* file = writer_open();
    sd_display_bus_unlock_card();
    bool ok = file != NULL;

    portENTER_CRITICAL(&marker_lock);
    last_open.seq = writer.seq;
    last_open.ok = ok;
    strlcpy(last_open.name, ok ? recording_name : "", sizeof(last_open.name));
    portEXIT_CRITICAL(&marker_lock);
    note_stack();

    int64_t last_sync_us = esp_timer_get_time();
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(WRITER_WAKE_MS));
        // Before the rows are taken: every row the control task pushed before it set stop is
        // then in the ring.
        bool stopping = __atomic_load_n(&writer.stop, __ATOMIC_ACQUIRE);

        // Not opened: nothing to write, but the ring stays until the control task has let go of
        // it (opening_tick closes the recording, then sets stop).
        if (file != NULL) {
            sd_display_bus_lock_for_card();
            sample_ring_write_csv(&writer.ring, file, &ok);
            int64_t now_us = esp_timer_get_time();
            if (stopping || now_us - last_sync_us >= SAVE_INTERVAL_MS * 1000LL) {
                last_sync_us = now_us;
                if (ok) ok = fflush(file) == 0 && fsync(fileno(file)) == 0;
            }
            if (stopping && fclose(file) != 0) ok = false;
            sd_display_bus_unlock_card();

            if (!ok) {
                portENTER_CRITICAL(&marker_lock);
                writer.failed = true;
                portEXIT_CRITICAL(&marker_lock);
            }
        }
        note_stack();
        if (stopping) break;
    }

    free(writer.ring.rows);
    uint32_t stack_free = note_stack();
    portENTER_CRITICAL(&marker_lock);
    last_closed.seq = writer.seq;
    last_closed.saved = ok;
    last_closed.opened = file != NULL;
    last_closed.stack_free = stack_free;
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

/**
 * Whether the writer of recording `seq` has ended; if so, `saved`, `opened` and `stack_free` are
 * its own. Writers run one at a time, so a later number closed means this one ended too (its
 * figures are then gone: `saved` and `opened` read true and `stack_free` 0).
 */
static bool
writer_closed_opened(uint32_t seq, bool* saved, bool* opened, uint32_t* stack_free) {
    portENTER_CRITICAL(&marker_lock);
    bool ended = (int32_t)(last_closed.seq - seq) >= 0;
    bool own = last_closed.seq == seq;
    *saved = !own || last_closed.saved;
    *opened = !own || last_closed.opened;
    *stack_free = own ? last_closed.stack_free : 0;
    portEXIT_CRITICAL(&marker_lock);
    return ended;
}

static bool writer_closed(uint32_t seq, bool* saved, uint32_t* stack_free) {
    bool opened;
    return writer_closed_opened(seq, saved, &opened, stack_free);
}

// Start a writer task for a new recording (writer.when set). It opens the file itself. False if it
// cannot start.
static bool writer_start(void) {
    recording_sample_t* rows = malloc(WRITER_RING_ROWS * sizeof(*rows));
    if (!rows) return false;
    sample_ring_init(&writer.ring, rows, WRITER_RING_ROWS);
    writer.stop = false;
    portENTER_CRITICAL(&marker_lock);
    writer.failed = false;
    if (++writer_seq == 0) ++writer_seq; // 0 means none
    writer.seq = writer_seq;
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
        return false;
    }
    // The handle is stored before the task can run, but writer.task is read under the lock.
    portENTER_CRITICAL(&marker_lock);
    writer.task = task;
    portEXIT_CRITICAL(&marker_lock);
    return true;
}

/**
 * Tell the writer to finish: it writes what is left, saves, closes the file and ends on its own.
 * Never waits for it: a slow or pulled card must not hold up the control task. Returns the number
 * of the recording, 0 if no writer runs.
 */
static uint32_t writer_stop(void) {
    portENTER_CRITICAL(&marker_lock);
    TaskHandle_t task = writer.task;
    uint32_t seq = writer.seq;
    if (task != NULL) last_dropped = sample_ring_dropped(&writer.ring);
    portEXIT_CRITICAL(&marker_lock);
    if (task == NULL) return 0;

    // After the last push, so the writer sees every row.
    __atomic_store_n(&writer.stop, true, __ATOMIC_RELEASE);
    xTaskNotifyGive(task);
    return seq;
}

/**
 * Close the open recording: from here on it is not recording (no rows, no marks, the record icon
 * goes out) while its writer saves and closes the file. closing_tick reports the result.
 *
 * quiet: no message unless the recording could not be saved completely. failure_shown: the error
 * message is up already. Returns the number of the recording, 0 if none was open.
 */
static uint32_t close_recording(bool quiet, bool failure_shown) {
    portENTER_CRITICAL(&marker_lock);
    marks_open = false;
    portEXIT_CRITICAL(&marker_lock);
    logger_state.active = false;
    uint32_t seq = writer_stop();
    auto_record_closed(&auto_record);
    ui_set_icon(UI_ICON_RECORD, -1);
    // Stopped before the file was open: the stop's message replaces "Preparing recording...",
    // which would otherwise stay up.
    if (opening.pending && !opening.quiet) quiet = false;
    opening.pending = false;
    closing.pending = seq != 0;
    closing.seq = seq;
    closing.quiet = quiet;
    closing.failure_shown = failure_shown;
    return seq;
}

// On the control task, every step: once the writer of a stopped recording has ended, log and show
// how it went.
static void closing_tick(void) {
    bool saved, opened;
    uint32_t stack_free;
    if (!closing.pending || !writer_closed_opened(closing.seq, &saved, &opened, &stack_free)) {
        return;
    }
    closing.pending = false;

    portENTER_CRITICAL(&marker_lock);
    uint32_t dropped = last_dropped;
    uint32_t stack_min = writer_stack_min;
    portEXIT_CRITICAL(&marker_lock);
    if (dropped && opened) {
        ESP_LOGW(TAG, "%u rows dropped: the card fell behind", (unsigned)dropped);
    }

    if (saved) {
        ESP_LOGI(TAG, "Writer stack: %u bytes never used", (unsigned)stack_free);
        if (!closing.quiet) ui_toast("%s", _("Recording stopped."));
    } else if (!opened) {
        // Stopped before the writer found it could not open the file (the writer logged why).
        ESP_LOGE(
            TAG, "The recording file could not be opened; writer stack: %u bytes never used",
            (unsigned)stack_free
        );
        if (!closing.failure_shown) ui_toast("%s", _("Error opening logfile!"));
    } else {
        // The margin on the card's error path (sdspi logs under the writer's own fprintf).
        ESP_LOGE(
            TAG,
            "Failed to save complete recording; writer stack: %u bytes never used (%u least since "
            "power-on)",
            (unsigned)stack_free, (unsigned)stack_min
        );
        if (!closing.failure_shown) ui_toast("%s", _("Recording save error!"));
    }
}

void data_logger_closing_poll(void) {
    closing_tick();
}

// On the control task, every step: once the writer of the running recording has tried to open its
// file, show that it started, or close it and show that it could not.
static void opening_tick(void) {
    if (!opening.pending) return;
    char name[sizeof(last_open.name)];
    portENTER_CRITICAL(&marker_lock);
    bool known = last_open.seq == opening.seq;
    bool ok = last_open.ok;
    strlcpy(name, last_open.name, sizeof(name));
    portEXIT_CRITICAL(&marker_lock);
    if (!known) return;
    opening.pending = false;

    if (ok) {
        if (!opening.quiet) ui_toast(_("Recording started:\n%s"), name);
    } else {
        // Shown also after a quiet start, as when the file was opened here. The writer logged why.
        ui_toast("%s", _("Error opening logfile!"));
        close_recording(true, true);
    }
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
    // Already recording: a stop could not finish in time for a new start (see below).
    if (logger_state.active) return;
    auto_record_closed(&auto_record);

    // The writer of the last recording may have ended since the last step: report it first, so
    // that its result is not mistaken for the next one's.
    closing_tick();
    // The last recording's writer still has its file open (a slow card). Refused at once: the
    // control task never waits for the card.
    if (writer_running()) {
        ESP_LOGE(TAG, "The last recording is still being saved");
        // A quiet start (record_auto_sessions) shows nothing: the message would take the next
        // button press, which may be the stop button.
        if (!quiet) ui_toast("%s", _("Still saving the last recording."));
        return;
    }

    // Not blocking (not dismissable) any more: the file is opened in the background, and a card
    // that hangs must not leave a message up that only a stop button gets past.
    if (!quiet) ui_toast("%s", _("Preapring recording..."));

    // The name comes from now; the writer chooses it, opens the file and writes the header, all
    // on the card, which may be slow or fail. Rows wait in its ring meanwhile.
    time_t now = time(NULL);
    writer.when.local_valid =
        wall_clock_epoch_valid((int64_t)now) && localtime_r(&now, &writer.when.local) != NULL;
    writer.when.boot = boot_number;
    writer.when.uptime_s = (uint32_t)(esp_timer_get_time() / 1000000);

    if (!writer_start()) {
        ESP_LOGE(TAG, "Couldn't start the recording's writer (low memory)");
        ui_toast("%s", _("Error opening logfile!"));
        return;
    }

    logger_state.recording_start_ms = (esp_timer_get_time() / 1000UL);
    logger_state.active = true;
    opening.pending = true;
    opening.seq = writer.seq;
    opening.quiet = quiet;

    // Drop markers from before this recording; the first row names the current mode.
    uint16_t first_marker = mode_marker(orgasm_control_get_output_mode());
    portENTER_CRITICAL(&marker_lock);
    pending_markers = first_marker;
    marks_open = true;
    portEXIT_CRITICAL(&marker_lock);

    ui_set_icon(UI_ICON_RECORD, RECORD_ICON_RECORDING);
}

void data_logger_start_recording(void) {
    start_recording(false);
}

// quiet: the end of a post-roll. It comes minutes after the session, when nobody expects a
// message, and a message takes the next button press (which may be the stop button) and holds
// the knob until then. The record icon going out shows it.
// Returns the number of the recording stopped, 0 if none was open.
static uint32_t finish_recording(bool quiet) {
    auto_record_closed(&auto_record);
    if (!logger_state.active) return 0;
    ESP_LOGI(TAG, "Closing logfile.");
    return close_recording(quiet, false);
}

void data_logger_stop_recording(void) {
    finish_recording(false);
}

bool data_logger_is_recording(void) {
    return logger_state.active;
}

bool data_logger_get_recording_elapsed_ms(uint32_t* out) {
    // Two aligned 32-bit reads: the start is set before active, and only the control task sets
    // either.
    bool active = logger_state.active;
    uint32_t start_ms = (uint32_t)logger_state.recording_start_ms;
    *out = active ? (uint32_t)(esp_timer_get_time() / 1000) - start_ms : 0;
    return active;
}

bool data_logger_file_open(void) {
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
    uint32_t stack_free = last_closed.stack_free;
    portEXIT_CRITICAL(&marker_lock);
    return stack_free;
}

uint32_t data_logger_get_writer_stack_min(void) {
    portENTER_CRITICAL(&marker_lock);
    uint32_t stack_min = writer_stack_min;
    portEXIT_CRITICAL(&marker_lock);
    return stack_min;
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
 * nothing. Never waits for the card's writer: a stop only tells it to finish.
 */
static void request_tick(void) {
    portENTER_CRITICAL(&marker_lock);
    record_request_action_t action = record_request_take(&record_request);
    portEXIT_CRITICAL(&marker_lock);
    if (action == RECORD_REQUEST_NONE) return;

    record_result_t result = RECORD_RESULT_OK;
    uint32_t closed_seq = 0, opened_seq = 0;
    char name[sizeof(request_out.name)];
    // A stop names the recording it closes; the name goes when the writer has closed it.
    data_logger_get_recording_name(name, sizeof(name));

    if (action == RECORD_REQUEST_START) {
        if (logger_state.active) {
            // Already recording. One whose file is still being opened has no name yet: the
            // requester waits for the open as for its own start, and replies "starting" if it
            // takes too long, never OK without a name.
            if (opening.pending) opened_seq = opening.seq;
        } else if (!sd_present()) {
            result = RECORD_RESULT_NO_SD;
        } else if (writer_running()) {
            result = RECORD_RESULT_SAVING;
        } else {
            start_recording(true);
            if (!logger_state.active) {
                result = RECORD_RESULT_OPEN_FAILED;
            } else if (opening.pending) {
                opened_seq = opening.seq;
            }
        }
        data_logger_get_recording_name(name, sizeof(name));
        if (!logger_state.active) name[0] = '\0';
    } else if (logger_state.active) {
        closed_seq = finish_recording(true);
    } else {
        // Nothing open; a name is that of a recording still being saved, not closed by this.
        name[0] = '\0';
    }

    portENTER_CRITICAL(&marker_lock);
    record_request_report(&record_request, result);
    strlcpy(request_out.name, name, sizeof(request_out.name));
    request_out.closed_seq = closed_seq;
    request_out.opened_seq = opened_seq;
    request_out.dropped = last_dropped;
    portEXIT_CRITICAL(&marker_lock);
}

static data_logger_result_t to_result(record_result_t result) {
    switch (result) {
    case RECORD_RESULT_OK: return DATA_LOGGER_OK;
    case RECORD_RESULT_NO_SD: return DATA_LOGGER_NO_SD;
    case RECORD_RESULT_OPEN_FAILED: return DATA_LOGGER_OPEN_FAILED;
    case RECORD_RESULT_SAVE_FAILED: return DATA_LOGGER_SAVE_FAILED;
    case RECORD_RESULT_SAVING: return DATA_LOGGER_SAVING;
    }
    return DATA_LOGGER_OPEN_FAILED;
}

data_logger_result_t
data_logger_request(bool start, uint32_t timeout_ms, data_logger_reply_t* reply) {
    memset(reply, 0, sizeof(*reply));
    if (start && !sd_present()) return DATA_LOGGER_NO_SD;
    // Refused at once, without a trip to the control task.
    if (start && !logger_state.active && writer_running()) return DATA_LOGGER_SAVING;

    portENTER_CRITICAL(&marker_lock);
    uint32_t id =
        record_request_post(&record_request, start ? RECORD_REQUEST_START : RECORD_REQUEST_STOP);
    portEXIT_CRITICAL(&marker_lock);

    TickType_t begin = xTaskGetTickCount();
    TickType_t limit = pdMS_TO_TICKS(timeout_ms);
    record_result_t result;
    uint32_t closed_seq = 0, opened_seq = 0;
    for (;;) {
        portENTER_CRITICAL(&marker_lock);
        bool done = record_request_done(&record_request, id, &result);
        if (done) {
            strlcpy(reply->name, request_out.name, sizeof(reply->name));
            closed_seq = request_out.closed_seq;
            opened_seq = request_out.opened_seq;
            reply->dropped = request_out.dropped;
        }
        portEXIT_CRITICAL(&marker_lock);
        if (done) break;

        // An update that the control task starts waits for this command to end. Withdrawn, so
        // that it does not run later, after the requester has given up (a start would reopen a
        // recording the update closed). One the control task has taken already ends shortly.
        if (update_mode_active() || xTaskGetTickCount() - begin >= limit) {
            portENTER_CRITICAL(&marker_lock);
            record_request_withdraw(&record_request, id);
            portEXIT_CRITICAL(&marker_lock);
            return DATA_LOGGER_TIMEOUT;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    // The time left for waiting on the writer: what is left of the timeout, at most
    // WRITER_REPLY_WAIT_MS.
    TickType_t waited = xTaskGetTickCount() - begin;
    TickType_t wait = waited < limit ? limit - waited : 0;
    if (wait > pdMS_TO_TICKS(WRITER_REPLY_WAIT_MS)) wait = pdMS_TO_TICKS(WRITER_REPLY_WAIT_MS);
    TickType_t wait_begin = xTaskGetTickCount();

    if (start && opened_seq != 0) {
        // A start: the writer opens the file. Wait a little for it, as for a stop's save. The
        // name the control task saw may be one the writer chose but has not opened yet: only the
        // writer's result names the recording.
        reply->name[0] = '\0';
        for (;;) {
            portENTER_CRITICAL(&marker_lock);
            bool known = (int32_t)(last_open.seq - opened_seq) >= 0;
            bool own = last_open.seq == opened_seq;
            bool ok = !own || last_open.ok;
            if (own && ok) strlcpy(reply->name, last_open.name, sizeof(reply->name));
            portEXIT_CRITICAL(&marker_lock);
            if (known) return ok ? DATA_LOGGER_OK : DATA_LOGGER_OPEN_FAILED;
            if (xTaskGetTickCount() - wait_begin >= wait) {
                reply->starting = true;
                return DATA_LOGGER_OK;
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
    if (start || closed_seq == 0) return to_result(result);

    // A stop: the writer saves and closes the file after the control task has let go of it. Wait
    // a little for it here, on the requester's task, within what is left of the timeout.
    reply->closed = true;
    bool saved;
    while (!writer_closed(closed_seq, &saved, &reply->writer_stack_free)) {
        if (xTaskGetTickCount() - wait_begin >= wait) {
            reply->saving = true;
            return DATA_LOGGER_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return saved ? DATA_LOGGER_OK : DATA_LOGGER_SAVE_FAILED;
}

void data_logger_tick(unsigned long tick_ms) {
    closing_tick();
    opening_tick();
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
        ui_toast("%s", _("Recording save error!"));
        close_recording(false, true);
        return;
    }

    sample.elapsed_ms = recording_csv_elapsed_ms(&logger_state.recording_start_ms, tick_ms);
    sample.pressure = orgasm_control_get_last_pressure();
    sample.markers = take_markers();
    // A full ring drops this row; its events and marks go into the next one.
    if (!sample_ring_push(&writer.ring, &sample)) add_markers(sample.markers);
}
