/* OpenE87 - navigation, services and LVGL rendering.
 *
 * Design notes
 *  - One LVGL object (a 360x360 panel) for the whole OS; every page is drawn in its
 *    DRAW_MAIN handler. No screens or widgets are created or deleted at run time, so
 *    page switches cannot leak LVGL memory (verified by the host heap test).
 *  - Only regions that change are invalidated (seconds bar, game board ...) to keep
 *    SPI traffic and power low.
 *  - Text in the 36 px font is limited to ASCII 32..90 (digits, upper case, symbols),
 *    the only glyphs left in the SDK's stripped font.
 */
#include "opene87_os.h"
#include "lvgl.h"
#include "../core/dw_calc.h"
#include "../core/dw_clock.h"
#include "../core/dw_games.h"
#include "../core/dw_guard.h"
#include "../core/dw_hal.h"
#include "../core/dw_input.h"
#include "../core/dw_link.h"
#include "../core/dw_mbox.h"
#include "../core/dw_photo.h"
#include "../core/dw_power.h"
#include "../core/dw_proto.h"
#include "../core/dw_store.h"
#include "../core/dw_time.h"
#ifdef __GCC_PI32V2__
#include "generic/printf.h" /* SDK snprintf; <stdio.h> clashes with fs.h FILE */
#else
#include <stdio.h>
#endif
#include <string.h>

/* Keep every draw helper and page renderer out of line: with -Oz + LTO the compiler
 * otherwise merges their lv_draw_*_dsc_t locals into one 360-byte render() frame. */
#define NOINLINE __attribute__((noinline))

#ifdef HOST
#include <assert.h>
#define DW_ASSERT(x) assert(x)
#else
#define DW_ASSERT(x) ((void)0)
#endif

#define C_BG 0x070e20     /* Orbit Club: deep space */
#define C_PANEL 0x1d2c49
enum { THEME_MASK = 3, HIDE_SECONDS = 4, HIDE_DATE = 8, GAMES_FIRST = 16 };
static const uint32_t accents[] = {0xcaff55, 0xffc15c, 0xff8ac8, 0x80deff}; /* LIME GOLD PINK ICE */
#define OPTIONS (S.store.settings.reserved)
#define C_ACCENT (accents[OPTIONS & THEME_MASK])
#define C_TEXT 0xf1fffa
#define C_DIM 0x9fb0d0
#define C_ICE 0x80deff
#define C_ORANGE 0xff8756
#define C_STAR 0x445677
#define C_TRACK 0x29354c
#define C_WARN 0xffd471
#define C_BAD 0xff6b6b
#define C_GOOD 0x7be08f

#define PHONE_IDLE_MS (180u * 1000u)
/* Hard cap: a link that stays up without any OpenE87 request (stuck or foreign host)
 * must not keep the radio and the screen on forever. */
#define PHONE_MAX_MS (600u * 1000u)
/* Recovery: both buttons held this long (also right after power-on) open the phone
 * link with Bluetooth and the Qix OTA server on, without idle timeout, so a broken
 * or unwanted OpenE87 build can always be replaced over BLE. */
#define RECOVERY_HOLD_MS 3000u

struct opene87_state {
    uint8_t reset_pending;
    uint8_t page, prev_page, menu_focus, settings_row, dir2048, started;
    uint8_t screen_off, last_sec, last_min, phone_seen;
    uint8_t dark, was_charging;   /* 2.2: backlight off but panel+touch on (tap wakes) */
    uint32_t dark_ms, chg_banner_ms;
    uint8_t photo_slot, slideshow, shutdown_saved, recovery;
    uint32_t both_since;
    uint32_t now, last_battery_ms, last_refresh_ms, game_tick, slide_ms, phone_since, phone_traffic, flash_ms;
    uint32_t utc, last_sync_utc;
    lv_point_t down;
    dw_tm tm;
    dw_store store;
    dw_power power;
    dw_wallclock wall;
    dw_stopwatch sw;
    dw_timer timer;
    dw_gallery gallery;
    dw_proto proto;
    dw_buttons buttons;
    dw_orbit orbit;
    dw_snake snake;
    dw_2048 g2048;
    dw_glide glide;
    dw_xo xo;
    dw_calc calc;
    uint8_t calc_focus;
    uint8_t game_started[5];
    uint32_t glide_tick;
    dw_link link;          /* TEST-004.5: non-blocking BLE state machine */
    uint8_t safe, streak, last_bc;
    uint16_t wd_resets;
};

static struct opene87_state S;
static lv_obj_t *panel;

/* One-slot mailbox filled by the BLE task (dw_mbox.h: release/acquire hand-over). */
static dw_mbox mbox;

struct opene87_state *opene87_os_state(void) { return &S; }

/* ------------------------------------------------------------------ drawing helpers */
NOINLINE static void box(lv_draw_ctx_t *ctx, int x, int y, int w, int h, uint32_t color, int radius)
{
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.bg_color = lv_color_hex(color);
    r.radius = (lv_coord_t)radius;
    lv_area_t a = {(lv_coord_t)x, (lv_coord_t)y, (lv_coord_t)(x + w - 1), (lv_coord_t)(y + h - 1)};
    lv_draw_rect(ctx, &r, &a);
}

NOINLINE static void ring(lv_draw_ctx_t *ctx, int cx, int cy, int r, int width, uint32_t color)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_TRANSP;
    d.border_color = lv_color_hex(color);
    d.border_width = (lv_coord_t)width;
    d.radius = LV_RADIUS_CIRCLE;
    lv_area_t a = {(lv_coord_t)(cx - r), (lv_coord_t)(cy - r), (lv_coord_t)(cx + r - 1), (lv_coord_t)(cy + r - 1)};
    lv_draw_rect(ctx, &d, &a);
}

NOINLINE static void line(lv_draw_ctx_t *ctx, int x1, int y1, int x2, int y2, int width, uint32_t color)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = lv_color_hex(color);
    d.width = (lv_coord_t)width;
    d.round_start = d.round_end = 1;
    lv_point_t a = {(lv_coord_t)x1, (lv_coord_t)y1}, b = {(lv_coord_t)x2, (lv_coord_t)y2};
    lv_draw_line(ctx, &d, &a, &b);
}

NOINLINE static void text_at(lv_draw_ctx_t *ctx, const lv_font_t *font, int x, int y, int w, const char *s,
                    uint32_t color, lv_text_align_t align)
{
#ifdef HOST
    if (font == &lv_font_montserrat_36) {
        for (const char *c = s; *c; c++) {
            DW_ASSERT(*c >= 32 && *c <= 90); /* stripped SDK font */
        }
    }
#endif
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.color = lv_color_hex(color);
    d.font = font;
    d.align = align;
    lv_area_t a = {(lv_coord_t)x, (lv_coord_t)y, (lv_coord_t)(x + w - 1), (lv_coord_t)(y + font->line_height)};
    lv_draw_label(ctx, &d, &a, s, NULL);
}

static void text(lv_draw_ctx_t *ctx, int y, const char *s, uint32_t color)
{
    text_at(ctx, &lv_font_montserrat_14, 40, y, 280, s, color, LV_TEXT_ALIGN_CENTER);
}

static void big(lv_draw_ctx_t *ctx, int y, const char *s, uint32_t color)
{
    text_at(ctx, &lv_font_montserrat_36, 20, y, 320, s, color, LV_TEXT_ALIGN_CENTER);
}

/* Seven-segment digit in a w x h cell with stroke t. */
NOINLINE static void digit(lv_draw_ctx_t *ctx, int x, int y, int w, int h, int t, unsigned v, uint32_t color)
{
    static const uint8_t seg[] = {63, 6, 91, 79, 102, 109, 125, 7, 127, 111};
    int hh = h / 2;
    int r[7][4] = {
        {x + t, y, w - 2 * t, t},                 /* a */
        {x + w - t, y + t, t, hh - t},            /* b */
        {x + w - t, y + hh, t, hh - t},           /* c */
        {x + t, y + h - t, w - 2 * t, t},         /* d */
        {x, y + hh, t, hh - t},                   /* e */
        {x, y + t, t, hh - t},                    /* f */
        {x + t, y + hh - t / 2, w - 2 * t, t},    /* g */
    };
    for (int i = 0; i < 7; i++) {
        if (seg[v % 10] & (1 << i)) {
            box(ctx, r[i][0], r[i][1], r[i][2], r[i][3], color, t / 2);
        }
    }
}

static void invalidate(int x, int y, int w, int h)
{
    lv_area_t a = {(lv_coord_t)x, (lv_coord_t)y, (lv_coord_t)(x + w - 1), (lv_coord_t)(y + h - 1)};
    lv_obj_invalidate_area(panel, &a);
}

static void invalidate_all(void) { lv_obj_invalidate(panel); }

/* Fixed-point sine for angles in degrees, result scaled by 1024 (no libm needed). */
static int isin(int deg)
{
    deg %= 360;
    if (deg < 0) deg += 360;
    return lv_trigo_sin((int16_t)deg) >> 5; /* lv_trigo_sin returns *32768 */
}
static int icos(int deg) { return isin(deg + 90); }

/* ------------------------------------------------------------------ status widgets */
NOINLINE static void battery_icon(lv_draw_ctx_t *ctx, int x, int y)
{
    uint8_t b = S.power.battery;
    uint32_t c = b > 100 ? C_DIM : b <= DW_BAT_LOW ? C_BAD : b <= 40 ? C_WARN : C_GOOD;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_TRANSP;
    d.border_width = 2;
    d.border_color = lv_color_hex(C_DIM);
    d.radius = 3;
    lv_area_t a = {(lv_coord_t)x, (lv_coord_t)y, (lv_coord_t)(x + 29), (lv_coord_t)(y + 13)};
    lv_draw_rect(ctx, &d, &a);
    box(ctx, x + 30, y + 4, 3, 6, C_DIM, 1);
    if (b <= 100) {
        box(ctx, x + 3, y + 3, (24 * b + 99) / 100, 8, c, 1);
    }
    if (S.power.charging) {
        text_at(ctx, &lv_font_montserrat_14, x + 36, y - 2, 40, "CHG", C_WARN, LV_TEXT_ALIGN_LEFT);
    }
}

static void format_time(char *buf, size_t n, int with_sec)
{
    unsigned h = S.tm.hour;
    if (S.store.settings.hour12) {
        h = h % 12 ? h % 12 : 12;
    }
    if (with_sec) {
        snprintf(buf, n, "%02u:%02u:%02u", h, (unsigned)S.tm.min, (unsigned)S.tm.sec);
    } else {
        snprintf(buf, n, "%02u:%02u", h, (unsigned)S.tm.min);
    }
}

/* ------------------------------------------------------------------ photos */
static uint16_t s_rows[360 * 4];

