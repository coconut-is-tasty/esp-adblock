/* board_config.c - pure C board table (host-testable, no esp includes). */
#include "board_config.h"

#include <string.h>

/* The static board table. Keep in sync with tools/build_matrix.py and the
 * partition CSVs. esp32c3o OLED: 0.42" 72x40 SSD1306, I2C 0x3C, SDA=GPIO5,
 * SCL=GPIO6. */
static const board_spec k_boards[] = {
    {"esp32c5", "XIAO ESP32-C5", 8u * 1024u * 1024u, true, true, false, -1, -1, 0, 0, 0, 9, -1, 0x2000u, 1, 0x5F0000u},
    {"esp32", "ESP32 Dev Module", 4u * 1024u * 1024u, false, false, false, -1, -1, 0, 0, 0, 0, 2, 0x1000u, 2, 0x250000u},
    {"esp32c3", "ESP32-C3 SuperMini", 4u * 1024u * 1024u, false, true, false, -1, -1, 0, 0, 0, 9, 8, 0x0u, 1, 0x250000u},
    {"esp32c3o", "ESP32-C3 SuperMini OLED", 4u * 1024u * 1024u, false, true, true, 5, 6, 0x3C, 72, 40, 9, 8, 0x0u, 1, 0x250000u},
    {"esp32c6", "XIAO ESP32-C6", 4u * 1024u * 1024u, false, true, false, -1, -1, 0, 0, 0, 9, 15, 0x0u, 1, 0x250000u},
    {"esp32s3", "ESP32-S3 Dev Module", 8u * 1024u * 1024u, true, true, false, -1, -1, 0, 0, 0, 0, 21, 0x0u, 2, 0x5F0000u},
};

static const size_t k_board_count = sizeof(k_boards) / sizeof(k_boards[0]);

static const board_spec k_unknown = {"unknown", "Unknown board", 0, false, false, false, -1, -1, 0, 0, 0, -1, -1, 0, 1, 0};

/* Stringize the compile-time ESPBOARD_ID token (e.g. esp32c5 -> "esp32c5"). */
#define ESPBOARD_STR2(x) #x
#define ESPBOARD_STR(x) ESPBOARD_STR2(x)

board_id board_id_from_string(const char *s) {
    if (!s) return BOARD_UNKNOWN;
    if (strcmp(s, "esp32c5") == 0) return BOARD_ESP32C5;
    if (strcmp(s, "esp32") == 0) return BOARD_ESP32;
    if (strcmp(s, "esp32c3") == 0) return BOARD_ESP32C3;
    if (strcmp(s, "esp32c3o") == 0) return BOARD_ESP32C3O;
    if (strcmp(s, "esp32c6") == 0) return BOARD_ESP32C6;
    if (strcmp(s, "esp32s3") == 0) return BOARD_ESP32S3;
    return BOARD_UNKNOWN;
}

const char *board_selected_id(void) {
    return ESPBOARD_STR(ESPBOARD_ID);
}

const char *board_selected_label(void) {
    return board_selected()->label;
}

const board_spec *board_get(board_id id) {
    const char *want = NULL;
    switch (id) {
    case BOARD_ESP32C5: want = "esp32c5"; break;
    case BOARD_ESP32: want = "esp32"; break;
    case BOARD_ESP32C3: want = "esp32c3"; break;
    case BOARD_ESP32C3O: want = "esp32c3o"; break;
    case BOARD_ESP32C6: want = "esp32c6"; break;
    case BOARD_ESP32S3: want = "esp32s3"; break;
    default: return &k_unknown;
    }
    for (size_t i = 0; i < k_board_count; i++) {
        if (strcmp(k_boards[i].id, want) == 0) return &k_boards[i];
    }
    return &k_unknown;
}

const board_spec *board_selected(void) {
    return board_get(board_id_from_string(board_selected_id()));
}

bool board_usb_native(void) { return board_selected()->usb_native; }

bool board_oled_present(void) { return board_selected()->oled_present; }

uint32_t board_blocks_bytes(void) { return board_selected()->blocks_bytes; }

size_t board_cache_entries_for(uint32_t actual_psram_bytes) {
    return actual_psram_bytes > 0 ? 512u : 96u;
}
