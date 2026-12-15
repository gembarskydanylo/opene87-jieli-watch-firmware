#include "dw_store.h"
#include "dw_hal.h"
#include <stddef.h>
#include <string.h>

enum { ID_SETTINGS = 0, ID_RECORDS = 1 };

uint16_t dw_crc16(const void *data, uint32_t len, uint16_t crc)
{
    const uint8_t *p = data;
    while (len--) {
        crc ^= (uint16_t)(*p++ << 8);
        for (int i = 0; i < 8; i++) {
            crc = crc & 0x8000 ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

static uint16_t settings_crc(const dw_settings *s)
{
    return dw_crc16(s, offsetof(dw_settings, crc), 0xFFFF);
}

static uint16_t records_crc(const dw_records *r)
{
    return dw_crc16(r, offsetof(dw_records, crc), 0xFFFF);
}

void dw_store_defaults(dw_store *s)
{
    memset(s, 0, sizeof *s);
    s->settings.version = DW_STORE_VERSION;
    s->settings.brightness_idx = 2;
    s->settings.timeout_idx = 1;
    s->settings.face = DW_FACE_DIGITAL;
    s->settings.wallpaper = 0xFF;
    s->settings.slideshow_s = 5;
    s->settings.tz = dw_zones[0].tz; /* Brussels, CET/CEST */
    s->records.version = DW_STORE_VERSION;
}

static int settings_ok(const dw_settings *s)
{
    return s->version == DW_STORE_VERSION && s->crc == settings_crc(s) && s->brightness_idx < 5 &&
           s->timeout_idx < 4 && s->face < DW_FACE_COUNT && s->slideshow_s >= 2 &&
           s->slideshow_s <= 60 && dw_tz_valid(&s->tz);
}

void dw_store_load(dw_store *s, uint32_t now)
{
    dw_store_defaults(s);
    dw_settings st;
    dw_records rc;
    if (dw_hal_store_read(ID_SETTINGS, &st, sizeof st) == (int)sizeof st && settings_ok(&st)) {
        s->settings = st;
    }
    if (dw_hal_store_read(ID_RECORDS, &rc, sizeof rc) == (int)sizeof rc &&
        rc.version == DW_STORE_VERSION && rc.crc == records_crc(&rc)) {
        s->records = rc;
    }
    s->settings.crc = settings_crc(&s->settings);
    s->records.crc = records_crc(&s->records);
    s->saved_settings = s->settings;
    s->saved_records = s->records;
    /* Allow the first change to be written immediately. */
    s->last_write[0] = s->last_write[1] = now - DW_STORE_MIN_INTERVAL_MS;
}

static int flush_one(dw_store *s, int id, void *cur, void *saved, uint16_t len, uint16_t *crc,
                     uint16_t crc_now, uint32_t now, int force)
{
    *crc = crc_now;
    if (!memcmp(cur, saved, len)) {
        return 0;
    }
    if (!force && now - s->last_write[id] < DW_STORE_MIN_INTERVAL_MS) {
        return 0;
    }
    if (dw_hal_store_write((uint8_t)id, cur, len) != (int)len) {
        return 0; /* keep dirty, retry next flush */
    }
    memcpy(saved, cur, len);
    s->last_write[id] = now;
    s->writes++;
    return 1;
}

int dw_store_flush(dw_store *s, uint32_t now, int force)
{
    int n = 0;
    n += flush_one(s, ID_SETTINGS, &s->settings, &s->saved_settings, sizeof s->settings,
                   &s->settings.crc, settings_crc(&s->settings), now, force);
    n += flush_one(s, ID_RECORDS, &s->records, &s->saved_records, sizeof s->records,
                   &s->records.crc, records_crc(&s->records), now, force);
    return n;
}

int dw_store_score(uint32_t *best, uint32_t score)
{
    if (score > *best) {
        *best = score;
        return 1;
    }
    return 0;
}