/* Draws the photo in `slot` into the current clip area, 4 rows per lv_draw_img. */
NOINLINE static int draw_photo(lv_draw_ctx_t *ctx, int slot)
{
    const lv_area_t *clip = ctx->clip_area;
    if (slot < 0 || !(S.gallery.valid_mask >> slot & 1)) {
        return 0;
    }
    lv_img_dsc_t img;
    memset(&img, 0, sizeof img);
    img.header.cf = LV_IMG_CF_TRUE_COLOR;
    img.header.w = 360;
    img.data = (const uint8_t *)s_rows;
    lv_draw_img_dsc_t d;
    lv_draw_img_dsc_init(&d);
    int y0 = clip->y1 < 0 ? 0 : clip->y1, y1 = clip->y2 > 359 ? 359 : clip->y2;
    for (int y = y0; y <= y1; y += 4) {
        int n = y1 - y + 1 < 4 ? y1 - y + 1 : 4;
        for (int i = 0; i < n; i++) {
            if (dw_gallery_read_row(&S.gallery, slot, (unsigned)(y + i), s_rows + 360 * i, 0) != 0) {
                return 0;
            }
        }
        img.header.h = (uint32_t)n;
        img.data_size = 360u * 2u * (uint32_t)n;
        lv_area_t a = {0, (lv_coord_t)y, 359, (lv_coord_t)(y + n - 1)};
        lv_draw_img(ctx, &d, &a, &img);
    }
    return 1;
}

/* ------------------------------------------------------------------ pages: render */
/* Orbit Club (2.2): starfield, the space pilot with the orange helmet and the
 * 60 second ticks around the rim. Integer geometry, no images. */
NOINLINE static void stars(lv_draw_ctx_t *ctx)
{
    for (int i = 1; i < 44; i++) {
        int x = i * 67 % 359, y = i * i * 47 % 353;
        box(ctx, x, y, i % 4 ? 2 : 3, i % 4 ? 2 : 3, C_STAR, 1);
    }
}

NOINLINE static void pilot(lv_draw_ctx_t *ctx, int cx, int cy)
{
    for (int s = -1; s <= 1; s += 2) { /* antenna ears */
        line(ctx, cx + 24 * s, cy - 8, cx + 31 * s, cy - 34, 10, C_ORANGE);
        line(ctx, cx + 31 * s, cy - 34, cx + 10 * s, cy - 16, 8, C_ORANGE);
    }
    box(ctx, cx - 34, cy - 34, 68, 68, C_ORANGE, LV_RADIUS_CIRCLE);
    box(ctx, cx - 31, cy - 14, 62, 28, C_BG, 14);           /* visor */
    line(ctx, cx - 12, cy - 4, cx - 10, cy + 4, 5, accents[0]); /* eyes */
    line(ctx, cx + 10, cy - 4, cx + 12, cy + 4, 5, accents[0]);
    line(ctx, cx - 5, cy + 23, cx + 5, cy + 23, 5, C_TEXT);  /* smile */
}

static void tick_xy(int i, int r, int *x, int *y)
{
    *x = 180 + isin(i * 6) * r / 1024;
    *y = 180 - icos(i * 6) * r / 1024;
}

NOINLINE static void second_ticks(lv_draw_ctx_t *ctx, int lit)
{
    for (int i = 0; i < 60; i++) {
        int x0, y0, x1, y1;
        tick_xy(i, i % 5 ? 163 : 154, &x0, &y0);
        tick_xy(i, 171, &x1, &y1);
        line(ctx, x0, y0, x1, y1, i % 5 ? 3 : 5, i <= lit ? C_ACCENT : C_TRACK);
    }
}

static void tick_area(int i)
{
    int x0, y0, x1, y1;
    tick_xy(i, 154, &x0, &y0);
    tick_xy(i, 171, &x1, &y1);
    int lx = x0 < x1 ? x0 : x1, ly = y0 < y1 ? y0 : y1;
    invalidate(lx - 5, ly - 5, (x0 > x1 ? x0 - x1 : x1 - x0) + 11, (y0 > y1 ? y0 - y1 : y1 - y0) + 11);
}

NOINLINE static void charge_bar(lv_draw_ctx_t *ctx, int y)
{
    uint8_t b = S.power.battery > 100 ? 0 : S.power.battery;
    uint32_t c = S.power.charging ? accents[0] : b <= DW_BAT_LOW ? C_BAD : b <= 40 ? C_WARN : accents[0];
    /* lightning bolt */
    line(ctx, 116, y - 9, 108, y + 1, 3, S.power.charging ? C_WARN : C_DIM);
    line(ctx, 108, y + 1, 116, y + 1, 3, S.power.charging ? C_WARN : C_DIM);
    line(ctx, 116, y + 1, 108, y + 11, 3, S.power.charging ? C_WARN : C_DIM);
    box(ctx, 130, y - 5, 100, 12, C_TRACK, 6);
    if (S.power.battery <= 100) box(ctx, 130, y - 5, b < 6 ? 6 : b, 12, c, 6);
}

NOINLINE static void render_clock(lv_draw_ctx_t *ctx)
{
    char buf[32];
    uint8_t face = S.store.settings.face;
    if (face == DW_FACE_PHOTO && !draw_photo(ctx, S.store.settings.wallpaper)) {
        face = DW_FACE_DIGITAL; /* no wallpaper yet */
    }
    if (S.safe) {
        text(ctx, 24, "SAFE MODE", C_WARN); /* boot-loop guard: no automatic Bluetooth (restored, audit) */
    }
    if (face == DW_FACE_ANALOG) face = DW_FACE_DIGITAL; /* 2.2: analog face removed */
    if (face == DW_FACE_PHOTO) {
        battery_icon(ctx, 160, 40);
        box(ctx, 105, 236, 150, 50, C_BG, 20); /* 2.2: small time, status line stays free below */
        format_time(buf, sizeof buf, 0);
        big(ctx, 240, buf, C_TEXT);
    } else {
        /* Orbit Club face */
        unsigned h = S.tm.hour;
        if (S.store.settings.hour12) {
            h = h % 12 ? h % 12 : 12;
        }
        stars(ctx);
        second_ticks(ctx, OPTIONS & HIDE_SECONDS ? -1 : S.tm.sec);
        pilot(ctx, 180, 84);
        digit(ctx, 69, 134, 44, 78, 12, h / 10, C_TEXT);
        digit(ctx, 121, 134, 44, 78, 12, h % 10, C_TEXT);
        box(ctx, 175, 152, 10, 10, C_TEXT, 5);
        box(ctx, 175, 186, 10, 10, C_TEXT, 5);
        digit(ctx, 195, 134, 44, 78, 12, S.tm.min / 10, C_TEXT);
        digit(ctx, 247, 134, 44, 78, 12, S.tm.min % 10, C_TEXT);
        snprintf(buf, sizeof buf, "%s, %u %s", dw_weekday_name(S.tm.wday), (unsigned)S.tm.day,
                 dw_month_name(S.tm.month));
        if (!(OPTIONS & HIDE_DATE)) text(ctx, 226, buf, C_ICE);
        charge_bar(ctx, 262);
    }
    if (S.power.charging) {
        if (S.power.battery <= 100) snprintf(buf, sizeof buf, "CHARGING %u %%", (unsigned)S.power.battery);
        else snprintf(buf, sizeof buf, "CHARGING");
        text(ctx, 296, buf, S.power.battery >= 100 ? C_GOOD : C_WARN);
    } else if (!S.wall.valid) {
        text(ctx, 296, "SET TIME IN PHONE APP", C_WARN);
    } else if (S.timer.running) {
        uint32_t left = dw_timer_left(&S.timer, S.now) / 1000;
        snprintf(buf, sizeof buf, "TIMER %02u:%02u", (unsigned)(left / 60), (unsigned)(left % 60));
        text(ctx, 296, buf, C_WARN);
    } else if (S.power.low) {
        text(ctx, 296, "CHARGE ME SOON", C_BAD);
    }
}

/* Keep the original icon IDs independent of navigation order. */
#define MENU_N 13       /* 2.2 Orbit Club: focus 0..7 = the ring, 8..12 = the games carousel */
#define MENU_PER_PAGE 8
#define RING_GAMES 100  /* pseudo id: opens the games carousel */
static const uint8_t ring_ids[MENU_PER_PAGE] = {RING_GAMES, 2, 1, 6, 8, 7, 11, 0};
static const uint8_t game_ids[MENU_N - MENU_PER_PAGE] = {9, 3, 4, 5, 10};
static const char *const menu_names[MENU_N] = {"CLOCK", "STOPWATCH", "TIMER", "ORBIT", "SNAKE",
                                               "2048", "PHOTOS", "SETTINGS", "BLUETOOTH", "GLIDE", "X O", "CALC"};
static const uint32_t menu_colors[MENU_N] = {0x17637b, 0x614099, 0xa05130, 0x413b9b, 0x186354,
                                             0x334688, 0x952851, 0x4a3e77, 0x284fa0, 0x265081, 0x833074,
                                             0x6a5a1c};

static uint8_t menu_target(int i)
{
    return (uint8_t)(i == 0 ? PAGE_CLOCK : i < 9 ? PAGE_MENU + i : i == 9 ? PAGE_GLIDE : i == 10 ? PAGE_XO : PAGE_CALC);
}

NOINLINE static void glide_bird(lv_draw_ctx_t *ctx, int cx, int cy, int r, int wing_up);

