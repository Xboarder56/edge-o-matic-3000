/**
 * Rules of the WebSocket API's chunked transfers (src/util/transfer.c, src/util/base64.c): which
 * names are accepted, base64, and how the chunks of a plugin upload are put together and checked.
 */
#include "../../src/util/base64.c"
#include "../../src/util/transfer.c"

#include <stdio.h>
#include <string.h>
#include <unity.h>

void test_transfer_plugin_names(void) {
    static const char* const good[] = {
        "a", "smart-lock", "sensitivity-per-denial", "lovense_max", "Plugin2", "0day", "a-_-b",
        "abcdefghijklmnopqrstuvwxyz012345", // 32 characters
    };
    static const char* const bad[] = {
        "", ".", "..", "../config", "a/b", "a\\b", "/plugins", "a.json", ".hidden", "-dash",
        "_under", "sp ace", "tab\t", "new\nline", "caf\xC3\xA9", "a:b", "a*", "nul%00", "~",
        "abcdefghijklmnopqrstuvwxyz0123456", // 33 characters
    };
    for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
        TEST_ASSERT_TRUE_MESSAGE(transfer_valid_plugin_name(good[i]), good[i]);
    }
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        TEST_ASSERT_FALSE_MESSAGE(transfer_valid_plugin_name(bad[i]), bad[i]);
    }
    TEST_ASSERT_FALSE(transfer_valid_plugin_name(NULL));
}

void test_transfer_log_names(void) {
    static const char* const good[] = {
        "log-20261204-101500.csv", "a.csv", "LOG.CSV", "log-19700101-000012.csv", "my_log.v2.csv",
    };
    static const char* const bad[] = {
        "", ".csv", "a", "a.txt", "config.json", "../log.csv", "logs/a.csv", "a\\b.csv",
        "/log.csv", ".hidden.csv", "a.csv ", "a.csv/", "a b.csv", "a.csvx", "csv",
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.csv",
    };
    for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
        TEST_ASSERT_TRUE_MESSAGE(transfer_valid_log_name(good[i]), good[i]);
    }
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        TEST_ASSERT_FALSE_MESSAGE(transfer_valid_log_name(bad[i]), bad[i]);
    }
    TEST_ASSERT_FALSE(transfer_valid_log_name(NULL));
}

void test_transfer_crc32_is_the_zlib_one(void) {
    TEST_ASSERT_EQUAL_HEX32(0x00000000, transfer_crc32(0, (const uint8_t*)"", 0));
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926, transfer_crc32(0, (const uint8_t*)"123456789", 9));
    // In pieces it is the same.
    uint32_t crc = transfer_crc32(0, (const uint8_t*)"1234", 4);
    crc = transfer_crc32(crc, (const uint8_t*)"", 0);
    crc = transfer_crc32(crc, (const uint8_t*)"56789", 5);
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926, crc);
}

void test_base64_known_values(void) {
    // RFC 4648 section 10.
    static const char* const plain[] = { "", "f", "fo", "foo", "foob", "fooba", "foobar" };
    static const char* const coded[] = {
        "", "Zg==", "Zm8=", "Zm9v", "Zm9vYg==", "Zm9vYmE=", "Zm9vYmFy",
    };
    for (size_t i = 0; i < 7; i++) {
        char text[16];
        uint8_t bytes[16];
        size_t len = strlen(plain[i]);
        TEST_ASSERT_EQUAL(strlen(coded[i]), base64_encode((const uint8_t*)plain[i], len, text));
        TEST_ASSERT_EQUAL_STRING(coded[i], text);
        TEST_ASSERT_EQUAL(BASE64_ENCODED_LEN(len), strlen(coded[i]));
        TEST_ASSERT_EQUAL(len, base64_decode(coded[i], strlen(coded[i]), bytes, sizeof(bytes)));
        if (len > 0) TEST_ASSERT_EQUAL_MEMORY(plain[i], bytes, len);
    }
}

