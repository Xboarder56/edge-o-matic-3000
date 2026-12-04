#include "util/json_print.h"
#include <stdlib.h>
#include <string.h>

// What a string takes inside its quotes: cJSON writes the common escapes as two characters and
// any other control character as \uXXXX.
static size_t _string_size(const char* text) {
    size_t size = 2;
    if (text == NULL) return size;

    for (const unsigned char* c = (const unsigned char*)text; *c != '\0'; c++) {
        switch (*c) {
        case '"':
        case '\\':
        case '\b':
        case '\f':
        case '\n':
        case '\r':
        case '\t': size += 2; break;
        default: size += *c < 0x20 ? 6 : 1; break;
        }
    }

    return size;
}

// `item` and the items after it in the same array or object. Recurses once per nesting level;
// replies are built by the firmware and are a few levels deep.
static size_t _list_size(const cJSON* item) {
    size_t size = 0;

    for (; item != NULL; item = item->next) {
        if (item->string != NULL) size += _string_size(item->string) + 1; // "key":
        size += 1;                                                        // comma or bracket

        switch (item->type & 0xFF) {
        case cJSON_String: size += _string_size(item->valuestring); break;
        case cJSON_Raw: size += item->valuestring != NULL ? strlen(item->valuestring) : 0; break;
        case cJSON_Number: size += 16; break;
        case cJSON_Array:
        case cJSON_Object: size += 2 + _list_size(item->child); break;
        default: size += 5; break; // true, false, null
        }
    }

    return size;
}

size_t json_print_size_hint(const cJSON* item) {
    if (item == NULL) return 0;

    // Count the item alone, not what follows it in a list it may be part of.
    cJSON alone = *item;
    alone.next = NULL;
    alone.string = NULL;

    // cJSON asks for a few bytes more than it writes.
    return _list_size(&alone) + 16;
}

char* json_print_compact(const cJSON* item) {
    if (item == NULL) return NULL;
    return cJSON_PrintBuffered(item, (int)json_print_size_hint(item), false);
}

bool json_add_owned(cJSON* object, const char* name, char* text, bool raw) {
    if (text == NULL) return false;

    cJSON* item = cJSON_CreateNull();
    if (item == NULL) {
        free(text);
        return false;
    }

    // cJSON frees valuestring with the item, with the same free() the block came from: cJSON
    // runs on the default allocator here (no cJSON_InitHooks anywhere).
    item->type = raw ? cJSON_Raw : cJSON_String;
    item->valuestring = text;

    if (!cJSON_AddItemToObject(object, name, item)) {
        cJSON_Delete(item);
        return false;
    }

    return true;
}
