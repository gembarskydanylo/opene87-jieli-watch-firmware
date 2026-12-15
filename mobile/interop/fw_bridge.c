/* Host bridge: runs the REAL OpenE87 firmware protocol code (TEST-003-CLAUDE
 * firmware/core/dw_proto.c + dw_photo.c + ... on the host flash simulator)
 * behind the same Qix byte stream the phone sees over BLE.
 *
 * stdin  : "W <hex>"  one FD02 write fragment
 *          "Q"        quit
 * stdout : "N <hex>"  one FD01 notification (a whole Qix frame)
 *          "."        all replies for the previous write were printed
 *
 * Reassembly copies qix_ota_server_rx_feed() (1100-byte buffer, resync on the
 * next 0x9E) and the reply path copies qix_send_frame() (payload <= 32 B is
 * sent, anything longer is silently dropped as on the badge). Opcodes outside
 * F0..F6 get the stock 0xFF [cmd, 0] answer. No radio, no hardware. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dw_proto.h"
#include "dw_port_host.h"

static dw_store st;
static dw_wallclock wall;
static dw_power pw;
static dw_gallery gal;
static dw_proto proto;

static unsigned char rx[1100];
static unsigned rx_len;

static void notify(uint8_t cmd, const uint8_t *p, uint16_t len)
{
    uint8_t f[6 + 32];
    if (len > 32) {
        return; /* qix_send_frame() drops it */
    }
    f[0] = 0x9E; f[2] = 0; f[3] = cmd; f[4] = len & 0xFF; f[5] = len >> 8;
    memcpy(f + 6, p, len);
    unsigned sum = 0;
    for (unsigned i = 2; i < 6u + len; i++) sum += f[i];
    f[1] = sum & 0xFF;
    printf("N ");
    for (unsigned i = 0; i < 6u + len; i++) printf("%02x", f[i]);
    printf("\n");
}

static void handle(uint8_t cmd, const uint8_t *p, uint16_t len)
{
    sim.ms += 7; /* a little time per request */
    if (cmd >= DWP_HELLO && cmd <= DWP_PHOTO_DEL) {
        dw_proto_handle(&proto, cmd, p, len, sim.ms);
    } else {
        uint8_t e[2] = {cmd, 0};
        notify(0xFF, e, 2);
    }
}

static void feed(const uint8_t *d, unsigned n)
{
    if (rx_len + n > sizeof rx) rx_len = 0;
    memcpy(rx + rx_len, d, n);
    rx_len += n;
    unsigned i = 0;
    for (;;) {
        while (i < rx_len && rx[i] != 0x9E) i++;
        if (i >= rx_len) { rx_len = 0; return; }
        if (rx_len - i < 6) break;
        unsigned plen = rx[i + 4] | rx[i + 5] << 8, total = 6 + plen;
        if (rx_len - i < total) break;
        unsigned sum = 0;
        for (unsigned k = i + 2; k < i + total; k++) sum += rx[k];
        if ((sum & 0xFF) == rx[i + 1]) {
            handle(rx[i + 3], rx + i + 6, (uint16_t)plen);
            i += total;
        } else {
            i++;
        }
    }
    memmove(rx, rx + i, rx_len - i);
    rx_len -= i;
}

int main(void)
{
    static char line[4096];
    static uint8_t buf[2048];
    setvbuf(stdout, NULL, _IOLBF, 0);
    host_sim_reset();
    dw_store_load(&st, 0);
    dw_wall_init(&wall, 0);
    dw_power_init(&pw, 0);
    dw_power_battery(&pw, sim.battery, 0);
    dw_gallery_scan(&gal);
    memset(&proto, 0, sizeof proto);
    proto.store = &st; proto.wall = &wall; proto.power = &pw; proto.gallery = &gal; proto.send = notify;
    dw_proto_init(&proto);
    proto.photo_locked = 0; /* release builds define OPENE87_PHOTO_FLASH_UNLOCK */
    while (fgets(line, sizeof line, stdin)) {
        if (line[0] == 'Q') break;
        if (line[0] == 'W' && line[1] == ' ') {
            unsigned n = 0;
            for (char *c = line + 2; c[0] && c[1] && c[0] != '\n' && n < sizeof buf; c += 2) {
                char h[3] = {c[0], c[1], 0};
                buf[n++] = (uint8_t)strtoul(h, NULL, 16);
            }
            feed(buf, n);
        }
        printf(".\n");
    }
    fprintf(stderr, "flash: writes=%u erases=%u write_without_erase=%u valid_mask=0x%x\n",
            sim.flash_writes, sim.erases, sim.write_without_erase, gal.valid_mask);
    return sim.write_without_erase ? 3 : 0;
}