void test_base64_every_byte_value_and_length(void) {
    uint8_t in[300], out[300];
    char text[BASE64_ENCODED_LEN(300) + 1];
    for (size_t len = 0; len <= 300; len++) {
        for (size_t i = 0; i < len; i++) in[i] = (uint8_t)(i * 7 + len);
        size_t chars = base64_encode(in, len, text);
        TEST_ASSERT_EQUAL(BASE64_ENCODED_LEN(len), chars);
        TEST_ASSERT_EQUAL(chars, strlen(text));
        TEST_ASSERT_EQUAL((int)len, base64_decode(text, chars, out, sizeof(out)));
        if (len > 0) TEST_ASSERT_EQUAL_MEMORY(in, out, len);
        // Decoding into the buffer the text is in, as the plugin upload does.
        TEST_ASSERT_EQUAL((int)len, base64_decode(text, chars, (uint8_t*)text, chars));
        if (len > 0) TEST_ASSERT_EQUAL_MEMORY(in, text, len);
    }
}

void test_base64_refuses_what_is_not_base64(void) {
    static const char* const bad[] = {
        "Z",        "Zg",       "Zg=",      "Zm9",      "Zg==Zg==", "=Zg=",     "Z===",
        "Zm9v\n",   "Zm 9",     "Zm9v Zm9v", "Zm-_",    "Zm9v!AAA", "Zg=A",     "====",
        "Zm9vZg=\n",
    };
    uint8_t out[16];
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        TEST_ASSERT_EQUAL_MESSAGE(-1, base64_decode(bad[i], strlen(bad[i]), out, sizeof(out)), bad[i]);
    }
    // Longer than the room given.
    TEST_ASSERT_EQUAL(-1, base64_decode("Zm9vYmFy", 8, out, 5));
    TEST_ASSERT_EQUAL(6, base64_decode("Zm9vYmFy", 8, out, 6));
    TEST_ASSERT_EQUAL(-1, base64_decode("Zm9vYg==", 8, out, 3));
    TEST_ASSERT_EQUAL(4, base64_decode("Zm9vYg==", 8, out, 4));
}

static const char PLUGIN[] =
    "{\"name\":\"stop-test\",\"display_name\":\"Stop Test\",\"version\":\"0.1.0\","
    "\"events\":{\"remote_toast\":{\"args\":[\"value\"],\"actions\":[{\"notify\":\"Test\"}]}}}\n";

// The whole text through an upload in pieces of `piece` bytes; the result of the last step.
static transfer_upload_t upload;
static transfer_err_t
upload_text(const char* text, size_t piece, const char* name, bool has_crc, uint32_t crc) {
    size_t len = strlen(text);
    transfer_err_t err = transfer_upload_begin(&upload, len, TRANSFER_PLUGIN_MAX_BYTES, has_crc, crc);
    for (size_t at = 0; err == TRANSFER_OK && at < len; at += piece) {
        size_t n = len - at < piece ? len - at : piece;
        err = transfer_upload_chunk(&upload, at, (const uint8_t*)text + at, n);
    }
    return err == TRANSFER_OK ? transfer_upload_finish(&upload, name) : err;
}

void test_transfer_upload_in_any_piece_size(void) {
    uint32_t crc = transfer_crc32(0, (const uint8_t*)PLUGIN, strlen(PLUGIN));
    for (size_t piece = 1; piece <= strlen(PLUGIN) + 1; piece++) {
        TEST_ASSERT_EQUAL(TRANSFER_OK, upload_text(PLUGIN, piece, "stop-test", true, crc));
        TEST_ASSERT_EQUAL_STRING("stop-test", upload.name);
        TEST_ASSERT_EQUAL_STRING("0.1.0", upload.version);
        TEST_ASSERT_EQUAL_HEX32(crc, upload.crc);
        TEST_ASSERT_EQUAL(TRANSFER_OK, upload_text(PLUGIN, piece, "stop-test", false, 0));
    }
}

