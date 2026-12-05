#include "tuya_local.h"
#include "app_settings.h"
#include "wifi_manager.h"
#include "dht22.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "cJSON.h"
#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include "mbedtls/md.h"
#include "psa/crypto.h"

static const char *TAG = "tuya_local";

static SemaphoreHandle_t s_mutex = NULL;
static evoair_state_t s_state = {
    .target_humidity = 50,
    .current_humidity = 0,
    .mode = "dehumidify",
    .fan_speed = "low",
    .raw_dps_json = "{}",
};
static uint32_t s_last_power_change_sec = 0;

// ---------- Crypto helpers (PSA Crypto for ESP-IDF v6.1) ----------
static int psa_make_aes_key(const uint8_t key[16], psa_algorithm_t alg, psa_key_usage_t usage, psa_key_id_t *out_id)
{
    psa_crypto_init();
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_AES);
    psa_set_key_bits(&attr, 128);
    psa_set_key_algorithm(&attr, alg);
    psa_set_key_usage_flags(&attr, usage);
    return (psa_import_key(&attr, key, 16, out_id) == PSA_SUCCESS) ? 0 : -1;
}

static int aes_ecb_crypt(const uint8_t key[16], const uint8_t *in, size_t in_len, uint8_t *out, bool enc, size_t *out_len)
{
    psa_key_id_t kid = 0;
    if (psa_make_aes_key(key, PSA_ALG_ECB_NO_PADDING, enc ? PSA_KEY_USAGE_ENCRYPT : PSA_KEY_USAGE_DECRYPT, &kid) != 0) return -1;
    psa_status_t st = PSA_ERROR_GENERIC_ERROR;
    if (enc) {
        uint8_t pad = (uint8_t)(16 - (in_len % 16));
        size_t tot = in_len + pad;
        uint8_t *tmp = malloc(tot);
        if (tmp) {
            memcpy(tmp, in, in_len);
            memset(tmp + in_len, pad, pad);
            size_t olen = 0;
            st = psa_cipher_encrypt(kid, PSA_ALG_ECB_NO_PADDING, tmp, tot, out, tot + 16, &olen);
            free(tmp);
            *out_len = olen;
        }
    } else if (in_len > 0 && (in_len % 16) == 0) {
        size_t olen = 0;
        st = psa_cipher_decrypt(kid, PSA_ALG_ECB_NO_PADDING, in, in_len, out, in_len, &olen);
        if (st == PSA_SUCCESS && olen > 0) {
            uint8_t pad = out[olen - 1];
            *out_len = (pad >= 1 && pad <= 16 && pad <= olen) ? (olen - pad) : olen;
        }
    }
    psa_destroy_key(kid);
    return (st == PSA_SUCCESS) ? 0 : -1;
}

static int aes_gcm_crypt(const uint8_t key[16], const uint8_t iv[12], const uint8_t *aad, size_t aad_len,
                         const uint8_t *in, size_t len, uint8_t *out, uint8_t tag[16], bool enc)
{
    psa_key_id_t kid = 0;
    if (psa_make_aes_key(key, PSA_ALG_GCM, enc ? PSA_KEY_USAGE_ENCRYPT : PSA_KEY_USAGE_DECRYPT, &kid) != 0) return -1;
    uint8_t *tmp = malloc(len + 16);
    if (!tmp) { psa_destroy_key(kid); return -1; }
    psa_status_t st;
    size_t olen = 0;
    if (enc) {
        st = psa_aead_encrypt(kid, PSA_ALG_GCM, iv, 12, aad, aad_len, in, len, tmp, len + 16, &olen);
        if (st == PSA_SUCCESS && olen >= 16) {
            memcpy(out, tmp, olen - 16);
            memcpy(tag, tmp + olen - 16, 16);
        }
    } else {
        memcpy(tmp, in, len);
        memcpy(tmp + len, tag, 16);
        st = psa_aead_decrypt(kid, PSA_ALG_GCM, iv, 12, aad, aad_len, tmp, len + 16, out, len + 16, &olen);
    }
    free(tmp);
    psa_destroy_key(kid);
    return (st == PSA_SUCCESS) ? 0 : -1;
}

static void hmac_sha256_raw(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t msg_len, uint8_t out[32])
{
    psa_crypto_init();
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_HMAC);
    psa_set_key_bits(&attr, key_len * 8);
    psa_set_key_algorithm(&attr, PSA_ALG_HMAC(PSA_ALG_SHA_256));
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_key_id_t kid = 0;
    if (psa_import_key(&attr, key, key_len, &kid) == PSA_SUCCESS) {
        size_t mac_len = 0;
        psa_mac_compute(kid, PSA_ALG_HMAC(PSA_ALG_SHA_256), msg, msg_len, out, 32, &mac_len);
        psa_destroy_key(kid);
    }
}

static void wr_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)(v);
}

static uint32_t rd_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static const char *jstr(cJSON *obj, const char *key, const char *def)
{
    cJSON *it = obj ? cJSON_GetObjectItem(obj, key) : NULL;
    return (cJSON_IsString(it) && it->valuestring && it->valuestring[0]) ? it->valuestring : def;
}

// ---------- UDP LAN Discovery ----------
typedef struct {
    char id[40];
    char ip[20];
    char ver[8];
} lan_disc_entry_t;

static void tuya_lan_udp_scan(lan_disc_entry_t *entries, int max_entries, int *out_count, int timeout_ms)
{
    *out_count = 0;
    uint8_t udp_key[16];
    const char *seed = "yGAdlopoPVldABfn";
    mbedtls_md(mbedtls_md_info_from_type(MBEDTLS_MD_MD5), (const uint8_t *)seed, strlen(seed), udp_key);

    const int ports[3] = {6667, 6666, 7000};
    int socks[3] = {-1, -1, -1};
    for (int i = 0; i < 3; i++) {
        int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s < 0) continue;
        int opt = 1;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
        struct sockaddr_in addr = {0};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(ports[i]);
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        if (bind(s, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
            struct timeval tv = {.tv_sec = 0, .tv_usec = 200000};
            setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            socks[i] = s;
        } else {
            close(s);
        }
    }

    uint8_t *buf = malloc(1536);
    uint8_t *dec = malloc(1536);
    if (buf && dec) {
        TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(timeout_ms);
        while (xTaskGetTickCount() < deadline && *out_count < max_entries) {
            for (int i = 0; i < 3; i++) {
                if (socks[i] < 0) continue;
                struct sockaddr_in from = {0};
                socklen_t flen = sizeof(from);
                int r = recvfrom(socks[i], buf, 1500, 0, (struct sockaddr *)&from, &flen);
                if (r <= 28) continue;
                uint32_t pref = rd_be32(buf);
                size_t dlen = 0;
                bool ok = false;
                if (pref == 0x000055AA && r > 28) {
                    if (ports[i] == 6666) {
                        dlen = (size_t)(r - 28);
                        memcpy(dec, buf + 20, dlen);
                        ok = true;
                    } else {
                        ok = (aes_ecb_crypt(udp_key, buf + 20, (size_t)(r - 28), dec, false, &dlen) == 0);
                    }
                } else if (pref == 0x00006699 && r > 38) {
                    size_t ct_len = (size_t)(r - 50);
                    if (aes_gcm_crypt(udp_key, buf + 18, buf + 4, 14, buf + 30, ct_len, dec, buf + r - 20, false) == 0) {
                        dlen = ct_len;
                        if (dlen >= 4 && rd_be32(dec) == 0) { memmove(dec, dec + 4, dlen - 4); dlen -= 4; }
                        ok = true;
                    }
                }
                if (!ok || dlen == 0 || dlen >= 1500) continue;
                dec[dlen] = '\0';
                cJSON *j = cJSON_Parse((char *)dec);
                if (!j) continue;
                const char *gid = jstr(j, "gwId", jstr(j, "devId", ""));
                if (gid[0]) {
                    bool dup = false;
                    for (int k = 0; k < *out_count; k++) {
                        if (strcmp(entries[k].id, gid) == 0) { dup = true; break; }
                    }
                    if (!dup) {
                        lan_disc_entry_t *e = &entries[*out_count];
                        strncpy(e->id, gid, sizeof(e->id) - 1);
                        const char *jip = jstr(j, "ip", "");
                        if (jip[0]) strncpy(e->ip, jip, sizeof(e->ip) - 1);
                        else inet_ntoa_r(from.sin_addr, e->ip, sizeof(e->ip));
                        strncpy(e->ver, jstr(j, "version", "3.3"), sizeof(e->ver) - 1);
                        (*out_count)++;
                    }
                }
                cJSON_Delete(j);
            }
        }
    }
    free(buf);
    free(dec);
    for (int i = 0; i < 3; i++) if (socks[i] >= 0) close(socks[i]);
}

