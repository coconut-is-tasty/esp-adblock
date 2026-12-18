/* oled.cpp - Minimal SSD1306 72x40 I2C driver + 5x7 tight font (esp32c3o only).
 *
 * Panel: 0.42" 72x40 SSD1306 (EastRising), I2C 0x3C, SDA=GPIO5, SCL=GPIO6.
 * Init sequence follows u8g2's U8G2_SSD1306_72X40_ER / u8x8_d_ssd1306_72x40.c
 * (u8x8_d_ssd1306_72x40_er_init_seq, default_x_offset = 28):
 *   https://github.com/olikraus/u8g2/blob/master/csrc/u8x8_d_ssd1306_72x40.c
 * which in turn documents the EastRising 0.42" 72x40 panel datasheet.
 *
 * Uses the Arduino Wire (I2C) library which ships with the core - no external
 * dependency. The whole translation unit is only compiled when ESPBOARD_OLED
 * is defined by the build matrix (board id esp32c3o); it is empty otherwise.
 */
#include "oled.h"

#if defined(ESPBOARD_OLED)

#include <Arduino.h>
#include <Wire.h>
#include <stdio.h>

#define OLED_MAX_W 128
#define OLED_MAX_H 64
#define OLED_MAX_BUF_BYTES (OLED_MAX_W * OLED_MAX_H / 8)

static uint8_t s_fb[OLED_MAX_BUF_BYTES];
static uint8_t s_addr = 0x3C;
static int s_w = 72;
static int s_h = 40;
static int s_pages = 5;
static int s_col_offset = 28;
static bool s_ready = false;

/* Minimal 5x7 font (columns of 5 bits per char). Only the glyphs we render are
 * populated; unknown chars render blank. Each glyph = 5 column bytes
 * (bit 0 = top row). Drawn tight (5 px/char, no gap) so a 13-char IPv4 such as
 * 10.163.133.99 = 65 px fits in the 72 px panel width. */
static const uint8_t GLYPH_SPACE[5] = {0, 0, 0, 0, 0};

