/* OpenE87 - hardware abstraction.
 *
 * Everything the portable core and the LVGL UI need from the board goes through
 * these functions. Two implementations exist:
 *   port/dw_port_host.c  - simulation for macOS/Linux tests (no hardware at all)
 *   port/dw_port_jieli.c - JieLi AC707N SDK mapping (compiled only in the
 *                          isolated build VM; NOT validated on a real E87)
 */
#ifndef DW_HAL_H
#define DW_HAL_H
#include <stdint.h>

/* Monotonic milliseconds since boot (wraps after ~49 days; all users use
 * unsigned subtraction so the wrap is harmless). */
uint32_t dw_hal_ms(void);

/* Real-time clock, seconds since 1970-01-01 00:00:00 UTC.
 * Returns 0 when the RTC delivered a plausible value, -1 otherwise. */
int dw_hal_rtc_read(uint32_t *utc);
void dw_hal_rtc_write(uint32_t utc);

/* Battery: 0..100 %, 255 = unknown. charging: 1 while external power present. */
uint8_t dw_hal_battery_percent(void);
uint8_t dw_hal_charging(void);

/* Display. Backlight 0..100 %. sleep(1) = backlight off, panel + touch off. */
void dw_hal_backlight(uint8_t percent);
void dw_hal_display_sleep(int sleep);

/* Physical buttons, raw level: bit0 = button 1 (BACK), bit1 = button 2 (NEXT). */
uint8_t dw_hal_buttons(void);

/* Small key/value store (wear-levelled VM on JieLi). id is a OpenE87 id 0..1. */
int dw_hal_store_read(uint8_t id, void *buf, uint16_t len);
int dw_hal_store_write(uint8_t id, const void *buf, uint16_t len);

/* Raw NOR access, restricted by the caller to the photo region. */
int dw_hal_flash_read(uint32_t addr, void *buf, uint32_t len);
int dw_hal_flash_erase_4k(uint32_t addr);
int dw_hal_flash_write(uint32_t addr, const void *buf, uint32_t len);

/* Bluetooth LE for the phone link (TEST-004.5: non-blocking, driven by dw_link).
 * request() only queues the on/off for another task and returns at once: 0 = queued,
 * -1 = could not queue. The three queries only read stack state. */
int dw_hal_ble_request(int on);
int dw_hal_ble_stack_ready(void);
int dw_hal_ble_advertising(void);
int dw_hal_ble_connected(void);

/* Deferred Bluetooth start while the SDK keeps a charger boot in charge-only idle mode:
 * state is DW_DEFER_* (dw_guard.h); force asks for an earlier start (recovery hold). */
int dw_hal_bt_defer_state(void);
void dw_hal_bt_force_start(void);

/* Watchdog breadcrumb (DW_BC_*) and the boot-loop guard's verdict for this run. */
void dw_hal_breadcrumb(uint8_t bc);
void dw_hal_guard_info(uint8_t *safe, uint8_t *streak, uint8_t *last_bc, uint16_t *wd_resets);

/* 0 while photo writes to NOR are locked in this build (TEST-004.5 default: locked,
 * the PID 1638 flash map is not confirmed). The port enforces it as well. */
int dw_hal_photo_writes_allowed(void);

/* Long operations call this so the watchdog never fires. */
void dw_hal_wdt_kick(void);

/* Controlled power off (critical battery). Marks the boot record clean first. May not return. */
void dw_hal_power_off(void);

#endif
