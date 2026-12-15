/* Host tests for the portable core. Build: tests/run.sh */
#include "../firmware/core/dw_clock.h"
#include "../firmware/core/dw_games.h"
#include "../firmware/core/dw_input.h"
#include "../firmware/core/dw_photo.h"
#include "../firmware/core/dw_power.h"
#include "../firmware/core/dw_proto.h"
#include "../firmware/core/dw_store.h"
#include "../firmware/core/dw_time.h"
#include "../firmware/port/dw_port_host.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks;
#define CHECK(x) do { assert(x); checks++; } while (0)

static uint32_t utc_of(int y, int mo, int d, int h, int mi, int s)
{
    dw_tm t = {(uint16_t)y, (uint8_t)mo, (uint8_t)d, (uint8_t)h, (uint8_t)mi, (uint8_t)s, 0, 0};
    return dw_mktime_utc(&t);
}

static void test_time(void)
{
    CHECK(dw_days_from_civil(1970, 1, 1) == 0);
    CHECK(dw_days_from_civil(2000, 3, 1) == 11017);
    /* round trip every day 1970..2105 */
    for (int32_t d = 0; d < 49710; d++) {
        int y; unsigned m, dd;
        dw_civil_from_days(d, &y, &m, &dd);
        CHECK(dw_days_from_civil(y, m, dd) == d);
    }
    CHECK(dw_weekday(dw_days_from_civil(2026, 12, 12)) == 5); /* Saturday */
    CHECK(dw_weekday(0) == 3);                                /* Thursday */
    CHECK(utc_of(2026, 12, 12, 21, 38, 39) == 1797111519u);
    CHECK(utc_of(2026, 2, 29, 0, 0, 0) == 0);    /* not a leap year */
    CHECK(utc_of(2028, 2, 29, 0, 0, 0) != 0);
    CHECK(utc_of(2026, 13, 1, 0, 0, 0) == 0);

    dw_tz bru = {60, DW_DST_EU}, kyiv = {120, DW_DST_EU}, ny = {-300, DW_DST_US}, utc = {0, DW_DST_NONE};
    dw_tm t;
    /* EU 2026: DST from 29 Mar 01:00 UTC to 25 Oct 01:00 UTC */
    dw_localtime(utc_of(2026, 3, 29, 0, 59, 59), &bru, &t);
    CHECK(t.hour == 1 && t.min == 59 && !t.dst);
    dw_localtime(utc_of(2026, 3, 29, 1, 0, 0), &bru, &t);
    CHECK(t.hour == 3 && t.dst);
    dw_localtime(utc_of(2026, 10, 25, 0, 59, 59), &bru, &t);
    CHECK(t.hour == 2 && t.min == 59 && t.dst);
    dw_localtime(utc_of(2026, 10, 25, 1, 0, 0), &bru, &t);
    CHECK(t.hour == 2 && t.min == 0 && !t.dst);
    dw_localtime(utc_of(2026, 7, 1, 12, 0, 0), &kyiv, &t);
    CHECK(t.hour == 15);
    dw_localtime(utc_of(2026, 12, 12, 21, 38, 39), &bru, &t);
    CHECK(t.hour == 22 && t.min == 38 && t.wday == 5 && t.day == 12 && t.month == 12);
    /* US 2026: 8 Mar 02:00 EST (07:00 UTC) .. 1 Nov 02:00 EDT (06:00 UTC) */
    dw_localtime(utc_of(2026, 3, 8, 6, 59, 59), &ny, &t);
    CHECK(t.hour == 1 && !t.dst);
    dw_localtime(utc_of(2026, 3, 8, 7, 0, 0), &ny, &t);
    CHECK(t.hour == 3 && t.dst);
    dw_localtime(utc_of(2026, 11, 1, 5, 59, 59), &ny, &t);
    CHECK(t.hour == 1 && t.dst);
    dw_localtime(utc_of(2026, 11, 1, 6, 0, 0), &ny, &t);
    CHECK(t.hour == 1 && !t.dst);
    dw_localtime(utc_of(2027, 1, 1, 0, 0, 0), &utc, &t);
    CHECK(t.year == 2027 && t.hour == 0 && t.wday == 4);
    /* local -> utc round trip across a year in 1 h steps, both rules */
    const dw_tz *zones[] = {&bru, &ny, &utc, &kyiv};
    for (int z = 0; z < 4; z++) {
        for (uint32_t u = utc_of(2026, 1, 1, 0, 0, 0); u < utc_of(2027, 1, 1, 0, 0, 0); u += 3600) {
            dw_localtime(u, zones[z], &t);
            uint32_t back = dw_local_to_utc(&t, zones[z]);
            /* the repeated autumn hour is ambiguous: either instant is accepted */
            CHECK(back == u || back + 3600 == u || back == u + 3600);
            if (!(t.month == 10 || t.month == 11)) {
                CHECK(back == u);
            }
        }
    }
    CHECK(dw_zone_find(&bru) == 0 && dw_zone_find(&kyiv) == 1);
    dw_tz bad = {900, 0};
    CHECK(!dw_tz_valid(&bad));
    puts("PASS time: civil 1970-2105, weekday, EU/US DST edges, zones, local<->UTC");
}