// ---------- TCP Tuya LAN Client (v3.3 / v3.4 / v3.5) ----------
static int tcp_connect_tmo(const char *ip, int port, int tmo_ms)
{
    int s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s < 0) return -1;
    struct timeval tv = {.tv_sec = tmo_ms / 1000, .tv_usec = (tmo_ms % 1000) * 1000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_aton(ip, &addr.sin_addr) == 0) { close(s); return -1; }
    if (connect(s, (struct sockaddr *)&addr, sizeof(addr)) != 0) { close(s); return -1; }
    return s;
}

static bool tcp_recv_pkt_55aa(int s, uint8_t *buf, size_t buf_sz, size_t *body_off, size_t *body_len, bool is_v34)
{
    size_t got = 0;
    while (got < 16) {
        int r = recv(s, buf + got, 16 - got, 0);
        if (r <= 0) return false;
        got += (size_t)r;
    }
    if (rd_be32(buf) != 0x000055AA) return false;
    uint32_t plen = rd_be32(buf + 12);
    size_t need = 16 + plen;
    if (need > buf_sz || plen < (is_v34 ? 36U : 8U)) return false;
    while (got < need) {
        int r = recv(s, buf + got, need - got, 0);
        if (r <= 0) break;
        got += (size_t)r;
    }
    if (got < need) return false;
    size_t off = 16;
    size_t blen = need - 16 - (is_v34 ? 36 : 8);
    if (blen >= 4 && rd_be32(buf + off) == 0) { off += 4; blen -= 4; }
    *body_off = off;
    *body_len = blen;
    return true;
}

static bool tuya_lan_v33(const char *did, const char *ip, const char *lkey, const char *dps_json, cJSON **out_dps, char *err, size_t err_sz)
{
    uint8_t key[16] = {0};
    memcpy(key, lkey, strlen(lkey) > 16 ? 16 : strlen(lkey));
    char *plain = malloc(512);
    uint8_t *pkt = malloc(768);
    uint8_t *rx = malloc(1536);
    if (!plain || !pkt || !rx) { free(plain); free(pkt); free(rx); return false; }

    long long ts = (long long)time(NULL);
    if (!dps_json) snprintf(plain, 512, "{\"gwId\":\"%s\",\"devId\":\"%s\",\"uid\":\"%s\",\"t\":\"%lld\"}", did, did, did, ts);
    else snprintf(plain, 512, "{\"devId\":\"%s\",\"uid\":\"%s\",\"t\":\"%lld\",\"dps\":%s}", did, did, ts, dps_json);

    size_t hdr_p = 16 + (dps_json ? 15 : 0);
    size_t enc_len = 0;
    if (dps_json) memcpy(pkt + 16, "3.3\0\0\0\0\0\0\0\0\0\0\0\0", 15);
    aes_ecb_crypt(key, (uint8_t *)plain, strlen(plain), pkt + hdr_p, true, &enc_len);
    size_t pay_len = (dps_json ? 15 : 0) + enc_len;
    wr_be32(pkt, 0x000055AA); wr_be32(pkt + 4, 1); wr_be32(pkt + 8, dps_json ? 0x07 : 0x0A); wr_be32(pkt + 12, (uint32_t)(pay_len + 8));
    uint32_t crc = esp_rom_crc32_le(0, pkt, 16 + pay_len);
    wr_be32(pkt + 16 + pay_len, crc); wr_be32(pkt + 20 + pay_len, 0x0000AA55);

    int s = tcp_connect_tmo(ip, 6668, 3000);
    bool ok = false;
    if (s >= 0) {
        if (send(s, pkt, 24 + pay_len, 0) > 0) {
            size_t boff = 0, blen = 0;
            if (tcp_recv_pkt_55aa(s, rx, 1536, &boff, &blen, false)) {
                if (blen >= 15 && memcmp(rx + boff, "3.3", 3) == 0) { boff += 15; blen -= 15; }
                if (blen == 0) { *out_dps = cJSON_CreateObject(); ok = true; }
                else {
                    size_t dlen = 0;
                    if (aes_ecb_crypt(key, rx + boff, blen, (uint8_t *)plain, false, &dlen) == 0 && dlen < 512) {
                        plain[dlen] = '\0';
                        cJSON *j = cJSON_Parse(plain);
                        cJSON *dp = j ? cJSON_GetObjectItem(j, "dps") : NULL;
                        *out_dps = dp ? cJSON_Duplicate(dp, true) : cJSON_CreateObject();
                        if (j) cJSON_Delete(j);
                        ok = true;
                    }
                }
            } else snprintf(err, err_sz, "v3.3 timeout");
        }
        close(s);
    } else snprintf(err, err_sz, "TCP %s:6668 refuzat", ip);
    free(plain); free(pkt); free(rx);
    return ok;
}

