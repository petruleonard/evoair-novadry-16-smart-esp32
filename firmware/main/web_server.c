#include "web_server.h"
#include "app_config.h"
#include "app_settings.h"
#include "wifi_manager.h"
#include "dht22.h"
#include "tuya_local.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_http_server.h"
#include "esp_system.h"
#include "esp_heap_caps.h"
#include "esp_ota_ops.h"
#include "esp_image_format.h"
#include "esp_wifi.h"
#include "esp_log.h"
#include "cJSON.h"

static const char *TAG = "web_server";

extern const uint8_t index_html_start[] asm("_binary_index_html_start");
extern const uint8_t index_html_end[]   asm("_binary_index_html_end");
extern uint8_t temprature_sens_read(void);

static const char *PORTAL_HTML =
"<!DOCTYPE html><html lang='ro'><head><meta charset='UTF-8'>"
"<meta name='viewport' content='width=device-width,initial-scale=1,maximum-scale=1'>"
"<title>Evoair Setup Wi-Fi</title><style>"
"*{box-sizing:border-box;margin:0;padding:0;font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif}"
"body{min-height:100vh;background:linear-gradient(165deg,#030711,#081223);color:#f8fafc;display:flex;align-items:center;justify-content:center;padding:16px}"
".card{width:100%;max-width:400px;background:rgba(15,23,42,.88);border:1px solid rgba(34,211,238,.28);border-radius:22px;padding:20px;box-shadow:0 20px 50px rgba(0,0,0,.6)}"
"h1{font-size:18px;font-weight:800;margin-bottom:4px}h1 span{color:#22d3ee}"
".sub{font-size:12px;color:#94a3b8;margin-bottom:16px}"
"label{display:block;font-size:11px;font-weight:700;color:#cbd5e1;margin:10px 0 5px}"
"input{width:100%;padding:10px 12px;border-radius:12px;border:1px solid rgba(255,255,255,.14);background:#020617;color:#fff;font-size:14px;outline:none}"
"input:focus{border-color:#22d3ee}"
".btn{width:100%;margin-top:14px;padding:12px;border-radius:14px;border:1px solid rgba(34,211,238,.5);background:rgba(6,182,212,.25);color:#cffafe;font-size:14px;font-weight:800;cursor:pointer}"
".btn-sm{padding:7px 11px;border-radius:10px;border:1px solid rgba(52,211,153,.4);background:rgba(16,185,129,.18);color:#a7f3d0;font-size:11px;font-weight:700;cursor:pointer}"
".row{display:flex;justify-content:space-between;align-items:center;margin-top:8px}"
".nets{margin-top:8px;max-height:140px;overflow-y:auto;display:flex;flex-direction:column;gap:5px}"
".net{display:flex;justify-content:space-between;padding:9px 11px;border-radius:10px;background:rgba(2,6,23,.8);border:1px solid rgba(255,255,255,.08);color:#e2e8f0;font-size:12.5px;cursor:pointer;text-align:left}"
".net:hover{border-color:#22d3ee}"
".net.sel{border-color:#22d3ee;background:rgba(6,182,212,.22);color:#cffafe;font-weight:700}"
".msg{margin-top:12px;padding:10px 12px;border-radius:12px;font-size:12.5px;display:none}"
".ok{display:block;background:rgba(16,185,129,.18);border:1px solid rgba(52,211,153,.4);color:#a7f3d0}"
".err{display:block;background:rgba(244,63,94,.18);border:1px solid rgba(251,113,133,.4);color:#fecdd3}"
"details{margin-top:14px;border-top:1px solid rgba(255,255,255,.1);padding-top:10px}"
"summary{font-size:12px;color:#67e8f9;font-weight:700;cursor:pointer}"
"</style></head><body><div class='card'>"
"<h1>Evoair <span>Novadry 16 Smart</span></h1>"
"<p class='sub'>Conectează modulul ESP32 la rețeaua Wi-Fi a casei. Apoi deschide <b>http://evoair.local/</b>.</p>"
"<div class='row'><label style='margin:0'>Selectează rețeaua Wi-Fi</label>"
"<button type='button' class='btn-sm' onclick='scanWifi()' id='sbtn'>Scanează Wi-Fi</button></div>"
"<div id='nets' class='nets'></div>"
"<input id='ssid' type='hidden'>"
"<div style='margin-top:6px;text-align:right'><a href='#' onclick=\"var i=document.getElementById('ssid');i.type='text';i.placeholder='Nume rețea Wi-Fi';i.focus();this.style.display='none';return false;\" style='font-size:11px;color:#67e8f9;text-decoration:none'>Introdu SSID manual</a></div>"
"<label>Parolă Wi-Fi</label>"
"<input id='pass' type='password' placeholder='Parola Wi-Fi'>"
"<details><summary>Opțional: Cont Tuya Cloud (detectare automată după conectare)</summary>"
"<label>Regiune Tuya (eu / us / cn / in)</label><input id='treg' type='text' value='eu' placeholder='eu'>"
"<label>Tuya Client ID</label><input id='tcid' type='text' placeholder='Client ID din iot.tuya.com'>"
"<label>Tuya Client Secret</label><input id='tsec' type='password' placeholder='Client Secret din iot.tuya.com'>"
"</details>"
"<button type='button' class='btn' onclick='save()'>Salvează și Conectează</button>"
"<div id='msg' class='msg'></div>"
"</div><script>"
"async function scanWifi(){"
"const b=document.getElementById('sbtn'),n=document.getElementById('nets');"
"b.disabled=true;b.textContent='Scanez...';n.innerHTML='';"
"try{const r=await fetch('/api/wifi_scan');const d=await r.json();"
"(d.nets||[]).forEach(x=>{const btn=document.createElement('button');btn.type='button';btn.className='net';"
"btn.innerHTML='<span>'+x.ssid.replace(/</g,'&lt;')+'</span><span>'+x.rssi+' dBm</span>';"
"btn.onclick=()=>{document.querySelectorAll('.net').forEach(el=>el.classList.remove('sel'));btn.classList.add('sel');document.getElementById('ssid').value=x.ssid;document.getElementById('pass').focus();};"
"n.appendChild(btn);});}catch(e){}finally{b.disabled=false;b.textContent='Scanează Wi-Fi';}}"
"async function save(){"
"const m=document.getElementById('msg'),s=document.getElementById('ssid').value.trim(),p=document.getElementById('pass').value;"
"if(!s){m.className='msg err';m.textContent='Introdu numele rețelei Wi-Fi (SSID)!';return;}"
"const body={wifi_ssid:s,wifi_password:p};"
"const reg=document.getElementById('treg').value.trim(),cid=document.getElementById('tcid').value.trim(),sec=document.getElementById('tsec').value.trim();"
"if(reg)body.tuya_region=reg;if(cid)body.tuya_client_id=cid;if(sec)body.tuya_client_secret=sec;"
"try{const r=await fetch('/api/settings',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body)});"
"const d=await r.json();if(r.ok&&d.ok){m.className='msg ok';m.innerHTML='Salvat! ESP32 se conectează la <b>'+s+'</b>.<br>Conectează telefonul la Wi-Fi-ul casei și deschide <b>http://evoair.local/</b>';}else{m.className='msg err';m.textContent=d.error||'Eroare salvare';}}"
"catch(e){m.className='msg err';m.textContent='Eroare comunicare cu ESP32';}}"
"setTimeout(scanWifi,500);"
"</script></body></html>";

