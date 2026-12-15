/* Stopwatch, countdown timer and the wall clock source. */
#ifndef DW_CLOCK_H
#define DW_CLOCK_H
#include <stdint.h>

typedef struct {
    uint32_t accumulated; /* ms counted in finished runs */
    uint32_t started_at;  /* dw_hal_ms() when the current run began */
    uint32_t lap;         /* elapsed value at the last lap press */
    uint8_t running;
} dw_stopwatch;

void dw_sw_reset(dw_stopwatch *s);
void dw_sw_toggle(dw_stopwatch *s, uint32_t now);
void dw_sw_lap(dw_stopwatch *s, uint32_t now);
uint32_t dw_sw_elapsed(const dw_stopwatch *s, uint32_t now);

#define DW_TIMER_MAX_MS (99u * 60u * 1000u + 59000u)

typedef struct {
    uint32_t duration;   /* configured ms */
    uint32_t remaining;  /* ms left when paused */
    uint32_t deadline;   /* dw_hal_ms() when it fires, valid while running */
    uint8_t running;
    uint8_t fired;       /* latched until acknowledged */
} dw_timer;

void dw_timer_set(dw_timer *t, uint32_t ms);
void dw_timer_add(dw_timer *t, int32_t ms); /* only while stopped */
void dw_timer_toggle(dw_timer *t, uint32_t now);
void dw_timer_reset(dw_timer *t);
uint32_t dw_timer_left(const dw_timer *t, uint32_t now);
/* Returns 1 exactly once, on the call that observes expiry. */
int dw_timer_poll(dw_timer *t, uint32_t now);

/* Wall clock: RTC when valid, otherwise a software clock from dw_hal_ms().
 * Keeps sub-second phase so the seconds tick at a steady rate. */
typedef struct {
    uint32_t base_utc;  /* UTC at base_ms */
    uint32_t base_ms;
    uint8_t valid;      /* 1 after RTC read or sync */
    uint8_t from_rtc;   /* 1 when the RTC itself is trusted */
} dw_wallclock;

void dw_wall_init(dw_wallclock *w, uint32_t now_ms);
uint32_t dw_wall_now(dw_wallclock *w, uint32_t now_ms);
/* Re-read the RTC (call once per second at most; cheap on JieLi). */
void dw_wall_refresh(dw_wallclock *w, uint32_t now_ms);
/* New time from the phone or the settings screen; writes the RTC. */
void dw_wall_set(dw_wallclock *w, uint32_t utc, uint32_t now_ms);

#endif
