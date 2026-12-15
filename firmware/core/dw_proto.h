/* OpenE87 phone protocol, carried inside Qix frames on the existing FD00 service
 * ([0x9E][sum][flags][cmd][len LE16][payload]); framing stays in the SDK port.
 *
 * Opcodes 0xF0..0xFE are unused by the Qix/OEM opcode table (only 0xFF is taken).
 * The phone sends them only to firmware that identifies itself as OpenE87.
 *
 *   F0 HELLO      []                                   -> F8 status block (see dw_proto.c)
 *                 TEST-004.5 appends [flags][last_bc]: flags bit0 photo writes locked,
 *                 bit1 safe mode, bit2 Bluetooth start deferred (charge-only boot).
 *                 Older apps read the first 20 bytes and ignore the rest.
 *   F1 SET_TIME   [utc LE32][tz_min LE16 signed][dst]  -> F9 [st]
 *   F2 SETTINGS   [bright][timeout][face][wallpaper][hour12][slideshow_s] -> FA [st]
 *   F3 PHOTO_BEGIN[slot][len LE32][crc32 LE32]         -> FB [st][max_chunk LE16]
 *   F4 PHOTO_DATA [slot][offset LE32][bytes...]        -> FC [st][next LE32]
 *   F5 PHOTO_END  [slot]                               -> FD [st]
 *   F6 PHOTO_DEL  [slot]                               -> FE [st]
 * len/crc32 cover the whole blob (16-byte header + payload). Data must arrive in order.
 */
#ifndef DW_PROTO_H
#define DW_PROTO_H
#include <stdint.h>
#include "dw_clock.h"
#include "dw_photo.h"
#include "dw_power.h"
#include "dw_store.h"

enum {
    DWP_HELLO = 0xF0, DWP_SET_TIME, DWP_SETTINGS, DWP_PHOTO_BEGIN, DWP_PHOTO_DATA,
    DWP_PHOTO_END, DWP_PHOTO_DEL,
    DWP_REPLY = 0x08 /* reply opcode = request | 0x08 */
};
enum {
    DWP_OK, DWP_E_ARGS, DWP_E_SLOT, DWP_E_OFFSET, DWP_E_FLASH, DWP_E_CRC, DWP_E_HEADER, DWP_E_STATE,
    DWP_E_LOCKED = 9 /* TEST-004.5: photo writes locked (8 is the app's v2 'unsupported') */
};
enum { DWP_CHANGED_TIME = 1, DWP_CHANGED_SETTINGS = 2, DWP_CHANGED_PHOTOS = 4 };
enum { DWP_FLAG_PHOTO_LOCKED = 1, DWP_FLAG_SAFE_MODE = 2, DWP_FLAG_BT_DEFERRED = 4 };
#define DWP_HELLO_LEN 22

#define DWP_MAX_CHUNK 480
#define DWP_VERSION 1

typedef void (*dw_proto_send_fn)(uint8_t cmd, const uint8_t *payload, uint16_t len);

typedef struct {
    dw_store *store;
    dw_wallclock *wall;
    dw_power *power;
    dw_gallery *gallery;
    dw_proto_send_fn send;
    /* photo upload */
    int8_t up_slot;
    uint32_t up_len, up_crc, up_next;
    uint8_t up_hdr[DW_PHOTO_HDR];
    uint32_t up_erased; /* bytes of the slot already erased */
    uint8_t changed;    /* DWP_CHANGED_* since the UI last looked */
    uint8_t photo_locked; /* 1 (default): PHOTO_BEGIN/DATA/END/DEL answer DWP_E_LOCKED */
    uint8_t status_flags, last_bc; /* reported by HELLO, kept current by the UI */
} dw_proto;

void dw_proto_init(dw_proto *p);
/* Handle one request. Returns 1 if the opcode belongs to OpenE87. */
int dw_proto_handle(dw_proto *p, uint8_t cmd, const uint8_t *payload, uint16_t len, uint32_t now_ms);

#endif
