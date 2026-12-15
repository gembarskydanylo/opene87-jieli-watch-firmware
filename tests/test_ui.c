/* Full UI test: real LVGL 8.3.11 (host build, same pool size as the SDK), a 360x360
 * RGB565 framebuffer, simulated touch, buttons, clock, battery, flash and BLE. */
#include "../firmware/core/dw_calc.h"
#include "../firmware/core/dw_input.h"
#include "../firmware/core/dw_photo.h"
#include "../firmware/core/dw_proto.h"
#include "../firmware/port/dw_port_host.h"
#include "../firmware/ui/opene87_os.h"
#include "lvgl.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Mirror of the private state layout is not needed: the tests use the public
 * introspection struct through this accessor. */
struct opene87_state;
extern int sky_games_open(void), sky_options(void), sky_confirming(void), sky_menu_focus(void);
extern uint8_t opene87_test_page(void);
#include "../firmware/core/dw_games.h"
extern const dw_glide *opene87_os_state_glide(void);
extern const dw_xo *opene87_os_state_xo(void);
extern const dw_calc *opene87_os_state_calc(void);
#include "../firmware/core/dw_link.h"
#include "../firmware/core/dw_mbox.h"
extern const dw_link *opene87_os_state_link(void);
extern const dw_mbox *opene87_os_state_mbox(void);
extern void opene87_os_set_photo_lock(int locked);
extern int opene87_os_photo_locked(void);

static uint16_t fb[360 * 360];
static uint32_t flushed_px;
static uint32_t flushed_asleep;
#define C_WARN_TEST 0xffd471 /* opene87_os.c C_WARN */
static int touch_down;
static lv_point_t touch_pt;
static int checks;
#define CHECK(x) do { assert(x); checks++; } while (0)

static void flush(lv_disp_drv_t *drv, const lv_area_t *a, lv_color_t *c)
{
    for (int y = a->y1; y <= a->y2; y++) {
        memcpy(&fb[y * 360 + a->x1], c, (size_t)(a->x2 - a->x1 + 1) * 2);
        c += a->x2 - a->x1 + 1;
    }
    flushed_px += (uint32_t)lv_area_get_size(a);
    if (sim.display_sleep) {
        flushed_asleep++; /* audit A1: must stay 0 */
    }
    lv_disp_flush_ready(drv);
}

static void touch_read(lv_indev_drv_t *drv, lv_indev_data_t *d)
{
    (void)drv;
    d->point = touch_pt;
    d->state = touch_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void run(uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += 10) {
        sim.ms += 10;
        lv_tick_inc(10);
        opene87_os_service();
        if (opene87_os_render_allowed()) {
            lv_timer_handler(); /* same gate as the target loop */
        }
    }
}

static void tap(int x, int y)
{
    touch_pt = (lv_point_t){(lv_coord_t)x, (lv_coord_t)y};
    touch_down = 1;
    run(60);
    touch_down = 0;
    run(60);
}

static void swipe(int x1, int y1, int x2, int y2)
{
    touch_pt = (lv_point_t){(lv_coord_t)x1, (lv_coord_t)y1};
    touch_down = 1;
    run(60);
    touch_pt = (lv_point_t){(lv_coord_t)x2, (lv_coord_t)y2};
    run(60);
    touch_down = 0;
    run(60);
}

static void press(uint8_t bit, uint32_t ms)
{
    sim.buttons |= bit;
    run(ms);
    sim.buttons &= (uint8_t)~bit;
    run(30);
}

static uint16_t px(int x, int y) { return fb[y * 360 + x]; }

