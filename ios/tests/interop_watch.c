/* Feeds the frames produced by the iPhone app core (frames.bin) through the real firmware
 * protocol code (dw_proto.c + dw_photo.c on the host port) and writes every reply as a Qix
 * frame to replies.bin. Then checks the photos that ended up in the simulated flash. */
#include "../../firmware/core/dw_proto.h"
#include "../../firmware/port/dw_port_host.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static FILE *out;
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static void emit(void)
{
    uint8_t f[6 + 64];
    f[0] = 0x9E; f[2] = 0; f[3] = sim.tx_cmd; f[4] = (uint8_t)sim.tx_len; f[5] = (uint8_t)(sim.tx_len >> 8);
    memcpy(f + 6, sim.tx, sim.tx_len);
    unsigned sum = 0;
    for (unsigned i = 2; i < 6u + sim.tx_len; i++) sum += f[i];
    f[1] = (uint8_t)sum;
    fwrite(f, 1, 6u + sim.tx_len, out);
}

static uint8_t *slurp(const char *dir, const char *name, long *n)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(2); }
    fseek(f, 0, SEEK_END); *n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc((size_t)*n);
    if (fread(b, 1, (size_t)*n, f) != (size_t)*n) exit(2);
    fclose(f);
    return b;
}

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    long n, n360, n180;
    uint8_t *fr = slurp(argv[1], "frames.bin", &n);
    uint8_t *b360 = slurp(argv[1], "blob360.bin", &n360);
    uint8_t *b180 = slurp(argv[1], "blob180.bin", &n180);
    char path[1024];
    snprintf(path, sizeof path, "%s/replies.bin", argv[1]);
    out = fopen(path, "wb");

    host_sim_reset();
    dw_store st; dw_wallclock wall; dw_power pw; dw_gallery gal; dw_proto p;
    dw_store_load(&st, 0);
    memset(&pw, 0, sizeof pw);
    dw_power_init(&pw, 0);
    dw_wall_init(&wall, 0);
    dw_gallery_scan(&gal);
    dw_proto_init(&p);
    p.photo_locked = 0; /* release builds define OPENE87_PHOTO_FLASH_UNLOCK */
    p.store = &st; p.wall = &wall; p.power = &pw; p.gallery = &gal; p.send = opene87_port_send;

    /* Same parsing as qix_ota_server_rx_feed(). */
    long i = 0, frames = 0, slot1_checked = 0;
    while (i + 6 <= n) {
        CHECK(fr[i] == 0x9E);
        unsigned plen = fr[i + 4] | fr[i + 5] << 8, sum = 0;
        for (long k = i + 2; k < i + 6 + plen; k++) sum += fr[k];
        CHECK((uint8_t)sum == fr[i + 1]);
        uint8_t cmd = fr[i + 3];
        if (cmd == DWP_PHOTO_DEL && !slot1_checked) {
            /* Before the delete: both photos are in flash and valid. */
            CHECK(gal.valid_mask == 3);
            CHECK(memcmp(sim.flash + dw_photo_slot_addr[1], b180, (size_t)n180) == 0);
            slot1_checked = 1;
        }
        unsigned tx0 = sim.tx_count;
        CHECK(dw_proto_handle(&p, cmd, fr + i + 6, (uint16_t)plen, sim.ms) == 1);
        CHECK(sim.tx_count == tx0 + 1);
        emit();
        sim.ms += 7;
        i += 6 + plen;
        frames++;
    }
    CHECK(i == n);
    CHECK(slot1_checked);
    fclose(out);

    /* Photo 0 in flash, byte for byte, and every pixel of the gradient through read_row. */
    CHECK(memcmp(sim.flash + dw_photo_slot_addr[0], b360, (size_t)n360) == 0);
    CHECK(gal.valid_mask == 1 && st.settings.wallpaper == 0 && st.settings.face == DW_FACE_PHOTO);
    CHECK(sim.write_without_erase == 0);
    static uint16_t row[360];
    long px = 0;
    for (unsigned y = 0; y < 360; y++) {
        CHECK(dw_gallery_read_row(&gal, 0, y, row, 0x1234) == 0);
        unsigned x0 = dw_photo_x0(360, y);
        for (unsigned x = 0; x < 360; x++) {
            uint16_t want = 0x1234;
            if (x >= x0 && x < 360 - x0) {
                unsigned r = x & 255, g = y & 255, b = (x + y) & 255;
                want = (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
                px++;
            }
            if (row[x] != want) { CHECK(row[x] == want); y = 360; break; }
        }
    }
    CHECK(px * 2 == (long)dw_photo_payload_len(360));
    printf("interop: %ld frames from the app core, %ld pixels verified%s\n", frames, px, fails ? "" : ", OK");
    return fails ? 1 : 0;
}