NOINLINE static void menu_icon(lv_draw_ctx_t *ctx, int i, int cx, int cy)
{
    switch (i) {
    case 0: ring(ctx, cx, cy, 16, 3, C_TEXT); line(ctx, cx, cy, cx, cy - 10, 3, C_TEXT); line(ctx, cx, cy, cx + 7, cy, 3, C_TEXT); break;
    case 1: ring(ctx, cx, cy + 3, 15, 3, C_TEXT); box(ctx, cx - 3, cy - 18, 6, 6, C_TEXT, 1); line(ctx, cx, cy + 3, cx + 6, cy - 4, 3, C_TEXT); break;
    case 2: line(ctx, cx - 10, cy - 14, cx + 10, cy - 14, 3, C_TEXT); line(ctx, cx - 10, cy + 14, cx + 10, cy + 14, 3, C_TEXT);
            line(ctx, cx - 8, cy - 12, cx + 8, cy + 12, 3, C_TEXT); line(ctx, cx + 8, cy - 12, cx - 8, cy + 12, 3, C_TEXT); break;
    case 3: box(ctx, cx - 15, cy - 10, 9, 9, 0xff9274, 2); box(ctx, cx - 5, cy - 10, 9, 9, 0xff9274, 2);
            box(ctx, cx + 5, cy - 10, 9, 9, 0xff9274, 2); box(ctx, cx - 5, cy, 9, 9, 0xff9274, 2); break;
    case 4: box(ctx, cx - 14, cy - 4, 22, 8, C_GOOD, 3); box(ctx, cx + 2, cy - 14, 8, 18, C_GOOD, 3); box(ctx, cx - 14, cy + 9, 6, 6, C_BAD, 3); break;
    case 5: text_at(ctx, &lv_font_montserrat_14, cx - 20, cy - 8, 40, "2048", C_TEXT, LV_TEXT_ALIGN_CENTER); break;
    case 6: ring(ctx, cx, cy, 16, 3, C_TEXT); box(ctx, cx + 2, cy - 9, 7, 7, C_WARN, 4); line(ctx, cx - 10, cy + 8, cx - 2, cy - 1, 3, C_TEXT); line(ctx, cx - 2, cy - 1, cx + 9, cy + 9, 3, C_TEXT); break;
    case 7: ring(ctx, cx, cy, 11, 5, C_TEXT);
            for (int k = 0; k < 8; k++) {
                int sx = isin(k * 45), cyy = icos(k * 45);
                box(ctx, cx + sx * 15 / 1024 - 3, cy - cyy * 15 / 1024 - 3, 6, 6, C_TEXT, 1);
            }
            break;
    case 9: glide_bird(ctx, cx, cy, 13, 1); break;
    case 11: /* calculator */
        box(ctx, cx - 13, cy - 17, 26, 34, C_TEXT, 5);
        box(ctx, cx - 9, cy - 13, 18, 8, menu_colors[11], 2);
        for (int k = 0; k < 6; k++) box(ctx, cx - 9 + (k % 3) * 7, cy - 1 + (k / 3) * 7, 4, 4, menu_colors[11], 1);
        break;
    case 10: line(ctx, cx - 14, cy - 14, cx - 2, cy - 2, 3, C_TEXT); line(ctx, cx - 2, cy - 14, cx - 14, cy - 2, 3, C_TEXT);
             ring(ctx, cx + 8, cy + 8, 7, 3, C_WARN); line(ctx, cx - 16, cy + 1, cx + 16, cy + 1, 2, C_DIM);
             line(ctx, cx + 1, cy - 16, cx + 1, cy + 16, 2, C_DIM); break;
    case 8: {
        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        d.bg_opa = LV_OPA_TRANSP; d.border_width = 3; d.border_color = lv_color_hex(C_TEXT); d.radius = 4;
        lv_area_t a = {(lv_coord_t)(cx - 9), (lv_coord_t)(cy - 16), (lv_coord_t)(cx + 9), (lv_coord_t)(cy + 16)};
        lv_draw_rect(ctx, &d, &a);
        box(ctx, cx - 2, cy + 9, 4, 4, C_TEXT, 2);
        break;
    }
    default: break;
    }
}

NOINLINE static void gamepad_icon(lv_draw_ctx_t *ctx, int cx, int cy, uint32_t fg, uint32_t bg)
{
    box(ctx, cx - 19, cy - 12, 38, 24, fg, 9);
    box(ctx, cx - 14, cy - 2, 12, 4, bg, 1);
    box(ctx, cx - 10, cy - 6, 4, 12, bg, 1);
    box(ctx, cx + 4, cy, 5, 5, bg, 2);
    box(ctx, cx + 10, cy - 6, 5, 5, bg, 2);
}

static void ring_xy(int k, int *cx, int *cy)
{
    *cx = 180 + isin(k * 45) * 126 / 1024;
    *cy = 180 - icos(k * 45) * 126 / 1024;
}

static int menu_games(void) { return S.menu_focus >= MENU_PER_PAGE; }

NOINLINE static void render_menu(lv_draw_ctx_t *ctx)
{
    char buf[16];
    stars(ctx);
    if (!menu_games()) {
        /* the ring: eight apps on an orbit, the focused one lit; the centre shows its name */
        for (int k = 0; k < MENU_PER_PAGE; k++) {
            int cx, cy, id = ring_ids[k];
            ring_xy(k, &cx, &cy);
            int focus = k == S.menu_focus;
            if (focus) box(ctx, cx - 39, cy - 39, 78, 78, C_ACCENT, LV_RADIUS_CIRCLE);
            box(ctx, cx - 34, cy - 34, 68, 68, id == RING_GAMES ? 0x2f5a2a : menu_colors[id], LV_RADIUS_CIRCLE);
            if (id == RING_GAMES) gamepad_icon(ctx, cx, cy, C_TEXT, 0x2f5a2a);
            else menu_icon(ctx, id, cx, cy);
        }
        box(ctx, 100, 100, 160, 160, C_PANEL, LV_RADIUS_CIRCLE);
        int id = ring_ids[S.menu_focus];
        text(ctx, 128, id == RING_GAMES ? "GAMES" : menu_names[id], C_ACCENT);
        format_time(buf, sizeof buf, 0);
        big(ctx, 154, buf, C_TEXT);
        text(ctx, 208, "TAP AN ICON", C_DIM);
        return;
    }
    /* games carousel */
    int g = S.menu_focus - MENU_PER_PAGE, id = game_ids[g];
    text(ctx, 44, "ARCADE", C_ICE);
    box(ctx, 132, 70, 96, 96, menu_colors[id], LV_RADIUS_CIRCLE);
    if (id == 9) pilot(ctx, 180, 122);
    else menu_icon(ctx, id, 180, 118);
    big(ctx, 180, menu_names[id], C_TEXT);
    for (int i = 0; i < MENU_N - MENU_PER_PAGE; i++) {
        box(ctx, 126 + i * 24, 236, 14, 14, i == g ? C_ACCENT : C_PANEL, LV_RADIUS_CIRCLE);
    }
    for (int s = -1; s <= 1; s += 2) {
        int x = 180 + s * 128;
        box(ctx, x - 30, 150, 60, 60, C_ACCENT, LV_RADIUS_CIRCLE);
        line(ctx, x - 6 * s, 166, x + 8 * s, 180, 6, C_BG); /* points outwards: < on the left */
        line(ctx, x + 8 * s, 180, x - 6 * s, 194, 6, C_BG);
    }
    box(ctx, 130, 278, 100, 34, C_PANEL, 17);
    text(ctx, 286, "MENU", C_ICE);
}

NOINLINE static void render_stopwatch(lv_draw_ctx_t *ctx)
{
    char buf[32];
    uint32_t e = dw_sw_elapsed(&S.sw, S.now);
    text(ctx, 70, "STOPWATCH", C_ACCENT);
    if (e >= 3600000u) {
        snprintf(buf, sizeof buf, "%u:%02u:%02u", (unsigned)(e / 3600000), (unsigned)(e / 60000 % 60),
                 (unsigned)(e / 1000 % 60));
    } else {
        snprintf(buf, sizeof buf, "%02u:%02u.%02u", (unsigned)(e / 60000), (unsigned)(e / 1000 % 60),
                 (unsigned)(e / 10 % 100));
    }
    big(ctx, 150, buf, S.sw.running ? C_TEXT : C_WARN);
    if (S.sw.lap) {
        snprintf(buf, sizeof buf, "LAP %02u:%02u.%02u", (unsigned)(S.sw.lap / 60000),
                 (unsigned)(S.sw.lap / 1000 % 60), (unsigned)(S.sw.lap / 10 % 100));
        text(ctx, 210, buf, C_DIM);
    }
    box(ctx, 110, 250, 140, 44, C_PANEL, 22);
    text(ctx, 263, S.sw.running ? "LAP" : e ? "RESET" : "TAP = START", C_TEXT);
}

NOINLINE static void render_timer(lv_draw_ctx_t *ctx)
{
    char buf[32];
    if (S.timer.fired) {
        int on = (S.now / 500) & 1;
        box(ctx, 0, 0, 360, 360, on ? 0x8a2b2b : C_BG, 0);
        big(ctx, 140, "TIME UP!", C_TEXT);
        text(ctx, 200, "TAP TO STOP", C_TEXT);
        return;
    }
    uint32_t left = (dw_timer_left(&S.timer, S.now) + 999) / 1000;
    text(ctx, 70, "TIMER", C_ACCENT);
    snprintf(buf, sizeof buf, "%02u:%02u", (unsigned)(left / 60), (unsigned)(left % 60));
    big(ctx, 140, buf, S.timer.running ? C_TEXT : C_WARN);
    if (!S.timer.running) {
        box(ctx, 50, 230, 80, 44, C_PANEL, 22);
        box(ctx, 140, 230, 80, 44, C_PANEL, 22);
        box(ctx, 230, 230, 80, 44, C_PANEL, 22);
        text_at(ctx, &lv_font_montserrat_14, 50, 243, 80, "-1 MIN", C_TEXT, LV_TEXT_ALIGN_CENTER);
        text_at(ctx, &lv_font_montserrat_14, 140, 243, 80, "+1 MIN", C_TEXT, LV_TEXT_ALIGN_CENTER);
        text_at(ctx, &lv_font_montserrat_14, 230, 243, 80, "+10 S", C_TEXT, LV_TEXT_ALIGN_CENTER);
    }
    text(ctx, 200, S.timer.running ? "TAP = PAUSE" : left ? "TAP TIME = START" : "ADD TIME", C_DIM);
}

static const uint32_t palette[8] = {0x332753, 0x86f5dd, 0xff9274, 0xc49aff, 0xffd471, 0x78acff, 0xff86ab, 0xbefd78};

#define ORBIT_X0 104
#define ORBIT_Y0 56
#define ORBIT_CELL 19

NOINLINE static void render_overlay(lv_draw_ctx_t *ctx, int over, int paused, uint32_t score, uint32_t best)
{
    if (!over && !paused) {
        return;
    }
    char buf[32];
    box(ctx, 65, 130, 230, 100, 0x0b121e, 18);
    text(ctx, 142, over ? "GAME OVER" : "PAUSED", C_ACCENT);
    snprintf(buf, sizeof buf, "SCORE %u   BEST %u", (unsigned)score, (unsigned)best);
    text(ctx, 170, buf, C_TEXT);
    text(ctx, 198, over ? "TAP TO PLAY AGAIN" : "TAP TO RESUME", C_DIM);
}

NOINLINE static void render_orbit(lv_draw_ctx_t *ctx)
{
    char buf[32];
    const dw_orbit *g = &S.orbit;
    snprintf(buf, sizeof buf, "ORBIT  %u", (unsigned)g->score);
    text(ctx, 30, buf, C_ACCENT);
    int ghost = dw_orbit_ghost_y(g);
    for (int j = 0; j < ORBIT_H; j++) {
        for (int i = 0; i < ORBIT_W; i++) {
            int a = i - g->x, b = j - g->y, gb = j - ghost;
            int active = a >= 0 && a < 3 && b >= 0 && b < 3 && (g->shape & (1 << (4 * b + a)));
            int shadow = !active && a >= 0 && a < 3 && gb >= 0 && gb < 3 && (g->shape & (1 << (4 * gb + a)));
            uint32_t c = palette[active ? g->color : g->cells[j][i]];
            if (shadow && !g->cells[j][i]) {
                c = 0x2a3c4c;
            }
            box(ctx, ORBIT_X0 + i * ORBIT_CELL, ORBIT_Y0 + j * ORBIT_CELL, 17, 17, c, 3);
        }
    }
    /* next piece preview */
    unsigned m = dw_orbit_masks[g->next_color - 1];
    for (int k = 0; k < 12; k++) {
        if (m & (1u << k)) {
            box(ctx, 268 + (k % 4) * 10, 150 + (k / 4) * 10, 9, 9, palette[g->next_color], 2);
        }
    }
    text_at(ctx, &lv_font_montserrat_14, 260, 128, 60, "NEXT", C_DIM, LV_TEXT_ALIGN_LEFT);
    render_overlay(ctx, g->over, g->paused, g->score, S.store.records.orbit);
    text(ctx, 313, g->over ? "RESTART" : g->paused ? "RESUME" : "PAUSE", C_TEXT);
}