static void test_clock(void)
{
    dw_stopwatch sw;
    dw_sw_reset(&sw);
    dw_sw_toggle(&sw, 1000);
    CHECK(dw_sw_elapsed(&sw, 2500) == 1500);
    dw_sw_lap(&sw, 3000);
    CHECK(sw.lap == 2000);
    dw_sw_toggle(&sw, 4000);
    CHECK(dw_sw_elapsed(&sw, 9000) == 3000);
    dw_sw_toggle(&sw, 0xFFFFFF00u); /* across the 32-bit wrap */
    CHECK(dw_sw_elapsed(&sw, 0x00000100u) == 3000 + 0x200);

    dw_timer t;
    dw_timer_set(&t, 3000);
    dw_timer_toggle(&t, 100);
    CHECK(!dw_timer_poll(&t, 3099) && dw_timer_left(&t, 1100) == 2000);
    dw_timer_toggle(&t, 1100); /* pause with 2 s left */
    CHECK(!t.running && t.remaining == 2000);
    dw_timer_add(&t, 60000);
    CHECK(t.remaining == 62000);
    dw_timer_add(&t, -100000);
    CHECK(t.remaining == 0);
    dw_timer_set(&t, 2000);
    dw_timer_toggle(&t, 0xFFFFFC00u);
    CHECK(!dw_timer_poll(&t, 0x00000300u));
    CHECK(dw_timer_poll(&t, 0x00000400u) && t.fired && !dw_timer_poll(&t, 0x500));
    dw_timer_set(&t, 1u << 31);
    CHECK(t.duration == DW_TIMER_MAX_MS);

    host_sim_reset();
    dw_wallclock w;
    sim.ms = 5000;
    sim.rtc_set_ms = 5000;
    dw_wall_init(&w, sim.ms);
    CHECK(w.valid && w.from_rtc && dw_wall_now(&w, sim.ms) == sim.rtc_utc);
    sim.ms += 61500;
    CHECK(dw_wall_now(&w, sim.ms) == sim.rtc_utc + 61);
    /* RTC fails: software clock continues */
    sim.rtc_ok = 0;
    dw_wall_refresh(&w, sim.ms);
    sim.ms += 10000;
    CHECK(dw_wall_now(&w, sim.ms) == sim.rtc_utc + 71 && !w.from_rtc);
    /* sync from phone writes the RTC */
    dw_wall_set(&w, 1800000000u, sim.ms);
    CHECK(sim.rtc_writes == 1 && dw_wall_now(&w, sim.ms + 999) == 1800000000u);
    /* invalid RTC at cold boot */
    host_sim_reset();
    sim.rtc_utc = 1000;
    dw_wall_init(&w, 0);
    CHECK(!w.valid && dw_wall_now(&w, 2000) == DW_TIME_MIN_VALID + 2);
    /* 30 simulated days without ms wrap problems */
    host_sim_reset();
    dw_wall_init(&w, 0);
    for (uint32_t i = 1; i <= 30 * 24; i++) {
        sim.ms = i * 3600000u;
        dw_wall_refresh(&w, sim.ms);
        CHECK(dw_wall_now(&w, sim.ms) == sim.rtc_utc + i * 3600u);
    }
    puts("PASS clock: stopwatch, lap, timer pause/add/expiry, ms wrap, RTC fallback, sync, 30 days");
}

static void test_power(void)
{
    dw_power p;
    memset(&p, 0, sizeof p);
    p.brightness_idx = 4;
    p.timeout_idx = 0; /* 10 s */
    dw_power_init(&p, 0);
    dw_power_battery(&p, 80, 0);
    CHECK(dw_power_step(&p, 1000) == 100);
    CHECK(dw_power_step(&p, 5000) == 33 && p.state == DW_PWR_DIM);
    CHECK(dw_power_step(&p, 10000) == 0 && p.state == DW_PWR_OFF);
    CHECK(dw_power_activity(&p, 11000) == 1); /* woke */
    CHECK(dw_power_step(&p, 11001) == 100 && dw_power_activity(&p, 11002) == 0);
    p.keep_awake = 1;
    CHECK(dw_power_step(&p, 100000) == 100);
    p.keep_awake = 0;
    /* low battery: brightness capped at 30, hysteresis */
    for (int i = 0; i < 20; i++) dw_power_battery(&p, 12, 0);
    CHECK(p.low && dw_power_step(&p, 100001) == 0);
    dw_power_activity(&p, 100002);
    CHECK(dw_power_step(&p, 100003) == 30);
    for (int i = 0; i < 20; i++) dw_power_battery(&p, 17, 0);
    CHECK(p.low); /* still low between 15 and 20 */
    dw_power_battery(&p, 17, 1);
    CHECK(!p.low);
    /* single brown-out sample must not shut down */
    dw_power_init(&p, 0);
    dw_power_battery(&p, 50, 0);
    dw_power_battery(&p, 0, 0);
    CHECK(p.critical_count == 0 && dw_power_step(&p, 10) != 0);
    for (int i = 0; i < 40; i++) dw_power_battery(&p, 2, 0);
    CHECK(p.critical_count >= 3);
    dw_power_step(&p, 1000);
    CHECK(p.state == DW_PWR_SHUTDOWN && dw_power_step(&p, 2000) == 20 && dw_power_step(&p, 4001) == 0);
    /* charging never shuts down */
    dw_power_init(&p, 0);
    for (int i = 0; i < 40; i++) dw_power_battery(&p, 1, 1);
    dw_power_step(&p, 10);
    CHECK(p.state != DW_PWR_SHUTDOWN);
    dw_power_battery(&p, 255, 0); /* unknown reading keeps estimate */
    CHECK(p.battery <= 100);
    puts("PASS power: dim, off, wake swallow, keep-awake, low cap + hysteresis, brown-out filter, shutdown, charging");
}

