/*
 * provision.h - First-boot / re-provision Wi-Fi setup (glue layer).
 *
 * Brings up an OPEN soft-AP "esp-adblock-setup" at 192.168.4.1/24 and serves a
 * single hand-written HTML page on :80. POST /wifi stores credentials in NVS and
 * restarts the device into STA mode with them.
 *
 * NOTE: plain HTTP is intentional and SAFE here - it is the user's own browser
 * talking to the box inches away over a local, internet-less soft-AP. This is a
 * setup channel, NOT the LAN/internet blocklist-upload endpoint.
 */
#ifndef ESPHOLE_PROVISION_H
#define ESPHOLE_PROVISION_H

#ifdef __cplusplus
extern "C" {
#endif

/* Block until credentials are submitted (then reboot), or never returns.
 * Call only when the device should enter provisioning mode. */
void provision_run(void);

#ifdef __cplusplus
}
#endif

#endif /* ESPHOLE_PROVISION_H */