#define SNAKE_X0 60
#define SNAKE_Y0 60
#define SNAKE_CELL 20

NOINLINE static void render_snake(lv_draw_ctx_t *ctx)
{
    char buf[32];
    const dw_snake *g = &S.snake;
    snprintf(buf, sizeof buf, "SNAKE  %u", (unsigned)g->score);
    text(ctx, 32, buf, C_ACCENT);
    box(ctx, SNAKE_X0 - 4, SNAKE_Y0 - 4, SNAKE_N * SNAKE_CELL + 8, SNAKE_N * SNAKE_CELL + 8, C_PANEL, 8);
    uint8_t head = dw_snake_head(g);
    for (unsigned c = 0; c < SNAKE_MAX; c++) {
        int x = SNAKE_X0 + (int)(c % SNAKE_N) * SNAKE_CELL, y = SNAKE_Y0 + (int)(c / SNAKE_N) * SNAKE_CELL;
        if (c == g->food) {
            box(ctx, x + 3, y + 3, 14, 14, C_BAD, 7);
        } else if (dw_snake_at(g, (uint8_t)c)) {
            box(ctx, x + 1, y + 1, 18, 18, c == head ? C_ACCENT : C_GOOD, 5);
        }
    }
    render_overlay(ctx, g->over, g->paused, g->score, S.store.records.snake);
    if (g->won) {
        text(ctx, 112, "YOU WIN!", C_WARN);
    }
}

static const uint32_t tile_colors[12] = {0x332753, 0x3b4f63, 0x4f6a5a, 0x8a6a2b, 0xa0582b, 0xb04a3b,
                                         0xc0393b, 0x9a8a2b, 0xaa9a2b, 0xbaa52b, 0xcab52b, 0xe0c52b};

NOINLINE static void render_2048(lv_draw_ctx_t *ctx)
{
    char buf[32];
    const dw_2048 *g = &S.g2048;
    snprintf(buf, sizeof buf, "2048   %u", (unsigned)g->score);
    text(ctx, 36, buf, C_ACCENT);
    for (int y = 0; y < 4; y++) {
        for (int x = 0; x < 4; x++) {
            uint8_t v = g->t[y][x];
            int px = 88 + x * 47, py = 76 + y * 47;
            box(ctx, px, py, 44, 44, tile_colors[v < 12 ? v : 11], 6);
            if (v) {
                snprintf(buf, sizeof buf, "%u", 1u << v);
                text_at(ctx, &lv_font_montserrat_14, px, py + 14, 44, buf, C_TEXT, LV_TEXT_ALIGN_CENTER);
            }
        }
    }
    static const char *const arrows[4] = {"BUTTON: UP", "BUTTON: RIGHT", "BUTTON: DOWN", "BUTTON: LEFT"};
    text(ctx, 274, arrows[S.dir2048 & 3], C_DIM);
    if (g->won && !g->over) {
        text(ctx, 300, "2048! KEEP GOING", C_WARN);
    }
    render_overlay(ctx, g->over, 0, g->score, S.store.records.g2048);
}

NOINLINE static void render_photos(lv_draw_ctx_t *ctx)
{
    char buf[32];
    if (!dw_gallery_count(&S.gallery)) {
        text(ctx, 140, "NO PHOTOS YET", C_TEXT);
        text(ctx, 170, "SEND THEM FROM THE PHONE APP", C_DIM);
        return;
    }
    draw_photo(ctx, S.photo_slot);
    box(ctx, 120, 300, 120, 30, C_BG, 15);
    snprintf(buf, sizeof buf, "%s %u/%d", S.slideshow ? "PLAY" : "PHOTO", (unsigned)S.photo_slot + 1,
             DW_PHOTO_SLOTS);
    text(ctx, 306, buf, C_TEXT);
    if (S.store.settings.wallpaper == S.photo_slot) {
        text(ctx, 30, "WATCH FACE", C_ACCENT);
    }
}

/* 2.2: settings redone as one setting per screen: a small name, the value in big
 * letters, large - and + buttons, swipe up/down for the next/previous setting.
 * FACE (swipe the watch face instead) and MENU START were dropped. */
enum { SET_BRIGHT, SET_TIMEOUT, SET_12H, SET_ZONE, SET_HOUR, SET_MIN, SET_SLIDE, SET_THEME, SET_SECONDS, SET_DATE,
       SET_RESET, SET_ROWS };
#define SET_BTN_Y 180
#define SET_BTN_H 64

static const char *const set_names[SET_ROWS] = {"BRIGHTNESS", "SCREEN OFF AFTER", "CLOCK", "TIME ZONE", "HOUR",
                                                 "MINUTE", "PHOTO SLIDESHOW", "COLOR", "SECONDS ON FACE",
                                                 "DATE ON FACE", "GAME RECORDS"};

NOINLINE static void setting_value(int row, char *buf, size_t n)
{
    const dw_settings *s = &S.store.settings;
    int z;
    switch (row) {
    case SET_BRIGHT: snprintf(buf, n, "%u / 5", (unsigned)s->brightness_idx + 1); break;
    case SET_TIMEOUT: snprintf(buf, n, "%u SEC", (unsigned)dw_timeout_s[s->timeout_idx]); break;
    case SET_12H: snprintf(buf, n, "%s", s->hour12 ? "12 H" : "24 H"); break;
    case SET_ZONE:
        z = dw_zone_find(&s->tz);
        snprintf(buf, n, "%s", z >= 0 ? dw_zones[z].name : "PHONE");
        break;
    case SET_HOUR: snprintf(buf, n, "%02u", (unsigned)S.tm.hour); break;
    case SET_MIN: snprintf(buf, n, "%02u", (unsigned)S.tm.min); break;
    case SET_SLIDE: snprintf(buf, n, "%u SEC", (unsigned)s->slideshow_s); break;
    case SET_THEME: {
        static const char *const colors[] = {"LIME", "GOLD", "PINK", "ICE"};
        snprintf(buf, n, "%s", colors[OPTIONS & THEME_MASK]);
        break;
    }
    case SET_SECONDS: snprintf(buf, n, "%s", OPTIONS & HIDE_SECONDS ? "OFF" : "ON"); break;
    case SET_DATE: snprintf(buf, n, "%s", OPTIONS & HIDE_DATE ? "OFF" : "ON"); break;
    default: snprintf(buf, n, "%s", S.reset_pending ? "CLEAR?" : "KEEP"); break;
    }
}

NOINLINE static void render_settings(lv_draw_ctx_t *ctx)
{
    char buf[40];
    int row = S.settings_row;
    snprintf(buf, sizeof buf, "SETTINGS   %u / %u", (unsigned)row + 1, (unsigned)SET_ROWS);
    text(ctx, 40, buf, C_DIM);
    text(ctx, 82, set_names[row], C_ACCENT);
    setting_value(row, buf, sizeof buf);
    big(ctx, 112, buf, row == SET_RESET && S.reset_pending ? C_WARN : C_TEXT);
    /* - and + */
    box(ctx, 54, SET_BTN_Y, 118, SET_BTN_H, C_PANEL, 30);
    box(ctx, 188, SET_BTN_Y, 118, SET_BTN_H, C_PANEL, 30);
    box(ctx, 95, SET_BTN_Y + 29, 36, 6, C_ACCENT, 3);
    box(ctx, 229, SET_BTN_Y + 29, 36, 6, C_ACCENT, 3);
    box(ctx, 244, SET_BTN_Y + 14, 6, 36, C_ACCENT, 3);
    /* where am I in the list */
    int x0 = 180 - (SET_ROWS * 14 - 6) / 2;
    for (int i = 0; i < SET_ROWS; i++) {
        box(ctx, x0 + i * 14, 262, 8, 8, i == row ? C_ACCENT : C_PANEL, 4);
    }
    text(ctx, 292, row == SET_RESET && S.reset_pending ? "+ CLEARS ALL SCORES" : "SWIPE UP FOR NEXT", C_DIM);
}

NOINLINE static void render_phone(lv_draw_ctx_t *ctx)
{
    char buf[40];
    if (S.recovery) {
        big(ctx, 70, "RECOVERY", C_WARN);
        text(ctx, 110, "UPDATE OVER BLUETOOTH IS ON", C_TEXT);
    } else {
        text(ctx, 80, "BLUETOOTH", C_ACCENT);
    }
    uint8_t st = S.link.state;
    if (st == DW_LINK_WAIT_STACK) {
        big(ctx, 130, "CHARGING", C_WARN);
        text(ctx, 190, dw_hal_bt_defer_state() == DW_DEFER_WAITING ? "BLUETOOTH STARTS WHEN CHARGED"
                                                                    : "BLUETOOTH IS NOT RUNNING", C_TEXT);
    } else if (st == DW_LINK_FAULT) {
        big(ctx, 130, "BT ERROR", C_BAD);
        text(ctx, 190, "RETRYING - CLOSE AND OPEN AGAIN", C_TEXT);
    } else {
        int conn = st == DW_LINK_CONNECTED;
        int adv = st == DW_LINK_ADVERTISING;
        big(ctx, 130, conn ? "CONNECTED" : adv ? "WAITING" : "STARTING", conn ? C_GOOD : C_WARN);
        text(ctx, 190, conn ? "OPEN OPENE87 APP ON IPHONE" : "OPEN OPENE87 APP NEAR THE WATCH", C_TEXT);
    }
    if (S.safe) {
        snprintf(buf, sizeof buf, "SAFE MODE  LAST %s", dw_bc_name(S.last_bc));
        text(ctx, 160, buf, C_WARN);
    }
    if (S.last_sync_utc) {
        dw_tm t;
        dw_localtime(S.last_sync_utc, &S.store.settings.tz, &t);
        snprintf(buf, sizeof buf, "LAST SYNC %02u:%02u", (unsigned)t.hour, (unsigned)t.min);
        text(ctx, 220, buf, C_DIM);
    }
    if (S.proto.photo_locked) {
        text(ctx, 250, "PHOTO UPLOAD LOCKED", C_DIM);
    } else {
        snprintf(buf, sizeof buf, "PHOTOS %d/%d", dw_gallery_count(&S.gallery), DW_PHOTO_SLOTS);
        text(ctx, 250, buf, C_DIM);
    }
    text(ctx, 290, "BUTTON 1 = CLOSE", C_DIM);
}

