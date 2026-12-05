#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AHT21_I2C_SDA_GPIO 21
#define AHT21_I2C_SCL_GPIO 22
#define AHT21_I2C_ADDR     0x38

bool aht21_init(void);
bool aht21_is_present(void);
bool aht21_read(float *out_temp_c, float *out_hum);

#ifdef __cplusplus
}
#endif
