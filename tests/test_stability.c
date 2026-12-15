/* TEST-004.5 regression tests: Bluetooth state machine, software watchdog, boot-loop
 * guard, deferred Bluetooth start, BLE->UI mailbox (with real threads), photo lock.
 * Build: tests/run.sh (ASan/UBSan) and tests/run.sh also builds the mailbox stress
 * under ThreadSanitizer. Every test names the finding it guards. */
#include "../firmware/core/dw_guard.h"
#include "../firmware/core/dw_link.h"
#include "../firmware/core/dw_mbox.h"
#include "../firmware/core/dw_proto.h"
#include "../firmware/port/dw_port_host.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static long checks;
#define CHECK(x) do { assert(x); checks++; } while (0)

static uint32_t rng = 0x12345678u;
static uint32_t rnd(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

/* ------------------------------------------------------------ dw_link */

/* A tiny model of the JieLi stack: commands take effect after `lag` ms. */
typedef struct {
    int stack, adv, conn;
    int adv_broken, disc_stuck;
    int pending, pending_on;
    uint32_t pending_at, lag;
    int cmds;
} stack_model;

static void model_apply(stack_model *m, uint32_t now)
{
    if (m->pending && now - m->pending_at >= m->lag) {
        m->pending = 0;
        if (!m->stack) return;
        if (m->pending_on) {
            m->adv = !m->adv_broken && !m->conn;
        } else {
            m->adv = 0;
            if (!m->disc_stuck) m->conn = 0;
        }
    }
}

static int link_run(dw_link *l, stack_model *m, uint32_t *now, uint32_t ms)
{
    int cmds = 0;
    for (uint32_t t = 0; t < ms; t += 10) {
        *now += 10;
        model_apply(m, *now);
        int c = dw_link_step(l, *now, m->stack, m->adv, m->conn);
        CHECK(c == DW_LINK_CMD_NONE || c == DW_LINK_CMD_ON || c == DW_LINK_CMD_OFF);
        if (c != DW_LINK_CMD_NONE) {
            cmds++;
            m->cmds++;
            m->pending = 1;
            m->pending_on = c == DW_LINK_CMD_ON;
            m->pending_at = *now;
        }
    }
    return cmds;
}

static void test_link(void)
{
    dw_link l;
    stack_model m;
    uint32_t now = 1000;

    /* normal page open -> advertise -> connect -> page close */
    dw_link_init(&l);
    memset(&m, 0, sizeof m);
    m.stack = 1;
    m.lag = 30;
    CHECK(link_run(&l, &m, &now, 100) == 0 && l.state == DW_LINK_OFF);
    dw_link_want(&l, 1, now);
    CHECK(link_run(&l, &m, &now, 200) == 1 && l.state == DW_LINK_ADVERTISING);
    m.conn = 1; m.adv = 0;
    link_run(&l, &m, &now, 50);
    CHECK(l.state == DW_LINK_CONNECTED);
    dw_link_want(&l, 0, now);
    CHECK(link_run(&l, &m, &now, 200) == 1 && l.state == DW_LINK_OFF && !m.conn && !m.adv);

    /* TEST-004.2 hang: a phone aborts the connect. The old code blocked the UI task in
     * ble_off(); here the link drops, the stack's own re-advertise is waited for, and
     * if it never comes the machine re-enables advertising itself - never blocking. */
    dw_link_want(&l, 1, now);
    link_run(&l, &m, &now, 200);
    m.conn = 1; m.adv = 0;
    link_run(&l, &m, &now, 50);
    CHECK(l.state == DW_LINK_CONNECTED);
    m.conn = 0; /* aborted: link gone, stack did not re-advertise */
    CHECK(link_run(&l, &m, &now, DW_LINK_ADV_GRACE_MS - 100) == 0 && l.state == DW_LINK_ADVERTISING);
    CHECK(link_run(&l, &m, &now, 300) == 1);
    link_run(&l, &m, &now, 100);
    CHECK(l.state == DW_LINK_ADVERTISING && m.adv);
    /* the stack re-advertised by itself within the grace: no extra command */
    m.conn = 1; m.adv = 0; link_run(&l, &m, &now, 50);
    m.conn = 0; m.adv = 1;
    CHECK(link_run(&l, &m, &now, 5000) == 0 && l.state == DW_LINK_ADVERTISING);

    /* controller never drops the link on disable: bounded retries, then FAULT, and the
     * UI loop keeps running (each step returns immediately) */
    m.conn = 1; m.adv = 0; link_run(&l, &m, &now, 50);
    m.disc_stuck = 1;
    dw_link_want(&l, 0, now);
    int c = link_run(&l, &m, &now, 4 * DW_LINK_STOP_TIMEOUT_MS);
    CHECK(c == 1 + DW_LINK_STOP_RETRIES && l.state == DW_LINK_FAULT && l.timeouts == 3);
    CHECK(link_run(&l, &m, &now, 60000) == 2); /* slow OFF retries in FAULT */
    m.disc_stuck = 0; m.conn = 0;
    link_run(&l, &m, &now, 100);
    CHECK(l.state == DW_LINK_OFF);

    /* enable never starts advertising: 1,2,4,8 s back-off, FAULT after 5, slow retry */
    m.adv_broken = 1;
    dw_link_want(&l, 1, now);
    c = link_run(&l, &m, &now, 5 * DW_LINK_START_TIMEOUT_MS + 1000 + 2000 + 4000 + 8000 + 100);
    CHECK(c == 5 && l.state == DW_LINK_FAULT && l.faults >= 2);
    c = link_run(&l, &m, &now, 10u * 60u * 1000u);
    printf("  FAULT retries in 10 min: %d\n", c);
    CHECK(c >= 17 && c <= 21); /* one try per 30 s + 3 s start timeout: no storm */
    m.adv_broken = 0;
    link_run(&l, &m, &now, DW_LINK_FAULT_RETRY_MS + 500);
    CHECK(l.state == DW_LINK_ADVERTISING && l.fails == 0);
    dw_link_want(&l, 0, now);
    link_run(&l, &m, &now, 200);
    CHECK(l.state == DW_LINK_OFF);

    /* charge-only idle boot: the BLE stack is not running. TEST-004.2 called into it
     * anyway; now nothing is queued until the stack exists */
    m.stack = 0; m.adv = m.conn = 0;
    dw_link_want(&l, 1, now);
    CHECK(link_run(&l, &m, &now, 60000) == 0 && l.state == DW_LINK_WAIT_STACK);
    m.stack = 1; /* deferred start happened */
    CHECK(link_run(&l, &m, &now, 200) == 1 && l.state == DW_LINK_ADVERTISING);
    dw_link_want(&l, 0, now);
    link_run(&l, &m, &now, 200);
    /* stack goes away while wanted off: no command into a dead stack */
    m.stack = 0;
    CHECK(link_run(&l, &m, &now, 5000) == 0 && l.state == DW_LINK_OFF);
    m.stack = 1;

    /* the stack re-enables advertising behind our back while we want it off */
    m.adv = 1;
    CHECK(link_run(&l, &m, &now, 200) == 1 && l.state == DW_LINK_OFF && !m.adv);

    /* the app_core queue is full: the command is counted as a failed start */
    dw_link_want(&l, 1, now);
    now += 10;
    CHECK(dw_link_step(&l, now, 1, 0, 0) == DW_LINK_CMD_ON);
    dw_link_cmd_failed(&l, now);
    CHECK(l.state == DW_LINK_BACKOFF && l.cmd_errors == 1);
    CHECK(dw_link_step(&l, now + 500, 1, 0, 0) == DW_LINK_CMD_NONE);
    CHECK(dw_link_step(&l, now + 1000, 1, 0, 0) == DW_LINK_CMD_ON);

    /* on/off flapping faster than the stack: commands never interleave */
    dw_link_init(&l);
    memset(&m, 0, sizeof m);
    m.stack = 1; m.lag = 400;
    now = 0;
    for (int i = 0; i < 50; i++) {
        dw_link_want(&l, i & 1 ? 0 : 1, now);
        link_run(&l, &m, &now, 70);
    }
    dw_link_want(&l, 0, now);
    link_run(&l, &m, &now, 5000);
    CHECK(l.state == DW_LINK_OFF && !m.adv && !m.conn);

    /* millisecond counter wraps (49.7 days) */
    dw_link_init(&l);
    memset(&m, 0, sizeof m);
    m.stack = 1; m.adv_broken = 1;
    now = 0xFFFFFFFFu - 5000u;
    dw_link_want(&l, 1, now);
    c = link_run(&l, &m, &now, 30000);
    CHECK(c >= 3 && c <= 6 && l.state != DW_LINK_OFF);

    /* random fuzz: invariants hold for any input sequence */
    for (int run = 0; run < 200; run++) {
        dw_link_init(&l);
        now = rnd();
        for (int i = 0; i < 5000; i++) {
            if (rnd() % 97 == 0) dw_link_want(&l, (int)(rnd() & 1), now);
            int st = (int)(rnd() % 8 != 0), adv = (int)(rnd() & 1), cn = (int)(rnd() % 5 == 0);
            now += rnd() % 200;
            uint8_t want = l.want;
            int cmd = dw_link_step(&l, now, st, adv, cn);
            CHECK(l.state <= DW_LINK_FAULT);
            if (!st) CHECK(cmd == DW_LINK_CMD_NONE);        /* never into a stopped stack */
            if (!want) CHECK(cmd != DW_LINK_CMD_ON);         /* never on while unwanted */
            if (want) CHECK(cmd != DW_LINK_CMD_OFF);         /* never off while wanted */
            if (cmd != DW_LINK_CMD_NONE && rnd() % 11 == 0) dw_link_cmd_failed(&l, now);
        }
    }
    printf("PASS link: open/close, aborted connect, stuck disconnect, start back-off, FAULT rate,\n"
           "           stack not running, behind-the-back adv, queue full, flapping, wrap, 1M fuzz steps\n");
}

/* ------------------------------------------------------------ watchdog */
static void test_wd(void)
{
    dw_wd w;
    dw_wd_init(&w, DW_WD_HARD_S);
    uint32_t hb = 0;
    for (int i = 0; i < 100000; i++) CHECK(dw_wd_tick(&w, ++hb, 0) == DW_WD_NONE);

    /* UI blocked: save request at 10 s exactly once, hard reset at 15 s */
    int save = 0, reset_at = 0;
    for (int s = 1; s <= 20 && !reset_at; s++) {
        int a = dw_wd_tick(&w, hb, 0);
        if (a == DW_WD_SAVE) { CHECK(s == (int)DW_WD_SOFT_S); save++; }
        if (a == DW_WD_RESET) reset_at = s;
    }
    CHECK(save == 1 && reset_at == (int)DW_WD_HARD_S);

    /* the loop recovers after the save request: counters clear */
    dw_wd_init(&w, DW_WD_HARD_S);
    for (int s = 0; s < 12; s++) dw_wd_tick(&w, hb, 0);
    CHECK(dw_wd_tick(&w, ++hb, 0) == DW_WD_NONE && w.stale_s == 0 && !w.save_requested);

    /* OTA: the BT task erases the staging area and starves the UI; TEST-004.3's watchdog
     * would have reset in the middle of it. Paused for up to 180 s, then normal again. */
    dw_wd_init(&w, DW_WD_HARD_S);
    dw_wd_tick(&w, hb, 1); /* last heartbeat seen */
    int first = 0;
    for (int s = 1; s <= 400 && !first; s++) {
        int a = dw_wd_tick(&w, hb, 1);
        if (a != DW_WD_NONE) first = s;
    }
    CHECK(first == (int)(DW_WD_OTA_PAUSE_S + DW_WD_SOFT_S));

    /* boot-loop mode: 300 s limit */
    dw_wd_init(&w, DW_WD_SLOW_S);
    dw_wd_tick(&w, hb, 0);
    reset_at = 0;
    for (int s = 1; s <= 400 && !reset_at; s++) if (dw_wd_tick(&w, hb, 0) == DW_WD_RESET) reset_at = s;
    CHECK(reset_at == (int)DW_WD_SLOW_S);
    /* a bogus limit falls back to the safe default */
    dw_wd_init(&w, 3);
    CHECK(w.limit_s == DW_WD_HARD_S);
    printf("PASS watchdog: 100k healthy ticks, save@10 s once, reset@15 s, recovery, OTA pause 180 s, slow 300 s\n");
}

/* ------------------------------------------------------------ boot record */
static void test_boot(void)
{
    dw_bootrec r;
    memset(&r, 0xA5, sizeof r);
    CHECK(dw_boot_begin(&r, 0) == 1 && r.magic == DW_GUARD_MAGIC && r.streak == 0 && r.running && !r.safe);
    CHECK(dw_boot_wd_limit(&r) == DW_WD_HARD_S);
    /* garbage with a valid read but wrong magic */
    r.magic = 0x11;
    CHECK(dw_boot_begin(&r, 1) == 1 && r.streak == 0 && r.boots == 1);

    /* stable run, then a controlled power off: next boot is clean */
    CHECK(dw_boot_stable(&r, DW_GUARD_STABLE_MS) == 0); /* nothing to clear */
    dw_boot_mark(&r, DW_CAUSE_POWEROFF, DW_BC_POWEROFF);
    CHECK(!r.running);
    CHECK(dw_boot_begin(&r, 1) == 1 && r.streak == 0 && !r.safe);

    /* watchdog: cause and breadcrumb survive into the next boot */
    dw_boot_mark(&r, DW_CAUSE_WATCHDOG, DW_BC_LCD_WAKE);
    CHECK(r.wd_resets == 1);
    CHECK(dw_boot_begin(&r, 1) == 1 && r.streak == 1 && r.last_cause == DW_CAUSE_WATCHDOG &&
          r.last_bc == DW_BC_LCD_WAKE && !r.safe);
    CHECK(strcmp(dw_bc_name(r.last_bc), "LCD WAKE") == 0 && strcmp(dw_bc_name(200), "?") == 0);
    /* out-of-range breadcrumb is not stored */
    dw_bootrec t = r;
    dw_boot_mark(&t, DW_CAUSE_WATCHDOG, 99);
    CHECK(t.last_bc == DW_BC_NONE);

    /* unclean resets in a row: safe mode at 3, slow watchdog at 6, writes stop at 7 */
    CHECK(dw_boot_begin(&r, 1) == 1 && r.streak == 2 && !r.safe && r.last_cause == DW_CAUSE_WATCHDOG);
    CHECK(dw_boot_begin(&r, 1) == 1 && r.streak == 3 && r.safe);
    CHECK(dw_boot_wd_limit(&r) == DW_WD_HARD_S);
    CHECK(dw_boot_begin(&r, 1) == 1 && dw_boot_begin(&r, 1) == 1 && dw_boot_begin(&r, 1) == 1);
    CHECK(r.streak == 6 && dw_boot_wd_limit(&r) == DW_WD_SLOW_S);
    CHECK(dw_boot_begin(&r, 1) == 1 && r.streak == DW_GUARD_STREAK_MAX);
    int writes = 0;
    for (int i = 0; i < 1000; i++) writes += dw_boot_begin(&r, 1);
    CHECK(writes == 0 && r.safe && r.streak == DW_GUARD_STREAK_MAX); /* no flash wear in a loop */

    /* a stable run clears the streak once */
    CHECK(dw_boot_stable(&r, DW_GUARD_STABLE_MS - 1) == 0);
    CHECK(dw_boot_stable(&r, DW_GUARD_STABLE_MS) == 1 && r.streak == 0 && r.last_cause == DW_CAUSE_NONE);
    CHECK(dw_boot_stable(&r, DW_GUARD_STABLE_MS + 1000) == 0);
    /* the next unclean reset counts from 1 again */
    CHECK(dw_boot_begin(&r, 1) == 1 && r.streak == 1 && !r.safe && r.last_cause == DW_CAUSE_UNCLEAN);

    /* simulated endless boot loop (crash 20 s after every boot): bounded flash writes */
    memset(&r, 0, sizeof r);
    writes = 0;
    for (int i = 0; i < 10000; i++) {
        writes += dw_boot_begin(&r, i > 0);
        writes += dw_boot_stable(&r, 20000);
    }
    CHECK(writes <= (int)DW_GUARD_STREAK_MAX + 1 && r.safe);
    printf("PASS boot guard: fresh/garbage record, clean power off, watchdog cause+breadcrumb,\n"
           "                 safe mode at 3, slow watchdog at 6, saturation (no writes), stability reset\n");
}

/* ------------------------------------------------------------ deferred BT start */
static int defer_run(dw_btdefer *d, uint32_t *now, uint32_t secs, int charger, uint16_t mv, int lvd)
{
    int starts = 0;
    for (uint32_t s = 0; s < secs; s++) {
        *now += 1000;
        starts += dw_btdefer_step(d, *now, charger, mv, lvd);
    }
    return starts;
}

static void test_defer(void)
{
    dw_btdefer d;
    uint32_t now = 0;
    const uint16_t thr = 3100;

    /* normal boot (not parked in charge-only idle): never acts */
    dw_btdefer_init(&d, 0, thr, 0, now);
    CHECK(defer_run(&d, &now, 600, 1, 4200, 0) == 0 && d.state == DW_DEFER_IDLE);

    /* parked, battery still low: never starts the radio */
    dw_btdefer_init(&d, 1, thr, 0, now);
    CHECK(defer_run(&d, &now, 3600, 1, 3400, 0) == 0 && d.state == DW_DEFER_WAITING);
    /* healthy voltage but the SDK low-voltage flag is set: no */
    CHECK(defer_run(&d, &now, 600, 1, 4000, 1) == 0);
    /* healthy: 20 good samples in a row, then exactly one start */
    CHECK(defer_run(&d, &now, DW_DEFER_GOOD_N - 1, 1, 3600, 0) == 0);
    CHECK(defer_run(&d, &now, 1, 1, 3600, 0) == 1 && d.state == DW_DEFER_STARTED);
    CHECK(defer_run(&d, &now, 600, 1, 4200, 0) == 0);

    /* one dip resets the count */
    now = 0;
    dw_btdefer_init(&d, 1, thr, 0, now);
    now = DW_DEFER_MIN_CHARGE_MS;
    CHECK(defer_run(&d, &now, 15, 1, 3600, 0) == 0);
    CHECK(defer_run(&d, &now, 1, 1, 3450, 0) == 0 && d.good == 0);
    CHECK(defer_run(&d, &now, DW_DEFER_GOOD_N - 1, 1, 3600, 0) == 0);
    CHECK(defer_run(&d, &now, 1, 1, 3600, 0) == 1);

    /* minimum charging time: good from the first second, still waits 60 s */
    now = 0;
    dw_btdefer_init(&d, 1, thr, 0, now);
    int at = 0;
    for (int s = 1; s <= 120 && !at; s++) if (defer_run(&d, &now, 1, 1, 3900, 0)) at = s;
    CHECK(at == (int)(DW_DEFER_MIN_CHARGE_MS / 1000));

    /* unplugged while waiting: hands over to the SDK, never starts */
    dw_btdefer_init(&d, 1, thr, 0, now);
    CHECK(defer_run(&d, &now, 1, 0, 3900, 0) == 0 && d.state == DW_DEFER_UNPLUGGED);
    CHECK(defer_run(&d, &now, 600, 1, 4200, 0) == 0);

    /* unknown threshold: never */
    dw_btdefer_init(&d, 1, 0, 0, now);
    CHECK(defer_run(&d, &now, 600, 1, 4200, 0) == 0);

    /* safe mode: only a recovery request starts it; still needs threshold + 100 mV */
    dw_btdefer_init(&d, 1, thr, 1, now);
    CHECK(defer_run(&d, &now, 600, 1, 4200, 0) == 0);
    dw_btdefer_force(&d);
    CHECK(defer_run(&d, &now, 600, 1, thr + DW_DEFER_FORCE_MARGIN_MV - 1, 0) == 0);
    CHECK(defer_run(&d, &now, DW_DEFER_FORCE_GOOD_N - 1, 1, thr + DW_DEFER_FORCE_MARGIN_MV, 0) == 0);
    CHECK(defer_run(&d, &now, 1, 1, thr + DW_DEFER_FORCE_MARGIN_MV, 0) == 1);
    /* force right after boot does not wait for the 60 s */
    now = 0;
    dw_btdefer_init(&d, 1, thr, 0, now);
    dw_btdefer_force(&d);
    CHECK(defer_run(&d, &now, DW_DEFER_FORCE_GOOD_N, 1, 3300, 0) == 1);

    /* fuzz: a start only ever happens on charger, no LVD, voltage >= threshold+margin */
    for (int r = 0; r < 2000; r++) {
        now = rnd();
        dw_btdefer_init(&d, 1, (uint16_t)(2800 + rnd() % 800), (int)(rnd() & 1), now);
        for (int s = 0; s < 400; s++) {
            if (rnd() % 150 == 0) dw_btdefer_force(&d);
            int ch = rnd() % 50 != 0, lv = rnd() % 30 == 0;
            uint16_t mv = (uint16_t)(2500 + rnd() % 2000);
            now += 1000;
            uint8_t forced = d.force;
            if (dw_btdefer_step(&d, now, ch, mv, lv)) {
                CHECK(ch && !lv && mv >= d.threshold_mv + (forced ? DW_DEFER_FORCE_MARGIN_MV : DW_DEFER_MARGIN_MV));
                CHECK(forced || !d.safe);
            }
        }
    }
    printf("PASS deferred BT: idle boot untouched, low battery, LVD flag, 20 samples, dip reset,\n"
           "                  60 s minimum, unplug, unknown threshold, safe mode + recovery, fuzz\n");
}

/* ------------------------------------------------------------ mailbox */
static void test_mbox_basic(void)
{
    static dw_mbox m;
    memset(&m, 0, sizeof m);
    uint8_t cmd;
    const uint8_t *d;
    uint16_t len;
    uint8_t buf[DW_MBOX_CAP + 1];
    for (unsigned i = 0; i < sizeof buf; i++) buf[i] = (uint8_t)i;
    CHECK(dw_mbox_get(&m, &cmd, &d, &len) == 0);
    CHECK(dw_mbox_put(&m, 0xF0, NULL, 0) == 0);
    CHECK(dw_mbox_put(&m, 0xF1, buf, 7) == -1 && m.busy_drops == 1); /* one slot */
    CHECK(dw_mbox_get(&m, &cmd, &d, &len) == 1 && cmd == 0xF0 && len == 0);
    /* the slot stays owned by the consumer until release, even after get */
    CHECK(dw_mbox_put(&m, 0xF1, buf, 7) == -1);
    dw_mbox_release(&m);
    CHECK(dw_mbox_put(&m, 0xF4, buf, DW_MBOX_CAP) == 0);
    CHECK(dw_mbox_get(&m, &cmd, &d, &len) == 1 && len == DW_MBOX_CAP && memcmp(d, buf, len) == 0);
    dw_mbox_release(&m);
    CHECK(dw_mbox_put(&m, 0xF4, buf, DW_MBOX_CAP + 1) == -2 && m.oversize_drops == 1);
    CHECK(dw_mbox_put(&m, 0xF4, NULL, 5) == -2);
    CHECK(dw_mbox_get(&m, &cmd, &d, &len) == 0 && m.accepted == 2);
}

#define STRESS_N 200000u
static dw_mbox sm;
static volatile int stress_fail;

static void *producer(void *arg)
{
    (void)arg;
    uint8_t p[DW_MBOX_CAP];
    for (uint32_t seq = 0; seq < STRESS_N; seq++) {
        uint16_t len = (uint16_t)(8 + (seq * 2654435761u >> 7) % (DW_MBOX_CAP - 8));
        uint32_t sum = 0;
        memcpy(p, &seq, 4);
        for (uint16_t i = 8; i < len; i++) {
            p[i] = (uint8_t)(seq * 31u + i);
            sum += p[i];
        }
        memcpy(p + 4, &sum, 4);
        while (dw_mbox_put(&sm, (uint8_t)(0xF0 + seq % 7), p, len) != 0) {
            /* busy: the phone would get DWP_E_STATE and retry */
        }
    }
    return NULL;
}

static void *consumer(void *arg)
{
    (void)arg;
    uint32_t expect = 0;
    while (expect < STRESS_N) {
        uint8_t cmd;
        const uint8_t *d;
        uint16_t len;
        if (!dw_mbox_get(&sm, &cmd, &d, &len)) continue;
        uint32_t seq, sum, s2 = 0;
        memcpy(&seq, d, 4);
        memcpy(&sum, d + 4, 4);
        for (uint16_t i = 8; i < len; i++) s2 += d[i];
        if (seq != expect || sum != s2 || cmd != (uint8_t)(0xF0 + seq % 7) ||
            len != (uint16_t)(8 + (seq * 2654435761u >> 7) % (DW_MBOX_CAP - 8))) {
            stress_fail = 1;
            return NULL;
        }
        dw_mbox_release(&sm);
        expect++;
    }
    return NULL;
}

static void test_mbox_threads(void)
{
    memset(&sm, 0, sizeof sm);
    pthread_t a, b;
    CHECK(pthread_create(&b, NULL, consumer, NULL) == 0);
    CHECK(pthread_create(&a, NULL, producer, NULL) == 0);
    pthread_join(a, NULL);
    pthread_join(b, NULL);
    CHECK(!stress_fail && sm.accepted == STRESS_N);
    printf("PASS mailbox: one slot, busy, oversize, NULL payload, hold until release;\n"
           "              %u messages between two real threads, no torn or lost request (%u busy retries)\n",
           STRESS_N, (unsigned)sm.busy_drops);
}

/* ------------------------------------------------------------ photo lock */
static void test_photo_lock(void)
{
    host_sim_reset();
    dw_store st;
    dw_wallclock wall;
    dw_power pw;
    dw_gallery gal;
    dw_proto p;
    dw_store_load(&st, 0);
    memset(&pw, 0, sizeof pw);
    dw_power_init(&pw, 0);
    dw_wall_init(&wall, 0);
    dw_gallery_scan(&gal);
    dw_proto_init(&p);
    p.store = &st; p.wall = &wall; p.power = &pw; p.gallery = &gal; p.send = opene87_port_send;
    CHECK(p.photo_locked == 1);
    uint32_t er = sim.erases, wr = sim.flash_writes;
    uint8_t a[9 + 16] = {2, 0x00, 0x10, 0, 0, 0, 0, 0, 0};
    static const uint8_t ops[4] = {DWP_PHOTO_BEGIN, DWP_PHOTO_DATA, DWP_PHOTO_END, DWP_PHOTO_DEL};
    static const uint16_t rl[4] = {3, 5, 1, 1};
    for (int i = 0; i < 4; i++) {
        for (uint16_t len = 0; len < sizeof a; len++) {
            CHECK(dw_proto_handle(&p, ops[i], a, len, 0) == 1);
            CHECK(sim.tx_cmd == (uint8_t)(ops[i] | DWP_REPLY) && sim.tx[0] == DWP_E_LOCKED && sim.tx_len == rl[i]);
        }
    }
    CHECK(sim.erases == er && sim.flash_writes == wr && p.up_slot == -1);
    p.status_flags = DWP_FLAG_SAFE_MODE | DWP_FLAG_BT_DEFERRED | DWP_FLAG_PHOTO_LOCKED;
    p.last_bc = DW_BC_LCD_WAKE;
    p.photo_locked = 0;
    CHECK(dw_proto_handle(&p, DWP_HELLO, NULL, 0, 0) == 1);
    CHECK(sim.tx_len == DWP_HELLO_LEN && sim.tx[20] == (DWP_FLAG_SAFE_MODE | DWP_FLAG_BT_DEFERRED) &&
          sim.tx[21] == DW_BC_LCD_WAKE);
    p.photo_locked = 1;
    dw_proto_handle(&p, DWP_HELLO, NULL, 0, 0);
    CHECK(sim.tx[20] & DWP_FLAG_PHOTO_LOCKED);
    printf("PASS photo lock: default locked, 4 opcodes x 25 lengths refused, 0 erase/write, HELLO flags\n");
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "--mailbox-only") == 0) {
        test_mbox_threads(); /* ThreadSanitizer build */
        printf("TSAN MAILBOX PASS (%ld checks)\n", checks);
        return 0;
    }
    test_link();
    test_wd();
    test_boot();
    test_defer();
    test_mbox_basic();
    test_mbox_threads();
    test_photo_lock();
    printf("ALL STABILITY TESTS PASS (%ld checks)\n", checks);
    return 0;
}