/* Glide: a round, fluffy night bird (OpenE87 original art, drawn with primitives). */
NOINLINE static void glide_bird(lv_draw_ctx_t *ctx, int cx, int cy, int r, int wing_up)
{
    /* Manta glider, folding wings and a wraparound amber visor. */
    int tip = wing_up ? cy - r : cy + r / 2;
    line(ctx, cx - r, tip, cx, cy + 2, 5, 0xad83ff);
    line(ctx, cx - r + 3, tip, cx - 1, cy - 3, 2, C_ACCENT);
    box(ctx, cx - r / 2, cy - r / 2, r + 4, r + 1, C_ACCENT, 5);
    box(ctx, cx, cy - r / 3, r / 2 + 5, 6, C_BG, 3);
    box(ctx, cx + 3, cy - r / 3 + 1, r / 2, 3, C_WARN, 1);

}

NOINLINE static void render_glide(lv_draw_ctx_t *ctx)
{
    char buf[32];
    const dw_glide *g = &S.glide;
    static const int16_t stars[8][2] = {{60, 80}, {140, 50}, {250, 70}, {300, 130}, {40, 190},
                                        {200, 120}, {320, 220}, {90, 260}};
    for (int i = 0; i < 8; i++) {
        box(ctx, stars[i][0], stars[i][1], 3, 3, C_DIM, 1);
    }
    for (int i = 0; i < GLIDE_COLS; i++) {
        int x = g->col_x[i];
        if (x > 360 || x + GLIDE_COL_W < 0) continue;
        int top = g->gap_y[i], bot = top + GLIDE_GAP;
        box(ctx, x, 0, GLIDE_COL_W, top, 0x2b8a7a, 0);
        box(ctx, x - 4, top - 14, GLIDE_COL_W + 8, 14, 0x86f5dd, 6);
        box(ctx, x, bot, GLIDE_COL_W, 360 - bot, 0x2b8a7a, 0);
        box(ctx, x - 4, bot, GLIDE_COL_W + 8, 14, 0x86f5dd, 6);
    }
    box(ctx, 0, GLIDE_FLOOR, 360, 360 - GLIDE_FLOOR, 0x1d3a4a, 0);
    int wing = g->started && !g->over ? (g->vy < 0 || ((S.now / 120) & 1)) : 1;
    glide_bird(ctx, GLIDE_BIRD_X, (int)(g->y / 16), GLIDE_R + 2, wing);
    snprintf(buf, sizeof buf, "%u", (unsigned)g->score);
    big(ctx, 40, buf, C_TEXT);
    if (!g->started) {
        box(ctx, 65, 200, 230, 76, 0x0b121e, 18);
        text(ctx, 212, "GLIDE", C_ACCENT);
        snprintf(buf, sizeof buf, "TAP TO FLAP   BEST %u", (unsigned)S.store.records.reserved);
        text(ctx, 240, buf, C_TEXT);
    }
    render_overlay(ctx, g->over, g->paused, g->score, S.store.records.reserved);
}

#define XO_X0 75
#define XO_Y0 75
#define XO_CELL 70

NOINLINE static void render_xo(lv_draw_ctx_t *ctx)
{
    char buf[40];
    const dw_xo *g = &S.xo;
    static const char *const status[4] = {"YOUR TURN: X", "YOU WIN!", "WATCH WINS", "DRAW"};
    text(ctx, 36, status[g->state & 3], g->state == XO_WIN_X ? C_GOOD : g->state == XO_WIN_O ? C_BAD : C_ACCENT);
    for (int k = 1; k < 3; k++) {
        line(ctx, XO_X0 + k * XO_CELL, XO_Y0 + 6, XO_X0 + k * XO_CELL, XO_Y0 + 3 * XO_CELL - 6, 4, C_DIM);
        line(ctx, XO_X0 + 6, XO_Y0 + k * XO_CELL, XO_X0 + 3 * XO_CELL - 6, XO_Y0 + k * XO_CELL, 4, C_DIM);
    }
    for (int i = 0; i < 9; i++) {
        int cx = XO_X0 + (i % 3) * XO_CELL + XO_CELL / 2, cy = XO_Y0 + (i / 3) * XO_CELL + XO_CELL / 2;
        if (g->cell[i] == XO_X) {
            line(ctx, cx - 18, cy - 18, cx + 18, cy + 18, 6, C_ACCENT);
            line(ctx, cx + 18, cy - 18, cx - 18, cy + 18, 6, C_ACCENT);
        } else if (g->cell[i] == XO_O) {
            ring(ctx, cx, cy, 20, 6, i == g->last_o && g->state == XO_PLAYING ? 0xffe9a8 : C_WARN);
        }
    }
    snprintf(buf, sizeof buf, "YOU %u   WATCH %u   DRAW %u", (unsigned)g->wins, (unsigned)g->losses,
             (unsigned)g->draws);
    text(ctx, 300, buf, C_DIM);
    if (g->state != XO_PLAYING) {
        text(ctx, 322, "TAP TO PLAY AGAIN", C_TEXT);
    }
}

#define CALC_X0 56
#define CALC_Y0 102
#define CALC_W 58
#define CALC_H 48
#define CALC_DX 63
#define CALC_DY 53
static const char calc_keys[16] = {'7', '8', '9', '/', '4', '5', '6', '*', '1', '2', '3', '-', 'C', '0', '=', '+'};

NOINLINE static void render_calc(lv_draw_ctx_t *ctx)
{
    char buf[DW_CALC_TEXT], op[2] = {0, 0};
    dw_calc_text(&S.calc, buf);
    box(ctx, 50, 38, 260, 56, C_PANEL, 16);
    text_at(ctx, &lv_font_montserrat_36, 58, 46, 244, buf, S.calc.err ? C_BAD : C_TEXT, LV_TEXT_ALIGN_RIGHT);
    if (S.calc.op) {
        op[0] = S.calc.op == '*' ? 'X' : S.calc.op;
        text_at(ctx, &lv_font_montserrat_14, 60, 44, 20, op, C_ACCENT, LV_TEXT_ALIGN_LEFT);
    }
    for (int i = 0; i < 16; i++) {
        int x = CALC_X0 + (i % 4) * CALC_DX, y = CALC_Y0 + (i / 4) * CALC_DY;
        char k = calc_keys[i], label[2] = {k == '*' ? 'X' : k, 0};
        int is_op = i % 4 == 3 || k == '=';
        if (i == S.calc_focus) box(ctx, x - 3, y - 3, CALC_W + 6, CALC_H + 6, C_ACCENT, 15);
        box(ctx, x, y, CALC_W, CALC_H, k == 'C' ? 0x7a2c3a : is_op ? 0x4a3e77 : C_PANEL, 13);
        text_at(ctx, &lv_font_montserrat_36, x, y + 4, CALC_W, label, C_TEXT, LV_TEXT_ALIGN_CENTER);
    }
}

NOINLINE static void render_shutdown(lv_draw_ctx_t *ctx)
{
    big(ctx, 130, "BATTERY LOW", C_BAD);
    text(ctx, 190, "PLEASE CHARGE THE WATCH", C_TEXT);
}

#define DW_CHG_BANNER_MS 4000u
NOINLINE static void render_page(lv_draw_ctx_t *ctx);

/* 2.2: iPhone/Samsung-style "charging started" banner, drawn over any page for 4 s. */
NOINLINE static void render_charge_banner(lv_draw_ctx_t *ctx)
{
    char buf[24];
    uint8_t b = S.power.battery > 100 ? 0 : S.power.battery;
    box(ctx, 60, 128, 240, 104, C_BG, 30);
    box(ctx, 64, 132, 232, 96, C_PANEL, 28);
    /* battery outline with the current level */
    box(ctx, 110, 148, 120, 40, C_GOOD, 8);
    box(ctx, 114, 152, 112, 32, C_PANEL, 6);
    box(ctx, 230, 160, 8, 16, C_GOOD, 3);
    if (b) box(ctx, 117, 155, (int)(106u * b / 100u) < 4 ? 4 : (int)(106u * b / 100u), 26, C_GOOD, 4);
    if (S.power.battery <= 100) snprintf(buf, sizeof buf, "CHARGING  %u %%", (unsigned)b);
    else snprintf(buf, sizeof buf, "CHARGING");
    text(ctx, 198, buf, C_TEXT);
}

static void render(lv_event_t *e)
{
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    if (S.chg_banner_ms) {
        render_page(ctx);
        render_charge_banner(ctx);
        return;
    }
    render_page(ctx);
}

NOINLINE static void render_page(lv_draw_ctx_t *ctx)
{
    switch (S.page) {
    case PAGE_CLOCK: render_clock(ctx); break;
    case PAGE_MENU: render_menu(ctx); break;
    case PAGE_STOPWATCH: render_stopwatch(ctx); break;
    case PAGE_TIMER: render_timer(ctx); break;
    case PAGE_ORBIT: render_orbit(ctx); break;
    case PAGE_SNAKE: render_snake(ctx); break;
    case PAGE_2048: render_2048(ctx); break;
    case PAGE_PHOTOS: render_photos(ctx); break;
    case PAGE_SETTINGS: render_settings(ctx); break;
    case PAGE_PHONE: render_phone(ctx); break;
    case PAGE_GLIDE: render_glide(ctx); break;
    case PAGE_XO: render_xo(ctx); break;
    case PAGE_CALC: render_calc(ctx); break;
    default: render_shutdown(ctx); break;
    }
}

/* ------------------------------------------------------------------ navigation */
static void game_pause(void)
{
    if (!S.orbit.over && S.game_started[0]) S.orbit.paused = 1;
    if (!S.snake.over && S.game_started[1]) S.snake.paused = 1;
    if (!S.glide.over && S.glide.started) S.glide.paused = 1;
}

static void check_records(void)
{
    /* Records change only on game over, so the store sees at most one write per game. */
    if (S.orbit.over) dw_store_score(&S.store.records.orbit, S.orbit.score);
    if (S.snake.over) dw_store_score(&S.store.records.snake, S.snake.score);
    /* Glide best lives in the records' spare 16-bit field: no layout or version change. */
    if (S.glide.over && S.glide.score > S.store.records.reserved) {
        S.store.records.reserved = (uint16_t)(S.glide.score > 0xFFFF ? 0xFFFF : S.glide.score);
    }
    if (S.g2048.over || S.g2048.won) {
        dw_store_score(&S.store.records.g2048, S.g2048.score);
        if (S.g2048.best > S.store.records.best_tile_log2) S.store.records.best_tile_log2 = S.g2048.best;
    }
}

