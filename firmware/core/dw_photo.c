#include "dw_photo.h"
#include "dw_hal.h"
#include <string.h>

/* 0x280000, 0x2B2000: between the OTA staging band (ends ~0x27E000) and the lock-image
 * slot at 0x300000. 0x30B000: after the lock image, ends 0x33D000 below VIRFAT 0x33E000.
 * UNVERIFIED for our E87. */
const uint32_t dw_photo_slot_addr[DW_PHOTO_SLOTS] = {0x280000u, 0x2B2000u, 0x30B000u};

uint32_t dw_crc32(const void *data, uint32_t len, uint32_t crc)
{
    const uint8_t *p = data;
    crc = ~crc;
    while (len--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

unsigned dw_photo_x0(unsigned D, unsigned y)
{
    int32_t dy = (int32_t)(2 * y + 1) - (int32_t)D;
    int32_t lim = (int32_t)(D * D) - dy * dy;
    /* smallest x with (2x+1-D)^2 <= lim, searched from the edge (<= D/2 steps). */
    for (unsigned x = 0; x < D / 2; x++) {
        int32_t dx = (int32_t)(2 * x + 1) - (int32_t)D;
        if (dx * dx <= lim) {
            return x;
        }
    }
    return D / 2;
}

/* Row offsets are cached for the last diameter used (360 or 180). */
static uint32_t s_off[DW_PHOTO_D + 1];
static unsigned s_off_d;

static void build_offsets(unsigned D)
{
    if (s_off_d == D) {
        return;
    }
    uint32_t o = 0;
    for (unsigned y = 0; y < D; y++) {
        s_off[y] = o;
        o += 2u * (D - 2 * dw_photo_x0(D, y));
    }
    s_off[D] = o;
    s_off_d = D;
}

uint32_t dw_photo_payload_len(unsigned D)
{
    if (D == 0 || D > DW_PHOTO_D) {
        return 0;
    }
    build_offsets(D);
    return s_off[D];
}

uint32_t dw_photo_row_offset(unsigned D, unsigned y)
{
    build_offsets(D);
    return s_off[y < D ? y : D];
}

static uint32_t rd32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

void dw_photo_hdr_parse(const uint8_t raw[16], dw_photo_hdr *h)
{
    h->magic = rd32(raw);
    h->version = raw[4];
    h->scale = raw[5];
    h->diameter = (uint16_t)(raw[6] | raw[7] << 8);
    h->payload_len = rd32(raw + 8);
    h->payload_crc = rd32(raw + 12);
}

void dw_photo_hdr_build(const dw_photo_hdr *h, uint8_t raw[16])
{
    wr32(raw, h->magic);
    raw[4] = h->version;
    raw[5] = h->scale;
    raw[6] = (uint8_t)h->diameter;
    raw[7] = (uint8_t)(h->diameter >> 8);
    wr32(raw + 8, h->payload_len);
    wr32(raw + 12, h->payload_crc);
}

int dw_photo_hdr_valid(const dw_photo_hdr *h)
{
    if (h->magic != DW_PHOTO_MAGIC || h->version != 1 || (h->scale != 1 && h->scale != 2)) {
        return 0;
    }
    if (h->diameter * h->scale != DW_PHOTO_D) {
        return 0;
    }
    return h->payload_len == dw_photo_payload_len(h->diameter) &&
           h->payload_len + DW_PHOTO_HDR <= DW_PHOTO_SLOT_SIZE;
}

void dw_gallery_scan(dw_gallery *g)
{
    memset(g, 0, sizeof *g);
    for (int i = 0; i < DW_PHOTO_SLOTS; i++) {
        uint8_t raw[16];
        if (dw_hal_flash_read(dw_photo_slot_addr[i], raw, sizeof raw) == 0) {
            dw_photo_hdr_parse(raw, &g->hdr[i]);
            if (dw_photo_hdr_valid(&g->hdr[i])) {
                g->valid_mask |= (uint8_t)(1u << i);
            }
        }
    }
}

int dw_gallery_count(const dw_gallery *g)
{
    int n = 0;
    for (int i = 0; i < DW_PHOTO_SLOTS; i++) {
        n += g->valid_mask >> i & 1;
    }
    return n;
}

int dw_gallery_next(const dw_gallery *g, int from, int step)
{
    if (!g->valid_mask) {
        return -1;
    }
    int s = from;
    for (int i = 0; i < DW_PHOTO_SLOTS; i++) {
        s = (s + step + DW_PHOTO_SLOTS) % DW_PHOTO_SLOTS;
        if (g->valid_mask >> s & 1) {
            return s;
        }
    }
    return -1;
}

int dw_gallery_read_row(const dw_gallery *g, int slot, unsigned y, uint16_t *row, uint16_t bg)
{
    if (slot < 0 || slot >= DW_PHOTO_SLOTS || !(g->valid_mask >> slot & 1) || y >= DW_PHOTO_D) {
        return -1;
    }
    const dw_photo_hdr *h = &g->hdr[slot];
    unsigned D = h->diameter, sy = y / h->scale;
    unsigned x0 = dw_photo_x0(D, sy), w = D - 2 * x0;
    for (unsigned x = 0; x < DW_PHOTO_D; x++) {
        row[x] = bg;
    }
    if (!w) {
        return 0;
    }
    uint32_t addr = dw_photo_slot_addr[slot] + DW_PHOTO_HDR + dw_photo_row_offset(D, sy);
    if (h->scale == 1) {
        if (dw_hal_flash_read(addr, row + x0, w * 2) != 0) {
            return -1;
        }
    } else {
        /* Read the half-resolution span into the right half of the buffer, then
         * double it in place from left to right (source always ahead of dest). */
        uint16_t *src = row + DW_PHOTO_D - w;
        if (dw_hal_flash_read(addr, src, w * 2) != 0) {
            return -1;
        }
        for (unsigned i = 0; i < w; i++) {
            uint16_t px = src[i];
            row[2 * (x0 + i)] = px;
            row[2 * (x0 + i) + 1] = px;
        }
        /* The tail of the buffer still holds source pixels: restore the background. */
        for (unsigned x = 2 * (x0 + w); x < DW_PHOTO_D; x++) {
            row[x] = bg;
        }
    }
    /* Payload is little-endian; the CPU is little-endian on both targets. */
    return 0;
}
