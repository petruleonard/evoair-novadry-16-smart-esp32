#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool tuya_ok;
    char tuya_err[64];
    char tuya_ver_used[8];

    bool power;
    int target_humidity;   // 30..80 (internal target or ext target)
    int current_humidity;  // internal Evoair sensor %
    char mode[16];         // "dehumidify", "drying", "continuous"
    char fan_speed[8];     // "low" or "high"
    bool anion;
    bool child_lock;
    int countdown_hours;   // 0..24
    int fault;             // bit0 = tank full, bit1/2 = defrost

    char raw_dps_json[512];
    int32_t comp_guard_rem_s;
    uint32_t last_poll_sec;
} evoair_state_t;

void tuya_local_init(void);
void tuya_local_get_state(evoair_state_t *out);
bool tuya_local_apply_cmd(const char *cmd_json, char *err, size_t err_sz);
int tuya_local_scan_lan(char *out_json, size_t out_sz, int timeout_ms);
bool tuya_local_cloud_discover(const char *region, const char *cid, const char *sec,
                               char *out_json, size_t out_sz, char *err, size_t err_sz);
bool tuya_local_get_spec(char *out_json, size_t out_sz);

#ifdef __cplusplus
}
#endif