static void go(uint8_t page)
{
    if (page == S.page) {
        return;
    }
    if (S.page == PAGE_PHONE) {
        dw_link_want(&S.link, 0, S.now); /* opene87_os_service() queues the stop */
        S.power.keep_awake = 0;
        S.recovery = 0;
    }
    if ((S.page >= PAGE_ORBIT && S.page <= PAGE_2048) || S.page == PAGE_GLIDE) {
        game_pause();
        check_records();
        dw_store_flush(&S.store, S.now, 1); /* leaving a game */
    }
    if (S.page == PAGE_SETTINGS) {
        S.reset_pending = 0;
        dw_store_flush(&S.store, S.now, 1);
    }
    S.prev_page = S.page;
    S.page = page;
    uint32_t seed = S.utc ^ S.now;
    switch (page) {
    case PAGE_MENU: S.menu_focus = 0; break; /* 2.2: MENU START setting dropped */
    case PAGE_ORBIT:
        if (!S.game_started[0] || S.orbit.over) { dw_orbit_restart(&S.orbit, seed); S.game_started[0] = 1; }
        S.game_tick = S.now;
        break;
    case PAGE_SNAKE:
        if (!S.game_started[1] || S.snake.over) { dw_snake_restart(&S.snake, seed); S.game_started[1] = 1; }
        S.game_tick = S.now;
        break;
    case PAGE_2048:
        if (!S.game_started[2] || S.g2048.over) { dw_2048_restart(&S.g2048, seed); S.game_started[2] = 1; }
        break;
    case PAGE_GLIDE:
        if (!S.game_started[3] || S.glide.over) { dw_glide_restart(&S.glide, seed); S.game_started[3] = 1; }
        S.glide_tick = S.now;
        break;
    case PAGE_XO:
        if (!S.game_started[4]) { dw_xo_restart(&S.xo, seed); S.game_started[4] = 1; }
        break;
    case PAGE_PHOTOS:
        S.slideshow = 0;
        if (!(S.gallery.valid_mask >> S.photo_slot & 1)) {
            int n = dw_gallery_next(&S.gallery, DW_PHOTO_SLOTS - 1, 1);
            S.photo_slot = (uint8_t)(n < 0 ? 0 : n);
        }
        break;
    case PAGE_PHONE:
        dw_link_want(&S.link, 1, S.now);
        S.power.keep_awake = 1;
        S.phone_since = S.now;
        S.phone_traffic = S.now;
        S.phone_seen = 0;
        break;
    default: break;
    }
    invalidate_all();
}

static void settings_change(int delta)
{
    dw_settings *s = &S.store.settings;
    switch (S.settings_row) {
    case SET_BRIGHT: s->brightness_idx = (uint8_t)((s->brightness_idx + 5 + delta) % 5); break;
    case SET_TIMEOUT: s->timeout_idx = (uint8_t)((s->timeout_idx + 4 + delta) % 4); break;
    case SET_12H: s->hour12 = !s->hour12; break;
    case SET_ZONE: {
        int z = dw_zone_find(&s->tz);
        z = z < 0 ? 0 : (int)((z + (int)dw_zone_count + delta) % (int)dw_zone_count);
        s->tz.offset_min = dw_zones[z].tz.offset_min;
        s->tz.dst_rule = dw_zones[z].tz.dst_rule;
        break;
    }
    case SET_HOUR:
    case SET_MIN: {
        /* Manual setting without a phone: shift the wall clock, keep seconds at 0. */
        dw_tm t = S.tm;
        if (S.settings_row == SET_HOUR) t.hour = (uint8_t)((t.hour + 24 + delta) % 24);
        else t.min = (uint8_t)((t.min + 60 + delta) % 60);
        t.sec = 0;
        if (t.year < 2024) { t.year = 2026; t.month = 1; t.day = 1; }
        uint32_t utc = dw_local_to_utc(&t, &s->tz);
        if (utc) dw_wall_set(&S.wall, utc, S.now);
        break;
    }
    case SET_SLIDE: {
        static const uint8_t v[] = {3, 5, 10, 20};
        int i = 0;
        while (i < 3 && v[i] < s->slideshow_s) i++;
        i = (i + 4 + delta) % 4;
        s->slideshow_s = v[i];
        break;
    }
    case SET_THEME: OPTIONS = (OPTIONS & ~THEME_MASK) | ((OPTIONS + 4 + delta) & THEME_MASK); break;
    case SET_SECONDS: OPTIONS ^= HIDE_SECONDS; break;
    case SET_DATE: OPTIONS ^= HIDE_DATE; break;
    case SET_RESET:
        if (delta > 0 && S.reset_pending) {
            dw_records *records = &S.store.records;
            records->orbit = records->snake = records->g2048 = 0;
            records->best_tile_log2 = records->reserved = 0;
            S.reset_pending = 0;
        } else S.reset_pending = delta > 0;
        break;
    }
    S.power.brightness_idx = s->brightness_idx;
    S.power.timeout_idx = s->timeout_idx;
}

static void photo_step(int step)
{
    int n = dw_gallery_next(&S.gallery, S.photo_slot, step);
    if (n >= 0) {
        S.photo_slot = (uint8_t)n;
    }
    S.slide_ms = S.now;
}

static void handle_game_event(int ev, int x, int y)
{
    if (S.page == PAGE_ORBIT) {
        dw_orbit *g = &S.orbit;
        if (ev == DW_EV_TAP) {
            if (S.down.y < 55) { go(PAGE_MENU); return; }
            if (g->over) { dw_orbit_restart(g, S.utc ^ S.now); }
            else if (g->paused || S.down.y > 305) dw_orbit_play(g, ORBIT_PAUSE);
            else dw_orbit_play(g, ORBIT_TURN);
        } else if (ev == DW_EV_SWIPE_LEFT) dw_orbit_play(g, ORBIT_LEFT);
        else if (ev == DW_EV_SWIPE_RIGHT) dw_orbit_play(g, ORBIT_RIGHT);
        else if (ev == DW_EV_SWIPE_DOWN || ev == DW_EV_NEXT_LONG) dw_orbit_play(g, ORBIT_DROP);
        else if (ev == DW_EV_NEXT) {
            if (g->over) dw_orbit_restart(g, S.utc ^ S.now);
            else if (g->paused) dw_orbit_play(g, ORBIT_PAUSE);
            else dw_orbit_play(g, ORBIT_TURN);
        }
        S.game_tick = S.now;
        check_records();
        invalidate(0, 20, 360, 320);
    } else if (S.page == PAGE_SNAKE) {
        dw_snake *g = &S.snake;
        if (ev == DW_EV_TAP) {
            if (g->over) dw_snake_restart(g, S.utc ^ S.now);
            else if (g->paused) g->paused = 0;
            else if (y > 300) g->paused = 1;
            else dw_snake_turn_relative(g, x >= 180);
        } else if (ev == DW_EV_SWIPE_UP) dw_snake_turn(g, DIR_UP);
        else if (ev == DW_EV_SWIPE_DOWN) dw_snake_turn(g, DIR_DOWN);
        else if (ev == DW_EV_SWIPE_LEFT) dw_snake_turn(g, DIR_LEFT);
        else if (ev == DW_EV_SWIPE_RIGHT) dw_snake_turn(g, DIR_RIGHT);
        else if (ev == DW_EV_NEXT) {
            if (g->over) dw_snake_restart(g, S.utc ^ S.now);
            else if (g->paused) g->paused = 0;
            else dw_snake_turn_relative(g, 1);
        } else if (ev == DW_EV_NEXT_LONG) dw_snake_turn_relative(g, 0);
        check_records();
        invalidate_all();
    } else {
        dw_2048 *g = &S.g2048;
        if (g->over && (ev == DW_EV_TAP || ev == DW_EV_NEXT)) { dw_2048_restart(g, S.utc ^ S.now); }
        else if (ev == DW_EV_SWIPE_UP) dw_2048_move(g, DIR_UP);
        else if (ev == DW_EV_SWIPE_DOWN) dw_2048_move(g, DIR_DOWN);
        else if (ev == DW_EV_SWIPE_LEFT) dw_2048_move(g, DIR_LEFT);
        else if (ev == DW_EV_SWIPE_RIGHT) dw_2048_move(g, DIR_RIGHT);
        else if (ev == DW_EV_NEXT) S.dir2048 = (uint8_t)((S.dir2048 + 1) & 3);
        else if (ev == DW_EV_NEXT_LONG) dw_2048_move(g, S.dir2048);
        check_records();
        invalidate_all();
    }
}

/* 2.2: the watch face cycles Sky Island (digital) -> photo 1 -> photo 2 -> ... -> Sky Island.
 * Only uploaded photos take part; with none, the face stays digital. */
static void clock_face_step(int dir)
{
    dw_settings *s = &S.store.settings;
    int on_photo = s->face == DW_FACE_PHOTO && s->wallpaper < DW_PHOTO_SLOTS &&
                   (S.gallery.valid_mask >> s->wallpaper & 1);
    int n;
    if (!on_photo) {
        n = dw_gallery_next(&S.gallery, dir > 0 ? DW_PHOTO_SLOTS - 1 : 0, dir > 0 ? 1 : -1);
        if (n >= 0 && dir < 0) n = dw_gallery_next(&S.gallery, 0, -1); /* last photo */
    } else {
        n = dw_gallery_next(&S.gallery, s->wallpaper, dir);
        if (n >= 0 && (dir > 0 ? n <= s->wallpaper : n >= s->wallpaper)) n = -1; /* wrapped: back to Sky Island */
    }
    if (n < 0) {
        s->face = DW_FACE_DIGITAL;
    } else {
        s->face = DW_FACE_PHOTO;
        s->wallpaper = (uint8_t)n;
    }
}

static void open_menu_item(int index)
{
    int id = ring_ids[index];
    if (id == RING_GAMES) {
        S.menu_focus = MENU_PER_PAGE;
        invalidate_all();
    } else go(menu_target(id));
}