static esp_err_t send_json_resp(httpd_req_t *req, const char *json_str, int code)
{
    httpd_resp_set_status(req, code == 200 ? "200 OK" : "400 Bad Request");
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_sendstr(req, json_str);
}

static bool read_req_body(httpd_req_t *req, char *buf, size_t max_sz)
{
    int tot = req->content_len;
    if (tot <= 0 || tot >= (int)max_sz) return false;
    int got = 0;
    while (got < tot) {
        int r = httpd_req_recv(req, buf + got, tot - got);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            return false;
        }
        got += r;
    }
    buf[got] = '\0';
    return true;
}

static esp_err_t handle_root_get(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (wifi_manager_is_ap_mode() && !wifi_manager_is_connected()) {
        return httpd_resp_sendstr(req, PORTAL_HTML);
    }
    size_t len = (size_t)(index_html_end - index_html_start);
    return httpd_resp_send(req, (const char *)index_html_start, len);
}

static esp_err_t handle_wifi_scan_get(httpd_req_t *req)
{
    wifi_scan_config_t scan_cfg = { .show_hidden = false };
    esp_wifi_scan_start(&scan_cfg, true);
    uint16_t num = 12;
    wifi_ap_record_t recs[12];
    if (esp_wifi_scan_get_ap_records(&num, recs) != ESP_OK) num = 0;

    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < (int)num; i++) {
        if (recs[i].ssid[0] == '\0') continue;
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "ssid", (const char *)recs[i].ssid);
        cJSON_AddNumberToObject(o, "rssi", recs[i].rssi);
        cJSON_AddItemToArray(arr, o);
    }
    cJSON_AddItemToObject(root, "nets", arr);
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    esp_err_t ret = send_json_resp(req, out ? out : "{\"ok\":false}", 200);
    if (out) free(out);
    return ret;
}