static bool tuya_lan_v34(const char *did, const char *ip, const char *lkey, const char *dps_json, cJSON **out_dps, char *err, size_t err_sz)
{
    uint8_t key[16] = {0}, cli_nonce[16], srv_nonce[16], hmac_b[32], xored[16], sess_full[32], sess_key[16];
    memcpy(key, lkey, strlen(lkey) > 16 ? 16 : strlen(lkey));
    esp_fill_random(cli_nonce, 16);

    uint8_t *pkt = malloc(768);
    uint8_t *rx = malloc(1536);
    char *plain = malloc(512);
    if (!pkt || !rx || !plain) { free(pkt); free(rx); free(plain); return false; }

    int s = tcp_connect_tmo(ip, 6668, 3000);
    bool ok = false;
    if (s >= 0) {
        size_t enc_len = 0, boff = 0, blen = 0, dlen = 0;
        wr_be32(pkt, 0x000055AA); wr_be32(pkt + 4, 1); wr_be32(pkt + 8, 0x03); wr_be32(pkt + 12, 16 + 36);
        memcpy(pkt + 16, cli_nonce, 16);
        hmac_sha256_raw(key, 16, pkt, 32, pkt + 32);
        wr_be32(pkt + 64, 0x0000AA55);
        if (send(s, pkt, 68, 0) > 0 && tcp_recv_pkt_55aa(s, rx, 1536, &boff, &blen, true) &&
            aes_ecb_crypt(key, rx + boff, blen, (uint8_t *)plain, false, &dlen) == 0 && dlen >= 48) {
            memcpy(srv_nonce, plain, 16);
            hmac_sha256_raw(key, 16, cli_nonce, 16, hmac_b);
            if (memcmp(plain + 16, hmac_b, 32) == 0) {
                hmac_sha256_raw(key, 16, srv_nonce, 16, hmac_b);
                wr_be32(pkt, 0x000055AA); wr_be32(pkt + 4, 2); wr_be32(pkt + 8, 0x05); wr_be32(pkt + 12, 32 + 36);
                memcpy(pkt + 16, hmac_b, 32);
                hmac_sha256_raw(key, 16, pkt, 48, pkt + 48);
                wr_be32(pkt + 80, 0x0000AA55);
                send(s, pkt, 84, 0);
                for (int i = 0; i < 16; i++) xored[i] = cli_nonce[i] ^ srv_nonce[i];
                size_t sl = 0;
                aes_ecb_crypt(key, xored, 16, sess_full, true, &sl);
                memcpy(sess_key, sess_full, 16);

                long long ts = (long long)time(NULL);
                size_t raw_len = 0;
                if (!dps_json) {
                    int jl = snprintf(plain, 512, "{\"gwId\":\"%s\",\"devId\":\"%s\",\"uid\":\"%s\",\"t\":\"%lld\"}", did, did, did, ts);
                    raw_len = (size_t)(jl > 0 ? jl : 0);
                } else {
                    memcpy(plain, "3.4\0\0\0\0\0\0\0\0\0\0\0\0", 15);
                    int jl = snprintf(plain + 15, 512 - 15, "{\"protocol\":5,\"t\":%lld,\"data\":{\"devId\":\"%s\",\"uid\":\"%s\",\"t\":\"%lld\",\"dps\":%s}}", ts, did, did, ts, dps_json);
                    raw_len = 15 + (size_t)(jl > 0 ? jl : 0);
                }
                aes_ecb_crypt(sess_key, (uint8_t *)plain, raw_len, pkt + 16, true, &enc_len);
                wr_be32(pkt, 0x000055AA); wr_be32(pkt + 4, 3); wr_be32(pkt + 8, dps_json ? 0x0D : 0x10); wr_be32(pkt + 12, (uint32_t)(enc_len + 36));
                hmac_sha256_raw(sess_key, 16, pkt, 16 + enc_len, pkt + 16 + enc_len);
                wr_be32(pkt + 16 + enc_len + 32, 0x0000AA55);
                if (send(s, pkt, 16 + enc_len + 36, 0) > 0 && tcp_recv_pkt_55aa(s, rx, 1536, &boff, &blen, true)) {
                    if (blen == 0) { *out_dps = cJSON_CreateObject(); ok = true; }
                    else if (aes_ecb_crypt(sess_key, rx + boff, blen, (uint8_t *)plain, false, &dlen) == 0 && dlen < 512) {
                        size_t off = (dlen >= 15 && memcmp(plain, "3.4", 3) == 0) ? 15 : 0;
                        plain[dlen] = '\0';
                        cJSON *j = cJSON_Parse(plain + off);
                        cJSON *data_o = j ? cJSON_GetObjectItem(j, "data") : NULL;
                        cJSON *dp = data_o ? cJSON_GetObjectItem(data_o, "dps") : (j ? cJSON_GetObjectItem(j, "dps") : NULL);
                        *out_dps = dp ? cJSON_Duplicate(dp, true) : cJSON_CreateObject();
                        if (j) cJSON_Delete(j);
                        ok = true;
                    }
                } else snprintf(err, err_sz, "v3.4 timeout");
            } else snprintf(err, err_sz, "v3.4 key invalid");
        } else snprintf(err, err_sz, "v3.4 handshake esuat");
        close(s);
    } else snprintf(err, err_sz, "TCP %s:6668 refuzat", ip);
    free(pkt); free(rx); free(plain);
    return ok;
}

static bool recv_pkt_6699(int s, const uint8_t key[16], uint8_t *rx, size_t rx_sz, uint8_t *dec, size_t *dec_len)
{
    size_t got = 0;
    while (got < 18) {
        int r = recv(s, rx + got, 18 - got, 0);
        if (r <= 0) return false;
        got += (size_t)r;
    }
    if (rd_be32(rx) != 0x00006699) return false;
    uint32_t plen = rd_be32(rx + 14);
    size_t need = 18 + plen + 4;
    if (need > rx_sz || plen < 28) return false;
    while (got < need) {
        int r = recv(s, rx + got, need - got, 0);
        if (r <= 0) break;
        got += (size_t)r;
    }
    if (got < need) return false;
    size_t ct_len = plen - 28;
    if (aes_gcm_crypt(key, rx + 18, rx + 4, 14, rx + 30, ct_len, dec, rx + 18 + plen - 16, false) != 0) return false;
    if (ct_len >= 4 && rd_be32(dec) == 0) { memmove(dec, dec + 4, ct_len - 4); ct_len -= 4; }
    *dec_len = ct_len;
    return true;
}

static size_t pack_6699(uint32_t seq, uint32_t cmd, const uint8_t *pay, size_t plen, const uint8_t key[16], uint8_t *out)
{
    uint8_t iv[12], tag[16];
    esp_fill_random(iv, 12);
    uint32_t tot = (uint32_t)(12 + plen + 16);
    wr_be32(out, 0x00006699);
    out[4] = 0; out[5] = 0;
    wr_be32(out + 6, seq);
    wr_be32(out + 10, cmd);
    wr_be32(out + 14, tot);
    memcpy(out + 18, iv, 12);
    aes_gcm_crypt(key, iv, out + 4, 14, pay, plen, out + 30, tag, true);
    memcpy(out + 30 + plen, tag, 16);
    wr_be32(out + 30 + plen + 16, 0x00009966);
    return 30 + plen + 20;
}

static bool tuya_lan_v35(const char *did, const char *ip, const char *lkey, const char *dps_json, cJSON **out_dps, char *err, size_t err_sz)
{
    uint8_t key[16] = {0}, cli_nonce[16], srv_nonce[16], hmac_b[32], xored[16], sess_key[16], tag[16];
    memcpy(key, lkey, strlen(lkey) > 16 ? 16 : strlen(lkey));
    esp_fill_random(cli_nonce, 16);

    uint8_t *pkt = malloc(768);
    uint8_t *rx = malloc(1536);
    char *plain = malloc(512);
    if (!pkt || !rx || !plain) { free(pkt); free(rx); free(plain); return false; }

    int s = tcp_connect_tmo(ip, 6668, 3000);
    bool ok = false;
    if (s >= 0) {
        size_t dlen = 0;
        size_t n1 = pack_6699(1, 0x03, cli_nonce, 16, key, pkt);
        if (send(s, pkt, n1, 0) > 0 && recv_pkt_6699(s, key, rx, 1536, (uint8_t *)plain, &dlen) && dlen >= 48) {
            memcpy(srv_nonce, plain, 16);
            hmac_sha256_raw(key, 16, cli_nonce, 16, hmac_b);
            if (memcmp(plain + 16, hmac_b, 32) == 0) {
                hmac_sha256_raw(key, 16, srv_nonce, 16, hmac_b);
                size_t n2 = pack_6699(2, 0x05, hmac_b, 32, key, pkt);
                send(s, pkt, n2, 0);
                for (int i = 0; i < 16; i++) xored[i] = cli_nonce[i] ^ srv_nonce[i];
                aes_gcm_crypt(key, cli_nonce, NULL, 0, xored, 16, sess_key, tag, true);

                long long ts = (long long)time(NULL);
                size_t raw_len = 0;
                if (!dps_json) {
                    int jl = snprintf(plain, 512, "{\"gwId\":\"%s\",\"devId\":\"%s\",\"uid\":\"%s\",\"t\":\"%lld\"}", did, did, did, ts);
                    raw_len = (size_t)(jl > 0 ? jl : 0);
                } else {
                    memcpy(plain, "3.5\0\0\0\0\0\0\0\0\0\0\0\0", 15);
                    int jl = snprintf(plain + 15, 512 - 15, "{\"protocol\":5,\"t\":%lld,\"data\":{\"devId\":\"%s\",\"uid\":\"%s\",\"t\":\"%lld\",\"dps\":%s}}", ts, did, did, ts, dps_json);
                    raw_len = 15 + (size_t)(jl > 0 ? jl : 0);
                }
                size_t n3 = pack_6699(3, dps_json ? 0x0D : 0x10, (uint8_t *)plain, raw_len, sess_key, pkt);
                if (send(s, pkt, n3, 0) > 0 && recv_pkt_6699(s, sess_key, rx, 1536, (uint8_t *)plain, &dlen)) {
                    if (dlen == 0) { *out_dps = cJSON_CreateObject(); ok = true; }
                    else if (dlen < 512) {
                        size_t off = (dlen >= 15 && memcmp(plain, "3.5", 3) == 0) ? 15 : 0;
                        plain[dlen] = '\0';
                        cJSON *j = cJSON_Parse(plain + off);
                        cJSON *data_o = j ? cJSON_GetObjectItem(j, "data") : NULL;
                        cJSON *dp = data_o ? cJSON_GetObjectItem(data_o, "dps") : (j ? cJSON_GetObjectItem(j, "dps") : NULL);
                        *out_dps = dp ? cJSON_Duplicate(dp, true) : cJSON_CreateObject();
                        if (j) cJSON_Delete(j);
                        ok = true;
                    }
                } else snprintf(err, err_sz, "v3.5 timeout");
            } else snprintf(err, err_sz, "v3.5 key invalid");
        } else snprintf(err, err_sz, "v3.5 handshake esuat");
        close(s);
    } else snprintf(err, err_sz, "TCP %s:6668 refuzat", ip);
    free(pkt); free(rx); free(plain);
    return ok;
}