/* We store glyphs by lookup function to keep the table tiny. */
static void glyph_for(char c, uint8_t out[5]) {
  /* default blank */
  for (int i = 0; i < 5; i++)
    out[i] = GLYPH_SPACE[i];
  /* tiny bitmaps for the characters we display */
  switch (c) {
  case '0': {
    const uint8_t g[5] = {0x3E, 0x51, 0x49, 0x45, 0x3E};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case '1': {
    const uint8_t g[5] = {0x00, 0x42, 0x7F, 0x40, 0x00};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case '2': {
    const uint8_t g[5] = {0x42, 0x61, 0x51, 0x49, 0x46};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case '3': {
    const uint8_t g[5] = {0x21, 0x41, 0x45, 0x4B, 0x31};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case '4': {
    const uint8_t g[5] = {0x18, 0x14, 0x12, 0x7F, 0x10};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case '5': {
    const uint8_t g[5] = {0x27, 0x45, 0x45, 0x45, 0x39};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case '6': {
    const uint8_t g[5] = {0x3C, 0x4A, 0x49, 0x49, 0x30};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case '7': {
    const uint8_t g[5] = {0x01, 0x71, 0x09, 0x05, 0x03};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case '8': {
    const uint8_t g[5] = {0x36, 0x49, 0x49, 0x49, 0x36};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case '9': {
    const uint8_t g[5] = {0x06, 0x49, 0x49, 0x29, 0x1E};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case '.': {
    const uint8_t g[5] = {0x00, 0x60, 0x60, 0x00, 0x00};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case ':': {
    const uint8_t g[5] = {0x00, 0x36, 0x36, 0x00, 0x00};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case '-': {
    const uint8_t g[5] = {0x08, 0x08, 0x08, 0x08, 0x08};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case 'E': {
    const uint8_t g[5] = {0x7F, 0x49, 0x49, 0x49, 0x41};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case 'S': {
    const uint8_t g[5] = {0x46, 0x49, 0x49, 0x49, 0x31};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case 'P': {
    const uint8_t g[5] = {0x7F, 0x09, 0x09, 0x09, 0x06};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case 'A': {
    const uint8_t g[5] = {0x7E, 0x11, 0x11, 0x11, 0x7E};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case 'D': {
    const uint8_t g[5] = {0x7F, 0x41, 0x41, 0x22, 0x1C};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case 'B': {
    const uint8_t g[5] = {0x7F, 0x49, 0x49, 0x49, 0x36};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case 'L': {
    const uint8_t g[5] = {0x7F, 0x40, 0x40, 0x40, 0x40};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case 'O': {
    const uint8_t g[5] = {0x3E, 0x41, 0x41, 0x41, 0x3E};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case 'Q': {
    const uint8_t g[5] = {0x3E, 0x41, 0x51, 0x21, 0x5E};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case 'C': {
    const uint8_t g[5] = {0x3E, 0x41, 0x41, 0x41, 0x22};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case 'K': {
    const uint8_t g[5] = {0x7F, 0x08, 0x14, 0x22, 0x41};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case 'I': {
    const uint8_t g[5] = {0x00, 0x41, 0x7F, 0x41, 0x00};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case 'N': {
    const uint8_t g[5] = {0x7F, 0x02, 0x0C, 0x20, 0x7F};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case 'b': {
    const uint8_t g[5] = {0x7F, 0x48, 0x44, 0x44, 0x38};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case 'l': {
    const uint8_t g[5] = {0x00, 0x41, 0x7F, 0x40, 0x00};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case 'k': {
    const uint8_t g[5] = {0x7F, 0x10, 0x18, 0x24, 0x43};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  case 'q': {
    const uint8_t g[5] = {0x38, 0x44, 0x44, 0x44, 0x7C};
    for (int i = 0; i < 5; i++)
      out[i] = g[i];
    break;
  }
  default:
    break;
  }
}

static void fb_set(int x, int y, bool on) {
  if (x < 0 || x >= s_w || y < 0 || y >= s_h)
    return;
  int idx = x + (y / 8) * s_w;
  uint8_t bit = (uint8_t)(1u << (y % 8));
  if (on)
    s_fb[idx] |= bit;
  else
    s_fb[idx] &= (uint8_t)~bit;
}

static void oled_cmd(uint8_t c) {
  Wire.beginTransmission(s_addr);
  Wire.write(0x00);
  Wire.write(c);
  Wire.endTransmission();
}

int oled_text(int x, int y, const char *s) {
  int cx = x;
  uint8_t g[5];
  for (const char *p = s; p && *p; p++) {
    glyph_for(*p, g);
    for (int col = 0; col < 5; col++) {
      for (int row = 0; row < 7; row++) {
        if (g[col] & (1 << row))
          fb_set(cx + col, y + row, true);
      }
    }
    cx += 5; /* 5x7 tight: no inter-character gap (13 chars = 65 px) */
  }
  return cx;
}

void oled_clear(void) {
  size_t used = (size_t)s_w * (size_t)s_pages;
  for (size_t i = 0; i < used; i++)
    s_fb[i] = 0;
}

void oled_flush(void) {
  if (s_w <= 0 || s_pages <= 0)
    return;
  int col_end = s_col_offset + s_w - 1;
  for (int page = 0; page < s_pages; page++) {
    /* Explicit horizontal-addressing window: GDDRAM columns 28..99, 5 pages. */
    oled_cmd(0x21);
    oled_cmd((uint8_t)s_col_offset);
    oled_cmd((uint8_t)col_end);
    oled_cmd(0x22);
    oled_cmd((uint8_t)page);
    oled_cmd((uint8_t)page);
    Wire.beginTransmission(s_addr);
    Wire.write(0x40);
    for (int x = 0; x < s_w; x++)
      Wire.write(s_fb[x + page * s_w]);
    Wire.endTransmission();
  }
}

void oled_init(int sda, int scl, uint8_t i2c_addr, int width, int height) {
  if (width <= 0 || width > OLED_MAX_W)
    width = 72;
  if (height <= 0 || height > OLED_MAX_H || (height % 8) != 0)
    height = 40;
  s_addr = i2c_addr ? i2c_addr : 0x3C;
  s_w = width;
  s_h = height;
  s_pages = s_h / 8;
  /* SSD1306 GDDRAM is 128 columns wide; center the 72-column panel (offset 28). */
  s_col_offset = (128 - s_w) / 2;
  if (s_col_offset < 0)
    s_col_offset = 0;
  Wire.begin(sda, scl);
  delay(100); /* u8g2 post-reset wait for the EastRising 0.42" panel */
  /* SSD1306_72X40_ER init sequence (u8g2 u8x8_d_ssd1306_72x40.c):
   * mux 0x27 (40-1), IREF 0x30, contrast 0xAF, precharge 0x22, VCOMH 0x20,
   * COM pins 0x12, segment remap 0xA1, COM scan dec 0xC8. */
  const uint8_t seq[] = {
      0xAE,                       /* display off */
      0xD5, 0x80,                 /* clock divide / oscillator frequency */
      0xA8, (uint8_t)(s_h - 1),   /* multiplex ratio: 0x27 = 40-1 */
      0xD3, 0x00,                 /* display offset 0 */
      0xAD, 0x30,                 /* internal IREF (0.42" panel) */
      0x8D, 0x14,                 /* charge pump on */
      0x40,                       /* start line 0 */
      0xA6,                       /* normal display */
      0xA4,                       /* output RAM to display */
      0x20, 0x00,                 /* horizontal addressing */
      0xA1,                       /* segment remap */
      0xC8,                       /* COM scan dec */
      0xDA, 0x12,                 /* COM pins: sequential, no L/R remap */
      0x81, 0xAF,                 /* contrast (0.42" panel) */
      0xD9, 0x22,                 /* pre-charge period (0.42" datasheet: 0x22) */
      0xDB, 0x20,                 /* VCOMH deselect (0.42" datasheet: 0x20) */
      0x2E,                       /* deactivate scroll */
      0xAF                        /* display on */
  };
  for (size_t i = 0; i < sizeof(seq); i++)
    oled_cmd(seq[i]);
  oled_clear();
  oled_flush();
  s_ready = true;
}

void oled_show_status(const char *ip, unsigned blocked, unsigned queries) {
  if (!s_ready)
    return;
  oled_clear();
  oled_text(0, 0, "ESP-ADBLOCK");
  oled_text(0, 10, ip ? ip : "0.0.0.0");
  char line[40];
  snprintf(line, sizeof(line), "BLK %u", blocked);
  oled_text(0, 20, line);
  snprintf(line, sizeof(line), "Q %u", queries);
  oled_text(0, 30, line);
  oled_flush();
}

#endif /* ESPBOARD_OLED */