static int get_flash_used_pct(void)
{
    static int s_pct = -1;
    if (s_pct >= 0) return s_pct;
    const esp_partition_t *part = esp_ota_get_running_partition();
    if (!part || part->size == 0) { s_pct = 0; return 0; }
    esp_partition_pos_t pos = { .offset = part->address, .size = part->size };
    esp_image_metadata_t meta = {0};
    if (esp_image_get_metadata(&pos, &meta) == ESP_OK && meta.image_len > 0) {
        s_pct = (int)(((uint64_t)meta.image_len * 100ULL) / part->size);
        if (s_pct > 100) s_pct = 100;
    } else {
        s_pct = 0;
    }
    return s_pct;
}

static int get_cpu_used_pct(void)
{
    static uint32_t s_prev_idle = 0;
    static uint32_t s_prev_total = 0;
    static int s_last_pct = 0;

    UBaseType_t n = uxTaskGetNumberOfTasks();
    TaskStatus_t *tasks = malloc(n * sizeof(TaskStatus_t));
    if (!tasks) return s_last_pct;

    uint32_t total = 0;
    UBaseType_t got = uxTaskGetSystemState(tasks, n, &total);
    uint32_t idle = 0;
    for (UBaseType_t i = 0; i < got; i++) {
        if (strncmp(tasks[i].pcTaskName, "IDLE", 4) == 0) {
            idle += tasks[i].ulRunTimeCounter;
        }
    }
    free(tasks);

    uint32_t dt = total - s_prev_total;
    uint32_t di = idle - s_prev_idle;
    if (s_prev_total > 0 && dt > 0) {
        // Pe dual-core, suma IDLE0 + IDLE1 poate fi ~2x total
        uint32_t cores = portNUM_PROCESSORS;
        uint32_t idle_pct = (uint32_t)(((uint64_t)di * 100ULL) / ((uint64_t)dt * cores));
        if (idle_pct > 100) idle_pct = 100;
        s_last_pct = (int)(100 - idle_pct);
    }
    s_prev_total = total;
    s_prev_idle = idle;
    return s_last_pct;
}