static bool tuya_lan_req(const char *dps_json, cJSON **out_dps, char *ver_used, size_t ver_sz, char *err, size_t err_sz)
{
    if (!g_settings.tuya_dev_id[0] || !g_settings.tuya_local_key[0]) {
        snprintf(err, err_sz, "Configureaza Device ID si Local Key");
        return false;
    }
    char ip[24] = {0}, ver[8] = {0};
    strncpy(ip, g_settings.tuya_ip, sizeof(ip) - 1);
    strncpy(ver, g_settings.tuya_ver[0] ? g_settings.tuya_ver : "auto", sizeof(ver) - 1);
    bool was_auto = (strcmp(ver, "auto") == 0);
    if (!ip[0]) {
        lan_disc_entry_t entries[6];
        int cnt = 0;
        tuya_lan_udp_scan(entries, 6, &cnt, 2000);
        for (int i = 0; i < cnt; i++) {
            if (strcmp(entries[i].id, g_settings.tuya_dev_id) == 0) {
                strncpy(ip, entries[i].ip, sizeof(ip) - 1);
                strncpy(g_settings.tuya_ip, ip, sizeof(g_settings.tuya_ip) - 1);
                if (was_auto) strncpy(ver, entries[i].ver, sizeof(ver) - 1);
                app_settings_save();
                break;
            }
        }
    }
    if (!ip[0]) {
        snprintf(err, err_sz, "Lipseste IP local Evoair");
        return false;
    }

    const char *try_vers[3] = {ver, NULL, NULL};
    int n_try = 1;
    if (strcmp(ver, "auto") == 0) {
        try_vers[0] = "3.5";
        try_vers[1] = "3.4";
        try_vers[2] = "3.3";
        n_try = 3;
    }

    for (int i = 0; i < n_try; i++) {
        bool ok = false;
        if (strcmp(try_vers[i], "3.5") == 0) ok = tuya_lan_v35(g_settings.tuya_dev_id, ip, g_settings.tuya_local_key, dps_json, out_dps, err, err_sz);
        else if (strcmp(try_vers[i], "3.4") == 0) ok = tuya_lan_v34(g_settings.tuya_dev_id, ip, g_settings.tuya_local_key, dps_json, out_dps, err, err_sz);
        else ok = tuya_lan_v33(g_settings.tuya_dev_id, ip, g_settings.tuya_local_key, dps_json, out_dps, err, err_sz);
        if (ok) {
            strncpy(ver_used, try_vers[i], ver_sz - 1);
            ver_used[ver_sz - 1] = '\0';
            if (was_auto) {
                strncpy(g_settings.tuya_ver, try_vers[i], sizeof(g_settings.tuya_ver) - 1);
                app_settings_save();
            }
            return true;
        }
    }
    return false;
}

static void parse_dps_into_state(cJSON *dps, evoair_state_t *st)
{
    if (!dps || !cJSON_IsObject(dps)) return;
    cJSON *it;
    if ((it = cJSON_GetObjectItem(dps, "1")) != NULL) st->power = cJSON_IsTrue(it);
    if ((it = cJSON_GetObjectItem(dps, "3")) != NULL) {
        int v = cJSON_IsString(it) ? atoi(it->valuestring) : it->valueint;
        if (v >= 30 && v <= 80) st->target_humidity = v;
    }
    if ((it = cJSON_GetObjectItem(dps, "4")) != NULL) {
        const char *fs = cJSON_IsString(it) ? it->valuestring : "";
        if (strcmp(fs, "3") == 0 || strcmp(fs, "2") == 0 || strcasecmp(fs, "high") == 0) strcpy(st->fan_speed, "high");
        else strcpy(st->fan_speed, "low");
    }
    if ((it = cJSON_GetObjectItem(dps, "5")) != NULL && cJSON_IsString(it)) {
        strncpy(st->mode, it->valuestring, sizeof(st->mode) - 1);
    }
    if ((it = cJSON_GetObjectItem(dps, "6")) != NULL) {
        st->current_humidity = cJSON_IsString(it) ? atoi(it->valuestring) : it->valueint;
    }
    if ((it = cJSON_GetObjectItem(dps, "10")) != NULL) st->anion = cJSON_IsTrue(it);
    if ((it = cJSON_GetObjectItem(dps, "16")) != NULL) st->child_lock = cJSON_IsTrue(it);
    if ((it = cJSON_GetObjectItem(dps, "17")) != NULL) {
        const char *cs = cJSON_IsString(it) ? it->valuestring : "";
        int h = atoi(cs);
        st->countdown_hours = (h >= 0 && h <= 24) ? h : 0;
    }
    if ((it = cJSON_GetObjectItem(dps, "19")) != NULL) {
        st->fault = cJSON_IsString(it) ? atoi(it->valuestring) : it->valueint;
    }
    char *raw = cJSON_PrintUnformatted(dps);
    if (raw) {
        strncpy(st->raw_dps_json, raw, sizeof(st->raw_dps_json) - 1);
        st->raw_dps_json[sizeof(st->raw_dps_json) - 1] = '\0';
        free(raw);
    }
}

