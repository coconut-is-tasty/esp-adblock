/*
 * auto_update.h - M9b board-side HTTPS blocklist auto-update glue.
 *
 * NVS namespace "cfg" (same as the upload token):
 *   autoupd_enabled  (bool, default 1 when PSRAM is present, else 0)
 *   au_interval_h    (uint32 hours, default 168 = weekly)
 *   autoupd_url      (string, default AU_BASE_URL_DEFAULT)
 *   installed_sha    (64-hex SHA-256 of the active ESPH image, or absent)
 *   last_check_at    (uint32 epoch seconds of last successful manifest fetch)
 *   last_result      (status token, e.g. "up_to_date", "updated")
 *
 * The board fetches <base>/<tier>/list-manifest.json over HTTPS using the
 * built-in ESP CA bundle with full certificate validation (never setInsecure),
 * then downloads blocklist.bin with SHA-256 verification. After install the
 * embedded must-resolve names are looked up; any hit restores the published
 * blocklist.prev.bin (or invalidates the unverified table if unavailable).
 */
#ifndef ESPHOLE_AUTO_UPDATE_H
#define ESPHOLE_AUTO_UPDATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AU_INTERVAL_DEFAULT_H 168u
#define AU_INTERVAL_MIN_H 1u
#define AU_INTERVAL_MAX_H 8760u
#define AU_BASE_URL_DEFAULT                                                    \
    "https://coconut-is-tasty.github.io/esp-adblock/firmware/lists"
#define AU_SHA_HEX_MAX 65
#define AU_RESULT_STR_MAX 16
#define AU_MIN_FREE_HEAP_BYTES 61440u /* abort download below 60 KB */
#define AU_BOOT_DELAY_MS 30000u
#define AU_RETRY_MS (60u * 60u * 1000u)

typedef struct {
    bool enabled;
    uint32_t interval_h;
    char installed_sha[AU_SHA_HEX_MAX]; /* "" => none (embedded fallback) */
    uint32_t last_check_at;             /* epoch seconds; 0 = never */
    char last_result[AU_RESULT_STR_MAX];
    bool busy; /* an async request is pending or running */
} auto_update_info;

/* Load NVS config/state, sync installed SHA with the mapped partition, start
 * SNTP and the low-priority auto-update task. `arm_now` schedules the first
 * periodic check ~30 s after boot; pass false in provisioning mode (no
 * upstream DNS yet) and call auto_update_arm() once the station connects. */
void auto_update_init(bool arm_now);

/* Schedule the next periodic check ~30 s from now (used after Wi-Fi connects,
 * including a WIFI_SET during provisioning). No-op effects when disabled. */
void auto_update_arm(void);

/* Snapshot config + state for /stats, serial STATS and AUTOUPD_GET. */
void auto_update_get_info(auto_update_info *out);

/* Persist autoupd_enabled + interval_h, update RAM state and start the task if
 * needed. Returns false on invalid args / NVS write failure. */
bool auto_update_set(bool enabled, uint32_t interval_h);

/* Queue async operations on the update task. Return false when busy or when
 * the task could not be started. */
bool auto_update_request_check(void);
bool auto_update_request_update(void);
bool auto_update_request_rollback(void);

/* Update the cached/NVS installed_sha (64-hex, or NULL/"" for none). Used by
 * /upload after streaming install and by the update task. */
void auto_update_note_installed_sha(const char *sha);

/* Recompute installed_sha from the mapped ESPH partition and persist it. */
void auto_update_note_flash_changed(void);

#ifdef __cplusplus
}
#endif

#endif /* ESPHOLE_AUTO_UPDATE_H */
