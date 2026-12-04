#ifndef __config_h
#define __config_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// SD card files:
#define CONFIG_PATH_MAX 64

// This is just a default, others can be loaded after boot.
static const char* CONFIG_FILENAME = "/config.json";

// String Lengths
#define WIFI_SSID_MAX_LEN 64
#define WIFI_KEY_MAX_LEN 64

// Some Experiments
// #define EOM_BETA 1
#define I18N_USE_CJSON_DICT 1

// System Defaults
// Online update feed: <url>/version.txt (latest version) and <url> (JSON with an "image" asset).
// Published by this fork's release workflow; set "remote_update_url" in config.json to use
// another feed, or to "" to disable online update checks.
static const char* REMOTE_UPDATE_URL = "https://xboarder56.github.io/edge-o-matic-3000";

// Previous (upstream Maus-Tec) default, rewritten to REMOTE_UPDATE_URL by config migration 5.
static const char* LEGACY_REMOTE_UPDATE_URL =
    "http://us-central1-maustec-io.cloudfunctions.net/gh-release-embedded-bridge";

// Vibration Modes
// See vibration_mode_controller.h for more.

enum vibration_mode { RampStop = 1, Depletion = 2, Enhancement = 3, Pattern = 4, GlobalSync = 0 };

typedef enum vibration_mode vibration_mode_t;

// How the denial count is formatted on the edging stats page.
enum denial_count_mode {
    DENIAL_COUNT_DECIMAL = 0, // Natural decimal; no overflow (default)
    DENIAL_COUNT_8BIT = 1,    // Wraps at 255 back to 0
    DENIAL_COUNT_HEX = 2,     // Hexadecimal, 8-bit (00-FF)
};
typedef enum denial_count_mode denial_count_mode_t;

// Orgasm detection modes — see orgasm_detection.h for details.
enum orgasm_detect_mode {
    OD_MODE_AUTO = 0,      // Try rhythmic; fall back to sustained
    OD_MODE_RHYTHMIC = 1,  // Only rhythmic peak detection
    OD_MODE_SUSTAINED = 2, // Only duration-gated sustained detection
};
typedef enum orgasm_detect_mode orgasm_detect_mode_t;

/**
 * Main Configuration Struct!
 *
 * Place all presistent runtime config variables in here, and be sure to add the appropriate def
 * in config.c!
 */

// Increment this if you need to trigger a migration on the system config file.
// Your migration should be defined in config_migrations.c
#define SYSTEM_CONFIG_FILE_VERSION 5

struct config {
    // Private Things, do not erase!
    int _version;
    char _filename[CONFIG_PATH_MAX + 1];

    //= Networking

    // Your WiFi SSID
    char wifi_ssid[WIFI_SSID_MAX_LEN + 1];
    // Your WiFi Password.
    char wifi_key[WIFI_KEY_MAX_LEN + 1];
    // True to enable WiFi / Websocket server.
    bool wifi_on;

    // Bluetooth device name, you might wanna change this.
    char bt_display_name[64];
    // True to enable the Bluetooth connection.
    bool bt_on;
    // True to force Bluetooth and WiFi at the same time.
    bool force_bt_coex;

    //= UI And Stuff

    // LED Ring max brightness, only for NoGasm+.
    uint8_t led_brightness;
    // Time, in seconds, before the screen dims. 0 to disable.
    int screen_dim_seconds;
    // Time, in seconds, before the screen turns off. 0 to disable.
    int screen_timeout_seconds;
    bool enable_screensaver;
    char language_file_name[CONFIG_PATH_MAX + 1];
    // Reverse the scroll direction in menus.
    bool reverse_menu_scroll;

    //= Console

    bool store_command_history;
    bool console_basic_mode;

    //= Server