static esp_err_t handle_status_get(httpd_req_t *req)
{
    evoair_state_t st;
    tuya_local_get_state(&st);
    dht22_reading_t dht;
    dht22_get_cached(&dht);
    char ip[20] = {0};
    wifi_manager_get_ip(ip, sizeof(ip));

    time_t now = time(NULL);
    struct tm tm_now = {0};
    localtime_r(&now, &tm_now);
    char time_buf[16] = {0};
    if (tm_now.tm_year > 120) snprintf(time_buf, sizeof(time_buf), "%02d:%02d:%02d", tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec);
    else strcpy(time_buf, "--:--:--");

    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddStringToObject(root, "fw_version", FW_VERSION);
    cJSON_AddBoolToObject(root, "wifi_connected", wifi_manager_is_connected());
    cJSON_AddBoolToObject(root, "ap_mode", wifi_manager_is_ap_mode());
    cJSON_AddStringToObject(root, "esp_ip", ip);
    cJSON_AddNumberToObject(root, "wifi_rssi", wifi_manager_get_rssi());
    cJSON_AddStringToObject(root, "local_time", time_buf);

    uint32_t heap_tot = heap_caps_get_total_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    uint32_t heap_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    int ram_pct = heap_tot ? (int)(((uint64_t)(heap_tot - heap_free) * 100ULL) / heap_tot) : 0;
    cJSON *jsys = cJSON_CreateObject();
    cJSON_AddNumberToObject(jsys, "cpu_pct", get_cpu_used_pct());
    cJSON_AddNumberToObject(jsys, "ram_pct", ram_pct);
    cJSON_AddNumberToObject(jsys, "flash_pct", get_flash_used_pct());
    float chip_t = (temprature_sens_read() - 32.0f) / 1.8f;
    cJSON_AddNumberToObject(jsys, "chip_temp_c", ((int)(chip_t * 10 + 0.5f)) / 10.0);
    cJSON_AddBoolToObject(jsys, "eco_mode", g_settings.eco_mode);
    cJSON_AddNumberToObject(jsys, "tx_dbm", wifi_manager_get_tx_power_dbm());
    cJSON_AddItemToObject(root, "sys", jsys);

    cJSON_AddStringToObject(root, "sensor_mode", g_settings.ext_sensor_en ? "external" : "internal");
    cJSON_AddStringToObject(root, "ext_run_mode", g_settings.ext_run_mode);
    cJSON_AddNumberToObject(root, "ext_target_rh", g_settings.ext_target_rh);
    cJSON_AddNumberToObject(root, "ext_hyst_rh", g_settings.ext_hyst_rh);
    cJSON_AddNumberToObject(root, "ext_rh_offset", ((int)roundf(g_settings.ext_rh_offset * 10.0f)) / 10.0);
    cJSON_AddNumberToObject(root, "comp_guard_sec", g_settings.comp_guard_sec);
    cJSON_AddNumberToObject(root, "comp_guard_rem_s", st.comp_guard_rem_s);

    cJSON *jdht = cJSON_CreateObject();
    cJSON_AddBoolToObject(jdht, "ok", dht.ok);
    cJSON_AddNumberToObject(jdht, "humidity", dht.ok ? ((int)(dht.humidity * 10 + 0.5f)) / 10.0 : 0.0);
    cJSON_AddNumberToObject(jdht, "temp_c", dht.ok ? ((int)(dht.temp_c * 10 + 0.5f)) / 10.0 : 0.0);
    cJSON_AddNumberToObject(jdht, "gpio", g_settings.dht_gpio);
    cJSON_AddItemToObject(root, "dht22", jdht);

    cJSON *jevo = cJSON_CreateObject();
    cJSON_AddBoolToObject(jevo, "ok", st.tuya_ok);
    cJSON_AddStringToObject(jevo, "error", st.tuya_err);
    cJSON_AddStringToObject(jevo, "tuya_ver", st.tuya_ver_used[0] ? st.tuya_ver_used : g_settings.tuya_ver);
    cJSON_AddStringToObject(jevo, "tuya_ip", g_settings.tuya_ip);
    cJSON_AddBoolToObject(jevo, "power", st.power);
    cJSON_AddNumberToObject(jevo, "target_humidity", g_settings.ext_sensor_en ? g_settings.ext_target_rh : st.target_humidity);
    cJSON_AddNumberToObject(jevo, "internal_target_rh", st.target_humidity);
    cJSON_AddNumberToObject(jevo, "current_humidity", st.current_humidity);
    cJSON_AddStringToObject(jevo, "mode", st.mode);
    cJSON_AddStringToObject(jevo, "fan_speed", st.fan_speed);
    cJSON_AddBoolToObject(jevo, "anion", st.anion);
    cJSON_AddBoolToObject(jevo, "child_lock", st.child_lock);
    cJSON_AddNumberToObject(jevo, "countdown_hours", st.countdown_hours);
    cJSON_AddNumberToObject(jevo, "fault", st.fault);
    cJSON *raw = cJSON_Parse(st.raw_dps_json);
    cJSON_AddItemToObject(jevo, "dps", raw ? raw : cJSON_CreateObject());
    cJSON_AddItemToObject(root, "evoair", jevo);

    cJSON *jsched = cJSON_CreateObject();
    cJSON_AddBoolToObject(jsched, "night_en", g_settings.sched_night_en);
    cJSON_AddStringToObject(jsched, "night_start", g_settings.sched_night_start);
    cJSON_AddStringToObject(jsched, "night_end", g_settings.sched_night_end);
    cJSON_AddStringToObject(jsched, "night_fan", g_settings.sched_night_fan);
    cJSON_AddBoolToObject(jsched, "day_en", g_settings.sched_day_en);
    cJSON_AddStringToObject(jsched, "day_start", g_settings.sched_day_start);
    cJSON_AddStringToObject(jsched, "day_end", g_settings.sched_day_end);
    cJSON_AddNumberToObject(jsched, "day_rh", g_settings.sched_day_rh);
    cJSON_AddItemToObject(root, "schedules", jsched);

    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    esp_err_t ret = send_json_resp(req, out ? out : "{\"ok\":false}", 200);
    if (out) free(out);
    return ret;
}

