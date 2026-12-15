#include "dw_proto.h"
#include "dw_hal.h"
#include <string.h>

#define DW_FW_MAJOR 0
#define DW_FW_MINOR 3
#define DW_FW_PATCH 0

static uint32_t rd32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void reply_st(dw_proto *p, uint8_t cmd, uint8_t st)
{
    p->send((uint8_t)(cmd | DWP_REPLY), &st, 1);
}

void dw_proto_init(dw_proto *p)
{
    p->up_slot = -1;
    p->up_len = p->up_crc = p->up_next = p->up_erased = 0;
    p->changed = 0;
    p->photo_locked = 1; /* safe default: no NOR writes until a build unlocks them */
    p->status_flags = p->last_bc = 0;
}

static void hello(dw_proto *p, uint32_t now)
{
    const dw_settings *s = &p->store->settings;
    uint8_t b[DWP_HELLO_LEN];
    uint32_t utc = dw_wall_now(p->wall, now);
    b[0] = DWP_VERSION;
    b[1] = DW_FW_MAJOR; b[2] = DW_FW_MINOR; b[3] = DW_FW_PATCH;
    b[4] = p->power->battery;
    b[5] = p->power->charging;
    b[6] = DW_PHOTO_SLOTS;
    b[7] = p->gallery->valid_mask;
    b[8] = s->face;
    b[9] = s->brightness_idx;
    b[10] = s->timeout_idx;
    b[11] = (uint8_t)s->tz.offset_min;
    b[12] = (uint8_t)((uint16_t)s->tz.offset_min >> 8);
    b[13] = s->tz.dst_rule;
    b[14] = p->wall->valid;
    b[15] = (uint8_t)utc; b[16] = (uint8_t)(utc >> 8); b[17] = (uint8_t)(utc >> 16); b[18] = (uint8_t)(utc >> 24);
    b[19] = s->wallpaper;
    b[20] = (uint8_t)((p->status_flags & (uint8_t)~DWP_FLAG_PHOTO_LOCKED) |
                      (p->photo_locked ? DWP_FLAG_PHOTO_LOCKED : 0));
    b[21] = p->last_bc;
    p->send(DWP_HELLO | DWP_REPLY, b, sizeof b);
}

static uint8_t set_time(dw_proto *p, const uint8_t *a, uint16_t len, uint32_t now)
{
    if (len != 7) {
        return DWP_E_ARGS;
    }
    uint32_t utc = rd32(a);
    dw_tz tz;
    memset(&tz, 0, sizeof tz);
    tz.offset_min = (int16_t)(a[4] | a[5] << 8);
    tz.dst_rule = a[6];
    if (utc < DW_TIME_MIN_VALID || !dw_tz_valid(&tz)) {
        return DWP_E_ARGS;
    }
    dw_wall_set(p->wall, utc, now);
    p->store->settings.tz.offset_min = tz.offset_min;
    p->store->settings.tz.dst_rule = tz.dst_rule;
    p->changed |= DWP_CHANGED_TIME | DWP_CHANGED_SETTINGS;
    return DWP_OK;
}

static uint8_t settings(dw_proto *p, const uint8_t *a, uint16_t len)
{
    if (len != 6 || a[0] >= 5 || a[1] >= 4 || a[2] >= DW_FACE_COUNT || a[4] > 1 || a[5] < 2 || a[5] > 60) {
        return DWP_E_ARGS;
    }
    if (a[3] != 0xFF && (a[3] >= DW_PHOTO_SLOTS || !(p->gallery->valid_mask >> a[3] & 1))) {
        return DWP_E_SLOT;
    }
    dw_settings *s = &p->store->settings;
    s->brightness_idx = a[0];
    s->timeout_idx = a[1];
    s->face = a[2];
    s->wallpaper = a[3];
    s->hour12 = a[4];
    s->slideshow_s = a[5];
    p->power->brightness_idx = a[0];
    p->power->timeout_idx = a[1];
    p->changed |= DWP_CHANGED_SETTINGS;
    return DWP_OK;
}

