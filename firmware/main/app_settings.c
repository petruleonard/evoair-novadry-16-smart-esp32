#include "app_settings.h"
#include "app_config.h"

#include <string.h>
#include <math.h>
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"

static const char *TAG = "app_settings";
static const char *NVS_NS = "evoair_cfg";

evoair_settings_t g_settings;

static void set_defaults(void)
{
    memset(&g_settings, 0, sizeof(g_settings));
    strncpy(g_settings.wifi_ssid, DEFAULT_WIFI_SSID, sizeof(g_settings.wifi_ssid) - 1);
    strncpy(g_settings.wifi_password, DEFAULT_WIFI_PASSWORD, sizeof(g_settings.wifi_password) - 1);
    strncpy(g_settings.tuya_region, DEFAULT_TUYA_REGION, sizeof(g_settings.tuya_region) - 1);
    strncpy(g_settings.tuya_client_id, DEFAULT_TUYA_CLIENT_ID, sizeof(g_settings.tuya_client_id) - 1);
    strncpy(g_settings.tuya_client_secret, DEFAULT_TUYA_CLIENT_SECRET, sizeof(g_settings.tuya_client_secret) - 1);
    strncpy(g_settings.tuya_dev_id, DEFAULT_TUYA_DEV_ID, sizeof(g_settings.tuya_dev_id) - 1);
    strncpy(g_settings.tuya_local_key, DEFAULT_TUYA_LOCAL_KEY, sizeof(g_settings.tuya_local_key) - 1);
    strncpy(g_settings.tuya_ip, DEFAULT_TUYA_IP, sizeof(g_settings.tuya_ip) - 1);
    strncpy(g_settings.tuya_ver, DEFAULT_TUYA_VER, sizeof(g_settings.tuya_ver) - 1);

    g_settings.dht_gpio = DEFAULT_DHT22_GPIO;
    g_settings.ext_sensor_en = DEFAULT_EXT_SENSOR_EN;
    strncpy(g_settings.ext_run_mode, DEFAULT_EXT_RUN_MODE, sizeof(g_settings.ext_run_mode) - 1);
    g_settings.ext_target_rh = DEFAULT_EXT_TARGET_RH;
    g_settings.ext_hyst_rh = DEFAULT_EXT_HYST_RH;
    g_settings.ext_rh_offset = 0.0f;
    g_settings.comp_guard_sec = DEFAULT_COMP_GUARD_SEC;
    g_settings.sched_night_en = false;
    strcpy(g_settings.sched_night_start, "22:30");
    strcpy(g_settings.sched_night_end, "07:00");
    strcpy(g_settings.sched_night_fan, "low");
    g_settings.sched_day_en = false;
    strcpy(g_settings.sched_day_start, "09:00");
    strcpy(g_settings.sched_day_end, "18:00");
    g_settings.sched_day_rh = 50;
    g_settings.eco_mode = false;
}

static void nvs_get_str_safe(nvs_handle_t h, const char *key, char *dst, size_t sz)
{
    size_t len = sz;
    if (nvs_get_str(h, key, dst, &len) != ESP_OK) {
        dst[sz - 1] = '\0';
    }
}