static esp_err_t handle_control_post(httpd_req_t *req)
{
    char body[512];
    if (!read_req_body(req, body, sizeof(body))) {
        return send_json_resp(req, "{\"ok\":false,\"error\":\"Body invalid\"}", 400);
    }
    char err[96] = {0};
    bool ok = tuya_local_apply_cmd(body, err, sizeof(err));
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", ok);
    if (!ok) cJSON_AddStringToObject(resp, "error", err[0] ? err : "Eroare comanda Tuya");
    char *out = cJSON_PrintUnformatted(resp);
    cJSON_Delete(resp);
    esp_err_t ret = send_json_resp(req, out ? out : "{\"ok\":false}", ok ? 200 : 400);
    if (out) free(out);
    return ret;
}

static esp_err_t handle_settings_get(httpd_req_t *req)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddStringToObject(root, "wifi_ssid", g_settings.wifi_ssid);
    cJSON_AddBoolToObject(root, "wifi_pass_set", g_settings.wifi_password[0] != '\0');
    cJSON_AddStringToObject(root, "tuya_region", g_settings.tuya_region);
    cJSON_AddStringToObject(root, "tuya_client_id", g_settings.tuya_client_id);
    cJSON_AddBoolToObject(root, "tuya_sec_set", g_settings.tuya_client_secret[0] != '\0');
    cJSON_AddStringToObject(root, "tuya_dev_id", g_settings.tuya_dev_id);
    cJSON_AddBoolToObject(root, "tuya_key_set", g_settings.tuya_local_key[0] != '\0');
    cJSON_AddStringToObject(root, "tuya_ip", g_settings.tuya_ip);
    cJSON_AddStringToObject(root, "tuya_ver", g_settings.tuya_ver);
    cJSON_AddNumberToObject(root, "dht_gpio", g_settings.dht_gpio);
    cJSON_AddNumberToObject(root, "ext_hyst_rh", g_settings.ext_hyst_rh);
    cJSON_AddNumberToObject(root, "ext_rh_offset", ((int)roundf(g_settings.ext_rh_offset * 10.0f)) / 10.0);
    cJSON_AddNumberToObject(root, "comp_guard_sec", g_settings.comp_guard_sec);
    cJSON_AddBoolToObject(root, "sched_night_en", g_settings.sched_night_en);
    cJSON_AddStringToObject(root, "sched_night_start", g_settings.sched_night_start);
    cJSON_AddStringToObject(root, "sched_night_end", g_settings.sched_night_end);
    cJSON_AddStringToObject(root, "sched_night_fan", g_settings.sched_night_fan);
    cJSON_AddBoolToObject(root, "sched_day_en", g_settings.sched_day_en);
    cJSON_AddStringToObject(root, "sched_day_start", g_settings.sched_day_start);
    cJSON_AddStringToObject(root, "sched_day_end", g_settings.sched_day_end);
    cJSON_AddNumberToObject(root, "sched_day_rh", g_settings.sched_day_rh);
    cJSON_AddBoolToObject(root, "eco_mode", g_settings.eco_mode);
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    esp_err_t ret = send_json_resp(req, out ? out : "{\"ok\":false}", 200);
    if (out) free(out);
    return ret;
}

