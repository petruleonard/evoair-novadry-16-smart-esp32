#pragma once

// ============================================================================
// Evoair Novadry 16 Smart — ESP32 Controller (Zero hardcoded credentials)
// Toate setarile (Wi-Fi, Tuya IP/ID/LocalKey, DHT22 GPIO) se configureaza
// din Portalul AP ("Evoair-Setup" -> http://192.168.4.1) sau din UI Web.
// ============================================================================

#define DEFAULT_WIFI_SSID ""
#define DEFAULT_WIFI_PASSWORD ""

#define DEFAULT_TUYA_REGION "eu"
#define DEFAULT_TUYA_CLIENT_ID ""
#define DEFAULT_TUYA_CLIENT_SECRET ""
#define DEFAULT_TUYA_DEV_ID ""
#define DEFAULT_TUYA_LOCAL_KEY ""
#define DEFAULT_TUYA_IP ""
#define DEFAULT_TUYA_VER "auto"

#define DEFAULT_DHT22_GPIO 4
#define DEFAULT_EXT_SENSOR_EN false
#define DEFAULT_EXT_RUN_MODE "continuous"
#define DEFAULT_EXT_TARGET_RH 50
#define DEFAULT_EXT_HYST_RH 2
#define DEFAULT_COMP_GUARD_SEC 180

#define AP_SETUP_SSID "Evoair-Setup"
#define MDNS_HOSTNAME "evoair"
#define BOOT_BTN_GPIO 0
#define FW_VERSION "v1.0.0"
