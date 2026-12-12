/* secrets.example.h - copy to secrets.h and edit. Never commit secrets.h.
 *
 * M4: Wi-Fi credentials are NO LONGER compiled in. The device is provisioned at
 * runtime via its setup soft-AP ("esp-adblock-setup" -> http://192.168.4.1) and
 * stores Wi-Fi settings in NVS. The defines below are OPTIONAL last-resort
 * fallbacks, used only if NVS is empty AND no provisioning happened.
 */
#ifndef ESPHOLE_SECRETS_H
#define ESPHOLE_SECRETS_H

/* Shared secret required in the X-Blocklist-Token header for POST /upload.
 * CHANGE THIS before building. Keep it out of version control (secrets.h is
 * git-ignored). */
#define ESPHOLE_UPLOAD_TOKEN "change-me-please"

/* ---- OPTIONAL fallbacks (leave commented out for runtime provisioning) -------
 * If defined, the device tries these ONLY when NVS has no stored credentials,
 * and falls back to provisioning mode if they fail. Most users never set these.
 *
 * #define ESPHOLE_DEFAULT_SSID   "your-2g4-ssid"
 * #define ESPHOLE_DEFAULT_PASS   "your-password"
 * #define ESPHOLE_DEFAULT_STATIC 1            // 1 = use static IP below
 * #define ESPHOLE_DEFAULT_IP     "192.168.1.53"
 * #define ESPHOLE_DEFAULT_GW     "192.168.1.1"
 * #define ESPHOLE_DEFAULT_MASK   "255.255.255.0"
 * --------------------------------------------------------------------------- */

#endif