static esp_err_t handle_settings_post(httpd_req_t *req)
{
    char body[768];
    if (!read_req_body(req, body, sizeof(body))) {
        return send_json_resp(req, "{\"ok\":false,\"error\":\"Body invalid\"}", 400);
    }
    cJSON *j = cJSON_Parse(body);
    if (!j || !cJSON_IsObject(j)) {
        if (j) cJSON_Delete(j);
        return send_json_resp(req, "{\"ok\":false,\"error\":\"JSON invalid\"}", 400);
    }

    bool wifi_changed = false;
    cJSON *it;
    if ((it = cJSON_GetObjectItem(j, "wifi_ssid")) != NULL && cJSON_IsString(it)) {
        if (strcmp(g_settings.wifi_ssid, it->valuestring) != 0) wifi_changed = true;
        strncpy(g_settings.wifi_ssid, it->valuestring, sizeof(g_settings.wifi_ssid) - 1);
    }
    if ((it = cJSON_GetObjectItem(j, "wifi_password")) != NULL && cJSON_IsString(it) && it->valuestring[0]) {
        strncpy(g_settings.wifi_password, it->valuestring, sizeof(g_settings.wifi_password) - 1);
        wifi_changed = true;
    }
    if ((it = cJSON_GetObjectItem(j, "tuya_region")) != NULL && cJSON_IsString(it) && it->valuestring[0]) {
        strncpy(g_settings.tuya_region, it->valuestring, sizeof(g_settings.tuya_region) - 1);
    }
    if ((it = cJSON_GetObjectItem(j, "tuya_client_id")) != NULL && cJSON_IsString(it)) {
        strncpy(g_settings.tuya_client_id, it->valuestring, sizeof(g_settings.tuya_client_id) - 1);
    }
    if ((it = cJSON_GetObjectItem(j, "tuya_client_secret")) != NULL && cJSON_IsString(it) && it->valuestring[0]) {
        strncpy(g_settings.tuya_client_secret, it->valuestring, sizeof(g_settings.tuya_client_secret) - 1);
    }
    if ((it = cJSON_GetObjectItem(j, "tuya_dev_id")) != NULL && cJSON_IsString(it)) {
        strncpy(g_settings.tuya_dev_id, it->valuestring, sizeof(g_settings.tuya_dev_id) - 1);
    }
    if ((it = cJSON_GetObjectItem(j, "tuya_local_key")) != NULL && cJSON_IsString(it) && it->valuestring[0]) {
        strncpy(g_settings.tuya_local_key, it->valuestring, sizeof(g_settings.tuya_local_key) - 1);
    }
    if ((it = cJSON_GetObjectItem(j, "tuya_ip")) != NULL && cJSON_IsString(it)) {
        strncpy(g_settings.tuya_ip, it->valuestring, sizeof(g_settings.tuya_ip) - 1);
    }
    if ((it = cJSON_GetObjectItem(j, "tuya_ver")) != NULL && cJSON_IsString(it) && it->valuestring[0]) {
        strncpy(g_settings.tuya_ver, it->valuestring, sizeof(g_settings.tuya_ver) - 1);
    }
    if ((it = cJSON_GetObjectItem(j, "dht_gpio")) != NULL && cJSON_IsNumber(it)) {
        int g = it->valueint;
        if (g >= 0 && g <= 39) {
            g_settings.dht_gpio = g;
            dht22_init(g);
        }
    }
    if ((it = cJSON_GetObjectItem(j, "ext_hyst_rh")) != NULL && cJSON_IsNumber(it)) {
        int h = it->valueint;
        if (h >= 1 && h <= 5) g_settings.ext_hyst_rh = h;
    }
    if ((it = cJSON_GetObjectItem(j, "ext_rh_offset")) != NULL && cJSON_IsNumber(it)) {
        float o = (float)it->valuedouble;
        if (o >= -25.0f && o <= 25.0f) g_settings.ext_rh_offset = roundf(o * 10.0f) / 10.0f;
    }
    if ((it = cJSON_GetObjectItem(j, "comp_guard_sec")) != NULL && cJSON_IsNumber(it)) {
        int c = it->valueint;
        if (c >= 30 && c <= 600) g_settings.comp_guard_sec = c;
    }
    if ((it = cJSON_GetObjectItem(j, "sched_night_en")) != NULL) {
        g_settings.sched_night_en = cJSON_IsTrue(it);
    }
    if ((it = cJSON_GetObjectItem(j, "sched_night_start")) != NULL && cJSON_IsString(it) && strlen(it->valuestring) == 5) {
        strncpy(g_settings.sched_night_start, it->valuestring, sizeof(g_settings.sched_night_start) - 1);
    }
    if ((it = cJSON_GetObjectItem(j, "sched_night_end")) != NULL && cJSON_IsString(it) && strlen(it->valuestring) == 5) {
        strncpy(g_settings.sched_night_end, it->valuestring, sizeof(g_settings.sched_night_end) - 1);
    }
    if ((it = cJSON_GetObjectItem(j, "sched_night_fan")) != NULL && cJSON_IsString(it)) {
        if (strcmp(it->valuestring, "low") == 0 || strcmp(it->valuestring, "high") == 0) {
            strncpy(g_settings.sched_night_fan, it->valuestring, sizeof(g_settings.sched_night_fan) - 1);
        }
    }
    if ((it = cJSON_GetObjectItem(j, "sched_day_en")) != NULL) {
        g_settings.sched_day_en = cJSON_IsTrue(it);
    }
    if ((it = cJSON_GetObjectItem(j, "sched_day_start")) != NULL && cJSON_IsString(it) && strlen(it->valuestring) == 5) {
        strncpy(g_settings.sched_day_start, it->valuestring, sizeof(g_settings.sched_day_start) - 1);
    }
    if ((it = cJSON_GetObjectItem(j, "sched_day_end")) != NULL && cJSON_IsString(it) && strlen(it->valuestring) == 5) {
        strncpy(g_settings.sched_day_end, it->valuestring, sizeof(g_settings.sched_day_end) - 1);
    }
    if ((it = cJSON_GetObjectItem(j, "sched_day_rh")) != NULL && cJSON_IsNumber(it)) {
        int rh = it->valueint;
        if (rh >= 30 && rh <= 80) g_settings.sched_day_rh = rh;
    }
    if ((it = cJSON_GetObjectItem(j, "eco_mode")) != NULL) {
        g_settings.eco_mode = cJSON_IsTrue(it);
        wifi_manager_apply_eco(g_settings.eco_mode);
    }
    cJSON_Delete(j);
    app_settings_save();

    char resp[128];
    snprintf(resp, sizeof(resp), "{\"ok\":true,\"reboot_needed\":%s}", wifi_changed ? "true" : "false");
    esp_err_t ret = send_json_resp(req, resp, 200);
    if (wifi_changed) {
        vTaskDelay(pdMS_TO_TICKS(500));
        esp_restart();
    }
    return ret;
}