void opene87_os_event(int ev, int x, int y)
{
    if (ev == DW_EV_NONE || S.page == PAGE_SHUTDOWN) {
        return;
    }
    /* Global buttons. */
    if (ev == DW_EV_BACK_LONG) {
        S.power.state = DW_PWR_OFF; /* sleep now */
        S.power.last_activity = S.now - 3600000u;
        return;
    }
    if (ev == DW_EV_BACK) {
        if (S.page == PAGE_CLOCK) {
            S.power.state = DW_PWR_OFF;
            S.power.last_activity = S.now - 3600000u;
        } else if (S.page == PAGE_TIMER && S.timer.fired) {
            S.timer.fired = 0;
            invalidate_all();
        } else {
            go(PAGE_CLOCK);
        }
        return;
    }
    switch (S.page) {
    case PAGE_CLOCK:
        if (ev == DW_EV_TAP || ev == DW_EV_NEXT_LONG) go(PAGE_MENU);
        else if (ev == DW_EV_NEXT || ev == DW_EV_SWIPE_LEFT || ev == DW_EV_SWIPE_RIGHT) {
            clock_face_step(ev == DW_EV_SWIPE_RIGHT ? -1 : 1);
            invalidate_all();
        }
        break;
    case PAGE_MENU:
        if (!menu_games()) {
            int k = S.menu_focus;
            if (ev == DW_EV_TAP) {
                for (int i = 0; i < MENU_PER_PAGE; i++) {
                    int cx, cy;
                    ring_xy(i, &cx, &cy);
                    if ((x - cx) * (x - cx) + (y - cy) * (y - cy) < 42 * 42) {
                        S.menu_focus = (uint8_t)i;
                        open_menu_item(i);
                        return;
                    }
                }
                if ((x - 180) * (x - 180) + (y - 180) * (y - 180) < 80 * 80) go(PAGE_CLOCK);
                return;
            }
            if (ev == DW_EV_NEXT || ev == DW_EV_SWIPE_UP || ev == DW_EV_SWIPE_LEFT) k = (k + 1) % MENU_PER_PAGE;
            else if (ev == DW_EV_SWIPE_DOWN || ev == DW_EV_SWIPE_RIGHT) k = (k + MENU_PER_PAGE - 1) % MENU_PER_PAGE;
            else if (ev == DW_EV_NEXT_LONG) { open_menu_item(k); return; }
            S.menu_focus = (uint8_t)k;
            invalidate_all();
        } else {
            int n = MENU_N - MENU_PER_PAGE, g = S.menu_focus - MENU_PER_PAGE;
            if (ev == DW_EV_TAP) {
                if (y >= 272) { S.menu_focus = 0; invalidate_all(); return; }  /* MENU */
                if (x < 100) g = (g + n - 1) % n;
                else if (x > 260) g = (g + 1) % n;
                else { go(menu_target(game_ids[g])); return; }
            } else if (ev == DW_EV_NEXT || ev == DW_EV_SWIPE_LEFT) g = (g + 1) % n;
            else if (ev == DW_EV_SWIPE_RIGHT) g = (g + n - 1) % n;
            else if (ev == DW_EV_SWIPE_DOWN) { S.menu_focus = 0; invalidate_all(); return; }
            else if (ev == DW_EV_NEXT_LONG) { go(menu_target(game_ids[g])); return; }
            S.menu_focus = (uint8_t)(MENU_PER_PAGE + g);
            invalidate_all();
        }
        break;
    case PAGE_STOPWATCH:
        if (ev == DW_EV_TAP && y >= 240 && y <= 300) {
            if (S.sw.running) dw_sw_lap(&S.sw, S.now);
            else dw_sw_reset(&S.sw);
        } else if (ev == DW_EV_TAP || ev == DW_EV_NEXT) {
            dw_sw_toggle(&S.sw, S.now);
        } else if (ev == DW_EV_NEXT_LONG) {
            if (S.sw.running) dw_sw_lap(&S.sw, S.now);
            else dw_sw_reset(&S.sw);
        }
        invalidate_all();
        break;
    case PAGE_TIMER:
        if (S.timer.fired) {
            S.timer.fired = 0;
        } else if (ev == DW_EV_TAP && !S.timer.running && y >= 225 && y <= 280) {
            if (x < 135) dw_timer_add(&S.timer, -60000);
            else if (x < 225) dw_timer_add(&S.timer, 60000);
            else dw_timer_add(&S.timer, 10000);
        } else if (ev == DW_EV_TAP || ev == DW_EV_NEXT) {
            dw_timer_toggle(&S.timer, S.now);
        } else if (ev == DW_EV_NEXT_LONG) {
            if (S.timer.running) dw_timer_toggle(&S.timer, S.now);
            dw_timer_reset(&S.timer);
        }
        invalidate_all();
        break;
    case PAGE_ORBIT:
    case PAGE_SNAKE:
    case PAGE_2048:
        handle_game_event(ev, x, y);
        break;
    case PAGE_GLIDE:
        if (ev == DW_EV_TAP && S.down.y < 55 && (S.glide.over || !S.glide.started || S.glide.paused)) {
            go(PAGE_MENU);
        } else if (ev == DW_EV_TAP || ev == DW_EV_NEXT || ev == DW_EV_SWIPE_UP) {
            if (S.glide.over) {
                check_records();
                dw_glide_restart(&S.glide, S.utc ^ S.now);
            } else {
                dw_glide_flap(&S.glide);
            }
            S.glide_tick = S.now;
        }
        invalidate_all();
        break;
    case PAGE_XO:
        if (ev == DW_EV_TAP && S.down.y < 55) {
            go(PAGE_MENU);
        } else if (S.xo.state != XO_PLAYING && (ev == DW_EV_TAP || ev == DW_EV_NEXT)) {
            dw_xo_restart(&S.xo, S.utc ^ S.now);
        } else if (ev == DW_EV_TAP && x >= XO_X0 && x < XO_X0 + 3 * XO_CELL && y >= XO_Y0 && y < XO_Y0 + 3 * XO_CELL) {
            dw_xo_play(&S.xo, (uint8_t)((y - XO_Y0) / XO_CELL * 3 + (x - XO_X0) / XO_CELL));
        }
        invalidate_all();
        break;
    case PAGE_CALC:
        if (ev == DW_EV_TAP) {
            for (int i = 0; i < 16; i++) {
                int kx = CALC_X0 + (i % 4) * CALC_DX, ky = CALC_Y0 + (i / 4) * CALC_DY;
                if (x >= kx && x < kx + CALC_W && y >= ky && y < ky + CALC_H) {
                    S.calc_focus = (uint8_t)i;
                    dw_calc_key(&S.calc, calc_keys[i]);
                    break;
                }
            }
        } else if (ev == DW_EV_NEXT || ev == DW_EV_SWIPE_UP) {
            S.calc_focus = (uint8_t)((S.calc_focus + 1) % 16); /* buttons: 2 moves, hold 2 presses */
        } else if (ev == DW_EV_SWIPE_DOWN) {
            S.calc_focus = (uint8_t)((S.calc_focus + 15) % 16);
        } else if (ev == DW_EV_NEXT_LONG) {
            dw_calc_key(&S.calc, calc_keys[S.calc_focus]);
        }
        invalidate_all();
        break;
    case PAGE_PHOTOS:
        if (ev == DW_EV_SWIPE_LEFT || ev == DW_EV_NEXT || (ev == DW_EV_TAP && x > 250)) photo_step(1);
        else if (ev == DW_EV_SWIPE_RIGHT || (ev == DW_EV_TAP && x < 110)) photo_step(-1);
        else if (ev == DW_EV_TAP) { S.slideshow = !S.slideshow; S.slide_ms = S.now; }
        else if (ev == DW_EV_NEXT_LONG || ev == DW_EV_SWIPE_UP) {
            /* Photo becomes the watch face. */
            if (S.gallery.valid_mask >> S.photo_slot & 1) {
                S.store.settings.wallpaper = S.photo_slot;
                S.store.settings.face = DW_FACE_PHOTO;
            }
        }
        invalidate_all();
        break;
    case PAGE_SETTINGS: {
        int before = S.settings_row;
        if (ev == DW_EV_SWIPE_UP || ev == DW_EV_NEXT) S.settings_row = (uint8_t)((S.settings_row + 1) % SET_ROWS);
        else if (ev == DW_EV_SWIPE_DOWN) S.settings_row = (uint8_t)((S.settings_row + SET_ROWS - 1) % SET_ROWS);
        else if (ev == DW_EV_TAP && y >= SET_BTN_Y - 10 && y < SET_BTN_Y + SET_BTN_H + 10) settings_change(x < 180 ? -1 : 1);
        else if (ev == DW_EV_TAP && y >= 250) S.settings_row = (uint8_t)((S.settings_row + 1) % SET_ROWS);
        else if (ev == DW_EV_NEXT_LONG) settings_change(1);
        if (before != S.settings_row) S.reset_pending = 0;
        }
        invalidate_all();
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------ touch */
static void touch_cb(lv_event_t *e)
{
    lv_indev_t *indev = lv_indev_get_act();
    if (!indev) {
        return;
    }
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    if (lv_event_get_code(e) == LV_EVENT_PRESSED) {
        S.down = p;
        return;
    }
    if (dw_power_activity(&S.power, S.now)) {
        return; /* this touch only woke the display */
    }
    opene87_os_event(dw_gesture(p.x - S.down.x, p.y - S.down.y), S.down.x, S.down.y);
}

/* ------------------------------------------------------------------ services */
int opene87_os_owns_cmd(uint8_t cmd)
{
    return cmd >= DWP_HELLO && cmd <= DWP_PHOTO_DEL;
}

int opene87_os_rx(uint8_t cmd, const uint8_t *payload, uint16_t len)
{
    return dw_mbox_put(&mbox, cmd, payload, len) == 0 ? 0 : -1;
}

static void proto_send(uint8_t cmd, const uint8_t *payload, uint16_t len)
{
    opene87_port_send(cmd, payload, len);
}

static void update_time(void)
{
    S.utc = dw_wall_now(&S.wall, S.now);
    dw_localtime(S.utc, &S.store.settings.tz, &S.tm);
}

/* 2.2 tap-to-wake. The touch chip shares the LCD power rail (TCFG_LCD_TP_USE_SAME_PWR), so a
 * powered-down panel cannot see a tap. When the screen times out it first goes DARK: backlight
 * off, panel and touch still powered, so a tap wakes it. After DW_DARK_MS (or never while the
 * charger is in) the panel is powered down as before and only a button wakes it. */
#define DW_DARK_MS 30000u

static void apply_backlight(uint8_t pct)
{
    if (!pct && !S.screen_off && !S.dark && S.page != PAGE_SHUTDOWN) {
        game_pause();
        check_records();
        dw_store_flush(&S.store, S.now, 1);
        dw_hal_backlight(0);
        S.dark = 1;
        S.dark_ms = S.now;
        if (!(S.page == PAGE_TIMER && S.timer.fired)) {
            go(PAGE_CLOCK); /* wake up on the clock (panel still powered: rendering is safe) */
        }
        S.power.applied_pct = 0;
        return;
    }
    if (S.dark) {
        if (pct) {
            S.dark = 0;
            dw_hal_backlight(pct);
            S.power.applied_pct = pct;
            invalidate_all();
            return;
        }
        if (S.power.charging || S.now - S.dark_ms < DW_DARK_MS) {
            return; /* stay dark, touch still listening */
        }
        S.dark = 0;
        S.power.applied_pct = 0xFF; /* fall through: power the panel down now */
    }
    if (pct != S.power.applied_pct || (pct && S.screen_off)) {
        if (pct && S.screen_off) {
            dw_hal_display_sleep(0);
            S.screen_off = 0;
            invalidate_all();
        }
        if (!pct && !S.screen_off) {
            /* Going dark: pause games, persist, then power the panel down. */
            game_pause();
            check_records();
            dw_store_flush(&S.store, S.now, 1);
            dw_hal_display_sleep(1);
            S.screen_off = 1;
            if (S.page != PAGE_SHUTDOWN && !(S.page == PAGE_TIMER && S.timer.fired)) {
                go(PAGE_CLOCK); /* wake up on the clock */
            }
        } else if (pct) {
            dw_hal_backlight(pct);
        }
        S.power.applied_pct = pct;
    }
}

void opene87_os_start(void)
{
    memset(&S, 0, sizeof S);
    S.now = dw_hal_ms();
    dw_store_load(&S.store, S.now);
    S.power.brightness_idx = S.store.settings.brightness_idx;
    S.power.timeout_idx = S.store.settings.timeout_idx;
    dw_power_init(&S.power, S.now);
    dw_power_battery(&S.power, dw_hal_battery_percent(), dw_hal_charging());
    dw_wall_init(&S.wall, S.now);
    dw_timer_set(&S.timer, 5u * 60u * 1000u);
    dw_gallery_scan(&S.gallery);
    if (S.store.settings.wallpaper != 0xFF &&
        (S.store.settings.wallpaper >= DW_PHOTO_SLOTS || !(S.gallery.valid_mask >> S.store.settings.wallpaper & 1))) {
        S.store.settings.wallpaper = 0xFF;
    }
    dw_proto_init(&S.proto);
    S.proto.store = &S.store;
    S.proto.wall = &S.wall;
    S.proto.power = &S.power;
    S.proto.gallery = &S.gallery;
    S.proto.send = proto_send;
    S.proto.photo_locked = (uint8_t)!dw_hal_photo_writes_allowed();
    dw_hal_guard_info(&S.safe, &S.streak, &S.last_bc, &S.wd_resets);
    dw_link_init(&S.link);
    S.page = PAGE_CLOCK;
    S.last_sec = 0xFF;
    update_time();

    /* A drag must reach the panel as PRESSED/RELEASED, never start a screen scroll. */
    lv_obj_clear_flag(lv_scr_act(), LV_OBJ_FLAG_SCROLLABLE);
    panel = lv_obj_create(lv_scr_act());
    lv_obj_remove_style_all(panel);
    lv_obj_set_size(panel, 360, 360);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(panel, lv_color_hex(C_BG), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_add_event_cb(panel, render, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(panel, touch_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(panel, touch_cb, LV_EVENT_RELEASED, NULL);
    S.power.applied_pct = 0xFF;
    S.started = 1;
}

static void tick_pages(void)
{
    /* clock-type pages: redraw on second change */
    if (S.tm.sec != S.last_sec) {
        int min_changed = S.tm.min != S.last_min;
        S.last_sec = S.tm.sec;
        S.last_min = S.tm.min;
        if (S.page == PAGE_CLOCK) {
            if (S.store.settings.face != DW_FACE_PHOTO && !min_changed) {
                if (!(OPTIONS & HIDE_SECONDS)) tick_area(S.tm.sec); /* the newly lit tick only */
                invalidate(40, 290, 280, 24);  /* timer line */
            } else {
                invalidate_all();
            }
        } else if (S.page == PAGE_PHONE || S.page == PAGE_TIMER || (S.page == PAGE_SETTINGS && min_changed)) {
            invalidate_all();
        }
    }
    if (S.page == PAGE_STOPWATCH && S.sw.running) {
        invalidate(20, 140, 320, 60); /* centiseconds */
    }
    if (S.page == PAGE_TIMER && S.timer.fired) {
        static uint8_t phase;
        uint8_t p = (uint8_t)((S.now / 500) & 1);
        if (p != phase) {
            phase = p;
            invalidate_all(); /* flash at 1 Hz, not every loop */
        }
    }
    if (S.page == PAGE_GLIDE && S.glide.started && !S.glide.paused && !S.glide.over) {
        /* fixed 20 ms physics steps, at most five per loop, one redraw */
        int moved = 0, n = 0;
        while (S.now - S.glide_tick >= GLIDE_STEP_MS && n < 5) {
            moved |= dw_glide_step(&S.glide);
            S.glide_tick += GLIDE_STEP_MS;
            n++;
        }
        if (n == 5) S.glide_tick = S.now;
        if (S.glide.over) check_records();
        if (moved) invalidate(0, 0, 360, 360);
    }
    if (S.page == PAGE_ORBIT && !S.orbit.paused && !S.orbit.over &&
        S.now - S.game_tick >= dw_orbit_period_ms(&S.orbit)) {
        dw_orbit_play(&S.orbit, ORBIT_STEP);
        S.game_tick = S.now;
        check_records();
        invalidate(0, 20, 360, 320);
    }
    if (S.page == PAGE_SNAKE && !S.snake.paused && !S.snake.over &&
        S.now - S.game_tick >= dw_snake_period_ms(&S.snake)) {
        dw_snake_step(&S.snake);
        S.game_tick = S.now;
        check_records();
        invalidate_all();
    }
    if (S.page == PAGE_PHOTOS && S.slideshow && S.now - S.slide_ms >= S.store.settings.slideshow_s * 1000u) {
        photo_step(1);
        S.power.last_activity = S.now; /* slideshow keeps the screen on */
        invalidate_all();
    }
    if (S.page == PAGE_PHONE) {
        int conn = S.link.state == DW_LINK_CONNECTED;
        if (conn) {
            S.phone_seen = 1;
            S.phone_since = S.now;
        }
        if (!S.recovery && (S.now - S.phone_since > PHONE_IDLE_MS ||
                            S.now - S.phone_traffic > PHONE_MAX_MS)) {
            go(PAGE_CLOCK); /* radio off again */
        }
    }
}

/* TEST-004.5 audit A1: the panel is powered off while screen_off (LCD_POWER_DOWN_EN), so no
 * frame may be flushed to it: the badge reference skips LVGL while locked for the same reason.
 * Invalidations made meanwhile are redrawn by invalidate_all() on wake. */
int opene87_os_render_allowed(void)
{
    return !S.screen_off && !S.shutdown_saved;
}

uint32_t opene87_os_service(void)
{
    if (!S.started) {
        return 10;
    }
    S.now = dw_hal_ms();
    dw_hal_wdt_kick();
    dw_hal_breadcrumb(DW_BC_SERVICE);

    /* phone request from the BLE task */
    uint8_t mcmd;
    const uint8_t *mdata;
    uint16_t mlen;
    if (dw_mbox_get(&mbox, &mcmd, &mdata, &mlen)) {
        dw_hal_breadcrumb(DW_BC_PROTO);
        S.proto.status_flags = (uint8_t)((S.safe ? DWP_FLAG_SAFE_MODE : 0) |
                                         (dw_hal_bt_defer_state() == DW_DEFER_WAITING ? DWP_FLAG_BT_DEFERRED : 0));
        S.proto.last_bc = S.last_bc;
        dw_proto_handle(&S.proto, mcmd, mdata, mlen, S.now);
        dw_mbox_release(&mbox); /* only after the handler is done with mdata */
        dw_hal_breadcrumb(DW_BC_SERVICE);
        if (S.proto.changed) {
            if (S.proto.changed & DWP_CHANGED_TIME) {
                S.last_sync_utc = dw_wall_now(&S.wall, S.now);
            }
            S.proto.changed = 0;
            S.phone_since = S.now;
            invalidate_all();
        }
        S.phone_traffic = S.now;
    }

    /* Bluetooth: one non-blocking step; a command is only queued to another task. */
    {
        int bcmd = dw_link_step(&S.link, S.now, dw_hal_ble_stack_ready(), dw_hal_ble_advertising(),
                                dw_hal_ble_connected());
        if (bcmd != DW_LINK_CMD_NONE) {
            dw_hal_breadcrumb(DW_BC_BLE_CMD);
            if (dw_hal_ble_request(bcmd == DW_LINK_CMD_ON) != 0) {
                dw_link_cmd_failed(&S.link, S.now);
            }
            dw_hal_breadcrumb(DW_BC_SERVICE);
        }
    }

    /* once per second: RTC re-read and battery */
    if (S.now - S.last_battery_ms >= 1000u) {
        S.last_battery_ms = S.now;
        dw_wall_refresh(&S.wall, S.now);
        dw_power_battery(&S.power, dw_hal_battery_percent(), dw_hal_charging());
        if (S.power.charging && !S.was_charging) {
            /* 2.2: charger plugged in -> light up and show a short banner with the percentage */
            dw_power_activity(&S.power, S.now);
            S.chg_banner_ms = S.now ? S.now : 1;
            invalidate_all();
        }
        S.was_charging = S.power.charging;
    }
    if (S.chg_banner_ms && S.now - S.chg_banner_ms >= DW_CHG_BANNER_MS) {
        S.chg_banner_ms = 0;
        invalidate_all();
    }
    update_time();

    /* buttons work also while the screen is off */
    uint8_t raw = dw_hal_buttons();
    int ev = dw_buttons_poll(&S.buttons, raw, S.now);
    if (raw == 3) {
        if (!S.both_since) {
            S.both_since = S.now ? S.now : 1;
        } else if (!S.recovery && S.now - S.both_since >= RECOVERY_HOLD_MS) {
            dw_power_activity(&S.power, S.now);
            if (S.page != PAGE_PHONE) {
                go(PAGE_PHONE);
            }
            S.recovery = 1;
            dw_hal_bt_force_start(); /* charge-only boot: start BT sooner (voltage still checked) */
            invalidate_all();
        }
        ev = DW_EV_NONE; /* a two-button hold never navigates */
    } else {
        S.both_since = 0;
    }
    if (ev != DW_EV_NONE) {
        int woke = dw_power_activity(&S.power, S.now);
        if (!woke) {
            opene87_os_event(ev, 180, 180);
        }
    }

    /* countdown timer fires even when another page is shown or the screen is off */
    if (dw_timer_poll(&S.timer, S.now)) {
        go(PAGE_TIMER);
        dw_power_activity(&S.power, S.now);
        S.flash_ms = S.now;
    }
    if (S.timer.fired && S.now - S.flash_ms > 60000u) {
        S.timer.fired = 0; /* stop flashing after a minute */
    }

    /* The phone link and a ringing timer keep the display on. */
    S.power.keep_awake = (uint8_t)(S.page == PAGE_PHONE || S.timer.fired);
    uint8_t pct = dw_power_step(&S.power, S.now);
    if (S.power.state == DW_PWR_SHUTDOWN) {
        if (S.page != PAGE_SHUTDOWN) {
            go(PAGE_SHUTDOWN);
            dw_store_flush(&S.store, S.now, 1);
        }
        if (!pct && !S.shutdown_saved) {
            S.shutdown_saved = 1;
            dw_store_flush(&S.store, S.now, 1);
            dw_hal_display_sleep(1);
            dw_hal_power_off();
        }
        if (pct) {
            dw_hal_backlight(pct);
        }
        return 30;
    }
    apply_backlight(pct);
    if (S.screen_off || S.dark) { /* dark: nothing visible to update, touch still read by LVGL */
        dw_store_flush(&S.store, S.now, 0);
        return 30;
    }
    tick_pages();
    dw_store_flush(&S.store, S.now, 0);
    return 10;
}

#ifdef HOST
int sky_games_open(void) { return menu_games(); }
int sky_menu_focus(void) { return S.menu_focus; }
int sky_options(void) { return OPTIONS; }
int sky_confirming(void) { return S.reset_pending; }
uint8_t opene87_test_page(void) { return S.page; }
const dw_glide *opene87_os_state_glide(void) { return &S.glide; }
const dw_xo *opene87_os_state_xo(void) { return &S.xo; }
const dw_calc *opene87_os_state_calc(void) { return &S.calc; }
const dw_link *opene87_os_state_link(void) { return &S.link; }
const dw_mbox *opene87_os_state_mbox(void) { return &mbox; }
void opene87_os_set_photo_lock(int locked) { S.proto.photo_locked = (uint8_t)(locked != 0); }
int opene87_os_photo_locked(void) { return S.proto.photo_locked; }
#endif
