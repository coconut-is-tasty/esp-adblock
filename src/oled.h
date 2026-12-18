/*
 * oled.h - Minimal SSD1306 72x40 I2C status display (esp32c3o only).
 *
 * Panel: 0.42" 72x40 SSD1306 at I2C 0x3C, SDA=GPIO5, SCL=GPIO6.
 * Hand-rolled driver: an init sequence, a tiny 5x7 tight font, and line
 * drawing. Dimensions/address/pins are config-driven from board_spec.
 * NO external library. Compiled out on all non-OLED boards (guard on
 * board_oled_present() + ESPBOARD_OLED compile flag) so it adds ~0 overhead.
 */
#ifndef ESPHOLE_OLED_H
#define ESPHOLE_OLED_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Initialise the panel on the given I2C pins/address with pixel dimensions
 * (esp32c3o: 72x40, addr 0x3C; 5 pages, GDDRAM column offset 28). */
void oled_init(int sda, int scl, uint8_t i2c_addr, int width, int height);

/* Draw text at (x, y) pixel coordinates; page = y/8. Returns cursor x after. */
int oled_text(int x, int y, const char *s);

/* Clear the framebuffer and push it. */
void oled_clear(void);

/* Push the configured framebuffer to the panel. */
void oled_flush(void);

/* Convenience: render brand / IP / blocked / queries on <=5 lines. */
void oled_show_status(const char *ip, unsigned blocked, unsigned queries);

#ifdef __cplusplus
}
#endif

#endif /* ESPHOLE_OLED_H */
