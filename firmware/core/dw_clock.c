#include "dw_clock.h"
#include "dw_hal.h"
#include "dw_time.h"
#include <string.h>

void dw_sw_reset(dw_stopwatch *s)
{
    memset(s, 0, sizeof *s);
}

uint32_t dw_sw_elapsed(const dw_stopwatch *s, uint32_t now)
{
    uint32_t e = s->accumulated + (s->running ? now - s->started_at : 0);
    /* Cap at 99:59:59.99 so the display never overflows. */
    return e > 359999990u ? 359999990u : e;
}

void dw_sw_toggle(dw_stopwatch *s, uint32_t now)
{
    if (s->running) {
        s->accumulated = dw_sw_elapsed(s, now);
        s->running = 0;
    } else {
        s->started_at = now;
        s->running = 1;
    }
}

void dw_sw_lap(dw_stopwatch *s, uint32_t now)
{
    if (s->running) {
        s->lap = dw_sw_elapsed(s, now);
    }
}

void dw_timer_set(dw_timer *t, uint32_t ms)
{
    if (ms > DW_TIMER_MAX_MS) {
        ms = DW_TIMER_MAX_MS;
    }
    memset(t, 0, sizeof *t);
    t->duration = t->remaining = ms;
}

void dw_timer_add(dw_timer *t, int32_t ms)
{
    if (t->running) {
        return;
    }
    int64_t v = (int64_t)t->remaining + ms;
    if (v < 0) {
        v = 0;
    }
    dw_timer_set(t, (uint32_t)(v > DW_TIMER_MAX_MS ? DW_TIMER_MAX_MS : v));
}

uint32_t dw_timer_left(const dw_timer *t, uint32_t now)
{
    if (!t->running) {
        return t->remaining;
    }
    int32_t left = (int32_t)(t->deadline - now);
    return left > 0 ? (uint32_t)left : 0;
}

void dw_timer_toggle(dw_timer *t, uint32_t now)
{
    t->fired = 0;
    if (t->running) {
        t->remaining = dw_timer_left(t, now);
        t->running = 0;
    } else if (t->remaining) {
        t->deadline = now + t->remaining;
        t->running = 1;
    }
}

void dw_timer_reset(dw_timer *t)
{
    dw_timer_set(t, t->duration);
}

int dw_timer_poll(dw_timer *t, uint32_t now)
{
    if (t->running && dw_timer_left(t, now) == 0) {
        t->running = 0;
        t->remaining = 0;
        t->fired = 1;
        return 1;
    }
    return 0;
}

void dw_wall_init(dw_wallclock *w, uint32_t now_ms)
{
    memset(w, 0, sizeof *w);
    w->base_ms = now_ms;
    w->base_utc = DW_TIME_MIN_VALID;
    dw_wall_refresh(w, now_ms);
}

uint32_t dw_wall_now(dw_wallclock *w, uint32_t now_ms)
{
    uint32_t elapsed = now_ms - w->base_ms;
    /* Re-base every ~24 days so the 32-bit ms difference never wraps. */
    if (elapsed > 0x7fffffffu) {
        w->base_utc += elapsed / 1000;
        w->base_ms += elapsed / 1000 * 1000;
        elapsed = now_ms - w->base_ms;
    }
    return w->base_utc + elapsed / 1000;
}

void dw_wall_refresh(dw_wallclock *w, uint32_t now_ms)
{
    uint32_t utc;
    if (dw_hal_rtc_read(&utc) == 0 && utc >= DW_TIME_MIN_VALID) {
        uint32_t soft = dw_wall_now(w, now_ms);
        /* Only re-phase when the RTC disagrees by a whole second or more; this keeps
         * the displayed seconds monotonic between RTC reads. */
        if (!w->from_rtc || utc > soft + 1 || utc + 1 < soft) {
            w->base_utc = utc;
            w->base_ms = now_ms;
        }
        w->valid = 1;
        w->from_rtc = 1;
    } else {
        w->from_rtc = 0;
    }
}

void dw_wall_set(dw_wallclock *w, uint32_t utc, uint32_t now_ms)
{
    w->base_utc = utc;
    w->base_ms = now_ms;
    w->valid = 1;
    dw_hal_rtc_write(utc);
}
