/* Display power and battery policy. Pure state machine, driven by dw_power_step(). */
#ifndef DW_POWER_H
#define DW_POWER_H
#include <stdint.h>

enum { DW_PWR_ON, DW_PWR_DIM, DW_PWR_OFF, DW_PWR_SHUTDOWN };

#define DW_BAT_LOW 15      /* % : warning banner, brightness capped */
#define DW_BAT_CRITICAL 5  /* % : save and power off (not while charging) */
#define DW_DIM_BEFORE_MS 5000u
#define DW_SHUTDOWN_NOTICE_MS 3000u

extern const uint8_t dw_brightness_pct[5];
extern const uint8_t dw_timeout_s[4];

typedef struct {
    /* settings */
    uint8_t brightness_idx; /* 0..4 */
    uint8_t timeout_idx;    /* 0..3 */
    /* state */
    uint8_t state;
    uint8_t battery;       /* filtered %, 255 = unknown */
    uint8_t charging;
    uint8_t low;           /* 1 while at or below DW_BAT_LOW (with hysteresis) */
    uint8_t keep_awake;    /* screens such as the phone link hold the display on */
    uint8_t applied_pct;   /* last value sent to the backlight */
    uint8_t critical_count;
    uint32_t last_activity;
    uint32_t shutdown_at;
} dw_power;

void dw_power_init(dw_power *p, uint32_t now);
/* Touch or button. Returns 1 when the event only woke the display and must not
 * be handled as a UI action. */
int dw_power_activity(dw_power *p, uint32_t now);
/* Feed a raw battery reading (call about once per second). */
void dw_power_battery(dw_power *p, uint8_t raw_percent, uint8_t charging);
/* Advance timers. Returns the backlight % that should be applied now. */
uint8_t dw_power_step(dw_power *p, uint32_t now);
uint8_t dw_power_target_pct(const dw_power *p);

#endif
