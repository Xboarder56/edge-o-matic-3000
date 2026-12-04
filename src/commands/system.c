#include "commands/index.h"
#include "config.h"
#include "console.h"
#include "eom-hal.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ui/screenshot.h"
#include <stdlib.h>

static command_err_t cmd_system_restart(int argc, char** argv, console_t* console) {
    if (argc != 0) {
        return CMD_ARG_ERR;
    }
    fprintf(console->out, "Device going down for restart, like, NOW!\n");
    fflush(stdout);
    // A settings save still running ends first, and no other starts and is cut short.
    config_flush_for_restart(2000);
    esp_restart();

    return CMD_OK;
}

static const command_t cmd_system_restart_s = {
    .command = "restart",
    .help = "Restart your device",
    .alias = '\0',
    .func = &cmd_system_restart,
    .subcommands = { NULL },
};

static command_err_t cmd_system_time(int argc, char** argv, console_t* console) {
    if (argc != 0) {
        return CMD_ARG_ERR;
    }
    time_t now;
    time(&now);
    fprintf(console->out, "Time: %s", ctime(&now));
    return CMD_OK;
}

static const command_t cmd_system_time_s = {
    .command = "time",
    .help = "Get system time",
    .alias = '\0',
    .func = &cmd_system_time,
    .subcommands = { NULL },
};

static command_err_t cmd_system_color(int argc, char** argv, console_t* console) {
    if (argc == 3) {
        eom_hal_color_t color = {
            .r = atoi(argv[0]),
            .g = atoi(argv[1]),
            .b = atoi(argv[2]),
        };

        eom_hal_set_encoder_color(color);
    } else if (argc == 1) {
        char* ptr = argv[0];
        if (ptr[0] == '#') ptr++;

        uint32_t color_hex = strtol(ptr, NULL, 16);
        eom_hal_color_t color = {
            .r = (color_hex >> 16) & 0xFF,
            .g = (color_hex >> 8) & 0xFF,
            .b = (color_hex >> 0) & 0xFF,
        };

        eom_hal_set_encoder_color(color);
    } else {
        return CMD_ARG_ERR;
    }

    return CMD_OK;
}

static const command_t cmd_system_color_s = {
    .command = "color",
    .help = "Set the illumination color of the device",
    .alias = '\0',
    .func = &cmd_system_color,
    .subcommands = { NULL },
};

static command_err_t cmd_system_screenshot(int argc, char** argv, console_t* console) {
    if (argc != 0) {
        return CMD_ARG_ERR;
    }

    char path[PATH_MAX + 1] = { 0 };
    if (ui_screenshot_save_p(path, PATH_MAX)) {
        console_send_file(path, console);
        return CMD_OK;
    }

    return CMD_FAIL;
}

static const command_t cmd_system_screenshot_s = {
    .command = "screenshot",
    .help = "Take a screenshot and save the file",
    .alias = 's',
    .func = &cmd_system_screenshot,
    .subcommands = { NULL },
};

static command_err_t cmd_system_tasklist(int argc, char** argv, console_t* console) {
    // One snapshot of every task, taken by the scheduler. Walking the task list from here
    // (pxTaskGetNext) is not safe: a task that ends meanwhile leaves the walk on freed memory.
    // A few spare entries, for tasks that start between the count and the snapshot.
    size_t room = uxTaskGetNumberOfTasks() + 4;
    TaskStatus_t* tasks = (TaskStatus_t*)malloc(room * sizeof(TaskStatus_t));
    if (tasks == NULL) {
        fprintf(console->out, "Out of memory.\n");
        return CMD_FAIL;
    }

    // 0 if more tasks exist than there is room for.
    size_t n = uxTaskGetSystemState(tasks, room, NULL);
    size_t waste = 0;

    fprintf(console->out, "ID  Task Name            High W STAT\n");

    for (size_t i = 0; i < n; i++) {
        // The least stack the task has ever had free, in bytes.
        size_t highw = tasks[i].usStackHighWaterMark;
        waste += highw;
        fprintf(
            console->out,
            "%-3d %-20s %-6d %02d\n",
            (int)tasks[i].xTaskNumber,
            tasks[i].pcTaskName,
            (int)highw,
            (int)tasks[i].eCurrentState
        );
    }

    free(tasks);

    fprintf(console->out, "-------------------------------\n");
    fprintf(console->out, "Wasted memory: %d\n", waste);

    fprintf(
        console->out,
        "Heap used: %d/%d (%02f) (%d bytes free, max %d)\n",
        heap_caps_get_total_size(MALLOC_CAP_8BIT) - heap_caps_get_free_size(MALLOC_CAP_8BIT),
        heap_caps_get_total_size(MALLOC_CAP_8BIT),
        (1.0f - ((float)heap_caps_get_free_size(MALLOC_CAP_8BIT) /
                 heap_caps_get_total_size(MALLOC_CAP_8BIT))) *
            100,
        heap_caps_get_free_size(MALLOC_CAP_8BIT),
        heap_caps_get_largest_free_block(MALLOC_CAP_8BIT)
    );

    return CMD_OK;
}

static const command_t cmd_system_tasklist_s = {
    .command = "tasklist",
    .help = "Dump tasks and heap information",
    .alias = 't',
    .func = &cmd_system_tasklist,
    .subcommands = { NULL },
};

static const command_t cmd_system_s = {
    .command = "system",
    .help = "System control",
    .alias = '\0',
    .func = NULL,
    .subcommands = {
        &cmd_system_restart_s,
        &cmd_system_time_s,
        &cmd_system_color_s,
        &cmd_system_screenshot_s,
        &cmd_system_tasklist_s,
        NULL,
    },
};

void commands_register_system(void) {
    console_register_command(&cmd_system_s);
}