static void photo_abort(dw_proto *p)
{
    p->up_slot = -1;
}

static void photo_begin(dw_proto *p, const uint8_t *a, uint16_t len)
{
    uint8_t r[3] = {DWP_OK, DWP_MAX_CHUNK & 0xFF, DWP_MAX_CHUNK >> 8};
    photo_abort(p);
    if (len != 9) {
        r[0] = DWP_E_ARGS;
    } else if (a[0] >= DW_PHOTO_SLOTS) {
        r[0] = DWP_E_SLOT;
    } else {
        uint32_t blob = rd32(a + 1);
        if (blob <= DW_PHOTO_HDR || blob > DW_PHOTO_SLOT_SIZE) {
            r[0] = DWP_E_ARGS;
        } else {
            p->up_slot = (int8_t)a[0];
            p->up_len = blob;
            p->up_crc = rd32(a + 5);
            p->up_next = 0;
            p->up_erased = 0;
            /* The slot stops being shown at once: its header sector is erased first. */
            if (p->gallery->valid_mask >> a[0] & 1) {
                p->gallery->valid_mask &= (uint8_t)~(1u << a[0]);
                p->changed |= DWP_CHANGED_PHOTOS;
            }
        }
    }
    p->send(DWP_PHOTO_BEGIN | DWP_REPLY, r, 3);
}

/* Erase lazily so no single request blocks for the whole 200 KB slot. */
static int ensure_erased(dw_proto *p, uint32_t end)
{
    uint32_t base = dw_photo_slot_addr[(int)p->up_slot];
    while (p->up_erased < end) {
        dw_hal_wdt_kick();
        if (dw_hal_flash_erase_4k(base + p->up_erased) != 0) {
            return -1;
        }
        p->up_erased += 0x1000;
    }
    return 0;
}

static void photo_data(dw_proto *p, const uint8_t *a, uint16_t len)
{
    uint8_t r[5];
    uint8_t st = DWP_OK;
    if (len < 6 || len - 5 > DWP_MAX_CHUNK) {
        st = DWP_E_ARGS;
    } else if (p->up_slot < 0 || a[0] != (uint8_t)p->up_slot) {
        st = DWP_E_STATE;
    } else if (rd32(a + 1) != p->up_next) {
        st = DWP_E_OFFSET;
    } else {
        const uint8_t *d = a + 5;
        uint32_t n = len - 5u, off = p->up_next;
        if (off + n > p->up_len) {
            st = DWP_E_ARGS;
        } else {
            /* The header is kept in RAM and written last, so an interrupted upload never
             * leaves a slot that looks valid. */
            while (n && off < DW_PHOTO_HDR) {
                p->up_hdr[off++] = *d++;
                n--;
            }
            if (n) {
                if (ensure_erased(p, off + n) != 0 ||
                    dw_hal_flash_write(dw_photo_slot_addr[(int)p->up_slot] + off, d, n) != 0) {
                    st = DWP_E_FLASH;
                } else {
                    off += n;
                }
            }
            if (st == DWP_OK) {
                p->up_next = off;
            }
        }
    }
    if (st != DWP_OK && st != DWP_E_OFFSET) {
        photo_abort(p);
    }
    r[0] = st;
    r[1] = (uint8_t)p->up_next; r[2] = (uint8_t)(p->up_next >> 8);
    r[3] = (uint8_t)(p->up_next >> 16); r[4] = (uint8_t)(p->up_next >> 24);
    p->send(DWP_PHOTO_DATA | DWP_REPLY, r, 5);
}