void app_settings_init(void)
{
    set_defaults();
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        ESP_LOGI(TAG, "NVS gol - folosesc valorile implicite");
        return;
    }
    nvs_get_str_safe(h, "w_ssid", g_settings.wifi_ssid, sizeof(g_settings.wifi_ssid));
    nvs_get_str_safe(h, "w_pass", g_settings.wifi_password, sizeof(g_settings.wifi_password));
    nvs_get_str_safe(h, "t_reg", g_settings.tuya_region, sizeof(g_settings.tuya_region));
    nvs_get_str_safe(h, "t_cid", g_settings.tuya_client_id, sizeof(g_settings.tuya_client_id));
    nvs_get_str_safe(h, "t_sec", g_settings.tuya_client_secret, sizeof(g_settings.tuya_client_secret));
    nvs_get_str_safe(h, "t_did", g_settings.tuya_dev_id, sizeof(g_settings.tuya_dev_id));
    nvs_get_str_safe(h, "t_key", g_settings.tuya_local_key, sizeof(g_settings.tuya_local_key));
    nvs_get_str_safe(h, "t_ip", g_settings.tuya_ip, sizeof(g_settings.tuya_ip));
    nvs_get_str_safe(h, "t_ver", g_settings.tuya_ver, sizeof(g_settings.tuya_ver));
    nvs_get_str_safe(h, "e_mode", g_settings.ext_run_mode, sizeof(g_settings.ext_run_mode));

    int32_t v = 0;
    if (nvs_get_i32(h, "dht_gpio", &v) == ESP_OK && v >= 0 && v <= 39) g_settings.dht_gpio = v;
    if (nvs_get_i32(h, "e_en", &v) == ESP_OK) g_settings.ext_sensor_en = (v != 0);
    if (nvs_get_i32(h, "e_tgt", &v) == ESP_OK && v >= 30 && v <= 80) g_settings.ext_target_rh = v;
    if (nvs_get_i32(h, "e_hyst", &v) == ESP_OK && v >= 1 && v <= 5) g_settings.ext_hyst_rh = v;
    if (nvs_get_i32(h, "e_off_x10", &v) == ESP_OK && v >= -250 && v <= 250) {
        g_settings.ext_rh_offset = (float)v / 10.0f;
    } else if (nvs_get_i32(h, "e_off", &v) == ESP_OK && v >= -25 && v <= 25) {
        g_settings.ext_rh_offset = (float)v;
    }
    if (nvs_get_i32(h, "c_grd", &v) == ESP_OK && v >= 30 && v <= 600) g_settings.comp_guard_sec = v;
    if (nvs_get_i32(h, "s_ngt", &v) == ESP_OK) g_settings.sched_night_en = (v != 0);
    nvs_get_str_safe(h, "s_ngt_s", g_settings.sched_night_start, sizeof(g_settings.sched_night_start));
    nvs_get_str_safe(h, "s_ngt_e", g_settings.sched_night_end, sizeof(g_settings.sched_night_end));
    nvs_get_str_safe(h, "s_ngt_f", g_settings.sched_night_fan, sizeof(g_settings.sched_night_fan));
    if (nvs_get_i32(h, "s_day", &v) == ESP_OK) g_settings.sched_day_en = (v != 0);
    nvs_get_str_safe(h, "s_day_s", g_settings.sched_day_start, sizeof(g_settings.sched_day_start));
    nvs_get_str_safe(h, "s_day_e", g_settings.sched_day_end, sizeof(g_settings.sched_day_end));
    if (nvs_get_i32(h, "s_day_rh", &v) == ESP_OK && v >= 30 && v <= 80) g_settings.sched_day_rh = v;
    if (nvs_get_i32(h, "eco_en", &v) == ESP_OK) g_settings.eco_mode = (v != 0);
    nvs_close(h);

    if (strcmp(g_settings.ext_run_mode, "cleaning") != 0 && strcmp(g_settings.ext_run_mode, "drying") != 0) {
        strcpy(g_settings.ext_run_mode, "cleaning");
    }
    if (!g_settings.tuya_ver[0]) strcpy(g_settings.tuya_ver, "auto");
}

void app_settings_save(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGE(TAG, "Nu pot deschide NVS pentru scriere");
        return;
    }
    nvs_set_str(h, "w_ssid", g_settings.wifi_ssid);
    nvs_set_str(h, "w_pass", g_settings.wifi_password);
    nvs_set_str(h, "t_reg", g_settings.tuya_region);
    nvs_set_str(h, "t_cid", g_settings.tuya_client_id);
    nvs_set_str(h, "t_sec", g_settings.tuya_client_secret);
    nvs_set_str(h, "t_did", g_settings.tuya_dev_id);
    nvs_set_str(h, "t_key", g_settings.tuya_local_key);
    nvs_set_str(h, "t_ip", g_settings.tuya_ip);
    nvs_set_str(h, "t_ver", g_settings.tuya_ver);
    nvs_set_str(h, "e_mode", g_settings.ext_run_mode);

    nvs_set_i32(h, "dht_gpio", g_settings.dht_gpio);
    nvs_set_i32(h, "e_en", g_settings.ext_sensor_en ? 1 : 0);
    nvs_set_i32(h, "e_tgt", g_settings.ext_target_rh);
    nvs_set_i32(h, "e_hyst", g_settings.ext_hyst_rh);
    nvs_set_i32(h, "e_off_x10", (int32_t)roundf(g_settings.ext_rh_offset * 10.0f));
    nvs_set_i32(h, "c_grd", g_settings.comp_guard_sec);
    nvs_set_i32(h, "s_ngt", g_settings.sched_night_en ? 1 : 0);
    nvs_set_str(h, "s_ngt_s", g_settings.sched_night_start);
    nvs_set_str(h, "s_ngt_e", g_settings.sched_night_end);
    nvs_set_str(h, "s_ngt_f", g_settings.sched_night_fan);
    nvs_set_i32(h, "s_day", g_settings.sched_day_en ? 1 : 0);
    nvs_set_str(h, "s_day_s", g_settings.sched_day_start);
    nvs_set_str(h, "s_day_e", g_settings.sched_day_end);
    nvs_set_i32(h, "s_day_rh", g_settings.sched_day_rh);
    nvs_set_i32(h, "eco_en", g_settings.eco_mode ? 1 : 0);
    nvs_commit(h);
    nvs_close(h);
}

void app_settings_reset_wifi(void)
{
    g_settings.wifi_ssid[0] = '\0';
    g_settings.wifi_password[0] = '\0';
    app_settings_save();
}
