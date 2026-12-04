#include "util/console_policy.h"
#include <string.h>
#include <strings.h>

const char CONSOLE_POLICY_ALLOWED[] =
    "help, echo, pwd, ls, cat, system tasklist, system time, config list, config get";

typedef enum {
    ARGS_NONE,      // no arguments
    ARGS_ANY,       // anything (they are only printed)
    ARGS_WORD_OPT,  // at most one word
    ARGS_WORD,      // exactly one word
    ARGS_PATH_OPT,  // at most one path on the card
    ARGS_PATH,      // exactly one path on the card
} args_rule_t;

// Everything a network client may run. Each entry was read for what it does: it prints, and
// changes nothing. Not here on purpose: cd, mkdir, rm, fput, fget, load, run, every other
// subcommand of config (load, save, set) and system (restart, color, screenshot), and all of bus
// (scan, read, write, writestr), which talks to the hardware on the I2C bus. "cat -b" (a hex
// dump) is left out too: the Wi-Fi password in a config file could not be found in it and hidden.
static const struct {
    const char* command;
    const char* subcommand; // NULL: the command has none
    args_rule_t args;
} ALLOWED[] = {
    { "help", NULL, ARGS_WORD_OPT },    { "echo", NULL, ARGS_ANY },
    { "pwd", NULL, ARGS_NONE },         { "ls", NULL, ARGS_PATH_OPT },
    { "cat", NULL, ARGS_PATH },         { "system", "tasklist", ARGS_NONE },
    { "system", "time", ARGS_NONE },    { "config", "list", ARGS_NONE },
    { "config", "get", ARGS_WORD },
};

// True if a path, split at '/' and '\' as the console splits it, has a ".." part: the console
// would walk out of the card's folder with it, to the device files next to it.
static bool leaves_card(const char* path) {
    const char* part = path;
    for (const char* p = path;; p++) {
        if (*p == '/' || *p == '\\' || *p == '\0') {
            if (p - part == 2 && part[0] == '.' && part[1] == '.') return true;
            if (*p == '\0') return false;
            part = p + 1;
        }
    }
}

// True for a path whose last real part is the console's history file, which can hold old Wi-Fi
// passwords typed at the USB port. Parts are compared as the card sees them: FAT ignores letter
// case and drops dots and spaces at the end of a name ("HISTORY.TXT." opens the same file), and
// the console's path join skips empty and "." parts ("history.txt/." and "history.txt/" too).
static bool is_history(const char* path) {
    static const char HISTORY[] = "history.txt";
    const char* last = NULL; // the last part that names something
    size_t last_len = 0;
    const char* part = path;

    for (const char* p = path;; p++) {
        if (*p == '/' || *p == '\\' || *p == '\0') {
            size_t len = (size_t)(p - part);
            while (len > 0 && (part[len - 1] == '.' || part[len - 1] == ' ')) len--;
            if (len > 0) {
                last = part;
                last_len = len;
            }
            if (*p == '\0') break;
            part = p + 1;
        }
    }

    return last != NULL && last_len == sizeof(HISTORY) - 1 &&
           strncasecmp(last, HISTORY, last_len) == 0;
}

