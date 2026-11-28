#include "wifi_manager.h"
#include "app_config.h"
#include "app_settings.h"

#include <string.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_sntp.h"
#include "mdns.h"
#include "lwip/sockets.h"

static const char *TAG = "wifi_mgr";
static esp_netif_t *s_sta_netif = NULL;
static esp_netif_t *s_ap_netif = NULL;
static bool s_connected = false;
static bool s_ap_mode = false;
static bool s_dns_started = false;
static char s_ip_str[20] = "0.0.0.0";
static bool s_mdns_started = false;
static bool s_sntp_started = false;
static int s_retry_count = 0;

static void captive_dns_task(void *arg)
{
    (void)arg;
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        s_dns_started = false;
        vTaskDelete(NULL);
        return;
    }
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(53);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(sock);
        s_dns_started = false;
        vTaskDelete(NULL);
        return;
    }
    struct timeval tv = {.tv_sec = 1, .tv_usec = 0};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    uint8_t buf[512];
    ESP_LOGI(TAG, "Captive Portal DNS pornit pe port 53 -> 192.168.4.1");
    while (s_ap_mode) {
        struct sockaddr_in from = {0};
        socklen_t flen = sizeof(from);
        int len = recvfrom(sock, buf, sizeof(buf) - 16, 0, (struct sockaddr *)&from, &flen);
        if (len < 12) continue;

        // Construim raspuns DNS A record cu 192.168.4.1
        // Gasim sfarsitul intrebarii (QNAME + QTYPE(2) + QCLASS(2)) ca sa nu corupem pachetele cu EDNS0 (ARCOUNT>0)
        int qend = 12;
        while (qend < len && buf[qend] != 0) {
            if ((buf[qend] & 0xC0) == 0xC0) { qend += 2; goto qname_done; }
            qend += buf[qend] + 1;
        }
        qend++; // null label
    qname_done:
        qend += 4; // QTYPE + QCLASS
        if (qend > len || qend + 16 > (int)sizeof(buf)) continue;

        buf[2] |= 0x80; // QR = 1 (Response)
        buf[3] |= 0x80; // RA = 1
        buf[6] = 0; buf[7] = 1; // ANCOUNT = 1
        buf[8] = 0; buf[9] = 0; // NSCOUNT = 0
        buf[10] = 0; buf[11] = 0; // ARCOUNT = 0

        int pos = qend;
        // Pointer la numele din intrebare (offset 12)
        buf[pos++] = 0xC0; buf[pos++] = 0x0C;
        buf[pos++] = 0x00; buf[pos++] = 0x01; // TYPE A
        buf[pos++] = 0x00; buf[pos++] = 0x01; // CLASS IN
        buf[pos++] = 0x00; buf[pos++] = 0x00; buf[pos++] = 0x00; buf[pos++] = 0x3C; // TTL 60s
        buf[pos++] = 0x00; buf[pos++] = 0x04; // RDLENGTH 4
        buf[pos++] = 192;  buf[pos++] = 168;  buf[pos++] = 4;    buf[pos++] = 1;
        sendto(sock, buf, pos, 0, (struct sockaddr *)&from, flen);
    }
    close(sock);
    s_dns_started = false;
    vTaskDelete(NULL);
}

static void start_captive_dns(void)
{
    if (s_dns_started) return;
    s_dns_started = true;
    xTaskCreate(captive_dns_task, "captive_dns", 3072, NULL, 4, NULL);
}

static void start_mdns_and_sntp(void)
{
    if (!s_mdns_started) {
        if (mdns_init() == ESP_OK) {
            mdns_hostname_set(MDNS_HOSTNAME);
            mdns_instance_name_set("Evoair Novadry 16 Smart");
            mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
            s_mdns_started = true;
            ESP_LOGI(TAG, "mDNS activ: http://%s.local/", MDNS_HOSTNAME);
        }
    }
    if (!s_sntp_started) {
        setenv("TZ", "EET-2EEST,M3.5.0/3,M10.5.0/4", 1);
        tzset();
        esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, "pool.ntp.org");
        esp_sntp_init();
        s_sntp_started = true;
    }
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (g_settings.wifi_ssid[0] != '\0') {
            esp_wifi_connect();
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_connected = false;
        strcpy(s_ip_str, "0.0.0.0");
        if (g_settings.wifi_ssid[0] == '\0') {
            return;
        }
        s_retry_count++;
        if (s_retry_count >= 12 && !s_ap_mode) {
            ESP_LOGW(TAG, "Wi-Fi nu s-a conectat dupa %d incercari; pornesc AP %s", s_retry_count, AP_SETUP_SSID);
            s_ap_mode = true;
            wifi_config_t ap_cfg = {0};
            strncpy((char *)ap_cfg.ap.ssid, AP_SETUP_SSID, sizeof(ap_cfg.ap.ssid) - 1);
            ap_cfg.ap.ssid_len = strlen(AP_SETUP_SSID);
            ap_cfg.ap.channel = 6;
            ap_cfg.ap.beacon_interval = 100;
            ap_cfg.ap.max_connection = 4;
            ap_cfg.ap.authmode = WIFI_AUTH_OPEN;
            esp_wifi_set_mode(WIFI_MODE_APSTA);
            esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);
            start_captive_dns();
        } else {
            esp_wifi_connect();
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_START) {
        ESP_LOGI(TAG, "SoftAP pornit!");
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
        ESP_LOGI(TAG, "Telefon conectat la SoftAP!");
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *evt = (ip_event_got_ip_t *)data;
        snprintf(s_ip_str, sizeof(s_ip_str), IPSTR, IP2STR(&evt->ip_info.ip));
        s_connected = true;
        s_retry_count = 0;
        ESP_LOGI(TAG, "Conectat Wi-Fi! IP: %s", s_ip_str);
        start_mdns_and_sntp();
        wifi_manager_apply_eco(g_settings.eco_mode);
    }
}

