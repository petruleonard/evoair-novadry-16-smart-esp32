#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char wifi_ssid[33];
    char wifi_password[65];

    char tuya_region[8];
    char tuya_client_id[48];
    char tuya_client_secret[48];
    char tuya_dev_id[40];
    char tuya_local_key[32];
    char tuya_ip[24];
    char tuya_ver[8]; // "auto", "3.5", "3.4", "3.3"

    int32_t dht_gpio;
    bool ext_sensor_en;      // false = Intern (Evoair), true = Extern (DHT22)
    char ext_run_mode[16];   // "continuous" or "drying"
    int32_t ext_target_rh;   // 30..80
    int32_t ext_hyst_rh;     // 1..5
    float ext_rh_offset;     // -25.0..25.0 (pas 0.1%)
    int32_t comp_guard_sec;  // 60..600

    bool sched_night_en;
    char sched_night_start[6]; // "HH:MM"
    char sched_night_end[6];   // "HH:MM"
    char sched_night_fan[8];   // "low" or "high"
    bool sched_day_en;
    char sched_day_start[6];   // "HH:MM"
    char sched_day_end[6];     // "HH:MM"
    int32_t sched_day_rh;      // 30..80
    bool eco_mode;             // Modem sleep + auto-calibrare TX Wi-Fi
} evoair_settings_t;

extern evoair_settings_t g_settings;

void app_settings_init(void);
void app_settings_save(void);
void app_settings_reset_wifi(void);

#ifdef __cplusplus
}
#endif