static void test_store(void)
{
    host_sim_reset();
    dw_store s;
    dw_store_load(&s, 0);
    CHECK(s.settings.brightness_idx == 2 && s.settings.wallpaper == 0xFF && s.settings.tz.offset_min == 60);
    CHECK(dw_store_flush(&s, 0, 0) == 0 && sim.store_writes == 0); /* nothing changed */
    s.settings.face = DW_FACE_ANALOG;
    CHECK(dw_store_flush(&s, 1, 0) == 1);
    s.settings.face = DW_FACE_DIGITAL;
    CHECK(dw_store_flush(&s, 2, 0) == 0); /* rate limited */
    CHECK(dw_store_flush(&s, 3, 1) == 1); /* forced (sleep) */
    /* 10 000 score updates in one session -> writes only when forced or interval */
    uint32_t writes = sim.store_writes;
    for (uint32_t i = 0; i < 10000; i++) {
        dw_store_score(&s.records.orbit, i);
        dw_store_flush(&s, 10 + i * 10, 0); /* 100 s of play */
    }
    uint32_t loop_writes = sim.store_writes - writes;
    CHECK(loop_writes <= 1);
    CHECK(dw_store_score(&s.records.orbit, 5) == 0 && dw_store_score(&s.records.orbit, 20000) == 1);
    dw_store_flush(&s, 200000, 1);
    dw_store r;
    dw_store_load(&r, 0);
    CHECK(r.records.orbit == 20000 && r.settings.face == DW_FACE_DIGITAL);
    /* corruption -> defaults */
    sim.store[0][3] ^= 0x55;
    dw_store_load(&r, 0);
    CHECK(r.settings.face == DW_FACE_DIGITAL && r.settings.brightness_idx == 2 && r.records.orbit == 20000);
    sim.store_len[1] = 3;
    dw_store_load(&r, 0);
    CHECK(r.records.orbit == 0);
    CHECK(dw_crc16("123456789", 9, 0xFFFF) == 0x29B1);
    printf("PASS store: defaults, dirty check, 10-min rate limit, forced flush, CRC-16, corruption fallback (%u writes for 10000 score updates)\n",
           (unsigned)loop_writes);
}

static void test_orbit(void)
{
    /* Codex TEST-002.2 test suite, ported to the struct API */
    dw_orbit g;
    for (int i = 0; i < 7; i++) {
        dw_orbit_restart(&g, 1);
        g.shape = dw_orbit_masks[i];
        g.x = 3;
        for (int j = 0; j < 4; j++) {
            dw_orbit_play(&g, ORBIT_TURN);
            CHECK(dw_orbit_fits(&g, g.x, 0, g.shape));
        }
        CHECK(g.shape == dw_orbit_masks[i]);
    }
    dw_orbit_restart(&g, 1);
    g.shape = 7; g.x = 0;
    dw_orbit_play(&g, ORBIT_LEFT);
    CHECK(!g.x);
    dw_orbit_play(&g, ORBIT_TURN);
    g.x = 7;
    dw_orbit_play(&g, ORBIT_TURN);
    CHECK(g.x == 5 && g.shape == 7);
    dw_orbit_play(&g, ORBIT_RIGHT);
    CHECK(g.x == 5);
    dw_orbit_play(&g, ORBIT_PAUSE);
    dw_orbit_play(&g, ORBIT_STEP);
    dw_orbit_play(&g, ORBIT_DROP);
    CHECK(!g.y && !g.score);
    dw_orbit_play(&g, ORBIT_PAUSE);
    g.x = 0; g.shape = 51;
    memset(g.cells[11] + 2, 1, 6);
    memset(g.cells[12] + 2, 1, 6);
    dw_orbit_play(&g, ORBIT_DROP);
    CHECK(g.score == 401 && dw_orbit_period_ms(&g) == 587 && g.lines == 2);
    g.score = 4000;
    CHECK(dw_orbit_period_ms(&g) == 150);
    for (int i = 0; i < 30 && !g.over; i++) dw_orbit_play(&g, ORBIT_DROP);
    CHECK(g.over);
    dw_orbit_play(&g, ORBIT_RESET);
    CHECK(!g.over && !g.score);
    uint32_t r = 401;
    for (int i = 0; i < 100000; i++) {
        r = 1664525u * r + 1013904223u;
        dw_orbit_play(&g, g.over ? ORBIT_RESET : (enum dw_orbit_action)((r >> 16) % 5));
        CHECK(g.over || dw_orbit_fits(&g, g.x, g.y, g.shape));
        CHECK(dw_orbit_ghost_y(&g) >= g.y);
        CHECK(g.next_color >= 1 && g.next_color <= 7);
        for (int y = 0; y < ORBIT_H; y++)
            for (int x = 0; x < ORBIT_W; x++) CHECK(g.cells[y][x] <= 7);
    }
    puts("PASS orbit: Codex suite (7x4 rotations, walls, kick, pause, 2 lines, speed, game over) + ghost/next, 100000 actions");
}

