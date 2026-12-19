/*
 * provision.h - First-boot / re-provision Wi-Fi setup (glue layer).
 *
 * Brings up an OPEN soft-AP "esp-adblock-setup" at 192.168.4.1/24 and serves a
 * single hand-written HTML page on :80. POST /wifi stores credentials in NVS
 * and asks the main loop to switch to STA mode with them.
 *
 * Provisioning is a normal running state: the caller keeps the main loop
 * (serial, DNS/TCP :53, admin :8080) alive and calls provision_poll() each
 * iteration. No function here blocks.
 *
 * NOTE: plain HTTP is intentional and SAFE here - it is the user's own browser
 * talking to the box inches away over a local, internet-less soft-AP. This is a
 * setup channel, NOT the LAN/internet blocklist-upload endpoint.
 */
#ifndef ESPHOLE_PROVISION_H
#define ESPHOLE_PROVISION_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Start the soft-AP + :80 setup server. Returns immediately. */
void provision_start(void);

/* Service the setup server (accept/read/respond). Never blocks; call from the
 * main loop. No-op when provisioning is not active. */
void provision_poll(void);

/* True while the setup AP is up and waiting for credentials. */
bool provision_active(void);

/* Tear down the setup AP and :80 socket (idempotent). The caller is
 * responsible for switching Wi-Fi back to station mode. */
void provision_stop(void);

#ifdef __cplusplus
}
#endif

#endif /* ESPHOLE_PROVISION_H */
