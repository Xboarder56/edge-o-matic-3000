#ifndef __util__config_rename_h
#define __util__config_rename_h

#ifdef __cplusplus
extern "C" {
#endif

#include "cJSON.h"

/**
 * Settings renamed during the 2.1.1 test builds (2.1.1-dev.N): a config file from such a build
 * keeps its values under the new names. Needs only cJSON, so the native tests build this file
 * as it is.
 *
 * None of these names was in a release, so the config file version stays as it is: a version
 * bump would make older firmware refuse the file.
 */

/**
 * For each renamed setting in a config file's JSON: an old key whose new key is absent is
 * renamed to the new key, value unchanged; with both present the new one is kept and the old
 * one removed. Call before the settings are read from the JSON, so a carried-over value goes
 * through the same parsing and range checks as the new key.
 *
 * Old keys leave the file at the next save, which writes from the settings, not from this JSON.
 *
 * @return The number of values carried over to a new key.
 */
int config_rename_old_keys(cJSON* root);

#ifdef __cplusplus
}
#endif

#endif
