#ifndef __system__diagnostics_h
#define __system__diagnostics_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>

/**
 * Health figures for getState. Every read here is cheap: no card or bus access, no lock held for
 * longer than a few instructions, and nothing the control loop waits for.
 */

/** esp_reset_reason() as a name: "poweron", "panic", "task_wdt", "brownout", "sw", ... */
const char* diagnostics_reset_reason(void);

#ifdef __cplusplus
}
#endif

#endif
