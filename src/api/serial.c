/**
 * "serialCmd" (2.1.1): a few read-only commands of the device's console for WebSocket clients.
 *
 * The console was written for someone at the USB port, so nothing of it is reachable here unless
 * two things hold:
 *  - the owner has turned Remote Console on at the device (Config.remote_console_enabled, which
 *    cannot be changed over the network: config_schema_is_local_only);
 *  - the command is on the list in util/console_policy.c, a list of what is allowed. Commands
 *    that change something, the I2C bus commands and output to a file are not on it.
 *
 * The console's commands keep paths of PATH_MAX bytes on the stack, far more than the HTTP server
 * task has (4 KB). So a command runs in a task of its own, as the console's commands were meant
 * to, at the lowest priority: it never takes time from the control loop. This file waits for it,
 * for a limited time, and sends what it printed.
 */
#include "SDHelper.h"
#include "api/index.h"
#include "config.h"
#include "console.h"
#include "data_logger.h"
#include "eom-hal.h"
#include "esp_console.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "orgasm_control.h"
#include "system/websocket_handler.h"
#include "update_mode.h"
#include "util/console_policy.h"
#include "util/json_print.h"
#include "util/redact.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static const char* TAG = "api:serial";

// Most bytes of output in one reply. "config list" prints about 1.9 KB.
#define REMOTE_OUTPUT_MAX 3072
// Largest file "cat" is run on: it reads a file to its end, whatever becomes of the output.
#define REMOTE_FILE_MAX 32768
// Stack of the task a command runs in: what the console's own task is given.
#define REMOTE_STACK_BYTES 8192
// How long a reply waits for the command.
#define REMOTE_WAIT_MS 10000
// Free heap (as getState reports it) below which no command is started. A command holds its
// task's stack, its output and the console's own working memory for a moment: about 13 KB, and
// 22 KB for "config list". Devices with plugins and Bluetooth have had as little as 32 KB free;
// this is a diagnostic aid and must not be what runs the device out of memory.
#define REMOTE_MIN_FREE_HEAP 40960
// A card path here: the card's folder and a command line at its longest.
#define REMOTE_PATH_MAX (CONSOLE_REMOTE_LINE_MAX + 48)

typedef struct {
    console_t console; // holds a path of PATH_MAX bytes: on the heap with the rest, not on a stack
    char line[CONSOLE_REMOTE_LINE_MAX + 1];
    char* argv[ARGV_MAX];
    int argc;

    char* out; // REMOTE_OUTPUT_MAX + 1 bytes
    size_t len;
    bool truncated;

    bool is_file; // "cat": the output is a file's content
    bool binary;  // the output had control characters in it: not a text file

    bool no_memory;
    bool too_large;
    long file_size;
    command_err_t err;
    uint32_t stack_free;

    // Under job_lock. Whoever finds the other side gone frees the job.
    volatile bool finished; // the task is done with the job
    bool abandoned;         // the reply stopped waiting
} remote_job_t;

static portMUX_TYPE job_lock = portMUX_INITIALIZER_UNLOCKED;

// A command outlasted its reply and is still running: no other is started meanwhile.
static volatile bool left_running = false;

static command_err_t _fail(cJSON* response, const char* message, const char* code) {
    websocket_add_error(response, message, code);
    return CMD_FAIL;
}

// Where the console's output goes: the first REMOTE_OUTPUT_MAX bytes are kept. The console's
// commands do not look for write errors, so everything is taken and the rest is dropped.
static int _capture(void* cookie, const char* data, int n) {
    remote_job_t* job = (remote_job_t*)cookie;

    for (int i = 0; i < n; i++) {
        char c = console_printable(data[i]);
        if (c != data[i]) job->binary = true;

        if (job->len >= REMOTE_OUTPUT_MAX) {
            job->truncated = true;
        } else {
            job->out[job->len++] = c;
        }
    }

    return n;
}

static void _run(remote_job_t* job) {
    // "cat" would read a recording of megabytes to its end, a byte at a time.
    const char* file = console_policy_file_arg(job->argc, job->argv);
    if (file != NULL) {
        job->is_file = true;
        char path[REMOTE_PATH_MAX] = "";
        struct stat st;
        SDHelper_getRelativePath(path, sizeof(path) - 1, file, &job->console);
        if (stat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > REMOTE_FILE_MAX) {
            job->too_large = true;
            job->file_size = (long)st.st_size;
            return;
        }
    }

    FILE* out = funopen(job, NULL, _capture, NULL, NULL);
    if (out == NULL) {
        job->no_memory = true;
        return;
    }

    job->console.out = out;
    job->console.in = NULL;
    console_run_command(job->argc, job->argv, &job->console);
    fclose(out);
    job->err = job->console.err;
}