static void dump_ppm(const char *name)
{
    char path[256];
    snprintf(path, sizeof path, "build/host/%s", name);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6 360 360 255\n");
    for (int i = 0; i < 360 * 360; i++) {
        uint16_t c = fb[i];
        unsigned char rgb[3] = {(unsigned char)((c >> 11) << 3), (unsigned char)(((c >> 5) & 63) << 2),
                                (unsigned char)((c & 31) << 3)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}
static uint16_t rgb565(uint32_t c) { return lv_color_to16(lv_color_hex(c)); }

static uint32_t heap_used(void)
{
    lv_mem_monitor_t m;
    lv_mem_monitor(&m);
    return m.total_size - m.free_size;
}

static void rx(uint8_t cmd, const uint8_t *p, uint16_t len)
{
    CHECK(opene87_os_rx(cmd, p, len) == 0);
    CHECK(opene87_os_rx(cmd, p, len) == -1); /* one-slot mailbox busy until serviced */
    run(10);
}

extern uint32_t make_blob(uint8_t *buf, unsigned D, unsigned scale, uint16_t seed);
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static void upload(uint8_t slot, unsigned D, unsigned scale, uint16_t seed)
{
    static uint8_t blob[DW_PHOTO_SLOT_SIZE];
    uint32_t len = make_blob(blob, D, scale, seed);
    uint8_t a[9 + DWP_MAX_CHUNK];
    a[0] = slot; wr32(a + 1, len); wr32(a + 5, dw_crc32(blob, len, 0));
    rx(DWP_PHOTO_BEGIN, a, 9);
    CHECK(sim.tx_cmd == 0xFB && sim.tx[0] == 0);
    for (uint32_t off = 0; off < len; off += DWP_MAX_CHUNK) {
        uint32_t k = len - off < DWP_MAX_CHUNK ? len - off : DWP_MAX_CHUNK;
        a[0] = slot; wr32(a + 1, off); memcpy(a + 5, blob + off, k);
        rx(DWP_PHOTO_DATA, a, (uint16_t)(5 + k));
        CHECK(sim.tx[0] == 0);
    }
    rx(DWP_PHOTO_END, &slot, 1);
    CHECK(sim.tx_cmd == 0xFD && sim.tx[0] == 0);
}

/* 2.2 Orbit Club menu: eight apps on a ring (focus 0..7), games in a carousel (8..12). */
static void ring_pos(int k, int *x, int *y)
{
    static const int dx[8] = {0, 89, 126, 89, 0, -89, -126, -89}, dy[8] = {-126, -89, 0, 89, 126, 89, 0, -89};
    *x = 180 + dx[k]; *y = 180 + dy[k];
}
static void open_games(void)
{
    int x, y;
    ring_pos(0, &x, &y);
    if (!sky_games_open()) tap(x, y);
}
static void choose_app(int id)
{
    static const int ring[8] = {-1, 2, 1, 6, 8, 7, 11, 0}, games[5] = {9, 3, 4, 5, 10};
    for (int k = 0; k < 8; k++) {
        if (ring[k] == id) {
            int x, y;
            if (sky_games_open()) tap(180, 290); /* back to the ring */
            ring_pos(k, &x, &y);
            tap(x, y);
            return;
        }
    }
    open_games();
    int g = 0;
    while (games[g] != id) g++;
    for (int i = 0; i < 5 && sky_menu_focus() != 8 + g; i++) swipe(250, 180, 100, 180);
    assert(sky_menu_focus() == 8 + g);
    tap(180, 150);
}

int main(void)
{
    host_sim_reset();
    lv_init();
    static lv_color_t buf[360 * 12];
    static lv_disp_draw_buf_t db;
    static lv_disp_drv_t drv;
    lv_disp_draw_buf_init(&db, buf, NULL, 360 * 12);
    lv_disp_drv_init(&drv);
    drv.hor_res = drv.ver_res = 360;
    drv.draw_buf = &db;
    drv.flush_cb = flush;
    lv_disp_drv_register(&drv);
    static lv_indev_drv_t idrv;
    lv_indev_drv_init(&idrv);
    idrv.type = LV_INDEV_TYPE_POINTER;
    idrv.read_cb = touch_read;
    lv_indev_drv_register(&idrv);

    uint32_t heap0 = heap_used();
    opene87_os_start();
    run(100);
    CHECK(opene87_test_page() == PAGE_CLOCK && flushed_px >= 360 * 360);
    CHECK(sim.backlight == 50 && !sim.display_sleep); /* default brightness idx 2 */
    /* digital face: top segment of the second hour digit (10:00 UTC = 12:00 Brussels summer) */
    CHECK(px(140, 139) == rgb565(0xf1fffa));
    CHECK(px(5, 5) == rgb565(0x070e20));
    dump_ppm("sky-clock.ppm");
    /* audit: SAFE MODE line restored on the Sky Island 2 face (boot-loop guard visible) */
    {
        int warn = 0;
        for (int y = 14; y < 44; y++) for (int x = 100; x < 260; x++) warn += px(x, y) == rgb565(C_WARN_TEST);
        CHECK(warn == 0);
        sim.safe_mode = 1;
        opene87_os_start(); /* re-reads guard info */
        run(100);
        warn = 0;
        for (int y = 14; y < 44; y++) for (int x = 100; x < 260; x++) warn += px(x, y) == rgb565(C_WARN_TEST);
        CHECK(warn > 50);
        dump_ppm("sky-clock-safe-mode.ppm");
        sim.safe_mode = 0;
        opene87_os_start();
        run(100);
    }
    uint32_t heap_start = heap_used();
    printf("  LVGL heap: %u bytes before start, %u after start\n", (unsigned)heap0, (unsigned)heap_start);

    /* partial refresh: one second on the digital face redraws only small areas */
    flushed_px = 0;
    run(1000);
    printf("  digital face: %u px flushed per second (full screen = 129600)\n", (unsigned)flushed_px);
    CHECK(flushed_px < 360 * 60);

    /* faces (2.2): no analog face; without photos NEXT and swipes keep the Sky Island face */
    press(2, 30);
    run(100);
    CHECK(px(140, 139) == rgb565(0xf1fffa) && px(180, 180) != rgb565(0xffd471));
    swipe(250, 180, 100, 180); swipe(100, 180, 250, 180);
    run(50);
    CHECK(px(140, 139) == rgb565(0xf1fffa));

    /* menu and every page, back to clock with BACK */
    for (int i = 1; i < 9; i++) {
        tap(180, 180);
        CHECK(opene87_test_page() == PAGE_MENU);
        if (i == 1) dump_ppm("sky-menu.ppm");
        choose_app(i);
        CHECK(opene87_test_page() == PAGE_MENU + i);
        run(500);
        press(1, 30);
        CHECK(opene87_test_page() == PAGE_CLOCK);
    }
    CHECK(!sim.ble_on);
    run(200);
    uint32_t heap_after_pages = heap_used();

    /* leak check: 2000 page round trips */
    for (int k = 0; k < 2000; k++) {
        tap(180, 180);
        choose_app(1 + k % 8);
        press(1, 30);
    }
    run(200);
    uint32_t heap_end = heap_used();
    printf("  heap after page tour %u, after 2000 round trips %u\n", (unsigned)heap_after_pages, (unsigned)heap_end);
    CHECK(heap_end == heap_after_pages);

    /* stopwatch */
    tap(180, 180); choose_app(1);
    CHECK(opene87_test_page() == PAGE_STOPWATCH);
    tap(180, 150); run(2000); tap(180, 150);
    run(500);
    press(1, 30);

    /* orbit: gravity, buttons, pause when leaving, resume */
    tap(180, 180); choose_app(3);
    CHECK(opene87_test_page() == PAGE_ORBIT);
    run(3000);
    press(2, 30);     /* turn */
    press(2, 900);    /* long = drop */
    press(1, 30);     /* BACK -> clock, game paused */
    CHECK(opene87_test_page() == PAGE_CLOCK);
    tap(180, 180); choose_app(3);
    run(100);
    tap(180, 200);    /* tap resumes */
    run(2000);

    /* snake until game over, record saved */
    press(1, 30);
    tap(180, 180); choose_app(4);
    CHECK(opene87_test_page() == PAGE_SNAKE);
    run(10000); /* runs into the wall */
    press(1, 30);
    /* 2048 by buttons */
    tap(180, 180); choose_app(5);
    CHECK(opene87_test_page() == PAGE_2048);
    for (int i = 0; i < 40; i++) { press(2, 30); press(2, 900); }
    swipe(180, 200, 100, 200);
    press(1, 30);

    /* 2.2 tap-to-wake: after the timeout the screen goes dark (backlight 0) with panel and
     * touch still powered; a tap wakes it and is swallowed */
    run(16000);
    CHECK(sim.backlight == 0 && !sim.display_sleep && opene87_test_page() == PAGE_CLOCK);
    tap(180, 180);
    run(50);
    CHECK(sim.backlight > 0 && !sim.display_sleep && opene87_test_page() == PAGE_CLOCK); /* tap only woke it */
    /* dark for 30 s -> panel powered down, only a button wakes it */
    run(16000 + 30000);
    CHECK(sim.display_sleep && opene87_test_page() == PAGE_CLOCK);
    tap(180, 180); run(50);
    CHECK(sim.display_sleep); /* touch is off with the panel */
    /* audit A1: going dark switched to the clock (an invalidation), but nothing is rendered
     * into the powered-down panel; the wake redraws it */
    CHECK(!opene87_os_render_allowed());
    { uint32_t px = flushed_px; run(3000); CHECK(flushed_px == px && flushed_asleep == 0); }
    /* the case that renders on hardware: timing out on another page switches to the clock
     * (a full invalidation) right after the panel lost power */
    press(2, 30); run(50);
    tap(180, 180); choose_app(5);
    CHECK(opene87_test_page() == PAGE_2048 && !sim.display_sleep);
    run(16000 + 30000);
    CHECK(sim.display_sleep && opene87_test_page() == PAGE_CLOCK && flushed_asleep == 0);
    { uint32_t px = flushed_px; press(2, 30); run(100); CHECK(!sim.display_sleep && flushed_px > px); } /* wake redraws */
    press(1, 30); run(30); press(1, 30); run(30); /* back to the state the next checks expect */
    uint32_t sw_before = sim.store_writes;
    press(2, 30);
    run(50);
    CHECK(!sim.display_sleep && sim.backlight == 50 && opene87_test_page() == PAGE_CLOCK);
    (void)sw_before;
    /* BACK on the clock darkens at once (2.2: tap or button wakes) */
    press(1, 30);
    run(30);
    CHECK(sim.backlight == 0 && !sim.display_sleep);
    press(1, 30);
    run(30);
    CHECK(sim.backlight > 0 && !sim.display_sleep);

    /* timer fires while asleep and wakes the screen */
    tap(180, 180); choose_app(2);
    CHECK(opene87_test_page() == PAGE_TIMER);
    tap(180, 150); /* start 5:00 */
    press(1, 30);
    run(16000 + 30000);
    CHECK(sim.display_sleep);
    run(5 * 60 * 1000);
    CHECK(opene87_test_page() == PAGE_TIMER && !sim.display_sleep);
    tap(180, 180); /* acknowledge */
    run(100);
    press(1, 30);

    /* phone link: BLE only while the page is open, sync over the mailbox */
    tap(180, 180); choose_app(8);
    CHECK(opene87_test_page() == PAGE_PHONE && sim.ble_on);
    sim.ble_connected = 1;
    rx(DWP_HELLO, NULL, 0);
    CHECK(sim.tx_cmd == 0xF8 && sim.tx[0] == 1);
    uint8_t t[7];
    wr32(t, 1797111519u); t[4] = 120; t[5] = 0; t[6] = 1;
    rx(DWP_SET_TIME, t, 7);
    CHECK(sim.tx_cmd == 0xF9 && sim.tx[0] == 0);
    /* TEST-004.5: photo writes are locked by default (PID 1638 flash map unconfirmed):
     * every photo opcode is refused before any erase or write */
    CHECK(opene87_os_photo_locked());
    {
        uint32_t er = sim.erases, wr = sim.flash_writes;
        uint8_t a[9] = {0, 0x10, 0x27, 0, 0, 1, 2, 3, 4};
        rx(DWP_PHOTO_BEGIN, a, 9);
        CHECK(sim.tx_cmd == 0xFB && sim.tx[0] == DWP_E_LOCKED && sim.tx_len == 3);
        rx(DWP_PHOTO_DATA, a, 9);
        CHECK(sim.tx_cmd == 0xFC && sim.tx[0] == DWP_E_LOCKED && sim.tx_len == 5);
        rx(DWP_PHOTO_END, a, 1);
        CHECK(sim.tx_cmd == 0xFD && sim.tx[0] == DWP_E_LOCKED);
        rx(DWP_PHOTO_DEL, a, 1);
        CHECK(sim.tx_cmd == 0xFE && sim.tx[0] == DWP_E_LOCKED);
        CHECK(sim.erases == er && sim.flash_writes == wr);
        rx(DWP_HELLO, NULL, 0);
        CHECK(sim.tx_len == DWP_HELLO_LEN && (sim.tx[20] & DWP_FLAG_PHOTO_LOCKED));
    }
    opene87_os_set_photo_lock(0); /* the rest of this suite tests an unlocked build */
    sim.photo_writes = 1;
    upload(0, 360, 1, 0x1234);
    upload(1, 180, 2, 0x4321);
    run(30000); /* stays on: keep-awake while phone link is open */
    CHECK(!sim.display_sleep);
    sim.ble_connected = 0;
    run(181000); /* auto-close after 3 min without a connection */
    CHECK(opene87_test_page() == PAGE_CLOCK && !sim.ble_on);

    /* a link that stays up without any OpenE87 request (stuck or foreign host) must not hold
     * the radio and the screen on forever: closed after 10 min (real E87 hang, TEST-004.3) */
    press(2, 30); run(50);
    if (opene87_test_page() != PAGE_CLOCK) press(1, 30);
    run(50);
    tap(180, 180); choose_app(8);
    CHECK(opene87_test_page() == PAGE_PHONE && sim.ble_on);
    sim.ble_connected = 1;
    run(590000);
    CHECK(opene87_test_page() == PAGE_PHONE && sim.ble_on);
    run(15000);
    CHECK(opene87_test_page() == PAGE_CLOCK && !sim.ble_on);
    sim.ble_connected = 0;

    /* recovery: a short two-button press does nothing, a 3 s hold opens the link with
     * BLE (Qix OTA server) on and no idle timeout; button 1 closes it again */
    press(2, 30); run(50);
    if (opene87_test_page() != PAGE_CLOCK) press(1, 30);
    run(50);
    sim.buttons = 3; run(1000); sim.buttons = 0; run(200);
    CHECK(opene87_test_page() == PAGE_CLOCK && !sim.ble_on);
    sim.buttons = 3; run(3200);
    CHECK(opene87_test_page() == PAGE_PHONE && sim.ble_on);
    sim.buttons = 0; run(200);
    CHECK(opene87_test_page() == PAGE_PHONE && sim.ble_on); /* release does not navigate */
    run(600000); /* 10 min without a phone: stays open, screen stays on */
    CHECK(opene87_test_page() == PAGE_PHONE && sim.ble_on && !sim.display_sleep);
    press(1, 30); run(100);
    CHECK(opene87_test_page() == PAGE_CLOCK && !sim.ble_on);

    /* photos: full-res slot 0 shows its pixels, scale-2 slot 1 too */
    press(2, 30); /* wake if dark */
    run(50);
    if (opene87_test_page() != PAGE_CLOCK) press(1, 30);
    tap(180, 180); choose_app(6);
    CHECK(opene87_test_page() == PAGE_PHOTOS);
    run(100);
    CHECK(px(180, 100) == (uint16_t)(0x1234 + 100 * 7 + 180 * 3));
    swipe(250, 180, 120, 180);
    run(100);
    CHECK(px(181, 100) == (uint16_t)(0x4321 + 50 * 7 + 90 * 3));
    press(2, 900); /* long -> wallpaper */
    press(1, 30);
    run(100);
    CHECK(px(180, 100) == (uint16_t)(0x4321 + 50 * 7 + 90 * 3)); /* photo face */
    /* 2.2: swipes cycle Sky Island -> photo 1 -> photo 2 -> Sky Island; photo faces keep a small time */
    press(2, 30); run(100);                                   /* from photo 2: wraps to Sky Island */
    CHECK(px(140, 139) == rgb565(0xf1fffa));
    swipe(250, 180, 100, 180); run(100);                      /* photo 1 */
    CHECK(px(180, 100) == (uint16_t)(0x1234 + 100 * 7 + 180 * 3));
    dump_ppm("photo-face.ppm");
    swipe(250, 180, 100, 180); run(100);                      /* photo 2 */
    CHECK(px(181, 100) == (uint16_t)(0x4321 + 50 * 7 + 90 * 3));
    swipe(100, 180, 250, 180); run(100);                      /* back to photo 1 */
    CHECK(px(180, 100) == (uint16_t)(0x1234 + 100 * 7 + 180 * 3));
    swipe(100, 180, 250, 180); run(100);                      /* back to Sky Island */
    CHECK(px(140, 139) == rgb565(0xf1fffa));
    swipe(100, 180, 250, 180); run(100);                      /* backwards from Sky Island: last photo */
    CHECK(px(181, 100) == (uint16_t)(0x4321 + 50 * 7 + 90 * 3));
    /* 2.2: charger plugged in -> screen lights up with a CHARGING banner for 4 s */
    run(16000);
    CHECK(sim.backlight == 0);
    sim.charging = 1;
    run(1100);
    CHECK(sim.backlight > 0 && !sim.display_sleep);
    CHECK(px(150, 170) == rgb565(0x7be08f)); /* banner: battery fill (80 %) */
    dump_ppm("charging.ppm");
    run(4000);
    run(16000 + 60000);
    CHECK(sim.backlight == 0 && !sim.display_sleep); /* charging: stays dark, a tap still wakes */
    tap(180, 180); run(50);
    CHECK(sim.backlight > 0);
    sim.charging = 0;
    run(1100);
    /* slideshow */
    tap(180, 180); choose_app(6);
    tap(180, 180); /* toggle slideshow */
    run(5200);
    press(1, 30);

    /* settings: brightness +, persisted on leave */
    tap(180, 180); choose_app(7);
    CHECK(opene87_test_page() == PAGE_SETTINGS);
    dump_ppm("settings.ppm");
    tap(250, 212); /* + brightness */
    run(50);
    CHECK(sim.backlight == 75);
    tap(110, 212); /* - */
    run(50);
    CHECK(sim.backlight == 50);
    tap(250, 212);
    run(50);
    CHECK(sim.backlight == 75);
    swipe(180, 250, 180, 150); /* next: timeout */
    swipe(180, 250, 180, 150); /* 12h */
    tap(250, 212);
    swipe(180, 250, 180, 150); /* zone */
    tap(250, 212);
    press(1, 30);
    CHECK(sim.store_len[0] > 0);

    tap(180,180);
    open_games(); /* GAMES on the ring */
    CHECK(sky_games_open());
    dump_ppm("games.ppm");
    tap(180, 290); /* MENU: back to the ring */
    CHECK(!sky_games_open());
    choose_app(7);
    for (int j = 0; j < 4; j++) tap(180, 290); /* zone -> hour -> minute -> slideshow -> color */
    dump_ppm("options.ppm");
    for (int j=0; j<3; j++) {
        tap(250,212);
        CHECK(sky_options() == ((2 << (j+1)) - 3)); /* 1, 5, 13 */
        tap(180,290);
    }
    tap(250,212);
    CHECK(sky_confirming());
    dump_ppm("settings-reset.ppm");
    tap(110,212);
    CHECK(!sky_confirming());
    press(1,30);
    dw_store saved;
    dw_store_load(&saved,sim.ms);
    CHECK(saved.settings.reserved == 13);
    tap(180,180);
    CHECK(!sky_games_open()); /* 2.2: the menu always opens on the ring */
    press(1,30);

    /* random stress: 20000 events, heap must return to the same level */
    uint32_t r = 77;
    uint32_t h0 = heap_used();
    for (int i = 0; i < 20000; i++) {
        r = r * 1664525u + 1013904223u;
        int kind = (r >> 24) % 6, x = (int)((r >> 8) % 360), y = (int)((r >> 16) % 360);
        if (kind == 0) tap(x, y);
        else if (kind == 1) swipe(x, y, (int)((r >> 4) % 360), (int)((r >> 12) % 360));
        else if (kind == 2) press(2, (r & 1) ? 30 : 900);
        else if (kind == 3 && (r & 7) == 0) press(1, 30);
        else run(100);
        if (sim.display_sleep || sim.backlight == 0) press(2, 30);
    }
    press(1, 30);
    press(1, 30);
    if (sim.display_sleep || sim.backlight == 0) press(2, 30);
    while (opene87_test_page() != PAGE_CLOCK) press(1, 30);
    run(500);
    printf("  heap before stress %u, after 20000 random events %u\n", (unsigned)h0, (unsigned)heap_used());
    CHECK(heap_used() <= h0 + 64);

    /* second menu page: GLIDE and noughts-and-crosses (TEST-004.3) */
    tap(180, 180);
    CHECK(opene87_test_page() == PAGE_MENU);
    open_games();
    CHECK(sky_menu_focus() == 8); /* GLIDE first */
    dump_ppm("arcade.ppm");
    tap(180, 150);
    CHECK(opene87_test_page() == PAGE_GLIDE);
    run(2000);
    {
        const dw_glide *g = opene87_os_state_glide();
        /* the random-event stress above may have left a run paused: finish it first */
        CHECK(!g->started || g->paused || g->over);
        if (g->started && !g->over) { tap(180, 200); run(4000); }
        if (g->over) tap(180, 200);
        CHECK(!g->started && g->y == 170 * 16);            /* waits for the first flap */
        run(1000);
        CHECK(!g->started && g->steps == 0);
        tap(180, 200);
        CHECK(g->started && !g->over);
        int y0 = (int)g->y;
        (void)y0;
        run(2000);                                          /* 2.2: no flaps: the floor bounces it */
        CHECK(!g->over && g->y / 16 + GLIDE_R < GLIDE_FLOOR);
        for (int k = 0; k < 120 && !g->over; k++) run(500);  /* only a column ends the run */
        CHECK(g->over);
        dump_ppm("glide.ppm");
        tap(180, 200);                                      /* restart */
        CHECK(!g->over && !g->started);
        /* flapping on a rhythm keeps it in the air for a while */
        tap(180, 200);
        for (int k = 0; k < 400 && !g->over && g->steps < 140; k++) {
            if (g->y / 16 > 190 && g->vy > 0) tap(180, 200); else run(20);
        }
        printf("  glide rhythm: steps %u y %d over %d\n", (unsigned)g->steps, (int)(g->y / 16), g->over);
        CHECK(g->steps > 100);
        press(1, 30);
        CHECK(opene87_test_page() == PAGE_CLOCK);
    }
    tap(180, 180);                                          /* open games from home */
    choose_app(10);
    CHECK(opene87_test_page() == PAGE_XO);
    {
        const dw_xo *x = opene87_os_state_xo();
        if (x->state != XO_PLAYING) tap(180, 200);            /* stress may have finished a game */
        int done0 = x->wins + x->losses + x->draws;
        if (x->cell[0]) { for (int k = 0; k < 40 && x->state == XO_PLAYING; k++) { int c = k % 9; tap(75 + (c % 3) * 70 + 35, 75 + (c / 3) * 70 + 35); } tap(180, 200); done0++; }
        tap(75 + 35, 75 + 35);                              /* X in the corner */
        CHECK(x->cell[0] == XO_X && x->last_o < 9);
        for (int k = 0; k < 40 && x->state == XO_PLAYING; k++) {
            int c = k % 9;
            tap(75 + (c % 3) * 70 + 35, 75 + (c / 3) * 70 + 35);
        }
        CHECK(x->state != XO_PLAYING);
        dump_ppm("xo.ppm");
        tap(180, 200);
        CHECK(x->state == XO_PLAYING && x->wins + x->losses + x->draws == done0 + 1);
        press(1, 30);
    }
    if (sim.display_sleep || sim.backlight == 0) press(2, 30);
    while (opene87_test_page() != PAGE_CLOCK) press(1, 30);

    /* critical battery: save and power off */
    uint32_t w0 = sim.store_writes;
    if (sim.display_sleep || sim.backlight == 0) press(2, 30);
    /* Sky Island 2.2 calculator: touch, then buttons only */
    {
        char out[DW_CALC_TEXT];
        tap(180, 180); choose_app(11);
        CHECK(opene87_test_page() == PAGE_CALC);
        /* keys: col x = 56 + c*63 (+29), row y = 102 + r*53 (+24) */
        #define KEY(c, r) tap(56 + (c) * 63 + 29, 102 + (r) * 53 + 24)
        KEY(0, 3);              /* C: the random-event fuzz above may have used it */
        KEY(0, 2); KEY(1, 2);   /* 1 2 */
        KEY(3, 3);              /* + */
        KEY(0, 0);              /* 7 */
        KEY(2, 3);              /* = */
        dw_calc_text(opene87_os_state_calc(), out);
        CHECK(strcmp(out, "19") == 0);
        dump_ppm("calc.ppm");
        KEY(0, 3);              /* C */
        /* buttons: button 2 moves the focus, hold 2 presses the key */
        CHECK(opene87_os_state_calc()->acc == 0);
        for (int i = 0; i < 13; i++) press(2, 30);      /* focus 12 (C) -> 9 = '2' */
        press(2, 900);
        for (int i = 0; i < 6; i++) press(2, 30);       /* 15 = '+' ... wrap: 9+6=15 */
        press(2, 900);
        for (int i = 0; i < 15; i++) press(2, 30);      /* 15+15=30 -> 14 = '=' */
        press(2, 900);
        dw_calc_text(opene87_os_state_calc(), out);
        CHECK(strcmp(out, "4") == 0);                    /* 2 + = doubles */
        #undef KEY
        press(1, 30);
        CHECK(opene87_test_page() == PAGE_CLOCK);
    }
    sim.battery = 3;
    run(12000); /* filtered estimate falls ~1/4 per second; 3 critical readings needed */
    CHECK(!sim.powered_off);
    run(6000);
    CHECK(opene87_test_page() == PAGE_SHUTDOWN && sim.backlight == 20); /* notice shown */
    run(8000);
    CHECK(sim.powered_off && sim.display_sleep);
    printf("  store writes total %u (last %u during shutdown)\n", (unsigned)sim.store_writes, (unsigned)(sim.store_writes - w0));
    CHECK(sim.write_without_erase == 0);
    CHECK(flushed_asleep == 0); /* audit A1, whole run */
    printf("ALL UI TESTS PASS (%d checks)\n", checks);
    return 0;
}
