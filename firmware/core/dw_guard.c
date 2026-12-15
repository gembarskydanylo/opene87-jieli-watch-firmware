#include "dw_guard.h"
#include <string.h>

/* ---------------------------------------------------------------- watchdog */
void dw_wd_init(dw_wd *w, uint16_t limit_s)
{
    memset(w, 0, sizeof *w);
    w->limit_s = limit_s < DW_WD_SOFT_S + 1u ? DW_WD_HARD_S : limit_s;
}

int dw_wd_tick(dw_wd *w, uint32_t heartbeat, int ota_active)
{
    if (heartbeat != w->last_hb) {
        w->last_hb = heartbeat;
        w->stale_s = 0;
        w->ota_s = 0;
        w->save_requested = 0;
        return DW_WD_NONE;
    }
    if (ota_active && w->ota_s < DW_WD_OTA_PAUSE_S) {
        w->ota_s++;
        return DW_WD_NONE; /* the BT task owns the CPU during a staged OTA erase */
    }
    if (w->stale_s < 0xFFFFu) {
        w->stale_s++;
    }
    if (w->stale_s >= w->limit_s) {
        return DW_WD_RESET;
    }
    if (w->stale_s >= DW_WD_SOFT_S && !w->save_requested) {
        w->save_requested = 1;
        return DW_WD_SAVE;
    }
    return DW_WD_NONE;
}

/* ---------------------------------------------------------------- boot record */
int dw_boot_begin(dw_bootrec *r, int valid)
{
    if (!valid || r->magic != DW_GUARD_MAGIC) {
        memset(r, 0, sizeof *r);
        r->magic = DW_GUARD_MAGIC;
    } else if (r->running) {
        /* previous run ended without a controlled power off */
        if (r->last_cause != DW_CAUSE_WATCHDOG) {
            r->last_cause = DW_CAUSE_UNCLEAN;
            r->last_bc = DW_BC_NONE;
        }
        if (r->streak < DW_GUARD_STREAK_MAX) {
            r->streak++;
        } else {
            /* saturated boot loop: the record already says everything; no flash write */
            r->safe = 1;
            return 0;
        }
    } else {
        r->streak = 0;
    }
    r->running = 1;
    r->safe = (uint8_t)(r->streak >= DW_GUARD_SAFE_STREAK);
    if (r->boots < 0xFFFFu) {
        r->boots++;
    }
    return 1;
}

int dw_boot_stable(dw_bootrec *r, uint32_t uptime_ms)
{
    if (uptime_ms < DW_GUARD_STABLE_MS || (r->streak == 0 && r->last_cause == DW_CAUSE_NONE)) {
        return 0;
    }
    r->streak = 0;
    r->last_cause = DW_CAUSE_NONE; /* last_bc stays for the HELLO diagnostics */
    return 1; /* safe mode ends at the next boot; this run keeps its mode */
}

void dw_boot_mark(dw_bootrec *r, uint8_t cause, uint8_t bc)
{
    r->magic = DW_GUARD_MAGIC;
    r->last_cause = cause;
    r->last_bc = bc < DW_BC_COUNT ? bc : DW_BC_NONE;
    if (cause == DW_CAUSE_WATCHDOG) {
        if (r->wd_resets < 0xFFFFu) {
            r->wd_resets++;
        }
        r->running = 1; /* counted as unclean at the next boot */
    } else if (cause == DW_CAUSE_POWEROFF) {
        r->running = 0;
    }
}

uint16_t dw_boot_wd_limit(const dw_bootrec *r)
{
    return r->streak >= DW_GUARD_SLOW_STREAK ? DW_WD_SLOW_S : DW_WD_HARD_S;
}

const char *dw_bc_name(uint8_t bc)
{
    static const char *const n[] = {"NONE", "SERVICE", "LVGL", "LCD SLEEP", "LCD WAKE",
                                    "PROTO", "FLASH", "STORE", "POWEROFF", "BLE CMD"};
    return bc < DW_BC_COUNT ? n[bc] : "?";
}

/* ---------------------------------------------------------------- deferred BT start */
void dw_btdefer_init(dw_btdefer *d, int charge_idle, uint16_t threshold_mv, int safe, uint32_t now)
{
    memset(d, 0, sizeof *d);
    d->state = charge_idle ? DW_DEFER_WAITING : DW_DEFER_IDLE;
    d->threshold_mv = threshold_mv;
    d->safe = (uint8_t)(safe != 0);
    d->since = now;
}

void dw_btdefer_force(dw_btdefer *d)
{
    if (d->state == DW_DEFER_WAITING && !d->force) {
        d->force = 1;
        d->good = 0;
    }
}

int dw_btdefer_step(dw_btdefer *d, uint32_t now, int charger, uint16_t vbat_mv, int lvd_low)
{
    if (d->state != DW_DEFER_WAITING) {
        return 0;
    }
    d->last_mv = vbat_mv;
    if (!charger) {
        /* unplugged: the SDK's own charger-out handling decides (power off); never
         * start the radio on a battery that was too low to boot */
        d->state = DW_DEFER_UNPLUGGED;
        return 0;
    }
    if (d->safe && !d->force) {
        return 0;
    }
    uint32_t margin = d->force ? DW_DEFER_FORCE_MARGIN_MV : DW_DEFER_MARGIN_MV;
    uint8_t need = d->force ? DW_DEFER_FORCE_GOOD_N : DW_DEFER_GOOD_N;
    if (!d->threshold_mv || lvd_low || vbat_mv < (uint32_t)d->threshold_mv + margin) {
        d->good = 0;
        return 0;
    }
    if (d->good < 0xFF) {
        d->good++;
    }
    if (d->good < need || (!d->force && now - d->since < DW_DEFER_MIN_CHARGE_MS)) {
        return 0;
    }
    d->state = DW_DEFER_STARTED;
    return 1;
}
