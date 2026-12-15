#include "../firmware/core/dw_photo.h"
#include <stdint.h>

/* Builds a photo blob into buf; returns length. */
uint32_t make_blob(uint8_t *buf, unsigned D, unsigned scale, uint16_t seed)
{
    dw_photo_hdr h = {DW_PHOTO_MAGIC, 1, (uint8_t)scale, (uint16_t)D, dw_photo_payload_len(D), 0};
    uint8_t *p = buf + DW_PHOTO_HDR;
    for (unsigned y = 0; y < D; y++) {
        unsigned x0 = dw_photo_x0(D, y);
        for (unsigned x = x0; x < D - x0; x++) {
            uint16_t v = (uint16_t)(seed + y * 7 + x * 3);
            *p++ = (uint8_t)v;
            *p++ = (uint8_t)(v >> 8);
        }
    }
    h.payload_crc = dw_crc32(buf + DW_PHOTO_HDR, h.payload_len, 0);
    dw_photo_hdr_build(&h, buf);
    return DW_PHOTO_HDR + h.payload_len;
}

