#include "util/transfer.h"
#include <string.h>

static bool is_alnum(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

bool transfer_valid_log_name(const char* name) {
    if (name == NULL) return false;
    size_t len = strlen(name);
    if (len < 5 || len > TRANSFER_LOG_NAME_MAX || name[0] == '.') return false;

    for (size_t i = 0; i < len; i++) {
        char c = name[i];
        if (!is_alnum(c) && c != '-' && c != '_' && c != '.') return false;
    }

    const char* ext = name + len - 4;
    return ext[0] == '.' && (ext[1] == 'c' || ext[1] == 'C') && (ext[2] == 's' || ext[2] == 'S') &&
           (ext[3] == 'v' || ext[3] == 'V');
}

bool transfer_valid_plugin_name(const char* name) {
    if (name == NULL) return false;
    size_t len = strlen(name);
    if (len < 1 || len > TRANSFER_PLUGIN_NAME_MAX || !is_alnum(name[0])) return false;

    for (size_t i = 0; i < len; i++) {
        char c = name[i];
        if (!is_alnum(c) && c != '-' && c != '_') return false;
    }

    return true;
}

uint32_t transfer_crc32(uint32_t crc, const uint8_t* data, size_t len) {
    crc = ~crc;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

transfer_err_t transfer_upload_begin(
    transfer_upload_t* upload, uint32_t size, uint32_t max_size, bool has_crc, uint32_t crc
) {
    if (size == 0 || size > max_size) return TRANSFER_ERR_SIZE;

    memset(upload, 0, sizeof(*upload));
    upload->size = size;
    upload->has_crc = has_crc;
    upload->want_crc = crc;
    upload->captures[0] = (json_capture_t){
        .key = "name", .out = upload->name, .out_size = sizeof(upload->name),
    };
    upload->captures[1] = (json_capture_t){
        .key = "version", .out = upload->version, .out_size = sizeof(upload->version),
    };
    json_check_init(&upload->json, TRANSFER_PLUGIN_MAX_DEPTH, true);
    json_check_capture(&upload->json, upload->captures, 2);
    return TRANSFER_OK;
}

transfer_err_t
transfer_upload_chunk(transfer_upload_t* upload, uint32_t offset, const uint8_t* data, size_t len) {
    if (offset != upload->received) return TRANSFER_ERR_OFFSET;
    if (len == 0 || len > TRANSFER_CHUNK_MAX || len > upload->size - upload->received) {
        return TRANSFER_ERR_OVERFLOW;
    }
    if (!json_check_feed(&upload->json, (const char*)data, len)) return TRANSFER_ERR_CONTENT;

    upload->crc = transfer_crc32(upload->crc, data, len);
    upload->received += (uint32_t)len;
    return TRANSFER_OK;
}

transfer_err_t transfer_upload_finish(const transfer_upload_t* upload, const char* name) {
    if (upload->received != upload->size) return TRANSFER_ERR_INCOMPLETE;
    if (!json_check_complete(&upload->json)) return TRANSFER_ERR_CONTENT;
    if (upload->has_crc && upload->crc != upload->want_crc) return TRANSFER_ERR_CRC;
    if (name == NULL || strcmp(upload->name, name) != 0) return TRANSFER_ERR_NAME;
    return TRANSFER_OK;
}