static void _free_job(remote_job_t* job) {
    free(job->out);
    free(job);
}

static void _task(void* arg) {
    remote_job_t* job = (remote_job_t*)arg;

    _run(job);
    job->stack_free = (uint32_t)uxTaskGetStackHighWaterMark(NULL);

    portENTER_CRITICAL(&job_lock);
    bool abandoned = job->abandoned;
    job->finished = true;
    portEXIT_CRITICAL(&job_lock);

    if (abandoned) {
        // Nobody waits for the job any more: it is this task's to free.
        _free_job(job);
        left_running = false;
        vTaskDelete(NULL);
        return;
    }

    // The waiting side deletes this task, which gives its stack back at once.
    vTaskSuspend(NULL);
    vTaskDelete(NULL);
}

// The command line as it may be sent: 1 to CONSOLE_REMOTE_LINE_MAX bytes, no control characters
// (the console reads one line; a line break has no meaning in it).
static bool _valid_line(const char* line) {
    size_t len = strlen(line);
    if (len == 0 || len > CONSOLE_REMOTE_LINE_MAX) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)line[i];
        if (c < 0x20 || c == 0x7F) return false;
    }
    return true;
}

/**
 * {"serialCmd": {"cmd": "ls plugins"}}: run one console command and reply with what it printed:
 * {"text": "...", "exit": 0, "stackFree": 5000} and "truncated": true if the output was cut.
 */