console_verdict_t console_policy_check(int argc, char* const* argv) {
    if (argc <= 0 || argv == NULL || argv[0] == NULL || argv[0][0] == '\0') {
        return CONSOLE_REFUSE_EMPTY;
    }

    // The console takes "> file" and ">> file" anywhere on the line and writes the output there.
    for (int i = 0; i < argc; i++) {
        if (argv[i] == NULL) return CONSOLE_REFUSE_ARGS;
        if (argv[i][0] == '>') return CONSOLE_REFUSE_REDIRECT;
    }

    for (size_t i = 0; i < sizeof(ALLOWED) / sizeof(ALLOWED[0]); i++) {
        if (strcasecmp(argv[0], ALLOWED[i].command) != 0) continue;
        int first = 1;
        if (ALLOWED[i].subcommand != NULL) {
            if (argc < 2 || strcasecmp(argv[1], ALLOWED[i].subcommand) != 0) continue;
            first = 2;
        }

        int count = argc - first;
        char* const* args = argv + first;
        switch (ALLOWED[i].args) {
        case ARGS_NONE: return count == 0 ? CONSOLE_ALLOWED : CONSOLE_REFUSE_ARGS;
        case ARGS_ANY: return CONSOLE_ALLOWED;
        case ARGS_WORD_OPT: return count <= 1 ? CONSOLE_ALLOWED : CONSOLE_REFUSE_ARGS;
        case ARGS_WORD: return count == 1 ? CONSOLE_ALLOWED : CONSOLE_REFUSE_ARGS;
        case ARGS_PATH_OPT:
        case ARGS_PATH:
            if (count > 1 || (count == 0 && ALLOWED[i].args == ARGS_PATH)) {
                return CONSOLE_REFUSE_ARGS;
            }
            if (count == 0) return CONSOLE_ALLOWED;
            // The console's commands take a first word like "-b" or "-r" as an option.
            if (args[0][0] == '-') return CONSOLE_REFUSE_ARGS;
            if (leaves_card(args[0])) return CONSOLE_REFUSE_PATH;
            // "cat" would print it; "ls" only shows its name.
            bool shown = ALLOWED[i].args == ARGS_PATH && is_history(args[0]);
            return shown ? CONSOLE_REFUSE_FILE : CONSOLE_ALLOWED;
        }
    }

    return CONSOLE_REFUSE_COMMAND;
}

const char* console_policy_reason(console_verdict_t verdict) {
    switch (verdict) {
    case CONSOLE_ALLOWED: return NULL;
    case CONSOLE_REFUSE_EMPTY: return "No command";
    case CONSOLE_REFUSE_ARGS: return "Not with these arguments over the network";
    case CONSOLE_REFUSE_REDIRECT: return "Output cannot be written to a file over the network";
    case CONSOLE_REFUSE_PATH: return "The path leaves the SD card";
    case CONSOLE_REFUSE_FILE: return "This file cannot be read over the network";
    default: return "This command cannot be run over the network";
    }
}

bool console_history_keeps(int argc, char* const* argv) {
    for (int i = 0; i < argc && argv != NULL; i++) {
        if (argv[i] != NULL && strcasecmp(argv[i], "wifi_key") == 0) return false;
    }
    return true;
}

const char* console_policy_file_arg(int argc, char* const* argv) {
    if (argc < 2 || argv == NULL || argv[0] == NULL || strcasecmp(argv[0], "cat") != 0) return NULL;
    return argv[argc - 1];
}

bool console_policy_uses_card(int argc, char* const* argv) {
    if (argc < 1 || argv == NULL || argv[0] == NULL) return false;
    return strcasecmp(argv[0], "cat") == 0 || strcasecmp(argv[0], "ls") == 0;
}

char console_printable(char c) {
    unsigned char u = (unsigned char)c;
    return (u < 0x20 && c != '\n' && c != '\r' && c != '\t') || u == 0x7F ? '?' : c;
}

bool console_holds_private_key(const char* text) {
    return text != NULL && strstr(text, "PRIVATE KEY") != NULL;
}

void console_sanitize_utf8(char* text) {
    unsigned char* p = (unsigned char*)text;

    while (*p != '\0') {
        size_t more = 0;
        unsigned char low = 0x80, high = 0xBF; // range of the byte after the first

        if (*p < 0x80) {
            p++;
            continue;
        } else if (*p >= 0xC2 && *p <= 0xDF) {
            more = 1;
        } else if (*p >= 0xE0 && *p <= 0xEF) {
            more = 2;
            if (*p == 0xE0) low = 0xA0;  // no overlong forms
            if (*p == 0xED) high = 0x9F; // no surrogates
        } else if (*p >= 0xF0 && *p <= 0xF4) {
            more = 3;
            if (*p == 0xF0) low = 0x90;
            if (*p == 0xF4) high = 0x8F; // nothing above U+10FFFF
        }

        bool whole = more > 0;
        for (size_t i = 1; whole && i <= more; i++) {
            unsigned char lo = i == 1 ? low : 0x80, hi = i == 1 ? high : 0xBF;
            // A NUL ends the text and is never in range, so this never reads past it.
            if (p[i] < lo || p[i] > hi) whole = false;
        }

        if (whole) {
            p += more + 1;
        } else {
            *p++ = '?';
        }
    }
}
