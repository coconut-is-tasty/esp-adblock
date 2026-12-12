/*
 * wifi_creds.h - Runtime Wi-Fi credential store in NVS (glue layer).
 *
 * Namespace "wifi", keys: ssid, pass, use_static (bool), ip[4], gw[4], mask[4]
 * (IPv4 addresses stored as 4-byte arrays). This is framework glue (esp_*
 * allowed) - it is NOT part of the host-tested pure-C core.
 */
#ifndef ESPHOLE_WIFI_CREDS_H
#define ESPHOLE_WIFI_CREDS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WIFI_CREDS_MAX_SSID 32
#define WIFI_CREDS_MAX_PASS 64

typedef struct {
    char ssid[WIFI_CREDS_MAX_SSID + 1];
    char pass[WIFI_CREDS_MAX_PASS + 1];
    bool use_static;
    uint8_t ip[4];
    uint8_t gw[4];
    uint8_t mask[4];
    bool present; /* set by wifi_creds_load(): true if a usable ssid was found */
} wifi_creds;

/* Load from NVS into *out. Returns true if a non-empty ssid was found. */
bool wifi_creds_load(wifi_creds *out);

/* Persist *c to NVS. Returns true on success. */
bool wifi_creds_save(const wifi_creds *c);

/* Erase the whole "wifi" namespace. Returns true on success. */
bool wifi_creds_clear(void);

#ifdef __cplusplus
}
#endif

#endif /* ESPHOLE_WIFI_CREDS_H */