static void run_external_sensor_control(uint32_t now_s)
{
    if (!g_settings.ext_sensor_en) {
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        s_state.comp_guard_rem_s = 0;
        xSemaphoreGive(s_mutex);
        return;
    }
    dht22_reading_t dht;
    dht22_get_cached(&dht);
    if (!dht.ok) return;

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    bool cur_ok = s_state.tuya_ok;
    bool cur_pwr = s_state.power;
    int cur_target = s_state.target_humidity;
    char cur_mode[16];
    strncpy(cur_mode, s_state.mode, sizeof(cur_mode));
    int fault = s_state.fault;
    xSemaphoreGive(s_mutex);

    if (!cur_ok || (fault & 0x01)) return; // nu fortam daca e offline sau rezervor plin

    const char *want_mode = (strcmp(g_settings.ext_run_mode, "drying") == 0) ? "drying" : "cleaning";
    bool cur_running = cur_pwr && (strcmp(cur_mode, "dehumidify") != 0 || cur_target <= 35);

    float hi = (float)g_settings.ext_target_rh + (float)g_settings.ext_hyst_rh;
    float lo = (float)g_settings.ext_target_rh - (float)g_settings.ext_hyst_rh;
    int want_run = -1;
    if (!cur_running && dht.humidity >= hi) want_run = 1;
    else if (cur_running && dht.humidity <= lo) want_run = 0;

    // Protectia hardware a compresorului este gestionata nativ de dezumidificator,
    // deci ESP32 trimite imediat atat oprirea in Standby, cat si repornirea.
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_state.comp_guard_rem_s = 0;
    xSemaphoreGive(s_mutex);

    if (want_run >= 0) {
        const char *tgt_mode = (want_run == 1) ? want_mode : "dehumidify";
        const char *tgt_rh_str = (want_run == 1) ? "30" : "80";
        int tgt_rh_val = (want_run == 1) ? 30 : 80;
        bool all_ok = true;

        // Trimitem DP-urile secvential: MCU-ul Tuya al Evoair poate ignora DP 3
        // daca este trimis in acelasi pachet inainte ca modul (DP 5) sa treaca in dehumidify.
        if (!cur_pwr) {
            cJSON *cmd = cJSON_CreateObject();
            cJSON_AddBoolToObject(cmd, "1", true);
            char *js = cJSON_PrintUnformatted(cmd);
            cJSON_Delete(cmd);
            if (js) {
                cJSON *resp = NULL;
                char ver[8] = {0}, err[64] = {0};
                if (tuya_lan_req(js, &resp, ver, sizeof(ver), err, sizeof(err))) {
                    if (resp) cJSON_Delete(resp);
                } else {
                    all_ok = false;
                }
                free(js);
            }
            vTaskDelay(pdMS_TO_TICKS(300));
        }

        if (all_ok && strcmp(cur_mode, tgt_mode) != 0) {
            cJSON *cmd = cJSON_CreateObject();
            cJSON_AddStringToObject(cmd, "5", tgt_mode);
            char *js = cJSON_PrintUnformatted(cmd);
            cJSON_Delete(cmd);
            if (js) {
                cJSON *resp = NULL;
                char ver[8] = {0}, err[64] = {0};
                if (tuya_lan_req(js, &resp, ver, sizeof(ver), err, sizeof(err))) {
                    if (resp) cJSON_Delete(resp);
                } else {
                    all_ok = false;
                }
                free(js);
            }
            vTaskDelay(pdMS_TO_TICKS(300));
        }

        if (all_ok && cur_target != tgt_rh_val) {
            cJSON *cmd = cJSON_CreateObject();
            cJSON_AddStringToObject(cmd, "3", tgt_rh_str);
            char *js = cJSON_PrintUnformatted(cmd);
            cJSON_Delete(cmd);
            if (js) {
                cJSON *resp = NULL;
                char ver[8] = {0}, err[64] = {0};
                if (tuya_lan_req(js, &resp, ver, sizeof(ver), err, sizeof(err))) {
                    if (resp) cJSON_Delete(resp);
                } else {
                    all_ok = false;
                }
                free(js);
            }
        }

        if (all_ok) {
            if (want_run == 0) s_last_power_change_sec = now_s;
            xSemaphoreTake(s_mutex, portMAX_DELAY);
            s_state.power = true;
            strncpy(s_state.mode, tgt_mode, sizeof(s_state.mode) - 1);
            s_state.target_humidity = tgt_rh_val;
            s_state.comp_guard_rem_s = 0;
            xSemaphoreGive(s_mutex);
            ESP_LOGI(TAG, "Control extern: RH=%.1f%% (tinta %ld%% +/-%ld%%) -> %s",
                     dht.humidity, (long)g_settings.ext_target_rh, (long)g_settings.ext_hyst_rh,
                     (want_run == 1) ? "PORNIT (30%)" : "STANDBY (80%)");
        }
    }
}

static int hhmm_to_min(const char *hhmm)
{
    if (!hhmm || strlen(hhmm) < 5 || hhmm[2] != ':') return -1;
    return atoi(hhmm) * 60 + atoi(hhmm + 3);
}

static bool time_in_window(int cur_min, const char *start_s, const char *end_s)
{
    int s = hhmm_to_min(start_s);
    int e = hhmm_to_min(end_s);
    if (s < 0 || e < 0 || s == e) return false;
    if (s < e) return (cur_min >= s && cur_min < e);
    return (cur_min >= s || cur_min < e);
}

static void run_local_schedules(uint32_t now_s)
{
    static uint32_t s_last_check_s = 0;
    if (s_last_check_s != 0 && (now_s - s_last_check_s) < 30) return;
    s_last_check_s = now_s;

    time_t now_t = time(NULL);
    if (now_t < 1700000000) return;
    struct tm tm_now;
    localtime_r(&now_t, &tm_now);
    int cur_min = tm_now.tm_hour * 60 + tm_now.tm_min;

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    bool tuya_ok = s_state.tuya_ok;
    bool cur_power = s_state.power;
    char cur_fan[16];
    strncpy(cur_fan, s_state.fan_speed, sizeof(cur_fan) - 1);
    cur_fan[sizeof(cur_fan) - 1] = '\0';
    int cur_tgt = s_state.target_humidity;
    xSemaphoreGive(s_mutex);
    if (!tuya_ok || !cur_power) return;

    if (g_settings.sched_night_en && time_in_window(cur_min, g_settings.sched_night_start, g_settings.sched_night_end)) {
        if (strcmp(cur_fan, g_settings.sched_night_fan) != 0) {
            char cmd[48], err[64] = {0};
            snprintf(cmd, sizeof(cmd), "{\"4\":\"%s\"}", strcmp(g_settings.sched_night_fan, "high") == 0 ? "2" : "1");
            if (tuya_lan_req(cmd, NULL, NULL, 0, err, sizeof(err))) {
                ESP_LOGI(TAG, "Program 1 activ -> ventilator %s", g_settings.sched_night_fan);
            }
        }
    }
    if (g_settings.sched_day_en && !g_settings.ext_sensor_en && time_in_window(cur_min, g_settings.sched_day_start, g_settings.sched_day_end)) {
        if (cur_tgt != g_settings.sched_day_rh) {
            char cmd[48], err[64] = {0};
            snprintf(cmd, sizeof(cmd), "{\"3\":\"%ld\"}", (long)g_settings.sched_day_rh);
            if (tuya_lan_req(cmd, NULL, NULL, 0, err, sizeof(err))) {
                ESP_LOGI(TAG, "Program 2 activ -> tinta %ld%%", (long)g_settings.sched_day_rh);
            }
        }
    }
}