    // Port to listen for incoming Websocket connections.
    int websocket_port;
    // Output continuous stream of arousal data over serial for backwards compatibility with other
    // software.
    bool classic_serial;
    // Enable SSL server, which will eat all your RAM!
    bool use_ssl;
    // Path to cacert.pem, which will be needed to run SSL server.
    char* ssl_cacert_path;
    // Path to prvtkey.pem, which will be needed to run SSL server.
    char* ssl_prvtkey_path;
    // Local hostname for your device.
    char hostname[64];
    // Enable mDNS (.local) advertising and service discovery
    bool mdns_enabled;
    // POSIX TZ string for the local time of recording names, e.g. "PST8PDT,M3.2.0,M11.1.0".
    // Checked by wall_clock_tz_valid(); anything else becomes "UTC0".
    char time_zone[64];
    // Let a WebSocket client run read-only console commands (serialCmd). Changed only at the
    // device: the menu or config.json, never over the network (config_schema_is_local_only).
    bool remote_console_enabled;

    //= Orgasms and Stuff

    // Maximum speed for the motor in auto-ramp mode.
    uint8_t motor_max_speed;
    // Floor speed for motor when ramping in automatic mode.
    uint8_t motor_min_speed;
    // Minimum time (ms) after a denial event before the motor resumes.
    int cooldown_delay_ms;
    // Maximum random time (ms) added to cooldown delay each cycle. 0 to disable.
    int cooldown_random_ms;
    // Time (ms) after motor resumes before arousal threshold detection re-engages.
    int arousal_holdoff_ms;
    // Number of samples to take an average of. Higher results in lag and lower resolution!
    uint8_t pressure_smoothing;
    // The arousal threshold for orgasm detection. Lower = sooner cutoff.
    int sensitivity_threshold;
    // The time it takes for the motor to reach `motor_max_speed` in auto ramp mode.
    int motor_ramp_time_s;
    // Update frequency for pressure readings and arousal steps. Higher = crash your serial monitor.
    int update_frequency_hz;
    // Analog pressure prescaling. Adjust this until the pressure is ~60-70%
    uint8_t sensor_sensitivity;
    // Use average values when calculating arousal. This smooths noisy data.
    bool use_average_values;
    // Arousal decay rate (1-99): percent of arousal retained over 50 control ticks (about 1.4 s),
    // so the default 60 retains about two thirds per second. Arousal also falls by at least one
    // point per tick (about 35 per second). Lower = faster decay.
    int arousal_decay_rate;
    // How arousal_decay_rate is applied. 0 (default): as in every release so far. 1: a plain
    // exponential, arousal_decay_rate percent retained per second, with no minimum loss.
    int arousal_decay_mode;
    // Smallest pressure rise (ADC counts) that is counted as arousal. 0 (default): one tenth of
    // the Arousal Limit, as in every release so far.
    int arousal_peak_min_amplitude;
    // Seconds over which the low point that rises are measured from creeps up toward the current
    // pressure, so that a slow upward drift is not counted. 0 (default): off; otherwise 5 or more.
    int arousal_drift_follow_s;
    // Stop as soon as the squeeze in progress would take arousal over the limit, instead of at
    // its peak. Only the stop decision uses it; arousal itself is unchanged. Default off.
    bool arousal_early_stop;
    // Calibrate Limit (Edging Settings): the suggested Arousal Limit as a percentage of the measured
    // squeeze size. 25 to 300, default 100: one firm squeeze from rest reaches the limit.
    int calibrate_limit_percent;
    // How far a plugin's session offset (set_arousal_threshold_offset) may lower the limit in use:
    // never below this percentage of the Arousal Limit. 0 to 100, default 0: off, the offset may
    // lower it to 10 as before. Changes to the Arousal Limit itself are not held back.
    int arousal_limit_floor_percent;

    //= Orgasm Detection