static void test_snake(void)
{
    dw_snake g;
    dw_snake_restart(&g, 7);
    CHECK(g.len == 3 && dw_snake_head(&g) == SNAKE_N / 2 * SNAKE_N + 4 && !dw_snake_at(&g, g.food));
    dw_snake_turn(&g, DIR_LEFT); /* reverse ignored */
    CHECK(g.pending_dir == DIR_RIGHT);
    dw_snake_turn(&g, DIR_UP);
    dw_snake_turn(&g, DIR_LEFT); /* would reverse relative to travelled RIGHT? no: LEFT is reverse of RIGHT */
    CHECK(g.pending_dir == DIR_UP);
    /* wall */
    dw_snake_restart(&g, 7);
    g.food = 0;
    for (int i = 0; i < 20 && !g.over; i++) dw_snake_step(&g);
    CHECK(g.over && !g.won);
    /* eating grows and scores */
    dw_snake_restart(&g, 7);
    g.food = (uint8_t)(dw_snake_head(&g) + 1);
    dw_snake_step(&g);
    CHECK(g.len == 4 && g.score == 10 && !dw_snake_at(&g, g.food));
    /* following its own tail is legal */
    dw_snake_restart(&g, 9);
    g.food = 0;
    uint8_t dirs[] = {DIR_DOWN, DIR_LEFT, DIR_UP};
    for (int i = 0; i < 3; i++) { dw_snake_turn(&g, dirs[i]); dw_snake_step(&g); }
    CHECK(!g.over);
    /* random play: invariants hold */
    uint32_t r = 3;
    for (int i = 0; i < 100000; i++) {
        if (g.over) dw_snake_restart(&g, r);
        r = r * 1664525u + 1013904223u;
        if ((r >> 20) % 3 == 0) dw_snake_turn_relative(&g, (r >> 10) & 1);
        dw_snake_step(&g);
        unsigned bits = 0;
        for (unsigned c = 0; c < SNAKE_MAX; c++) bits += (unsigned)dw_snake_at(&g, (uint8_t)c);
        CHECK(bits == g.len);
        CHECK(g.over || g.food == 0xFF || !dw_snake_at(&g, g.food));
    }
    /* filling the board wins */
    dw_snake_restart(&g, 1);
    g.len = SNAKE_MAX - 1;
    memset(g.occupied, 0xFF, sizeof g.occupied);
    g.occupied[0] &= 0xFE;
    for (unsigned i = 0; i < SNAKE_MAX - 1; i++) g.body[i] = (uint8_t)(i + 1);
    g.tail = 0;
    g.food = 0;
    /* head at cell 143 (bottom-right); put food next to head instead to test win path */
    g.body[g.len - 1] = 1; g.body[0] = 143;
    g.dir = g.pending_dir = DIR_LEFT;
    dw_snake_step(&g);
    CHECK(g.won && g.over && g.len == SNAKE_MAX);
    puts("PASS snake: reverse guard, wall, grow, tail follow, 100000 random steps, win on full board");
}

static void test_2048(void)
{
    dw_2048 g;
    dw_2048_restart(&g, 5);
    unsigned n = 0;
    for (int i = 0; i < 16; i++) n += !!g.t[i / 4][i % 4];
    CHECK(n == 2);
    memset(g.t, 0, sizeof g.t);
    g.t[0][0] = g.t[0][1] = g.t[0][2] = g.t[0][3] = 1; /* 2,2,2,2 */
    g.score = 0;
    CHECK(dw_2048_move(&g, DIR_LEFT));
    CHECK(g.t[0][0] == 2 && g.t[0][1] == 2 && g.t[0][2] == 0 && g.t[0][3] == 0 && g.score == 8);
    memset(g.t, 0, sizeof g.t);
    g.t[1][0] = 2; g.t[1][1] = 1; g.t[1][2] = 1; /* 4,2,2 -> right: 0,0,4,4 */
    CHECK(dw_2048_move(&g, DIR_RIGHT) && g.t[1][3] == 2 && g.t[1][2] == 2);
    /* no move -> no new tile */
    memset(g.t, 0, sizeof g.t);
    g.t[0][0] = 3;
    CHECK(!dw_2048_move(&g, DIR_LEFT) && !dw_2048_move(&g, DIR_UP));
    CHECK(dw_2048_move(&g, DIR_DOWN) && g.t[3][0] == 3);
    /* game over detection */
    static const uint8_t full[16] = {1, 2, 1, 2, 2, 1, 2, 1, 1, 2, 1, 2, 2, 1, 2, 1};
    memcpy(g.t, full, 16);
    CHECK(!dw_2048_can_move(&g));
    /* win */
    memset(g.t, 0, sizeof g.t);
    g.t[0][0] = g.t[0][1] = 10;
    g.over = 0;
    dw_2048_move(&g, DIR_LEFT);
    CHECK(g.won && g.best == 11);
    uint32_t r = 9;
    dw_2048_restart(&g, 1);
    for (int i = 0; i < 100000; i++) {
        if (g.over) dw_2048_restart(&g, r);
        r = r * 1664525u + 1013904223u;
        dw_2048_move(&g, (uint8_t)((r >> 16) & 3));
        for (int k = 0; k < 16; k++) CHECK(g.t[k / 4][k % 4] <= 17);
        CHECK(g.over == !dw_2048_can_move(&g) || !g.over);
    }
    puts("PASS 2048: 2222->44, merge once, no-move no-tile, game over, win, 100000 random moves");
}