static uint8_t photo_end(dw_proto *p, const uint8_t *a, uint16_t len)
{
    if (len != 1 || p->up_slot < 0 || a[0] != (uint8_t)p->up_slot) {
        return DWP_E_STATE;
    }
    int slot = p->up_slot;
    uint32_t base = dw_photo_slot_addr[slot];
    photo_abort(p);
    if (p->up_next != p->up_len) {
        return DWP_E_OFFSET;
    }
    dw_photo_hdr h;
    dw_photo_hdr_parse(p->up_hdr, &h);
    if (!dw_photo_hdr_valid(&h) || h.payload_len + DW_PHOTO_HDR != p->up_len) {
        return DWP_E_HEADER;
    }
    /* Read back what is really in flash and check both CRCs. */
    uint32_t blob_crc = dw_crc32(p->up_hdr, DW_PHOTO_HDR, 0);
    uint32_t pay_crc = 0;
    static uint8_t buf[256]; /* UI task only; keeps the frame small on pi32v2 */
    for (uint32_t off = DW_PHOTO_HDR; off < p->up_len; off += sizeof buf) {
        uint32_t n = p->up_len - off < sizeof buf ? p->up_len - off : sizeof buf;
        if (dw_hal_flash_read(base + off, buf, n) != 0) {
            return DWP_E_FLASH;
        }
        blob_crc = dw_crc32(buf, n, blob_crc);
        pay_crc = dw_crc32(buf, n, pay_crc);
        if ((off & 0x3FFF) == DW_PHOTO_HDR) {
            dw_hal_wdt_kick();
        }
    }
    if (blob_crc != p->up_crc || pay_crc != h.payload_crc) {
        return DWP_E_CRC;
    }
    /* Sector 0 was erased by the first data write (blob > header is enforced). */
    if (p->up_erased < DW_PHOTO_HDR || dw_hal_flash_write(base, p->up_hdr, DW_PHOTO_HDR) != 0) {
        return DWP_E_FLASH;
    }
    p->gallery->hdr[slot] = h;
    p->gallery->valid_mask |= (uint8_t)(1u << slot);
    p->changed |= DWP_CHANGED_PHOTOS;
    return DWP_OK;
}

static uint8_t photo_del(dw_proto *p, const uint8_t *a, uint16_t len)
{
    if (len != 1 || a[0] >= DW_PHOTO_SLOTS) {
        return DWP_E_ARGS;
    }
    if (p->up_slot == (int8_t)a[0]) {
        photo_abort(p);
    }
    if (dw_hal_flash_erase_4k(dw_photo_slot_addr[a[0]]) != 0) {
        return DWP_E_FLASH;
    }
    p->gallery->valid_mask &= (uint8_t)~(1u << a[0]);
    if (p->store->settings.wallpaper == a[0]) {
        p->store->settings.wallpaper = 0xFF;
        p->changed |= DWP_CHANGED_SETTINGS;
    }
    p->changed |= DWP_CHANGED_PHOTOS;
    return DWP_OK;
}

int dw_proto_handle(dw_proto *p, uint8_t cmd, const uint8_t *a, uint16_t len, uint32_t now)
{
    if (p->photo_locked && cmd >= DWP_PHOTO_BEGIN && cmd <= DWP_PHOTO_DEL) {
        /* Nothing is parsed, erased or written; same reply length as when unlocked. */
        static const uint8_t z[5] = {DWP_E_LOCKED, 0, 0, 0, 0};
        uint16_t n = cmd == DWP_PHOTO_BEGIN ? 3 : cmd == DWP_PHOTO_DATA ? 5 : 1;
        p->send((uint8_t)(cmd | DWP_REPLY), z, n);
        return 1;
    }
    switch (cmd) {
    case DWP_HELLO: hello(p, now); return 1;
    case DWP_SET_TIME: reply_st(p, cmd, set_time(p, a, len, now)); return 1;
    case DWP_SETTINGS: reply_st(p, cmd, settings(p, a, len)); return 1;
    case DWP_PHOTO_BEGIN: photo_begin(p, a, len); return 1;
    case DWP_PHOTO_DATA: photo_data(p, a, len); return 1;
    case DWP_PHOTO_END: reply_st(p, cmd, photo_end(p, a, len)); return 1;
    case DWP_PHOTO_DEL: reply_st(p, cmd, photo_del(p, a, len)); return 1;
    default: return 0;
    }
}
