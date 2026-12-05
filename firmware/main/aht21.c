#include "aht21.h"

#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "aht21";
static i2c_master_bus_handle_t s_bus = NULL;
static i2c_master_dev_handle_t s_dev = NULL;
static bool s_present = false;

static uint8_t aht21_crc8(const uint8_t *data, size_t len)
{
    uint8_t crc = 0xFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            if (crc & 0x80) crc = (uint8_t)((crc << 1) ^ 0x31);
            else crc <<= 1;
        }
    }
    return crc;
}

bool aht21_init(void)
{
    if (!s_bus) {
        i2c_master_bus_config_t bus_cfg = {
            .i2c_port = I2C_NUM_0,
            .sda_io_num = AHT21_I2C_SDA_GPIO,
            .scl_io_num = AHT21_I2C_SCL_GPIO,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .flags.enable_internal_pullup = true,
        };
        if (i2c_new_master_bus(&bus_cfg, &s_bus) != ESP_OK) {
            ESP_LOGW(TAG, "Nu s-a putut initializa magistrala I2C (SDA=%d, SCL=%d)",
                     AHT21_I2C_SDA_GPIO, AHT21_I2C_SCL_GPIO);
            s_bus = NULL;
            return false;
        }
    }

    if (i2c_master_probe(s_bus, AHT21_I2C_ADDR, 100) != ESP_OK) {
        s_present = false;
        return false;
    }

    if (!s_dev) {
        i2c_device_config_t dev_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = AHT21_I2C_ADDR,
            .scl_speed_hz = 100000,
        };
        if (i2c_master_bus_add_device(s_bus, &dev_cfg, &s_dev) != ESP_OK) {
            s_dev = NULL;
            s_present = false;
            return false;
        }
    }

    vTaskDelay(pdMS_TO_TICKS(45));
    uint8_t status_cmd = 0x71;
    uint8_t status = 0;
    if (i2c_master_transmit_receive(s_dev, &status_cmd, 1, &status, 1, 100) == ESP_OK) {
        if ((status & 0x08) == 0) {
            uint8_t init_cmd[3] = {0xBE, 0x08, 0x00};
            i2c_master_transmit(s_dev, init_cmd, sizeof(init_cmd), 100);
            vTaskDelay(pdMS_TO_TICKS(15));
        }
    }

    s_present = true;
    ESP_LOGI(TAG, "AHT21 detectat pe I2C 0x%02X (SDA=%d, SCL=%d)",
             AHT21_I2C_ADDR, AHT21_I2C_SDA_GPIO, AHT21_I2C_SCL_GPIO);
    return true;
}

bool aht21_is_present(void)
{
    return s_present;
}

bool aht21_read(float *out_temp_c, float *out_hum)
{
    if (!s_present && !aht21_init()) return false;
    if (!s_dev) return false;

    uint8_t trig[3] = {0xAC, 0x33, 0x00};
    if (i2c_master_transmit(s_dev, trig, sizeof(trig), 100) != ESP_OK) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(85));

    uint8_t buf[7] = {0};
    if (i2c_master_receive(s_dev, buf, sizeof(buf), 100) != ESP_OK) {
        return false;
    }
    if (buf[0] & 0x80) {
        vTaskDelay(pdMS_TO_TICKS(20));
        if (i2c_master_receive(s_dev, buf, sizeof(buf), 100) != ESP_OK) return false;
        if (buf[0] & 0x80) return false;
    }
    if (aht21_crc8(buf, 6) != buf[6]) {
        ESP_LOGW(TAG, "AHT21 CRC invalid");
        return false;
    }

    uint32_t raw_h = ((uint32_t)buf[1] << 12) | ((uint32_t)buf[2] << 4) | ((uint32_t)(buf[3] >> 4));
    uint32_t raw_t = (((uint32_t)buf[3] & 0x0F) << 16) | ((uint32_t)buf[4] << 8) | (uint32_t)buf[5];
    float hum = ((float)raw_h * 100.0f) / 1048576.0f;
    float temp = (((float)raw_t * 200.0f) / 1048576.0f) - 50.0f;

    if (hum < 0.0f) hum = 0.0f;
    if (hum > 100.0f) hum = 100.0f;
    if (temp < -40.0f || temp > 85.0f) return false;

    if (out_hum) *out_hum = hum;
    if (out_temp_c) *out_temp_c = temp;
    return true;
}
