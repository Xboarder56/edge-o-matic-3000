#ifndef __util__transfer_h
#define __util__transfer_h

#ifdef __cplusplus
extern "C" {
#endif

#include "util/json_scan.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * Rules of the WebSocket API's chunked transfers (recording download, plugin install), kept apart
 * from the device code so that the native tests cover them: which names are accepted, and how the
 * chunks of an upload are put together and checked.
 */

/**
 * Most bytes of file data in one chunk, in either direction. In base64 this is 2732 characters,
 * which with the rest of the message stays under the 4096-byte frame limit, and one chunk costs
 * about 7 KB of heap for a moment.
 */
#define TRANSFER_CHUNK_MAX 2048

/**
 * Largest plugin.json accepted. The largest known plugin is 29 KB. The loader reads the whole
 * file into one block at start-up, so this is also the largest block it will ask for.
 */
#define TRANSFER_PLUGIN_MAX_BYTES 49152

#define TRANSFER_PLUGIN_NAME_MAX 32
#define TRANSFER_PLUGIN_VERSION_MAX 23
#define TRANSFER_LOG_NAME_MAX 64

/**
 * Deepest JSON nesting accepted in a plugin: refused at upload, and skipped at start-up
 * (action_manager_load_plugin) for a file copied onto the card. Known plugins reach 15.
 *
 * The loader parses the file at start-up on the IDF main task (app_main), whose stack is
 * CONFIG_ESP_MAIN_TASK_STACK_SIZE 6144 + 512 = 6656 bytes (sdkconfig.defaults; freed when
 * app_main returns). cJSON's parse_value takes 128 bytes a level (parse_object and parse_array
 * are inlined into it): at 24 levels that is 25 frames, 3.2 KB, plus about 0.4 KB for the
 * callers, 3.6 KB in all, leaving about 3 KB for an interrupt's frame and a log line. With the
 * old 3072-byte setting (3584) a file at this depth overflowed the stack at every start.
 */
#define TRANSFER_PLUGIN_MAX_DEPTH 24

/**
 * A recording's file name: a plain name ending in ".csv" made of letters, digits, '-', '_' and
 * '.', at most TRANSFER_LOG_NAME_MAX characters, not starting with a dot. No path of any kind.
 */
bool transfer_valid_log_name(const char* name);

/**
 * A plugin's folder name under /plugins: 1 to TRANSFER_PLUGIN_NAME_MAX letters, digits, '-' and
 * '_', starting with a letter or digit. No dots and no separators, so it cannot leave /plugins.
 */
bool transfer_valid_plugin_name(const char* name);

/** CRC-32 as in zlib (start with 0, pass the previous result to continue). */
uint32_t transfer_crc32(uint32_t crc, const uint8_t* data, size_t len);

typedef enum {
    TRANSFER_OK = 0,
    TRANSFER_ERR_SIZE,       // begin: size 0 or above the limit
    TRANSFER_ERR_OFFSET,     // chunk: not the next byte expected
    TRANSFER_ERR_OVERFLOW,   // chunk: empty, too large, or more data than announced
    TRANSFER_ERR_CONTENT,    // the data is not one well-formed JSON object, or is nested too deep
    TRANSFER_ERR_INCOMPLETE, // finish: fewer bytes than announced
    TRANSFER_ERR_CRC,        // finish: checksum does not match
    TRANSFER_ERR_NAME,       // finish: the plugin's "name" is not the name it is installed under
} transfer_err_t;

/**
 * An upload being put together: chunks must arrive in order, without gaps or overlap. The struct
 * points into itself once begun, so it must stay where it is (no copies).
 */
typedef struct {
    uint32_t size;     // announced total
    uint32_t received; // bytes accepted so far, which is also the next offset expected
    uint32_t crc;      // of the bytes accepted so far
    uint32_t want_crc;
    bool has_crc;
    json_check_t json;
    json_capture_t captures[2];
    char name[TRANSFER_PLUGIN_NAME_MAX + 1];       // the plugin's own "name", "" if not found
    char version[TRANSFER_PLUGIN_VERSION_MAX + 1]; // its "version", "" if not found or too long
} transfer_upload_t;

transfer_err_t transfer_upload_begin(
    transfer_upload_t* upload, uint32_t size, uint32_t max_size, bool has_crc, uint32_t crc
);

/**
 * Check one chunk and count it in. On anything but TRANSFER_OK the upload is unchanged, except
 * for TRANSFER_ERR_CONTENT, after which it can only be abandoned.
 */
transfer_err_t
transfer_upload_chunk(transfer_upload_t* upload, uint32_t offset, const uint8_t* data, size_t len);

/**
 * After the last chunk: everything announced arrived, is one JSON object, matches the CRC, and
 * its "name" member is `name`. The loader knows a plugin by that member, so a file installed
 * under another name could not be found again to replace it.
 */
transfer_err_t transfer_upload_finish(const transfer_upload_t* upload, const char* name);

#ifdef __cplusplus
}
#endif

#endif
