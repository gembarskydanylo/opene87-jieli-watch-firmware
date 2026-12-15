/* OpenE87 - watchdog policy, boot-loop guard, deferred Bluetooth start (TEST-004.5).
 *
 * Pure logic, no hardware access: the JieLi port feeds it measurements and executes
 * the returned action. Host tests drive every branch.
 *
 * 1. Software watchdog (dw_wd). The SDK idle task feeds the hardware WDT, so a UI task
 *    that blocks forever (pends on a semaphore that never comes) never resets the chip;
 *    this was the TEST-004.2 hang. dw_wd_tick() runs once per second in the hardware
 *    timer ISR and only reads two words. At DW_WD_SOFT_S stale seconds it asks the
 *    app_core task to record the cause and reset (DW_WD_SAVE); if that task is stuck
 *    too, it resets directly at the hard limit (DW_WD_RESET). While a Qix OTA transfer
 *    is active the BT task may starve the UI for many seconds (staging erase), so the
 *    count pauses, for at most DW_WD_OTA_PAUSE_S.
 *
 * 2. Boot-loop guard (dw_bootrec). A record in VM is marked "running" at every boot.
 *    Finding it still marked at the next boot means the previous run ended without a
 *    controlled power off; DW_GUARD_STABLE_MS of uptime clears the streak. Three
 *    unclean boots in a row -> safe mode (no automatic Bluetooth). From six on, the
 *    watchdog waits DW_WD_SLOW_S instead of DW_WD_HARD_S, so a persistent fault costs
 *    one reboot every five minutes instead of one every 15 s. The streak saturates, so
 *    a boot loop stops writing flash.
 *
 * 3. Deferred Bluetooth start (dw_btdefer). With the charger attached and a battery
 *    under the SDK's power-on voltage, the SDK parks in charge-only idle mode where the
 *    BT stack never starts (kept as is: TEST-004.3's "if (0)" bypass is removed). Once
 *    the battery has recovered - charger present, no low-voltage flag, vbat above the
 *    SDK threshold plus a margin for DW_DEFER_GOOD_N consecutive samples, and at least
 *    DW_DEFER_MIN_CHARGE_MS of charging - the port starts BT through the same mode
 *    switch the SDK uses for a long power-key press in that mode. A recovery request
 *    (both buttons) shortens the wait but never lowers the voltage requirement below
 *    the SDK threshold. In safe mode only a recovery request starts BT.
 */
#ifndef DW_GUARD_H
#define DW_GUARD_H
#include <stdint.h>

/* ---- software watchdog ---- */
#define DW_WD_SOFT_S 10u
#define DW_WD_HARD_S 15u
#define DW_WD_SLOW_S 300u
#define DW_WD_OTA_PAUSE_S 180u
enum { DW_WD_NONE, DW_WD_SAVE, DW_WD_RESET };

typedef struct {
    uint32_t last_hb;
    uint16_t stale_s, ota_s;
    uint16_t limit_s; /* DW_WD_HARD_S or DW_WD_SLOW_S */
    uint8_t save_requested;
} dw_wd;

void dw_wd_init(dw_wd *w, uint16_t limit_s);
int dw_wd_tick(dw_wd *w, uint32_t heartbeat, int ota_active);

/* ---- boot record (stored in VM, 12 bytes) ---- */
#define DW_GUARD_MAGIC 0xD7u
#define DW_GUARD_STABLE_MS (120u * 1000u)
#define DW_GUARD_SAFE_STREAK 3u
#define DW_GUARD_SLOW_STREAK 6u
#define DW_GUARD_STREAK_MAX 7u

enum { DW_CAUSE_NONE, DW_CAUSE_UNCLEAN, DW_CAUSE_WATCHDOG, DW_CAUSE_POWEROFF };
/* Breadcrumbs: what the UI task was doing when the watchdog fired. */
enum {
    DW_BC_NONE, DW_BC_SERVICE, DW_BC_LVGL, DW_BC_LCD_SLEEP, DW_BC_LCD_WAKE, DW_BC_PROTO,
    DW_BC_FLASH, DW_BC_STORE, DW_BC_POWEROFF, DW_BC_BLE_CMD, DW_BC_COUNT
};

typedef struct {
    uint8_t magic, running, streak, last_cause;
    uint8_t last_bc, safe, reserved[2];
    uint16_t wd_resets, boots;
} dw_bootrec;

/* At boot: rec as read from VM (valid = read succeeded and magic matches).
 * Updates rec for the new run; returns 1 if it must be written back. */
int dw_boot_begin(dw_bootrec *rec, int valid);
/* Every loop: returns 1 once, when the run became stable and rec must be written. */
int dw_boot_stable(dw_bootrec *rec, uint32_t uptime_ms);
/* Before a deliberate reset by the watchdog / a controlled power off. */
void dw_boot_mark(dw_bootrec *rec, uint8_t cause, uint8_t bc);
uint16_t dw_boot_wd_limit(const dw_bootrec *rec);
const char *dw_bc_name(uint8_t bc);

/* ---- deferred Bluetooth start ---- */
#define DW_DEFER_MARGIN_MV 400u   /* 3100 + 400 = 3.5 V measured under charge */
#define DW_DEFER_FORCE_MARGIN_MV 100u
#define DW_DEFER_GOOD_N 20u
#define DW_DEFER_FORCE_GOOD_N 3u
#define DW_DEFER_MIN_CHARGE_MS (60u * 1000u)
enum { DW_DEFER_IDLE, DW_DEFER_WAITING, DW_DEFER_STARTED, DW_DEFER_UNPLUGGED };

typedef struct {
    uint8_t state, good, force, safe;
    uint16_t threshold_mv, last_mv;
    uint32_t since;
} dw_btdefer;

/* charge_idle: the SDK parked the boot in charge-only idle mode (BT stack not started). */
void dw_btdefer_init(dw_btdefer *d, int charge_idle, uint16_t threshold_mv, int safe, uint32_t now);
void dw_btdefer_force(dw_btdefer *d);
/* One sample (call about once a second). Returns 1 exactly once: start BT now. */
int dw_btdefer_step(dw_btdefer *d, uint32_t now, int charger, uint16_t vbat_mv, int lvd_low);

#endif