void test_transfer_upload_checks_at_the_end(void) {
    uint32_t crc = transfer_crc32(0, (const uint8_t*)PLUGIN, strlen(PLUGIN));
    TEST_ASSERT_EQUAL(TRANSFER_ERR_CRC, upload_text(PLUGIN, 64, "stop-test", true, crc ^ 1));
    // The plugin's own name decides, to the letter.
    TEST_ASSERT_EQUAL(TRANSFER_ERR_NAME, upload_text(PLUGIN, 64, "stop-tes", false, 0));
    TEST_ASSERT_EQUAL(TRANSFER_ERR_NAME, upload_text(PLUGIN, 64, "Stop-Test", false, 0));
    TEST_ASSERT_EQUAL(TRANSFER_ERR_NAME, upload_text(PLUGIN, 64, "", false, 0));
    TEST_ASSERT_EQUAL(TRANSFER_ERR_NAME, upload_text(PLUGIN, 64, NULL, false, 0));
    TEST_ASSERT_EQUAL(TRANSFER_ERR_NAME, upload_text("{\"version\":\"1\"}", 64, "x", false, 0));
    TEST_ASSERT_EQUAL(TRANSFER_ERR_NAME, upload_text("{\"name\":7}", 64, "7", false, 0));
    // A name inside something else is not the plugin's.
    TEST_ASSERT_EQUAL(
        TRANSFER_ERR_NAME, upload_text("{\"config\":{\"name\":\"x\"},\"name\":\"y\"}", 5, "x", false, 0)
    );
    // The first "name" is the one the loader reads.
    TEST_ASSERT_EQUAL(TRANSFER_OK, upload_text("{\"name\":\"x\",\"name\":\"y\"}", 5, "x", false, 0));
    TEST_ASSERT_EQUAL(
        TRANSFER_ERR_NAME, upload_text("{\"name\":\"x\",\"name\":\"y\"}", 5, "y", false, 0)
    );
    // Without a version the plugin still installs.
    TEST_ASSERT_EQUAL(TRANSFER_OK, upload_text("{\"name\":\"x\"}", 5, "x", false, 0));
    TEST_ASSERT_EQUAL_STRING("", upload.version);
    // Incomplete, in the count or in the text.
    TEST_ASSERT_EQUAL(TRANSFER_OK, transfer_upload_begin(&upload, 20, 100, false, 0));
    TEST_ASSERT_EQUAL(
        TRANSFER_OK, transfer_upload_chunk(&upload, 0, (const uint8_t*)"{\"name\":\"x\"}", 12)
    );
    TEST_ASSERT_EQUAL(TRANSFER_ERR_INCOMPLETE, transfer_upload_finish(&upload, "x"));
    TEST_ASSERT_EQUAL(TRANSFER_ERR_CONTENT, upload_text("{\"name\":\"x\"", 5, "x", false, 0));
}

void test_transfer_upload_refuses_bad_content_at_once(void) {
    TEST_ASSERT_EQUAL(TRANSFER_ERR_CONTENT, upload_text("[\"name\",\"x\"]", 4, "x", false, 0));
    TEST_ASSERT_EQUAL(0, upload.received);
    TEST_ASSERT_EQUAL(TRANSFER_ERR_CONTENT, upload_text("{\"name\":\"x\"}x", 4, "x", false, 0));
    TEST_ASSERT_EQUAL(TRANSFER_ERR_CONTENT, upload_text("{\"name\":\"x\",\"n\":01}", 4, "x", false, 0));
    TEST_ASSERT_EQUAL(TRANSFER_ERR_CONTENT, upload_text("{\"name\":\"x\",}", 4, "x", false, 0));

    // Nesting: as deep as the loader is given room for, and no deeper.
    char text[200];
    for (int depth = TRANSFER_PLUGIN_MAX_DEPTH; depth <= TRANSFER_PLUGIN_MAX_DEPTH + 1; depth++) {
        size_t n = (size_t)sprintf(text, "{\"name\":\"x\",\"a\":");
        for (int i = 1; i < depth; i++) text[n++] = '[';
        for (int i = 1; i < depth; i++) text[n++] = ']';
        text[n++] = '}';
        text[n] = '\0';
        TEST_ASSERT_EQUAL(
            depth <= TRANSFER_PLUGIN_MAX_DEPTH ? TRANSFER_OK : TRANSFER_ERR_CONTENT,
            upload_text(text, 7, "x", false, 0)
        );
    }
}