static void test_input(void)
{
    dw_buttons b;
    memset(&b, 0, sizeof b);
    CHECK(dw_buttons_poll(&b, 1, 0) == DW_EV_NONE);
    CHECK(dw_buttons_poll(&b, 0, 100) == DW_EV_BACK);
    CHECK(dw_buttons_poll(&b, 2, 200) == DW_EV_NONE);
    CHECK(dw_buttons_poll(&b, 2, 999) == DW_EV_NONE);
    CHECK(dw_buttons_poll(&b, 2, 1000) == DW_EV_NEXT_LONG);
    CHECK(dw_buttons_poll(&b, 2, 3000) == DW_EV_NONE);
    CHECK(dw_buttons_poll(&b, 0, 3100) == DW_EV_NONE); /* no short after long */
    CHECK(dw_buttons_poll(&b, 3, 4000) == DW_EV_NONE);
    CHECK(dw_buttons_poll(&b, 0, 4100) == DW_EV_BACK);
    CHECK(dw_buttons_poll(&b, 0, 4110) == DW_EV_NEXT);
    CHECK(dw_gesture(5, -10) == DW_EV_TAP && dw_gesture(-50, 10) == DW_EV_SWIPE_LEFT);
    CHECK(dw_gesture(10, 60) == DW_EV_SWIPE_DOWN && dw_gesture(40, -45) == DW_EV_SWIPE_UP);
    puts("PASS input: short, long while held, no short after long, two buttons, gestures");
}

uint32_t make_blob(uint8_t *buf, unsigned D, unsigned scale, uint16_t seed);

static void test_photo(void)
{
    CHECK(dw_crc32("123456789", 9, 0) == 0xCBF43926u);
    uint32_t full = dw_photo_payload_len(360), half = dw_photo_payload_len(180);
    printf("  photo payload D=360: %u bytes (square 259200), D=180: %u bytes\n", (unsigned)full, (unsigned)half);
    CHECK(full + DW_PHOTO_HDR <= DW_PHOTO_SLOT_SIZE && full < 259200);
    /* geometry: symmetric, inside test exact */
    for (unsigned D = 180; D <= 360; D += 180) {
        for (unsigned y = 0; y < D; y++) {
            unsigned x0 = dw_photo_x0(D, y);
            CHECK(x0 == dw_photo_x0(D, D - 1 - y));
            long dy = 2L * y + 1 - D, dx = 2L * x0 + 1 - D;
            CHECK(dx * dx + dy * dy <= (long)D * D);
            if (x0) { long dx2 = 2L * (x0 - 1) + 1 - D; CHECK(dx2 * dx2 + dy * dy > (long)D * D); }
        }
    }
    /* slots do not overlap and stay inside the research map's free span */
    for (int i = 0; i < DW_PHOTO_SLOTS; i++) {
        CHECK(dw_photo_slot_addr[i] % 0x1000 == 0 && dw_photo_slot_addr[i] >= 0x27E000u);
        CHECK(dw_photo_slot_addr[i] + DW_PHOTO_SLOT_SIZE <= 0x33E000u);
        CHECK(!(dw_photo_slot_addr[i] < 0x30B000u && dw_photo_slot_addr[i] + DW_PHOTO_SLOT_SIZE > 0x300000u));
        for (int j = i + 1; j < DW_PHOTO_SLOTS; j++)
            CHECK(dw_photo_slot_addr[i] + DW_PHOTO_SLOT_SIZE <= dw_photo_slot_addr[j]);
    }
    /* read rows back from a slot written directly into the simulated flash */
    host_sim_reset();
    static uint8_t blob[DW_PHOTO_SLOT_SIZE];
    uint32_t n = make_blob(blob, 180, 2, 100);
    memcpy(sim.flash + dw_photo_slot_addr[1], blob, n);
    dw_gallery g;
    dw_gallery_scan(&g);
    CHECK(g.valid_mask == 2 && dw_gallery_count(&g) == 1 && dw_gallery_next(&g, 1, 1) == 1);
    uint16_t row[360];
    CHECK(dw_gallery_read_row(&g, 1, 41, row, 0xBEEF) == 0); /* source row 20 */
    unsigned x0 = dw_photo_x0(180, 20);
    CHECK(x0 > 0 && row[0] == 0xBEEF && row[2 * x0 - 1] == 0xBEEF);
    CHECK(row[2 * x0] == (uint16_t)(100 + 20 * 7 + x0 * 3) && row[2 * x0 + 1] == row[2 * x0]);
    CHECK(row[359 - 2 * x0] == (uint16_t)(100 + 20 * 7 + (179 - x0) * 3) && row[360 - 2 * x0] == 0xBEEF);
    CHECK(dw_gallery_read_row(&g, 0, 10, row, 0) == -1);
    puts("PASS photo: CRC-32, circle geometry exact, slot map, scale-2 row read");
}

