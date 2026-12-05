#include "dht22.h"
#include "aht21.h"
#include "app_settings.h"

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_log.h"

static const char *TAG = "dht22";
static portMUX_TYPE s_dht_mux = portMUX_INITIALIZER_UNLOCKED;
static dht22_reading_t s_cached = {0};

static int dht_wait_level(gpio_num_t pin, int level, int timeout_us)
{
    int64_t start = esp_timer_get_time();
    while (gpio_get_level(pin) == level) {
        int elapsed = (int)(esp_timer_get_time() - start);
        if (elapsed >= timeout_us) return -1;
    }
    return (int)(esp_timer_get_time() - start);
}

void dht22_init(int gpio_num)
{
    aht21_init();
    if (gpio_num < 0 || gpio_num > 39) return;
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << gpio_num),
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);
    gpio_set_level((gpio_num_t)gpio_num, 1);
    ESP_LOGI(TAG, "DHT22 initializat pe GPIO %d", gpio_num);
}

static bool dht22_read_once(int gpio_num, int start_low_us, float *out_hum, float *out_temp, const char **err_stage)
{
    gpio_num_t pin = (gpio_num_t)gpio_num;
    uint8_t data[5] = {0};

    gpio_set_direction(pin, GPIO_MODE_INPUT);
    gpio_pullup_en(pin);
    esp_rom_delay_us(100);
    int idle_lvl = gpio_get_level(pin);
    if (idle_lvl == 0) {
        *err_stage = "linie blocata LOW";
        return false;
    }

    // Start pulse: push-pull LOW (2ms pentru DHT22, 18ms pentru DHT11)
    gpio_set_direction(pin, GPIO_MODE_OUTPUT);
    gpio_set_level(pin, 0);
    esp_rom_delay_us(start_low_us);
    int low_lvl = gpio_get_level(pin);

    portENTER_CRITICAL(&s_dht_mux);
    gpio_set_direction(pin, GPIO_MODE_INPUT);
    gpio_pullup_en(pin);

    // Measure rise time (pull-up check)
    int rise_us = dht_wait_level(pin, 0, 100);
    if (rise_us < 0) {
        portEXIT_CRITICAL(&s_dht_mux);
        *err_stage = "nu urca HIGH (fir/pullup lipsa)";
        return false;
    }

    // Wait for sensor ACK LOW (20-40us after release)
    int ack_delay = dht_wait_level(pin, 1, 200);
    if (ack_delay < 0) {
        portEXIT_CRITICAL(&s_dht_mux);
        static char msg[64];
        snprintf(msg, sizeof(msg), "lipsa raspuns (idle=%d low=%d rise=%dus)", idle_lvl, low_lvl, rise_us);
        *err_stage = msg;
        return false;
    }
    if (dht_wait_level(pin, 0, 120) < 0) {
        portEXIT_CRITICAL(&s_dht_mux);
        *err_stage = "timeout ACK LOW";
        return false;
    }
    if (dht_wait_level(pin, 1, 120) < 0) {
        portEXIT_CRITICAL(&s_dht_mux);
        *err_stage = "timeout ACK HIGH";
        return false;
    }

    for (int i = 0; i < 40; i++) {
        if (dht_wait_level(pin, 0, 90) < 0) {
            portEXIT_CRITICAL(&s_dht_mux);
            *err_stage = "timeout bit LOW";
            return false;
        }
        int high_us = dht_wait_level(pin, 1, 110);
        if (high_us < 0) {
            portEXIT_CRITICAL(&s_dht_mux);
            *err_stage = "timeout bit HIGH";
            return false;
        }
        data[i / 8] <<= 1;
        if (high_us > 45) {
            data[i / 8] |= 1;
        }
    }
    portEXIT_CRITICAL(&s_dht_mux);

    uint8_t sum = (uint8_t)(data[0] + data[1] + data[2] + data[3]);
    if (sum != data[4]) {
        *err_stage = "checksum gresit";
        return false;
    }

    uint16_t raw_h = ((uint16_t)data[0] << 8) | data[1];
    uint16_t raw_t = ((uint16_t)(data[2] & 0x7F) << 8) | data[3];
    float hum = raw_h * 0.1f;
    float temp = raw_t * 0.1f;
    if (data[2] & 0x80) temp = -temp;

    if (hum < 0.0f || hum > 100.0f || temp < -40.0f || temp > 80.0f) {
        *err_stage = "valori invalide";
        return false;
    }
    *out_hum = hum;
    *out_temp = temp;
    return true;
}

static float apply_rh_offset(float raw_hum)
{
    float v = raw_hum + (float)g_settings.ext_rh_offset;
    if (v < 0.0f) v = 0.0f;
    if (v > 100.0f) v = 100.0f;
    return v;
}

bool dht22_read(int gpio_num, dht22_reading_t *out)
{
    float h = 0.0f, t = 0.0f;
    const char *err_stage = "";
    bool ok = false;
    bool used_aht21 = false;
    if (aht21_is_present() || aht21_init()) {
        used_aht21 = true;
        ok = aht21_read(&t, &h);
        if (!ok) err_stage = "aht21_read";
    } else {
        if (gpio_num < 0 || gpio_num > 39) return false;
        int start_us = (s_cached.err_count % 2 == 1) ? 18000 : 2000;
        ok = dht22_read_once(gpio_num, start_us, &h, &t, &err_stage);
    }

    uint32_t now_s = (uint32_t)(esp_timer_get_time() / 1000000ULL);
    if (ok) {
        if (!s_cached.ok) {
            if (used_aht21) {
                ESP_LOGI(TAG, "AHT21 conectat pe I2C (SDA=%d, SCL=%d): %.1f%% RH, %.1f C",
                         AHT21_I2C_SDA_GPIO, AHT21_I2C_SCL_GPIO, h, t);
            } else {
                ESP_LOGI(TAG, "DHT22 conectat pe GPIO %d: %.1f%% RH, %.1f C", gpio_num, h, t);
            }
        }
        s_cached.ok = true;
        s_cached.humidity = h;
        s_cached.temp_c = t;
        s_cached.last_ok_sec = now_s;
        s_cached.err_count = 0;
    } else {
        s_cached.err_count++;
        if (s_cached.last_ok_sec == 0 || (now_s - s_cached.last_ok_sec) > 30) {
            s_cached.ok = false;
        }
        if (s_cached.err_count <= 2 || (s_cached.err_count % 5) == 0) {
            ESP_LOGW(TAG, "Citire %s esuata (%s, err=%lu)",
                     used_aht21 ? "AHT21" : "DHT22", err_stage, (unsigned long)s_cached.err_count);
        }
    }
    if (out) {
        *out = s_cached;
        out->humidity = apply_rh_offset(s_cached.humidity);
    }
    return ok;
}

void dht22_get_cached(dht22_reading_t *out)
{
    if (out) {
        *out = s_cached;
        out->humidity = apply_rh_offset(s_cached.humidity);
    }
}