void test_transfer_upload_order_and_sizes(void) {
    static uint8_t block[TRANSFER_CHUNK_MAX + 1];
    TEST_ASSERT_EQUAL(TRANSFER_ERR_SIZE, transfer_upload_begin(&upload, 0, 100, false, 0));
    TEST_ASSERT_EQUAL(TRANSFER_ERR_SIZE, transfer_upload_begin(&upload, 101, 100, false, 0));
    TEST_ASSERT_EQUAL(TRANSFER_OK, transfer_upload_begin(&upload, 100, 100, false, 0));

    const uint8_t* text = (const uint8_t*)"{\"name\":\"x\",\"pad\":\"";
    TEST_ASSERT_EQUAL(TRANSFER_ERR_OFFSET, transfer_upload_chunk(&upload, 1, text, 5));
    TEST_ASSERT_EQUAL(TRANSFER_ERR_OVERFLOW, transfer_upload_chunk(&upload, 0, text, 0));
    TEST_ASSERT_EQUAL(TRANSFER_OK, transfer_upload_chunk(&upload, 0, text, 19));
    // Again, a gap, and one from before: none moves the upload.
    TEST_ASSERT_EQUAL(TRANSFER_ERR_OFFSET, transfer_upload_chunk(&upload, 0, text, 19));
    TEST_ASSERT_EQUAL(TRANSFER_ERR_OFFSET, transfer_upload_chunk(&upload, 20, text, 1));
    TEST_ASSERT_EQUAL(TRANSFER_ERR_OFFSET, transfer_upload_chunk(&upload, 18, text, 1));
    TEST_ASSERT_EQUAL(19, upload.received);
    // More than was announced, by one byte.
    memset(block, 'a', sizeof(block));
    TEST_ASSERT_EQUAL(TRANSFER_ERR_OVERFLOW, transfer_upload_chunk(&upload, 19, block, 82));
    TEST_ASSERT_EQUAL(19, upload.received);
    TEST_ASSERT_EQUAL(TRANSFER_OK, transfer_upload_chunk(&upload, 19, block, 79));
    TEST_ASSERT_EQUAL(TRANSFER_OK, transfer_upload_chunk(&upload, 98, (const uint8_t*)"\"}", 2));
    TEST_ASSERT_EQUAL(TRANSFER_ERR_OVERFLOW, transfer_upload_chunk(&upload, 100, block, 1));
    TEST_ASSERT_EQUAL(TRANSFER_OK, transfer_upload_finish(&upload, "x"));

    // A chunk is at most TRANSFER_CHUNK_MAX bytes.
    TEST_ASSERT_EQUAL(TRANSFER_OK, transfer_upload_begin(&upload, 40000, 49152, false, 0));
    TEST_ASSERT_EQUAL(TRANSFER_OK, transfer_upload_chunk(&upload, 0, text, 19));
    TEST_ASSERT_EQUAL(
        TRANSFER_ERR_OVERFLOW, transfer_upload_chunk(&upload, 19, block, TRANSFER_CHUNK_MAX + 1)
    );
    TEST_ASSERT_EQUAL(TRANSFER_OK, transfer_upload_chunk(&upload, 19, block, TRANSFER_CHUNK_MAX));
}

void test_transfer_limits_fit_the_frame(void) {
    // A full chunk in base64 with the rest of a pluginInstall command stays inside one frame of
    // 4096 bytes (WS_MAX_INBOUND_FRAME), with the longest name and offset.
    size_t envelope = strlen("{\"pluginInstall\": {\"name\": \"\", \"offset\": 4294967295, "
                             "\"data\": \"\", \"nonce\": 4294967295}}") +
                      TRANSFER_PLUGIN_NAME_MAX;
    TEST_ASSERT_LESS_OR_EQUAL(4096, BASE64_ENCODED_LEN(TRANSFER_CHUNK_MAX) + envelope);
    TEST_ASSERT_LESS_OR_EQUAL(JSON_CHECK_MAX_DEPTH, TRANSFER_PLUGIN_MAX_DEPTH);
}