static esp_err_t handle_scan_get(httpd_req_t *req)
{
    char arr_json[512];
    int cnt = tuya_local_scan_lan(arr_json, sizeof(arr_json), 4500);
    char resp[600];
    snprintf(resp, sizeof(resp), "{\"ok\":true,\"count\":%d,\"devices\":%s}", cnt, arr_json);
    return send_json_resp(req, resp, 200);
}

static esp_err_t handle_tuya_discover_post(httpd_req_t *req)
{
    char body[512];
    if (!read_req_body(req, body, sizeof(body))) {
        strcpy(body, "{}");
    }
    cJSON *j = cJSON_Parse(body);
    char reg[8] = {0}, cid[48] = {0}, sec[48] = {0};
    if (j && cJSON_IsObject(j)) {
        cJSON *it;
        if ((it = cJSON_GetObjectItem(j, "tuya_region")) && cJSON_IsString(it)) strncpy(reg, it->valuestring, sizeof(reg) - 1);
        if ((it = cJSON_GetObjectItem(j, "tuya_client_id")) && cJSON_IsString(it)) strncpy(cid, it->valuestring, sizeof(cid) - 1);
        if ((it = cJSON_GetObjectItem(j, "tuya_client_secret")) && cJSON_IsString(it)) strncpy(sec, it->valuestring, sizeof(sec) - 1);
    }
    if (j) cJSON_Delete(j);

    char dev_json[256], err[96] = {0};
    bool ok = tuya_local_cloud_discover(reg, cid, sec, dev_json, sizeof(dev_json), err, sizeof(err));
    char resp[384];
    if (ok) {
        snprintf(resp, sizeof(resp), "{\"ok\":true,\"device\":%s}", dev_json);
        return send_json_resp(req, resp, 200);
    }
    snprintf(resp, sizeof(resp), "{\"ok\":false,\"error\":\"%s\"}", err[0] ? err : "Detectare esuata");
    return send_json_resp(req, resp, 400);
}

