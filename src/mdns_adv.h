/*
 * mdns_adv.h - mDNS / DNS-SD responder glue (ESPmDNS).
 *
 * Advertises <hostname>.local (A + AAAA) on station and soft-AP interfaces so
 * http://<hostname>.local:8080 reaches the admin server and, during
 * provisioning, the :80 setup portal before any Wi-Fi credentials exist.
 *
 * DNS-SD: _http._tcp port 8080, instance "ESP-Adblock admin", TXT board=<id>
 * ver=M6. Hostname is persisted in NVS cfg/hostname (default "esp-adblock").
 */
#ifndef ESPHOLE_MDNS_ADV_H
#define ESPHOLE_MDNS_ADV_H

#ifdef __cplusplus
extern "C" {
#endif

/* Install the NVS cfg/hostname store (call once early in setup). */
void mdns_adv_init(void);

/* Start (or restart) the responder with the active hostname. Safe to call on
 * station connect, from provision_start(), and after HOSTNAME_SET. */
void mdns_adv_start(void);

/* Re-init mDNS if it is running (HOSTNAME_SET hook). */
void mdns_adv_hostname_changed(void);

#ifdef __cplusplus
}
#endif

#endif /* ESPHOLE_MDNS_ADV_H */