static void tuya_poll_task(void *arg)
{
    (void)arg;
    dht22_init((int)g_settings.dht_gpio);
    uint32_t last_dht_s = 0;
    uint32_t last_tuya_s = 0;

    while (1) {
        uint32_t now_s = (uint32_t)(esp_timer_get_time() / 1000000ULL);

        if (last_dht_s == 0 || (now_s - last_dht_s) >= 3) {
            dht22_reading_t r;
            dht22_read((int)g_settings.dht_gpio, &r);
            last_dht_s = now_s;
        }

        static int s_fail_streak = 0;
        static bool s_boot_disc_done = false;
        if (wifi_manager_is_connected()) {
            if (!s_boot_disc_done && g_settings.tuya_client_id[0] && g_settings.tuya_client_secret[0] &&
                (!g_settings.tuya_dev_id[0] || !g_settings.tuya_local_key[0])) {
                s_boot_disc_done = true;
                char ojson[256], derr[64];
                if (tuya_local_cloud_discover(g_settings.tuya_region, g_settings.tuya_client_id, g_settings.tuya_client_secret, ojson, sizeof(ojson), derr, sizeof(derr))) {
                    ESP_LOGI(TAG, "Auto-detectie Tuya la boot reusita: %s", ojson);
                } else {
                    ESP_LOGW(TAG, "Auto-detectie Tuya la boot esuata: %s", derr);
                }
            }
        }

        if (wifi_manager_is_connected() && (last_tuya_s == 0 || (now_s - last_tuya_s) >= 5)) {
            last_tuya_s = now_s;
            cJSON *dps = NULL;
            char ver[8] = {0}, err[64] = {0};
            bool ok = tuya_lan_req(NULL, &dps, ver, sizeof(ver), err, sizeof(err));
            xSemaphoreTake(s_mutex, portMAX_DELAY);
            s_state.tuya_ok = ok;
            if (ok && dps) {
                s_fail_streak = 0;
                s_state.tuya_err[0] = '\0';
                strncpy(s_state.tuya_ver_used, ver, sizeof(s_state.tuya_ver_used) - 1);
                parse_dps_into_state(dps, &s_state);
                s_state.last_poll_sec = now_s;
            } else {
                s_fail_streak++;
                strncpy(s_state.tuya_err, err, sizeof(s_state.tuya_err) - 1);
            }
            xSemaphoreGive(s_mutex);
            if (dps) cJSON_Delete(dps);

            run_external_sensor_control(now_s);
            run_local_schedules(now_s);
            if (g_settings.eco_mode) {
                static uint32_t s_last_eco_s = 0;
                if (s_last_eco_s == 0 || (now_s - s_last_eco_s) >= 30) {
                    s_last_eco_s = now_s;
                    wifi_manager_apply_eco(true);
                }
            }
        }

        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

void tuya_local_init(void)
{
    s_mutex = xSemaphoreCreateMutex();
    xTaskCreate(tuya_poll_task, "tuya_poll", 8192, NULL, 5, NULL);
}

void tuya_local_get_state(evoair_state_t *out)
{
    if (!out) return;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    *out = s_state;
    xSemaphoreGive(s_mutex);
}

bool tuya_local_apply_cmd(const char *cmd_json, char *err, size_t err_sz)
{
    cJSON *j = cJSON_Parse(cmd_json);
    if (!j || !cJSON_IsObject(j)) {
        snprintf(err, err_sz, "JSON invalid");
        if (j) cJSON_Delete(j);
        return false;
    }

    bool settings_changed = false;
    cJSON *it;
    if ((it = cJSON_GetObjectItem(j, "sensor_mode")) != NULL && cJSON_IsString(it)) {
        bool ext = (strcmp(it->valuestring, "external") == 0);
        g_settings.ext_sensor_en = ext;
        settings_changed = true;
    }
    if ((it = cJSON_GetObjectItem(j, "ext_run_mode")) != NULL && cJSON_IsString(it)) {
        const char *em = (strcmp(it->valuestring, "continuous") == 0 || strcmp(it->valuestring, "clean") == 0) ? "cleaning" : it->valuestring;
        if (strcmp(em, "drying") == 0 || strcmp(em, "cleaning") == 0) {
            strncpy(g_settings.ext_run_mode, em, sizeof(g_settings.ext_run_mode) - 1);
            settings_changed = true;
        }
    }

    cJSON *dps = cJSON_CreateObject();
    if ((it = cJSON_GetObjectItem(j, "power")) != NULL) {
        bool pwr_val = cJSON_IsTrue(it);
        cJSON_AddBoolToObject(dps, "1", pwr_val);
        if (!pwr_val) s_last_power_change_sec = (uint32_t)(esp_timer_get_time() / 1000000ULL);
    }
    if ((it = cJSON_GetObjectItem(j, "target_humidity")) != NULL) {
        int h = it->valueint;
        if (h < 30) h = 30;
        if (h > 80) h = 80;
        h = ((h + 2) / 5) * 5;
        if (g_settings.ext_sensor_en) {
            g_settings.ext_target_rh = h;
            settings_changed = true;
        } else {
            char buf[8];
            snprintf(buf, sizeof(buf), "%d", h);
            cJSON_AddStringToObject(dps, "3", buf);
        }
    }
    if ((it = cJSON_GetObjectItem(j, "mode")) != NULL && cJSON_IsString(it)) {
        const char *m = it->valuestring;
        if (strcmp(m, "continuous") == 0 || strcmp(m, "clean") == 0) m = "cleaning";
        if (g_settings.ext_sensor_en && strcmp(m, "dehumidify") == 0) {
            cJSON_Delete(dps);
            cJSON_Delete(j);
            snprintf(err, err_sz, "Modul Auto este indisponibil cu senzor extern (doar Continuu sau Uscare Rufe)");
            return false;
        }
        if (strcmp(m, "dehumidify") == 0 || strcmp(m, "drying") == 0 || strcmp(m, "cleaning") == 0) {
            cJSON_AddStringToObject(dps, "5", m);
            if (g_settings.ext_sensor_en) {
                strncpy(g_settings.ext_run_mode, m, sizeof(g_settings.ext_run_mode) - 1);
                settings_changed = true;
            }
        }
    }
    if (g_settings.ext_sensor_en && !cJSON_GetObjectItem(dps, "5")) {
        // Ne asiguram ca aparatul este in continuous sau drying cand activam senzorul extern
        if (cJSON_GetObjectItem(j, "sensor_mode")) {
            cJSON_AddStringToObject(dps, "5", g_settings.ext_run_mode);
        }
    }
    if ((it = cJSON_GetObjectItem(j, "fan_speed")) != NULL && cJSON_IsString(it)) {
        const char *fs = (strcmp(it->valuestring, "high") == 0) ? "2" : "1";
        cJSON_AddStringToObject(dps, "4", fs);
    }
    if ((it = cJSON_GetObjectItem(j, "anion")) != NULL) {
        cJSON_AddBoolToObject(dps, "10", cJSON_IsTrue(it));
    }
    if ((it = cJSON_GetObjectItem(j, "child_lock")) != NULL) {
        cJSON_AddBoolToObject(dps, "16", cJSON_IsTrue(it));
    }
    if ((it = cJSON_GetObjectItem(j, "countdown")) != NULL) {
        int h = it->valueint;
        if (h <= 0) cJSON_AddStringToObject(dps, "17", "cancel");
        else {
            char buf[8];
            snprintf(buf, sizeof(buf), "%dh", h > 24 ? 24 : h);
            cJSON_AddStringToObject(dps, "17", buf);
        }
    }

    if (settings_changed) app_settings_save();

    bool ok = true;
    if (cJSON_GetArraySize(dps) > 0) {
        cJSON *dp1 = cJSON_GetObjectItem(dps, "1");
        cJSON *dp5 = cJSON_GetObjectItem(dps, "5");
        if (dp1 && dp5 && cJSON_IsTrue(dp1)) {
            cJSON *p_only = cJSON_CreateObject();
            cJSON_AddBoolToObject(p_only, "1", true);
            char *p_str = cJSON_PrintUnformatted(p_only);
            cJSON_Delete(p_only);
            cJSON *p_resp = NULL;
            char ver[8] = {0};
            ok = tuya_lan_req(p_str, &p_resp, ver, sizeof(ver), err, err_sz);
            if (p_resp) cJSON_Delete(p_resp);
            free(p_str);
            if (ok) {
                vTaskDelay(pdMS_TO_TICKS(250));
                cJSON_DeleteItemFromObject(dps, "1");
            }
        }
        char *dps_str = cJSON_PrintUnformatted(dps);
        cJSON *resp = NULL;
        char ver[8] = {0};
        if (ok) ok = tuya_lan_req(dps_str, &resp, ver, sizeof(ver), err, err_sz);
        if (ok) {
            xSemaphoreTake(s_mutex, portMAX_DELAY);
            s_state.tuya_ok = true;
            s_state.tuya_err[0] = '\0';
            parse_dps_into_state(dps, &s_state);
            if (resp && cJSON_GetArraySize(resp) > 0) parse_dps_into_state(resp, &s_state);
            xSemaphoreGive(s_mutex);
        }
        if (resp) cJSON_Delete(resp);
        free(dps_str);
    }

    cJSON_Delete(dps);
    cJSON_Delete(j);
    return ok;
}

int tuya_local_scan_lan(char *out_json, size_t out_sz, int timeout_ms)
{
    lan_disc_entry_t entries[8];
    int cnt = 0;
    tuya_lan_udp_scan(entries, 8, &cnt, timeout_ms);
    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < cnt; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "id", entries[i].id);
        cJSON_AddStringToObject(o, "ip", entries[i].ip);
        cJSON_AddStringToObject(o, "ver", entries[i].ver);
        cJSON_AddItemToArray(arr, o);
    }
    char *s = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    if (s) {
        strncpy(out_json, s, out_sz - 1);
        out_json[out_sz - 1] = '\0';
        free(s);
    } else {
        snprintf(out_json, out_sz, "[]");
    }
    return cnt;
}

