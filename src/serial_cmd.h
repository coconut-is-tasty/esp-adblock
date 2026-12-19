/*
 * serial_cmd.h - USB-serial command glue (Arduino / esp_* allowed).
 *
 * Non-blocking: drains available bytes from the USB CDC serial into a ring
 * buffer, extracts complete newline-terminated lines, and dispatches them to the
 * pure-C parser (serial_proto). Never blocks or delay()s.
 */
#ifndef ESPHOLE_SERIAL_CMD_H
#define ESPHOLE_SERIAL_CMD_H

#ifdef __cplusplus
extern "C" {
#endif

/* Initialise the line ring buffer. Call once from setup(). */
void serial_cmd_init(void);

/* Drain serial + dispatch any complete lines. Call from loop() (non-blocking). */
void serial_cmd_poll(void);

/* Emit a structured EVENT line on the console (e.g. "EVENT wifi_connected ip=..").
 * Safe to call from connect/provision code. */
void serial_emit_event(const char *text);

/* True once (and clears) if a WIFI_SET/WIFI_CLEAR asked the loop to reconnect
 * now (async; does not block). */
bool serial_take_reconnect_request(void);

/* Ask the main loop to (re)connect using the credentials currently in NVS.
 * Used by WIFI_SET handlers and by the provisioning portal. */
void serial_request_reconnect(void);

#ifdef __cplusplus
}
#endif

#endif /* ESPHOLE_SERIAL_CMD_H */