    // Detection mode: 0=AUTO, 1=RHYTHMIC, 2=SUSTAINED
    int od_mode;
    // Pressure above baseline (ADC counts) to enter sustained phase.
    int od_sustained_threshold;
    // Duration (ms) before sustained-only detection fires.
    int od_sustained_fallback_ms;
    // Pressure drop duration (ms) before returning to IDLE.
    int od_sustained_dropout_ms;
    // Minimum peak-to-trough excursion to count as rhythmic peak.
    int od_peak_min_amplitude;
    // Minimum rhythmic peaks before confirming orgasm.
    int od_rhythmic_min_peaks;
    // Minimum inter-peak interval (ms).
    int od_rhythmic_interval_min_ms;
    // Maximum inter-peak interval (ms).
    int od_rhythmic_interval_max_ms;
    // Maximum std_dev of intervals (ms) for rhythmic confirmation.
    int od_rhythmic_interval_variance_ms;
    // Max gap between peaks (ms) before rhythmic detection resets.
    int od_rhythmic_timeout_ms;
    // Relaxation rule: a peak counts on the rhythmic path only if the pressure fell below the
    // baseline + od_relax_gate_counts since the last counted peak. Off by default.
    bool od_relax_gate;
    int od_relax_gate_counts;
    // Minimum arousal (% of threshold) to arm detection. 0 disables gating.
    int od_arousal_gate_percent;
    // Time at baseline (ms) after detection before returning to IDLE.
    int od_recovery_ms;
    // If the detector stays in DETECTED with the pressure away from its baseline for this long
    // (ms), and the pressure has then been steady for 10 seconds (it moved by less than
    // od_peak_min_amplitude), the current resting level becomes the new baseline and it returns
    // to IDLE. 0 (default) disables this; otherwise at least 30000. Without it the detector stays
    // in DETECTED for the rest of the session once the resting pressure has moved up. With it, if
    // an orgasm lasts longer than this value and its contractions pause for about 10 seconds or
    // more (or od_recovery_ms + 1000 if that is longer) and then resume, they count as a new
    // event: extra EVT_EDGE_START events, at least one and one for each contraction that relaxes
    // fully before the next, and a second EVT_ORGASM_START if a regular series is recognised
    // again. A larger value such as 120000 makes that less likely.
    int od_auto_rezero_ms;
    // Apply od_auto_rezero_ms to the SUSTAINED and RHYTHMIC states as well.
    bool od_auto_rezero_before_orgasm;
    // Feed clench events back into arousal accumulator.
    bool od_clench_arousal_boost;
    // Arousal boost per tick while in sustained phase.
    int od_clench_arousal_boost_amount;
    // Enable orgasm detection dispatch. False = log-only mode.
    bool od_detection_armed;

    //= Vibration Output Mode

    // Vibration Mode for main vibrator control.
    int vibration_mode;
    // How the denial count is displayed on the edging stats screen.
    int denial_count_mode;
    // Start an SD-card recording when a session starts and stop it three minutes after the
    // session ends (see util/auto_record.h).
    bool record_auto_sessions;
    // While a recording is open, a click of the knob on the main screen writes a mark into it
    // instead of opening the main menu; holding the knob opens the main menu.
    bool record_knob_marks;

    //= Internal System Configuration (Update only if you know what you're doing)

    // Remote update server URL. You may change this to OTA update other versions.
    char* remote_update_url;
};

typedef struct config config_t;

extern config_t Config;

// These operations work on the global Config struct. For more lower-level access, check out
// the ones presented on config_defs.h
void config_enqueue_save(long save_at_ms);
/**
 * Before esp_restart(), after the last settings change: run a save that is waiting now, wait for
 * it and any save running, at most timeout_ms, then hold the settings file lock so that no save
 * starts and is cut short by the restart. False if a save did not end in time (the restart may go
 * ahead: the next boot falls back to config.json.bak). Not on the control loop, unless it is
 * about to restart. A restart that is called off after this calls config_restart_dropped(), from
 * the same task.
 */
bool config_flush_for_restart(uint32_t timeout_ms);
void config_restart_dropped(void);
bool get_config_value(const char* option, char* buffer, size_t len);
bool set_config_value(const char* option, const char* value, bool* require_reboot);
// Shortest od_auto_rezero_ms other than 0 that the config check accepts for these settings.
int config_od_auto_rezero_min_ms(const config_t* cfg);

// TODO: These should be calculated values based on HAL, which works everywhere *BUT*
//       on chart rendering, where we're statically initializing our data array. That
//       should be dynamic initialization, thank yoooou. (Can be classified?)
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64

#ifdef __cplusplus
}
#endif

#endif