// ---------- Tuya Cloud Auto-Discovery (Client ID + Client Secret -> ID, Local Key, IP, Ver) ----------
static void bytes_to_hex(const uint8_t *in, size_t len, char *out, bool upper)
{
    const char *hex = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    for (size_t i = 0; i < len; i++) {
        out[i * 2] = hex[(in[i] >> 4) & 0xF];
        out[i * 2 + 1] = hex[in[i] & 0xF];
    }
    out[len * 2] = '\0';
}

static void calc_sha256_hex(const uint8_t *data, size_t len, char *out65)
{
    uint8_t digest[32] = {0};
    mbedtls_md(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), data, len, digest);
    bytes_to_hex(digest, 32, out65, false);
}

static const char *tuya_cloud_base(const char *region)
{
    if (region && strcmp(region, "us") == 0) return "https://openapi.tuyaus.com";
    if (region && strcmp(region, "cn") == 0) return "https://openapi.tuyacn.com";
    if (region && strcmp(region, "in") == 0) return "https://openapi.tuyain.com";
    return "https://openapi.tuyaeu.com";
}

static int tuya_cloud_http_get(const char *url, const char *cid, const char *sig, const char *t_str, const char *tok,
                               char *resp, size_t resp_sz)
{
    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .timeout_ms = 12000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 2048,
        .buffer_size_tx = 1024,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return 0;
    esp_http_client_set_header(client, "client_id", cid);
    esp_http_client_set_header(client, "sign", sig);
    esp_http_client_set_header(client, "t", t_str);
    esp_http_client_set_header(client, "sign_method", "HMAC-SHA256");
    if (tok && tok[0]) esp_http_client_set_header(client, "access_token", tok);

    if (esp_http_client_open(client, 0) != ESP_OK) {
        esp_http_client_cleanup(client);
        return 0;
    }
    esp_http_client_fetch_headers(client);
    int status = esp_http_client_get_status_code(client);
    size_t tot = 0;
    while (tot + 1 < resp_sz) {
        int r = esp_http_client_read(client, resp + tot, (int)(resp_sz - 1 - tot));
        if (r <= 0) break;
        tot += (size_t)r;
    }
    resp[tot] = '\0';
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return status;
}

static bool ci_contains(const char *hay, const char *needle)
{
    if (!hay || !needle || !needle[0]) return false;
    size_t nl = strlen(needle);
    for (const char *p = hay; *p; p++) {
        if (strncasecmp(p, needle, nl) == 0) return true;
    }
    return false;
}

