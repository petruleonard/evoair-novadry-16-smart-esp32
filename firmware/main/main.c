#include "app_config.h"
#include "app_settings.h"
#include "wifi_manager.h"
#include "tuya_local.h"
#include "web_server.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_system.h"

static const char *TAG = "main";

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    app_settings_init();
    wifi_manager_init();
    tuya_local_init();
    web_server_start();

    gpio_config_t btn = {
        .pin_bit_mask = (1ULL << BOOT_BTN_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&btn);

    ESP_LOGI(TAG, "Evoair Novadry 16 Smart Controller (%s) pornit!", FW_VERSION);
    int held_ms = 0;
    while (1) {
        if (gpio_get_level(BOOT_BTN_GPIO) == 0) {
            held_ms += 200;
            if (held_ms >= 3000) {
                ESP_LOGW(TAG, "Buton BOOT tinut 3s -> Resetare Wi-Fi & repornire in mod AP");
                app_settings_reset_wifi();
                vTaskDelay(pdMS_TO_TICKS(300));
                esp_restart();
            }
        } else {
            held_ms = 0;
        }
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}
