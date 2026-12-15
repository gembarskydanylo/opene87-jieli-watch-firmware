/* Photo slots: circle-packed RGB565 images in reserved NOR slots.
 *
 * Blob = 16-byte header + payload.
 *   u32 magic 'DWPH' (LE 0x48505744) | u8 version=1 | u8 scale (1 or 2)
 *   u16 diameter D (360 or 180)      | u32 payload length | u32 CRC-32 of payload
 * Payload: for every row y in 0..D-1, the pixels x0(y)..D-1-x0(y) that lie inside the
 * circle, RGB565 little-endian. A pixel is inside when
 *   (2x+1-D)^2 + (2y+1-D)^2 <= D^2.
 * D=360 needs 203 528 bytes instead of 259 200 for the square (-21 %); scale=2 (D=180)
 * is drawn pixel-doubled and needs ~51 KB.
 *
 * The slot addresses come from the e87 (badge 1) map in the research patch and are NOT
 * verified on our board. Nothing may be written there before the partition map of our
 * own E87 is confirmed from its own dump (see RECOVERY-PLAN.md).
 */
#ifndef DW_PHOTO_H
#define DW_PHOTO_H
#include <stdint.h>

#define DW_PHOTO_MAGIC 0x48505744u
#define DW_PHOTO_HDR 16u
#define DW_PHOTO_SLOT_SIZE 0x32000u /* 204 800 bytes, 50 x 4 KiB */
#define DW_PHOTO_SLOTS 3
#define DW_PHOTO_D 360

typedef struct {
    uint32_t magic;
    uint8_t version, scale;
    uint16_t diameter;
    uint32_t payload_len;
    uint32_t payload_crc;
} dw_photo_hdr;

extern const uint32_t dw_photo_slot_addr[DW_PHOTO_SLOTS];

uint32_t dw_crc32(const void *data, uint32_t len, uint32_t crc); /* IEEE, start with 0 */
unsigned dw_photo_x0(unsigned D, unsigned y);                   /* first inside x of row y */
uint32_t dw_photo_payload_len(unsigned D);
uint32_t dw_photo_row_offset(unsigned D, unsigned y);           /* bytes from payload start */
void dw_photo_hdr_parse(const uint8_t raw[16], dw_photo_hdr *h);
void dw_photo_hdr_build(const dw_photo_hdr *h, uint8_t raw[16]);
int dw_photo_hdr_valid(const dw_photo_hdr *h);

typedef struct {
    uint8_t valid_mask;
    dw_photo_hdr hdr[DW_PHOTO_SLOTS];
} dw_gallery;

void dw_gallery_scan(dw_gallery *g);
int dw_gallery_count(const dw_gallery *g);
int dw_gallery_next(const dw_gallery *g, int from, int step); /* -1 when empty */
/* Reads display row y (0..359) as RGB565 for the full width, pixels outside the circle
 * are set to `bg`. Returns 0 on success. */
int dw_gallery_read_row(const dw_gallery *g, int slot, unsigned y, uint16_t *row360, uint16_t bg);

#endif
