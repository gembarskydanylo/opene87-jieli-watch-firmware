/* Persistent settings and game records with minimal flash writes.
 *
 * Policy: RAM copies are edited freely; a write happens only when the content
 * differs from what was last written AND one of these is true:
 *   - dw_store_flush(force=1): before sleep, power off, leaving a game;
 *   - at least DW_STORE_MIN_INTERVAL_MS passed since the last write of that record.
 * Each record carries a version and CRC-16; a corrupt record falls back to defaults.
 */
#ifndef DW_STORE_H
#define DW_STORE_H
#include <stdint.h>
#include "dw_time.h"

#define DW_STORE_MIN_INTERVAL_MS (10u * 60u * 1000u)
#define DW_STORE_VERSION 1

enum { DW_FACE_DIGITAL, DW_FACE_ANALOG, DW_FACE_PHOTO, DW_FACE_COUNT };

typedef struct {
    uint8_t version;
    uint8_t brightness_idx;
    uint8_t timeout_idx;
    uint8_t face;
    uint8_t wallpaper;  /* photo slot, 0xFF = none */
    uint8_t hour12;
    uint8_t slideshow_s;
    uint8_t reserved;
    dw_tz tz;
    uint16_t crc;
} dw_settings;

typedef struct {
    uint8_t version;
    uint8_t best_tile_log2; /* 2048: 11 = 2048 */
    uint16_t reserved;
    uint32_t orbit;
    uint32_t snake;
    uint32_t g2048;
    uint16_t crc;
} dw_records;

typedef struct {
    dw_settings settings;
    dw_records records;
    dw_settings saved_settings;
    dw_records saved_records;
    uint32_t last_write[2];
    uint32_t writes;          /* total flash writes, for tests and diagnostics */
} dw_store;

uint16_t dw_crc16(const void *data, uint32_t len, uint16_t crc); /* CRC-16/CCITT-FALSE */
void dw_store_defaults(dw_store *s);
void dw_store_load(dw_store *s, uint32_t now);
/* Returns the number of records written. */
int dw_store_flush(dw_store *s, uint32_t now, int force);
/* Records a score; returns 1 for a new best. */
int dw_store_score(uint32_t *best, uint32_t score);

#endif
