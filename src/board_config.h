/*
 * board_config.h - Per-board hardware description (pure C, host-testable).
 *
 * The firmware is compiled with -DESPBOARD_ID=<id> (set by tools/build_matrix.py).
 * At runtime the flash/psram sizes are overridden from the real hardware
 * (esp_flash_get_size / esp_psram_get_size) so a mis-flagged board still behaves
 * correctly. The cache size follows the ACTUAL detected PSRAM.
 */
#ifndef ESPHOLE_BOARD_CONFIG_H
#define ESPHOLE_BOARD_CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Board ids (also the strings used in manifests / build_matrix.py). */
typedef enum {
    BOARD_UNKNOWN = 0,
    BOARD_ESP32C5,   /* XIAO ESP32-C5  8M flash, 8M PSRAM, native USB, bl 0x2000 */
    BOARD_ESP32,     /* classic ESP32  4M flash, no PSRAM,  UART bridge, bl 0x1000 */
    BOARD_ESP32C3,   /* ESP32-C3       4M flash, no PSRAM,  native USB, bl 0x0 */
    BOARD_ESP32C3O,  /* ESP32-C3 + 0.42" 72x40 SSD1306 OLED (same silicon as c3) */
    BOARD_ESP32C6,   /* XIAO ESP32-C6  4M flash, no PSRAM,  native USB, bl 0x0 */
    BOARD_ESP32S3,   /* ESP32-S3       8M flash, 8M PSRAM,  native USB, bl 0x0 */
} board_id;

typedef struct {
    const char *id;         /* "esp32c5", "esp32c3o", ... */
    const char *label;      /* human-readable name for the boot banner */
    uint32_t flash_bytes;   /* nominal; overridden at runtime with real size */
    bool psram_expected;    /* nominal; overridden at runtime */
    bool usb_native;        /* true: native USB-Serial/JTAG; false: UART bridge */
    bool oled_present;      /* true only for esp32c3o */
    int8_t oled_sda;        /* I2C SDA pin (esp32c3o), -1 if unused */
    int8_t oled_scl;        /* I2C SCL pin (esp32c3o), -1 if unused */
    uint8_t oled_i2c_addr;  /* 7-bit I2C address (0x3C on esp32c3o) */
    uint16_t oled_width;    /* panel width in pixels (72 on esp32c3o) */
    uint16_t oled_height;   /* panel height in pixels, multiple of 8 (40 on esp32c3o) */
    int8_t btn_pin;         /* BOOT button GPIO */
    int8_t led_pin;         /* onboard LED GPIO, -1 if none */
    uint32_t bootloader_offset; /* flash offset of the bootloader (0x2000/0x1000/0x0) */
    uint8_t cores;          /* MCU core count */
    uint32_t blocks_bytes;  /* "blocks" data partition size (see partitions/ CSVs) */
} board_spec;

/* Compile-time default board (overridden by -DESPBOARD_ID). */
#ifndef ESPBOARD_ID
#define ESPBOARD_ID esp32c5
#endif

/* Resolve a board id string to its enum. Returns BOARD_UNKNOWN if not found. */
board_id board_id_from_string(const char *s);

/* The compile-time selected board id (the id string). */
const char *board_selected_id(void);

/* Human-readable label for the selected board (boot banner / console). */
const char *board_selected_label(void);

/* Look up the static spec for a board id (never NULL; returns a safe default). */
const board_spec *board_get(board_id id);

/* Look up by the compile-time ESPBOARD_ID token. */
const board_spec *board_selected(void);

/* True if the board's serial console is native USB (false for UART bridge). */
bool board_usb_native(void);

/* True if this board has the OLED display compiled in. */
bool board_oled_present(void);

/* Size of this board's "blocks" partition in bytes. The runtime code prefers
 * the size reported by esp_partition_find_first() and uses this only as the
 * compile-time fallback, but the value must match the partition CSVs. */
uint32_t board_blocks_bytes(void);

/* The number of DNS cache entries to use given the ACTUAL detected PSRAM size:
 *   psram_bytes > 0  -> 512 (PSRAM-backed)
 *   psram_bytes == 0 -> 96  (internal SRAM LRU) */
size_t board_cache_entries_for(uint32_t actual_psram_bytes);

#ifdef __cplusplus
}
#endif

#endif /* ESPHOLE_BOARD_CONFIG_H */
