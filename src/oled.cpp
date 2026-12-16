/* oled.cpp - Minimal SSD1306 128x64 I2C driver + 5x7 font (esp32c3o only).
 *
 * Uses the Arduino Wire (I2C) library which ships with the core - no external
 * dependency. The whole translation unit is only compiled when ESPBOARD_OLED
 * is defined by the build matrix (board id esp32c3o); it is empty otherwise.
 */
#include "oled.h"

#if defined(ESPBOARD_OLED)

#include <Arduino.h>
#include <Wire.h>

#define OLED_ADDR 0x3C
#define OLED_W 128
#define OLED_H 64
#define OLED_BUF_BYTES (OLED_W * OLED_H / 8)

static uint8_t s_fb[OLED_BUF_BYTES];
static int s_sda = -1, s_scl = -1;
static bool s_ready = false;

/* Minimal 5x7 font (columns of 5 bits per char). Only the glyphs we render are
 * populated; unknown chars render blank. Indexed by ASCII code - 0x20. */
/* Each glyph = 5 column bytes (bit 0 = top row). */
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
  if (x < 0 || x >= OLED_W || y < 0 || y >= OLED_H)
    return;
  int idx = x + (y / 8) * OLED_W;
  uint8_t bit = (uint8_t)(1u << (y % 8));
  if (on)
    s_fb[idx] |= bit;
  else
    s_fb[idx] &= (uint8_t)~bit;
}

static void oled_cmd(uint8_t c) {
  Wire.beginTransmission(OLED_ADDR);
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
    cx += 6; /* 5 + 1 spacing */
  }
  return cx;
}

void oled_clear(void) {
  for (size_t i = 0; i < sizeof(s_fb); i++)
    s_fb[i] = 0;
}

void oled_flush(void) {
  for (int page = 0; page < 8; page++) {
    oled_cmd((uint8_t)(0xB0 | page));
    oled_cmd(0x00);
    oled_cmd(0x10);
    Wire.beginTransmission(OLED_ADDR);
    Wire.write(0x40);
    for (int x = 0; x < OLED_W; x++)
      Wire.write(s_fb[x + page * OLED_W]);
    Wire.endTransmission();
  }
}

void oled_init(int sda, int scl) {
  s_sda = sda;
  s_scl = scl;
  Wire.begin(sda, scl);
  /* Hand-rolled init: charge pump on, 128x64, horizontal addressing. */
  const uint8_t seq[] = {
      0xAE,       /* display off */
      0xD5, 0x80, /* clock divide */
      0xA8, 0x3F, /* multiplex 64 */
      0xD3, 0x00, /* display offset */
      0x40,       /* start line 0 */
      0x8D, 0x14, /* charge pump on */
      0x20, 0x00, /* horizontal addressing */
      0xA1,       /* segment remap */
      0xC8,       /* COM scan dec */
      0xDA, 0x12, /* COM pins */
      0x81, 0xCF, /* contrast */
      0xD9, 0xF1, /* precharge */
      0xDB, 0x40, /* vcomh */
      0xA4,       /* resume to RAM */
      0xA6,       /* normal display */
      0xAF        /* display on */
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
  if (ip)
    oled_text(0, 18, ip);
  char line[40];
  snprintf(line, sizeof(line), "blk %u  q %u", blocked, queries);
  oled_text(0, 36, line);
  oled_flush();
}

#endif /* ESPBOARD_OLED */
