#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void wifi_manager_init(void);
bool wifi_manager_is_connected(void);
bool wifi_manager_is_ap_mode(void);
int wifi_manager_get_rssi(void);
void wifi_manager_get_ip(char *buf, size_t sz);
void wifi_manager_apply_eco(bool eco_en);
int wifi_manager_get_tx_power_dbm(void);

#ifdef __cplusplus
}
#endif
