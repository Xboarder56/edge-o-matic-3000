#ifndef __native_stub_cJSON_h
#define __native_stub_cJSON_h

// Native-test stand-in: see README.md in this directory.
typedef struct cJSON cJSON;

cJSON* cJSON_GetObjectItem(const cJSON* object, const char* string);
cJSON* cJSON_AddStringToObject(cJSON* object, const char* name, const char* string);
cJSON* cJSON_AddNumberToObject(cJSON* object, const char* name, double number);
cJSON* cJSON_AddBoolToObject(cJSON* object, const char* name, int boolean);

#endif