static esp_err_t send_captive_redirect(httpd_req_t *req)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Connection", "close");
    return httpd_resp_sendstr(req, "<html><body><a href='http://192.168.4.1/'>Evoair Setup</a></body></html>");
}

static esp_err_t handle_captive_probe(httpd_req_t *req)
{
    if (wifi_manager_is_ap_mode() && !wifi_manager_is_connected()) {
        return send_captive_redirect(req);
    }
    httpd_resp_set_status(req, "204 No Content");
    return httpd_resp_send(req, NULL, 0);
}

static esp_err_t handle_captive_404(httpd_req_t *req, httpd_err_code_t err)
{
    (void)err;
    if (wifi_manager_is_ap_mode() && !wifi_manager_is_connected()) {
        return send_captive_redirect(req);
    }
    httpd_resp_send_404(req);
    return ESP_FAIL;
}

static esp_err_t handle_tuya_spec_get(httpd_req_t *req)
{
    char *buf = malloc(8192);
    if (!buf) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
        return ESP_OK;
    }
    tuya_local_get_spec(buf, 8192);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send(req, buf, HTTPD_RESP_USE_STRLEN);
    free(buf);
    return ESP_OK;
}

void web_server_start(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 10240;
    cfg.max_uri_handlers = 16;
    cfg.lru_purge_enable = true;

    httpd_handle_t srv = NULL;
    if (httpd_start(&srv, &cfg) != ESP_OK) {
        ESP_LOGE(TAG, "Eroare pornire server HTTP");
        return;
    }

    const httpd_uri_t uris[] = {
        { .uri = "/",                   .method = HTTP_GET,  .handler = handle_root_get },
        { .uri = "/generate_204",       .method = HTTP_GET,  .handler = handle_captive_probe },
        { .uri = "/gen_204",            .method = HTTP_GET,  .handler = handle_captive_probe },
        { .uri = "/hotspot-detect.html",.method = HTTP_GET,  .handler = handle_captive_probe },
        { .uri = "/connecttest.txt",    .method = HTTP_GET,  .handler = handle_captive_probe },
        { .uri = "/api/status",         .method = HTTP_GET,  .handler = handle_status_get },
        { .uri = "/api/control",        .method = HTTP_POST, .handler = handle_control_post },
        { .uri = "/api/settings",       .method = HTTP_GET,  .handler = handle_settings_get },
        { .uri = "/api/settings",       .method = HTTP_POST, .handler = handle_settings_post },
        { .uri = "/api/scan",           .method = HTTP_GET,  .handler = handle_scan_get },
        { .uri = "/api/wifi_scan",      .method = HTTP_GET,  .handler = handle_wifi_scan_get },
        { .uri = "/api/tuya/discover",  .method = HTTP_POST, .handler = handle_tuya_discover_post },
        { .uri = "/api/tuya/spec",      .method = HTTP_GET,  .handler = handle_tuya_spec_get },
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(srv, &uris[i]);
    }
    httpd_register_err_handler(srv, HTTPD_404_NOT_FOUND, handle_captive_404);
    ESP_LOGI(TAG, "Server HTTP pornit pe port 80");
}
