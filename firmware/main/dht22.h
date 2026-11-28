#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool ok;
    float humidity;
    float temp_c;
    uint32_t last_ok_sec;
    uint32_t err_count;
} dht22_reading_t;

void dht22_init(int gpio_num);
bool dht22_read(int gpio_num, dht22_reading_t *out);
void dht22_get_cached(dht22_reading_t *out);

#ifdef __cplusplus
}
#endif
