#include "dw_power.h"
#include <string.h>

/* Same 10..100 % range as the badge firmware, 5 kid-friendly steps. */
const uint8_t dw_brightness_pct[5] = {10, 30, 50, 75, 100};
const uint8_t dw_timeout_s[4] = {10, 15, 30, 60};

void dw_power_init(dw_power *p, uint32_t now)
{
    uint8_t b = p->brightness_idx < 5 ? p->brightness_idx : 2;
    uint8_t t = p->timeout_idx < 4 ? p->timeout_idx : 1;
    memset(p, 0, sizeof *p);
    p->brightness_idx = b;
    p->timeout_idx = t;
    p->state = DW_PWR_ON;
    p->battery = 255;
    p->last_activity = now;
}

int dw_power_activity(dw_power *p, uint32_t now)
{
    p->last_activity = now;
    if (p->state == DW_PWR_SHUTDOWN) {
        return 1;
    }
    int woke = p->state == DW_PWR_OFF;
    p->state = DW_PWR_ON;
    return woke;
}

void dw_power_battery(dw_power *p, uint8_t raw, uint8_t charging)
{
    p->charging = charging;
    if (raw > 100) {
        return; /* unknown reading: keep the previous estimate */
    }
    /* Exponential filter (1/4) against ADC noise and load dips while the backlight
     * is on. The first reading is taken as is. */
    if (p->battery > 100) {
        p->battery = raw;
    } else {
        p->battery = (uint8_t)((p->battery * 3 + raw + 2) / 4);
    }
    /* Hysteresis: enter low at <= 15 %, leave at >= 20 % or when charging. */
    if (p->battery <= DW_BAT_LOW && !charging) {
        p->low = 1;
    } else if (p->battery >= DW_BAT_LOW + 5 || charging) {
        p->low = 0;
    }
    /* Critical needs three consecutive filtered readings to avoid a shutdown on a
     * single brown-out sample. */
    if (!charging && p->battery <= DW_BAT_CRITICAL) {
        if (p->critical_count < 255) {
            p->critical_count++;
        }
    } else {
        p->critical_count = 0;
    }
}

uint8_t dw_power_target_pct(const dw_power *p)
{
    uint8_t pct = dw_brightness_pct[p->brightness_idx < 5 ? p->brightness_idx : 2];
    if (p->low && pct > 30) {
        pct = 30;
    }
    if (p->state == DW_PWR_DIM) {
        pct = pct / 3 < 5 ? 5 : pct / 3;
    }
    if (p->state == DW_PWR_OFF || p->state == DW_PWR_SHUTDOWN) {
        pct = 0;
    }
    return pct;
}

uint8_t dw_power_step(dw_power *p, uint32_t now)
{
    if (p->state != DW_PWR_SHUTDOWN && p->critical_count >= 3) {
        p->state = DW_PWR_SHUTDOWN;
        p->shutdown_at = now + DW_SHUTDOWN_NOTICE_MS;
    }
    if (p->state == DW_PWR_SHUTDOWN) {
        /* Keep the notice readable at a low level, then go dark. */
        return (int32_t)(now - p->shutdown_at) < 0 ? 20 : 0;
    }
    uint32_t idle = now - p->last_activity;
    uint32_t timeout = (uint32_t)dw_timeout_s[p->timeout_idx < 4 ? p->timeout_idx : 1] * 1000u;
    if (p->keep_awake) {
        p->state = DW_PWR_ON;
    } else if (idle >= timeout) {
        p->state = DW_PWR_OFF;
    } else if (idle + DW_DIM_BEFORE_MS >= timeout && p->state == DW_PWR_ON) {
        p->state = DW_PWR_DIM;
    }
    return dw_power_target_pct(p);
}