void wifi_manager_init(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_sta_netif = esp_netif_create_default_wifi_sta();
    s_ap_netif = esp_netif_create_default_wifi_ap();
    (void)s_sta_netif;
    (void)s_ap_netif;

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    if (g_settings.wifi_ssid[0] != '\0') {
        wifi_config_t sta_cfg = {0};
        strncpy((char *)sta_cfg.sta.ssid, g_settings.wifi_ssid, sizeof(sta_cfg.sta.ssid) - 1);
        strncpy((char *)sta_cfg.sta.password, g_settings.wifi_password, sizeof(sta_cfg.sta.password) - 1);
        sta_cfg.sta.threshold.authmode = WIFI_AUTH_OPEN;
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_cfg));
        ESP_ERROR_CHECK(esp_wifi_start());
        ESP_LOGI(TAG, "Pornire Wi-Fi STA spre '%s'", g_settings.wifi_ssid);
    } else {
        s_ap_mode = true;
        wifi_config_t empty_sta = {0};
        wifi_config_t ap_cfg = {0};
        strncpy((char *)ap_cfg.ap.ssid, AP_SETUP_SSID, sizeof(ap_cfg.ap.ssid) - 1);
        ap_cfg.ap.ssid_len = strlen(AP_SETUP_SSID);
        ap_cfg.ap.channel = 6;
        ap_cfg.ap.beacon_interval = 100;
        ap_cfg.ap.max_connection = 4;
        ap_cfg.ap.authmode = WIFI_AUTH_OPEN;
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &empty_sta));
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
        ESP_ERROR_CHECK(esp_wifi_start());
        esp_wifi_set_ps(WIFI_PS_NONE);
        esp_wifi_set_max_tx_power(78);
        strcpy(s_ip_str, "192.168.4.1");
        start_captive_dns();
        ESP_LOGI(TAG, "Wi-Fi neconfigurat -> AP Setup pornit: %s (192.168.4.1)", AP_SETUP_SSID);
    }
}

bool wifi_manager_is_connected(void) { return s_connected; }
bool wifi_manager_is_ap_mode(void) { return s_ap_mode; }

int wifi_manager_get_rssi(void)
{
    if (!s_connected) return 0;
    wifi_ap_record_t ap = {0};
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) return ap.rssi;
    return 0;
}

void wifi_manager_apply_eco(bool eco_en)
{
    if (s_ap_mode && !s_connected) return;
    if (!eco_en) {
        esp_pm_config_t pm = {
            .max_freq_mhz = 160,
            .min_freq_mhz = 160,
            .light_sleep_enable = false,
        };
        esp_pm_configure(&pm);
        esp_wifi_set_ps(WIFI_PS_NONE);
        esp_wifi_set_max_tx_power(78); // 19.5 dBm
        return;
    }
    esp_pm_config_t pm = {
        .max_freq_mhz = 80,
        .min_freq_mhz = 40,
        .light_sleep_enable = true,
    };
    esp_pm_configure(&pm);
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
    int rssi = wifi_manager_get_rssi();
    int8_t pwr = 78;
    if (rssi != 0) {
        if (rssi >= -45) pwr = 34;       // ~8.5 dBm (foarte aproape de router)
        else if (rssi >= -62) pwr = 52;  // ~13 dBm
        else if (rssi >= -74) pwr = 66;  // ~16.5 dBm
        else pwr = 78;                   // 19.5 dBm
    }
    esp_wifi_set_max_tx_power(pwr);
}

int wifi_manager_get_tx_power_dbm(void)
{
    int8_t pwr = 78;
    if (esp_wifi_get_max_tx_power(&pwr) == ESP_OK) {
        return pwr / 4;
    }
    return 19;
}

void wifi_manager_get_ip(char *buf, size_t sz)
{
    if (!buf || sz == 0) return;
    strncpy(buf, s_ip_str, sz - 1);
    buf[sz - 1] = '\0';
}