static uint8_t last_st(void) { return sim.tx[0]; }

static void send(dw_proto *p, uint8_t cmd, const uint8_t *a, uint16_t len)
{
    dw_proto_handle(p, cmd, a, len, sim.ms);
}

static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static int upload(dw_proto *p, uint8_t slot, const uint8_t *blob, uint32_t len, uint32_t crc, uint32_t stop_at)
{
    uint8_t a[9 + DWP_MAX_CHUNK];
    a[0] = slot; wr32(a + 1, len); wr32(a + 5, crc);
    send(p, DWP_PHOTO_BEGIN, a, 9);
    if (last_st()) return -last_st();
    for (uint32_t off = 0; off < len && off < stop_at; off += DWP_MAX_CHUNK) {
        uint32_t k = len - off < DWP_MAX_CHUNK ? len - off : DWP_MAX_CHUNK;
        a[0] = slot; wr32(a + 1, off); memcpy(a + 5, blob + off, k);
        send(p, DWP_PHOTO_DATA, a, (uint16_t)(5 + k));
        if (last_st()) return -100 - last_st();
    }
    if (stop_at < len) return 1;
    send(p, DWP_PHOTO_END, &slot, 1);
    return last_st();
}

static void test_proto(void)
{
    host_sim_reset();
    dw_store st; dw_wallclock wall; dw_power pw; dw_gallery gal; dw_proto p;
    dw_store_load(&st, 0);
    memset(&pw, 0, sizeof pw);
    dw_power_init(&pw, 0);
    dw_wall_init(&wall, 0);
    dw_gallery_scan(&gal);
    dw_proto_init(&p);
    CHECK(p.photo_locked == 1); /* safe default */
    p.photo_locked = 0;      /* this test covers the unlocked protocol */
    p.store = &st; p.wall = &wall; p.power = &pw; p.gallery = &gal; p.send = opene87_port_send;

    CHECK(!dw_proto_handle(&p, 0x60, NULL, 0, 0) && !dw_proto_handle(&p, 0xFF, NULL, 0, 0));
    send(&p, DWP_HELLO, NULL, 0);
    CHECK(sim.tx_cmd == 0xF8 && sim.tx_len == DWP_HELLO_LEN && sim.tx[0] == DWP_VERSION && sim.tx[6] == DW_PHOTO_SLOTS);
    /* time sync: 2026-12-12 21:38:39 UTC, Kyiv */
    uint8_t t[7];
    wr32(t, 1797111519u); t[4] = 120; t[5] = 0; t[6] = DW_DST_EU;
    send(&p, DWP_SET_TIME, t, 7);
    CHECK(sim.tx_cmd == 0xF9 && last_st() == DWP_OK && sim.rtc_utc == 1797111519u);
    CHECK(st.settings.tz.offset_min == 120 && (p.changed & DWP_CHANGED_TIME));
    wr32(t, 5); send(&p, DWP_SET_TIME, t, 7);
    CHECK(last_st() == DWP_E_ARGS);
    send(&p, DWP_SET_TIME, t, 6);
    CHECK(last_st() == DWP_E_ARGS);
    /* settings */
    uint8_t s[6] = {4, 3, DW_FACE_ANALOG, 0xFF, 1, 10};
    send(&p, DWP_SETTINGS, s, 6);
    CHECK(last_st() == DWP_OK && st.settings.brightness_idx == 4 && pw.timeout_idx == 3 && st.settings.hour12);
    s[3] = 1; send(&p, DWP_SETTINGS, s, 6);
    CHECK(last_st() == DWP_E_SLOT); /* empty slot cannot be wallpaper */
    s[3] = 0xFF; s[0] = 9; send(&p, DWP_SETTINGS, s, 6);
    CHECK(last_st() == DWP_E_ARGS);

    /* full-resolution upload */
    static uint8_t blob[DW_PHOTO_SLOT_SIZE];
    uint32_t len = make_blob(blob, 360, 1, 7);
    uint32_t crc = dw_crc32(blob, len, 0);
    CHECK(upload(&p, 0, blob, len, crc, len) == DWP_OK);
    CHECK(gal.valid_mask == 1 && sim.write_without_erase == 0);
    CHECK(!memcmp(sim.flash + dw_photo_slot_addr[0], blob, len));
    CHECK(sim.erases == (len + 0xFFF) / 0x1000);
    /* region outside the slot untouched */
    for (uint32_t a = dw_photo_slot_addr[0] + DW_PHOTO_SLOT_SIZE; a < dw_photo_slot_addr[1]; a++) CHECK(sim.flash[a] == 0xFF);
    dw_gallery g2; dw_gallery_scan(&g2);
    CHECK(g2.valid_mask == 1);

    /* wrong CRC -> slot stays invalid, header never written */
    uint32_t len2 = make_blob(blob, 180, 2, 9);
    CHECK(upload(&p, 2, blob, len2, crc ^ 1, len2) == DWP_E_CRC);
    CHECK(!(gal.valid_mask & 4));
    dw_gallery_scan(&g2);
    CHECK(!(g2.valid_mask & 4));
    /* interrupted upload over an existing photo: after reboot the slot is not shown */
    uint32_t len3 = make_blob(blob, 180, 2, 11);
    CHECK(upload(&p, 0, blob, len3, dw_crc32(blob, len3, 0), 4000) == 1);
    CHECK(!(gal.valid_mask & 1));
    dw_gallery_scan(&g2);
    CHECK(!(g2.valid_mask & 1)); /* old header erased with sector 0 */
    /* out-of-order chunk is rejected but the upload survives a retry */
    uint8_t a[9 + DWP_MAX_CHUNK];
    a[0] = 2; wr32(a + 1, len2); wr32(a + 5, dw_crc32(blob, len2, 0));
    len2 = make_blob(blob, 180, 2, 9);
    wr32(a + 5, dw_crc32(blob, len2, 0));
    send(&p, DWP_PHOTO_BEGIN, a, 9);
    a[0] = 2; wr32(a + 1, 960); send(&p, DWP_PHOTO_DATA, a, 5 + 100);
    CHECK(last_st() == DWP_E_OFFSET && p.up_slot == 2);
    CHECK(upload(&p, 2, blob, len2, dw_crc32(blob, len2, 0), len2) == DWP_OK && (gal.valid_mask & 4));
    /* bad header (wrong diameter) */
    uint32_t len4 = make_blob(blob, 360, 1, 1);
    blob[6] = 100; /* diameter 100 */
    CHECK(upload(&p, 1, blob, len4, dw_crc32(blob, len4, 0), len4) == DWP_E_HEADER);
    /* argument checks */
    a[0] = 7; send(&p, DWP_PHOTO_BEGIN, a, 9); CHECK(last_st() == DWP_E_SLOT);
    a[0] = 1; wr32(a + 1, DW_PHOTO_SLOT_SIZE + 1); send(&p, DWP_PHOTO_BEGIN, a, 9); CHECK(last_st() == DWP_E_ARGS);
    a[0] = 1; send(&p, DWP_PHOTO_DATA, a, 10); CHECK(last_st() == DWP_E_STATE);
    send(&p, DWP_PHOTO_END, a, 1); CHECK(last_st() == DWP_E_STATE);
    /* flash failure */
    sim.fail_flash = 1;
    len4 = make_blob(blob, 360, 1, 1);
    CHECK(upload(&p, 1, blob, len4, dw_crc32(blob, len4, 0), len4) == -100 - DWP_E_FLASH);
    sim.fail_flash = 0;
    /* wallpaper + delete */
    s[3] = 2; s[0] = 2; send(&p, DWP_SETTINGS, s, 6);
    CHECK(last_st() == DWP_OK && st.settings.wallpaper == 2);
    uint8_t slot = 2;
    send(&p, DWP_PHOTO_DEL, &slot, 1);
    CHECK(last_st() == DWP_OK && !(gal.valid_mask & 4) && st.settings.wallpaper == 0xFF);
    CHECK(sim.write_without_erase == 0 && sim.wdt_kicks > 0);
    puts("PASS proto: hello, time sync, settings, 360/180 uploads, CRC fail, interrupted upload, out-of-order retry, bad header, args, flash fail, delete");
}

