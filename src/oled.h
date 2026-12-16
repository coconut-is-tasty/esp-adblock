/*
 * oled.h - Minimal SSD1306 128x64 I2C status display (esp32c3o only).
 *
 * Hand-rolled driver: an init sequence, a tiny 5x7 font, and line drawing.
 * NO external library. Compiled out on all non-OLED boards (guard on
 * board_oled_present() + ESPHOLE_OLED compile flag) so it adds ~0 overhead.
 */
#ifndef ESPHOLE_OLED_H
#define ESPHOLE_OLED_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Initialise the panel (128x64, addr 0x3C) on the given I2C pins. */
void oled_init(int sda, int scl);

/* Draw text at (x, y) pixel coordinates; page = y/8. Returns cursor x after. */
int oled_text(int x, int y, const char *s);

/* Clear the framebuffer and push it. */
void oled_clear(void);

/* Push the 128x64 framebuffer to the panel. */
void oled_flush(void);

/* Convenience: render 3 status lines (title, ip, "blk N  q M"). */
void oled_show_status(const char *ip, unsigned blocked, unsigned queries);

#ifdef __cplusplus
}
#endif

#endif /* ESPHOLE_OLED_H */