static command_err_t cmd_serial_cmd(cJSON* command, cJSON* response, websocket_client_t* client) {
    // First of all, and before anything of the request is looked at.
    if (!Config.remote_console_enabled) {
        return _fail(
            response,
            "Remote Console is off: Networking > Remote Console on the device",
            "remote_console_off"
        );
    }

    cJSON* cmd = cJSON_IsObject(command) ? cJSON_GetObjectItem(command, "cmd") : NULL;
    if (!cJSON_IsString(cmd) || cmd->valuestring == NULL || !_valid_line(cmd->valuestring)) {
        return CMD_ARG_ERR;
    }

    if (update_mode_active()) return _fail(response, "Not during a firmware update", "updating");
    if (left_running) return _fail(response, "The last command is still running", "busy");

    // Split into words exactly as the console does, and judge the words that will run.
    char line[CONSOLE_REMOTE_LINE_MAX + 1];
    char* argv[ARGV_MAX];
    memset(line, 0, sizeof(line));
    strlcpy(line, cmd->valuestring, sizeof(line));
    int argc = (int)esp_console_split_argv(line, argv, ARGV_MAX);

    if (argc >= ARGV_MAX - 1) {
        // The console drops what follows its last word slot: refuse rather than run a part.
        websocket_add_error(response, "Too many words", "invalid_argument");
        return CMD_ARG_ERR;
    }

    console_verdict_t verdict = console_policy_check(argc, argv);
    if (verdict != CONSOLE_ALLOWED) {
        char message[176];
        snprintf(
            message,
            sizeof(message),
            "%s. Allowed: %s",
            console_policy_reason(verdict),
            CONSOLE_POLICY_ALLOWED
        );
        return _fail(response, message, "not_allowed");
    }

    if (console_policy_uses_card(argc, argv) && eom_hal_get_sd_size_bytes() <= 0) {
        return _fail(response, "No SD card", "no_sd");
    }

    // Reading a file keeps the card busy: like logGet, not while a session or a recording runs.
    if (console_policy_file_arg(argc, argv) != NULL) {
        if (orgasm_control_get_output_mode() != OC_MANUAL_CONTROL ||
            eom_hal_get_motor_speed() > 0) {
            return _fail(
                response,
                "Not while automatic or plugin mode is running or the motor is on",
                "session_active"
            );
        }
        // Also while a stopped recording is still being saved.
        if (data_logger_file_open()) {
            return _fail(response, "Not while a recording is running", "recording_active");
        }
    }

    size_t free_heap = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (free_heap < REMOTE_MIN_FREE_HEAP) {
        bool added = cJSON_AddNumberToObject(response, "freeHeap", (double)free_heap) != NULL &&
                     cJSON_AddNumberToObject(response, "minFreeHeap", REMOTE_MIN_FREE_HEAP) != NULL;
        if (!added) return _fail(response, "Out of memory", "no_memory");
        return _fail(response, "Not enough free memory to run a command", "low_memory");
    }

    remote_job_t* job = calloc(1, sizeof(remote_job_t));
    if (job == NULL) return _fail(response, "Out of memory", "no_memory");

    job->out = malloc(REMOTE_OUTPUT_MAX + 1);
    if (job->out == NULL) {
        free(job);
        return _fail(response, "Out of memory", "no_memory");
    }

    // The words as they were judged, moved with the line they point into.
    memcpy(job->line, line, sizeof(job->line));
    job->argc = argc;
    for (int i = 0; i < argc; i++) {
        job->argv[i] = job->line + (argv[i] - line);
    }

    // Every command starts in the card's folder: nothing is kept between commands.
    const char* mount = eom_hal_get_sd_mount_point();
    strlcpy(job->console.cwd, mount != NULL ? mount : "/", sizeof(job->console.cwd));

    // The command's name is one of the list here; its arguments are not logged.
    ESP_LOGI(TAG, "serialCmd: %s", job->argv[0]);

    TaskHandle_t task = NULL;
    if (xTaskCreate(_task, "REMOTECMD", REMOTE_STACK_BYTES, job, tskIDLE_PRIORITY, &task) !=
        pdPASS) {
        _free_job(job);
        return _fail(response, "Out of memory", "no_memory");
    }

    TickType_t start = xTaskGetTickCount();
    while (!job->finished && (xTaskGetTickCount() - start) < pdMS_TO_TICKS(REMOTE_WAIT_MS)) {
        vTaskDelay(1);
    }

    portENTER_CRITICAL(&job_lock);
    bool finished = job->finished;
    if (!finished) {
        job->abandoned = true;
        left_running = true;
    }
    portEXIT_CRITICAL(&job_lock);

    if (!finished) {
        // The task still uses the job, and frees it when it ends.
        ESP_LOGW(TAG, "serialCmd: no result after %d ms", REMOTE_WAIT_MS);
        return _fail(response, "The command took too long", "timeout");
    }

    vTaskDelete(task);

    if (job->no_memory) {
        _free_job(job);
        return _fail(response, "Out of memory", "no_memory");
    }

    if (job->too_large) {
        bool added = cJSON_AddNumberToObject(response, "size", (double)job->file_size) != NULL &&
                     cJSON_AddNumberToObject(response, "maxSize", REMOTE_FILE_MAX) != NULL;
        _free_job(job);
        if (!added) return _fail(response, "Out of memory", "no_memory");
        return _fail(response, "File too large to print (recordings: logGet)", "too_large");
    }

    // A file is sent only as text, and never one with a private key in it: the HTTPS server's
    // key is a file on the card (ssl_prvtkey_path), in either form. Key material follows the
    // armour line, so a key cut off by the output limit is caught as well.
    job->out[job->len] = '\0';
    if (job->is_file && (job->binary || console_holds_private_key(job->out))) {
        bool binary = job->binary;
        _free_job(job);
        return binary ? _fail(response, "Not a text file", "binary_file")
                      : _fail(response, "This file holds a private key", "private_key");
    }

    // The text is the job's buffer itself, handed to the reply below.
    char* text = job->out;
    bool truncated = job->truncated;
    command_err_t err = job->err;
    uint32_t stack_free = job->stack_free;
    free(job);

    // The Wi-Fi password never leaves the device: "config list", "config get wifi_key" and a
    // config file on the card all hold it. Then make the bytes valid text for a JSON string.
    redact_console_output(text, Config.wifi_key, truncated);
    console_sanitize_utf8(text);

    // A reply that lost a field to a failed allocation must not pass for a whole one.
    bool added = cJSON_AddNumberToObject(response, "exit", (double)err) != NULL &&
                 cJSON_AddNumberToObject(response, "stackFree", (double)stack_free) != NULL &&
                 (!truncated || cJSON_AddTrueToObject(response, "truncated") != NULL);

    if (!added) {
        free(text);
    } else if (json_add_owned(response, "text", text, false)) {
        return CMD_OK;
    }

    return _fail(response, "Out of memory", "no_memory");
}

static const websocket_command_t cmd_serial_cmd_s = {
    .command = "serialCmd",
    .func = &cmd_serial_cmd,
};

void api_register_serial(void) {
    websocket_register_command(&cmd_serial_cmd_s);
}
