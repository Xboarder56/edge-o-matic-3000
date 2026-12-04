#include "util/reset_reason.h"

const char* reset_reason_name(int reason) {
    static const char* const names[] = {
        "unknown", "poweron", "ext", "sw", "panic", "int_wdt", "task_wdt", "wdt", "deepsleep",
        "brownout", "sdio",
    };
    if (reason < 0 || reason >= (int)(sizeof(names) / sizeof(names[0]))) return "unknown";
    return names[reason];
}
