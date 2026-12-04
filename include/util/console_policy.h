#ifndef __util__console_policy_h
#define __util__console_policy_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>

/**
 * What the WebSocket "serialCmd" may run of the device's console. No dependencies, so the native
 * tests build this file as it is.
 *
 * The console was written for someone at the USB port: it can delete files, write to the I2C
 * bus and restart the device. Over the network only the commands listed in console_policy.c run,
 * a list of commands that read and change nothing. It is a list of what is allowed, not of what
 * is refused, so a command added to the console later is not reachable until it is added there
 * on purpose.
 */

typedef enum {
    CONSOLE_ALLOWED = 0,
    CONSOLE_REFUSE_EMPTY,    // no command
    CONSOLE_REFUSE_COMMAND,  // not on the list (or a subcommand that is not)
    CONSOLE_REFUSE_ARGS,     // on the list, but not with these arguments
    CONSOLE_REFUSE_REDIRECT, // "> file" would write a file
    CONSOLE_REFUSE_PATH,     // a path that leaves the SD card ("..")
    CONSOLE_REFUSE_FILE,     // a file that is not read over the network (history.txt)
} console_verdict_t;

/** Most characters of a command line taken from the network. */
#define CONSOLE_REMOTE_LINE_MAX 200

/**
 * May this command, split into words as the console splits it, run for a network client?
 * Command names must be spelled out: the console's one-letter aliases are refused.
 */
console_verdict_t console_policy_check(int argc, char* const* argv);

/**
 * May this typed line, split into words as the console splits it, go into the console's history
 * (history.txt on the card)? Not a line with a word "wifi_key" in it, in any letter case: the
 * history would keep the Wi-Fi password ("config set wifi_key ...") in plain text.
 */
bool console_history_keeps(int argc, char* const* argv);

/** A sentence for the client saying why not; NULL for CONSOLE_ALLOWED. */
const char* console_policy_reason(console_verdict_t verdict);

/** The allowed commands, for the reply to a refused one. */
extern const char CONSOLE_POLICY_ALLOWED[];

/**
 * The path argument of an allowed command whose output is the content of a file ("cat"), or NULL.
 * The caller checks the file's size before running it: the console reads such a file to its end
 * whatever becomes of the output.
 */
const char* console_policy_file_arg(int argc, char* const* argv);

/** True for an allowed command that reads the SD card ("ls", "cat"). */
bool console_policy_uses_card(int argc, char* const* argv);

/**
 * A byte of console output as it is sent: control characters other than newline, carriage
 * return and tab (a file that is not text has them, NUL among them) become '?'. They would
 * otherwise end the text early or take six bytes each in the reply.
 */
char console_printable(char c);

/**
 * True if the text of a file must not be sent: it has the armour line of a private key in it
 * ("-----BEGIN ... PRIVATE KEY-----", the form the HTTPS server's key file on the card has).
 * A key file that is not text is caught another way: "cat" sends no file with control
 * characters in it.
 */
bool console_holds_private_key(const char* text);

/**
 * Make text safe to put in a JSON string: every byte that is not part of well-formed UTF-8
 * becomes '?'. In place, same length. Control characters stay (the JSON printer escapes them).
 */
void console_sanitize_utf8(char* text);

#ifdef __cplusplus
}
#endif

#endif