static void test_glide(void)
{
    dw_glide g;
    dw_glide_restart(&g, 7);
    /* nothing moves before the first flap */
    CHECK(!dw_glide_step(&g) && g.y == 170 * 16 && !g.over);
    for (int i = 0; i < GLIDE_COLS; i++) {
        CHECK(g.gap_y[i] >= GLIDE_TOP + 20 && g.gap_y[i] + GLIDE_GAP <= GLIDE_FLOOR - 20);
    }
    dw_glide_flap(&g);
    CHECK(g.started && g.vy < 0);
    dw_glide_step(&g);
    CHECK(g.y < 170 * 16); /* flap goes up */
    /* 2.2: without flapping the bird is bounced off the floor (never below it, never
     * above the sky); only a column ends the run */
    int n = 0;
    while (!g.over && n < 5000) {
        dw_glide_step(&g); n++;
        CHECK(g.y / 16 + GLIDE_R < GLIDE_FLOOR && g.y / 16 - GLIDE_R > GLIDE_TOP);
    }
    CHECK(g.over && dw_glide_hits(&g));
    CHECK(!dw_glide_step(&g)); /* frozen after the crash */
    dw_glide_flap(&g);
    CHECK(g.over);             /* flap does not revive */
    /* kid-friendly: from rest the bird needs well over a second to fall 100 px */
    dw_glide_restart(&g, 3);
    dw_glide_flap(&g);
    { int32_t y0 = g.y; int k = 0; while (g.y < y0 + 100 * 16 && k < 1000) { dw_glide_step(&g); k++; }
      CHECK(k * GLIDE_STEP_MS >= 1200); }
    /* collision geometry */
    dw_glide_restart(&g, 1);
    g.col_x[0] = GLIDE_BIRD_X - 10; g.gap_y[0] = 100; g.col_x[1] = g.col_x[2] = 1000;
    g.y = (100 + GLIDE_GAP / 2) * 16;
    CHECK(!dw_glide_hits(&g));                 /* in the middle of the opening */
    g.y = (100 + 5) * 16;
    CHECK(dw_glide_hits(&g));                  /* touching the upper column */
    g.y = (100 + GLIDE_GAP - 5) * 16;
    CHECK(dw_glide_hits(&g));                  /* touching the lower column */
    g.col_x[0] = GLIDE_BIRD_X + GLIDE_R + 1; g.y = 50 * 16;
    CHECK(!dw_glide_hits(&g));                 /* just before the column */
    /* an autopilot that aims for the opening scores and keeps scoring (game is fair) */
    for (uint32_t seed = 1; seed <= 40; seed++) {
        dw_glide_restart(&g, seed);
        dw_glide_flap(&g);
        for (int k = 0; k < 12000 && !g.over; k++) {
            int next = -1;
            for (int i = 0; i < GLIDE_COLS; i++) {
                if (g.col_x[i] + GLIDE_COL_W >= GLIDE_BIRD_X - GLIDE_R &&
                    (next < 0 || g.col_x[i] < g.col_x[next])) next = i;
            }
            int target = g.gap_y[next] + GLIDE_GAP / 2 + 14;
            if (g.y / 16 > target && g.vy > 0) dw_glide_flap(&g);
            dw_glide_step(&g);
            for (int i = 0; i < GLIDE_COLS; i++) {
                CHECK(g.gap_y[i] >= GLIDE_TOP + 20 && g.gap_y[i] + GLIDE_GAP <= GLIDE_FLOOR - 20);
            }
        }
        CHECK(g.score >= 20);
    }
    puts("PASS glide: idle before flap, flap up, gravity to the floor, frozen after crash, "
         "collision edges, autopilot scores 20+ on 40 seeds");
}