bool tuya_local_cloud_discover(const char *region_in, const char *cid_in, const char *sec_in,
                               char *out_json, size_t out_sz, char *err, size_t err_sz)
{
    const char *reg = (region_in && region_in[0]) ? region_in : (g_settings.tuya_region[0] ? g_settings.tuya_region : "eu");
    const char *cid = (cid_in && cid_in[0]) ? cid_in : g_settings.tuya_client_id;
    const char *sec = (sec_in && sec_in[0]) ? sec_in : g_settings.tuya_client_secret;

    if (!cid || !cid[0] || !sec || !sec[0]) {
        snprintf(err, err_sz, "Introdu Client ID si Client Secret Tuya");
        return false;
    }
    if (!wifi_manager_is_connected()) {
        snprintf(err, err_sz, "ESP32 nu este conectat la Wi-Fi");
        return false;
    }

    // Salvam imediat credentialele in NVS
    if (region_in && region_in[0]) strncpy(g_settings.tuya_region, region_in, sizeof(g_settings.tuya_region) - 1);
    if (cid_in && cid_in[0]) strncpy(g_settings.tuya_client_id, cid_in, sizeof(g_settings.tuya_client_id) - 1);
    if (sec_in && sec_in[0]) strncpy(g_settings.tuya_client_secret, sec_in, sizeof(g_settings.tuya_client_secret) - 1);
    app_settings_save();

    // Asteptam sincronizarea SNTP (max 5s) ca timestamp-ul Tuya sa fie valid
    for (int w = 0; w < 25 && time(NULL) < 1700000000LL; w++) {
        vTaskDelay(pdMS_TO_TICKS(200));
    }
    long long now_ms = (long long)time(NULL) * 1000LL;
    if (now_ms < 1700000000000LL) {
        snprintf(err, err_sz, "Ora sistem nesincronizata inca (SNTP). Reincearca in 3s.");
        return false;
    }

    const char *base = tuya_cloud_base(reg);
    char empty_hash[65];
    calc_sha256_hex((const uint8_t *)"", 0, empty_hash);

    // 1. Obtinem access_token
    const char *tok_path = "/v1.0/token?grant_type=1";
    char t_str[24], sign_str[384], sig_hex[65], url[256];
    uint8_t sig[32];
    snprintf(t_str, sizeof(t_str), "%lld", now_ms);
    snprintf(sign_str, sizeof(sign_str), "%s%sGET\n%s\n\n%s", cid, t_str, empty_hash, tok_path);
    hmac_sha256_raw((const uint8_t *)sec, strlen(sec), (const uint8_t *)sign_str, strlen(sign_str), sig);
    bytes_to_hex(sig, 32, sig_hex, true);
    snprintf(url, sizeof(url), "%s%s", base, tok_path);

    char *resp = malloc(12288);
    if (!resp) { snprintf(err, err_sz, "Memorie insuficienta"); return false; }

    int code = tuya_cloud_http_get(url, cid, sig_hex, t_str, NULL, resp, 4096);
    cJSON *tj = cJSON_Parse(resp);
    if (code != 200 || !tj || !cJSON_IsTrue(cJSON_GetObjectItem(tj, "success"))) {
        cJSON *m = tj ? cJSON_GetObjectItem(tj, "msg") : NULL;
        snprintf(err, err_sz, "%s", cJSON_IsString(m) ? m->valuestring : "Eroare autentificare Tuya Cloud");
        if (tj) cJSON_Delete(tj);
        free(resp);
        return false;
    }
    cJSON *res_o = cJSON_GetObjectItem(tj, "result");
    const char *tok_val = res_o ? jstr(res_o, "access_token", "") : "";
    char token[96] = {0};
    strncpy(token, tok_val, sizeof(token) - 1);
    cJSON_Delete(tj);
    if (!token[0]) { free(resp); snprintf(err, err_sz, "Token Tuya gol"); return false; }

    // 2. Listam dispozitivele asociate contului
    const char *dev_path = "/v1.0/iot-01/associated-users/devices?size=50";
    now_ms = (long long)time(NULL) * 1000LL;
    snprintf(t_str, sizeof(t_str), "%lld", now_ms);
    snprintf(sign_str, sizeof(sign_str), "%s%s%sGET\n%s\n\n%s", cid, token, t_str, empty_hash, dev_path);
    hmac_sha256_raw((const uint8_t *)sec, strlen(sec), (const uint8_t *)sign_str, strlen(sign_str), sig);
    bytes_to_hex(sig, 32, sig_hex, true);
    snprintf(url, sizeof(url), "%s%s", base, dev_path);

    code = tuya_cloud_http_get(url, cid, sig_hex, t_str, token, resp, 12288);
    cJSON *dj = cJSON_Parse(resp);
    free(resp);
    if (code != 200 || !dj || !cJSON_IsTrue(cJSON_GetObjectItem(dj, "success"))) {
        cJSON *m = dj ? cJSON_GetObjectItem(dj, "msg") : NULL;
        snprintf(err, err_sz, "%s", cJSON_IsString(m) ? m->valuestring : "Eroare listare dispozitive Tuya");
        if (dj) cJSON_Delete(dj);
        return false;
    }

    cJSON *dres = cJSON_GetObjectItem(dj, "result");
    cJSON *devs = dres ? cJSON_GetObjectItem(dres, "devices") : NULL;
    cJSON *picked = NULL;
    if (cJSON_IsArray(devs)) {
        cJSON *d = NULL;
        cJSON_ArrayForEach(d, devs) {
            const char *cat = jstr(d, "category", "");
            const char *nm = jstr(d, "name", "");
            if (strcmp(cat, "cs") == 0) { picked = d; break; }
            if (!picked && (ci_contains(nm, "evoair") || ci_contains(nm, "novadry") || ci_contains(nm, "dezum") || ci_contains(nm, "dehum"))) {
                picked = d;
            }
        }
    }
    if (!picked) {
        cJSON_Delete(dj);
        snprintf(err, err_sz, "Nu am gasit niciun dezumidificator in contul Tuya");
        return false;
    }

    char found_id[40] = {0}, found_key[32] = {0}, found_name[64] = {0};
    strncpy(found_id, jstr(picked, "id", ""), sizeof(found_id) - 1);
    strncpy(found_key, jstr(picked, "local_key", ""), sizeof(found_key) - 1);
    strncpy(found_name, jstr(picked, "name", "Dezumidificator Evoair"), sizeof(found_name) - 1);
    cJSON_Delete(dj);

    if (!found_id[0] || !found_key[0]) {
        snprintf(err, err_sz, "Dispozitivul gasit nu are ID sau Local Key");
        return false;
    }

    // 3. Scanam LAN-ul (~4.5s) ca sa gasim automat IP-ul local si versiunea protocolului
    lan_disc_entry_t entries[8];
    int cnt = 0;
    tuya_lan_udp_scan(entries, 8, &cnt, 4500);
    char found_ip[24] = {0}, found_ver[8] = "auto";
    for (int i = 0; i < cnt; i++) {
        if (strcmp(entries[i].id, found_id) == 0) {
            strncpy(found_ip, entries[i].ip, sizeof(found_ip) - 1);
            if (entries[i].ver[0]) strncpy(found_ver, entries[i].ver, sizeof(found_ver) - 1);
            break;
        }
    }

    strncpy(g_settings.tuya_dev_id, found_id, sizeof(g_settings.tuya_dev_id) - 1);
    strncpy(g_settings.tuya_local_key, found_key, sizeof(g_settings.tuya_local_key) - 1);
    if (found_ip[0]) strncpy(g_settings.tuya_ip, found_ip, sizeof(g_settings.tuya_ip) - 1);
    strncpy(g_settings.tuya_ver, found_ver, sizeof(g_settings.tuya_ver) - 1);
    app_settings_save();

    cJSON *out = cJSON_CreateObject();
    cJSON_AddStringToObject(out, "name", found_name);
    cJSON_AddStringToObject(out, "id", found_id);
    cJSON_AddStringToObject(out, "ip", g_settings.tuya_ip);
    cJSON_AddStringToObject(out, "ver", g_settings.tuya_ver);
    char *s = cJSON_PrintUnformatted(out);
    cJSON_Delete(out);
    if (s) {
        strncpy(out_json, s, out_sz - 1);
        out_json[out_sz - 1] = '\0';
        free(s);
    } else {
        snprintf(out_json, out_sz, "{}");
    }
    ESP_LOGI(TAG, "Auto-detectat Evoair: %s | ID=%s | IP=%s | v=%s", found_name, found_id, g_settings.tuya_ip, g_settings.tuya_ver);
    return true;
}

bool tuya_local_get_spec(char *out_json, size_t out_sz)
{
    if (!out_json || out_sz == 0) return false;
    const char *reg = g_settings.tuya_region[0] ? g_settings.tuya_region : "eu";
    const char *cid = g_settings.tuya_client_id;
    const char *sec = g_settings.tuya_client_secret;
    const char *did = g_settings.tuya_dev_id;
    if (!cid[0] || !sec[0] || !did[0]) {
        snprintf(out_json, out_sz, "{\"ok\":false,\"error\":\"Missing Tuya Cloud creds/device_id\"}");
        return false;
    }

    long long now_ms = (long long)time(NULL) * 1000LL;
    const char *base = tuya_cloud_base(reg);
    char empty_hash[65];
    calc_sha256_hex((const uint8_t *)"", 0, empty_hash);

    const char *tok_path = "/v1.0/token?grant_type=1";
    char t_str[24], sign_str[384], sig_hex[65], url[256];
    uint8_t sig[32];
    snprintf(t_str, sizeof(t_str), "%lld", now_ms);
    snprintf(sign_str, sizeof(sign_str), "%s%sGET\n%s\n\n%s", cid, t_str, empty_hash, tok_path);
    hmac_sha256_raw((const uint8_t *)sec, strlen(sec), (const uint8_t *)sign_str, strlen(sign_str), sig);
    bytes_to_hex(sig, 32, sig_hex, true);
    snprintf(url, sizeof(url), "%s%s", base, tok_path);

    char *resp = malloc(8192);
    if (!resp) return false;
    int code = tuya_cloud_http_get(url, cid, sig_hex, t_str, NULL, resp, 4096);
    cJSON *tj = cJSON_Parse(resp);
    const char *tok_val = (code == 200 && tj) ? jstr(cJSON_GetObjectItem(tj, "result"), "access_token", "") : "";
    char token[96] = {0};
    strncpy(token, tok_val, sizeof(token) - 1);
    if (tj) cJSON_Delete(tj);
    if (!token[0]) {
        snprintf(out_json, out_sz, "{\"ok\":false,\"error\":\"Token failed\"}");
        free(resp);
        return false;
    }

    char spec_path[128];
    snprintf(spec_path, sizeof(spec_path), "/v1.0/iot-03/devices/%s/specification", did);
    now_ms = (long long)time(NULL) * 1000LL;
    snprintf(t_str, sizeof(t_str), "%lld", now_ms);
    snprintf(sign_str, sizeof(sign_str), "%s%s%sGET\n%s\n\n%s", cid, token, t_str, empty_hash, spec_path);
    hmac_sha256_raw((const uint8_t *)sec, strlen(sec), (const uint8_t *)sign_str, strlen(sign_str), sig);
    bytes_to_hex(sig, 32, sig_hex, true);
    snprintf(url, sizeof(url), "%s%s", base, spec_path);

    code = tuya_cloud_http_get(url, cid, sig_hex, t_str, token, resp, 8192);
    snprintf(out_json, out_sz, "%s", resp);
    free(resp);
    return (code == 200);
}