static void test_xo(void)
{
    static const uint8_t b1[9] = {1, 1, 1, 0, 2, 2, 0, 0, 0};
    static const uint8_t b2[9] = {2, 1, 0, 0, 2, 1, 0, 0, 2};
    static const uint8_t b3[9] = {1, 2, 1, 1, 2, 2, 2, 1, 1};
    CHECK(dw_xo_state(b1) == XO_WIN_X && dw_xo_state(b2) == XO_WIN_O && dw_xo_state(b3) == XO_DRAW);
    dw_xo g;
    memset(&g, 0, sizeof g);
    dw_xo_restart(&g, 3);
    CHECK(dw_xo_play(&g, 0) && g.cell[0] == XO_X && g.last_o < 9 && g.cell[g.last_o] == XO_O);
    CHECK(!dw_xo_play(&g, 0) && !dw_xo_play(&g, g.last_o) && !dw_xo_play(&g, 9));
    /* the watch blocks an open line and completes its own */
    dw_xo_restart(&g, 3);
    g.cell[0] = XO_X; g.cell[1] = XO_X; g.cell[4] = XO_O;
    CHECK(dw_xo_ai(&g) == 2);
    dw_xo_restart(&g, 3);
    g.cell[4] = XO_O; g.cell[1] = XO_O; g.cell[0] = XO_X; g.cell[3] = XO_X;
    CHECK(dw_xo_ai(&g) == 7);            /* win (1-4-7) beats block (0-3-6) */
    /* random games always end, board stays consistent, tally adds up */
    uint32_t r = 11;
    memset(&g, 0, sizeof g);
    for (int game = 0; game < 20000; game++) {
        dw_xo_restart(&g, r);
        int moves = 0;
        while (g.state == XO_PLAYING && moves < 9) {
            r = r * 1664525u + 1013904223u;
            if (dw_xo_play(&g, (uint8_t)((r >> 16) % 9))) moves++;
        }
        CHECK(g.state != XO_PLAYING);
        int x = 0, o = 0;
        for (int i = 0; i < 9; i++) { x += g.cell[i] == XO_X; o += g.cell[i] == XO_O; }
        CHECK(x == o || x == o + 1);
    }
    CHECK(g.losses > 0 && g.draws > 0);
    puts("PASS xo: win/draw detection, illegal moves, block, win first, 20000 random games");
}

int main(void)
{
    test_time();
    test_clock();
    test_power();
    test_store();
    test_orbit();
    test_snake();
    test_2048();
    test_glide();
    test_xo();
    test_input();
    test_photo();
    test_proto();
    printf("ALL CORE TESTS PASS (%d checks)\n", checks);
    return 0;
}
