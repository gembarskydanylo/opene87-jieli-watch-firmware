/* Host simulation of dw_hal.h for tests. Every input is a global the tests control.
 * The flash model enforces NOR semantics: a write can only clear bits, so writing
 * without a preceding erase is caught. */
#include "dw_port_host.h"
#include <string.h>

host_sim_t sim;

void host_sim_reset(void)
{
    memset(&sim, 0, sizeof sim);
    memset(sim.flash, 0xFF, sizeof sim.flash);
    sim.battery = 80;
    sim.rtc_ok = 1;
    sim.rtc_utc = 1781258400u; /* 2026-06-12 10:00:00 UTC */
    sim.ble_stack = 1;
}

uint32_t dw_hal_ms(void) { return sim.ms; }

int dw_hal_rtc_read(uint32_t *utc)
{
    if (!sim.rtc_ok) {
        return -1;
    }
    /* The simulated RTC advances with simulated time. */
    *utc = sim.rtc_utc + (sim.ms - sim.rtc_set_ms) / 1000;
    return 0;
}

void dw_hal_rtc_write(uint32_t utc)
{
    sim.rtc_utc = utc;
    sim.rtc_set_ms = sim.ms;
    sim.rtc_ok = 1;
    sim.rtc_writes++;
}

uint8_t dw_hal_battery_percent(void) { return sim.battery; }
uint8_t dw_hal_charging(void) { return sim.charging; }
void dw_hal_backlight(uint8_t p) { sim.backlight = p; sim.backlight_calls++; }
void dw_hal_display_sleep(int s) { sim.display_sleep = (uint8_t)s; }
uint8_t dw_hal_buttons(void) { return sim.buttons; }

int dw_hal_store_read(uint8_t id, void *buf, uint16_t len)
{
    if (id > 1 || !sim.store_len[id] || len != sim.store_len[id]) {
        return -1;
    }
    memcpy(buf, sim.store[id], len);
    return len;
}

int dw_hal_store_write(uint8_t id, const void *buf, uint16_t len)
{
    if (id > 1 || len > sizeof sim.store[0]) {
        return -1;
    }
    memcpy(sim.store[id], buf, len);
    sim.store_len[id] = len;
    sim.store_writes++;
    return len;
}

int dw_hal_flash_read(uint32_t addr, void *buf, uint32_t len)
{
    if (addr + len > sizeof sim.flash || addr + len < addr) {
        return -1;
    }
    memcpy(buf, sim.flash + addr, len);
    sim.flash_reads++;
    return 0;
}

int dw_hal_flash_erase_4k(uint32_t addr)
{
    if (addr & 0xFFF || addr >= sizeof sim.flash || sim.fail_flash) {
        return -1;
    }
    memset(sim.flash + addr, 0xFF, 0x1000);
    sim.erases++;
    return 0;
}

int dw_hal_flash_write(uint32_t addr, const void *buf, uint32_t len)
{
    if (addr + len > sizeof sim.flash || sim.fail_flash) {
        return -1;
    }
    const uint8_t *p = buf;
    for (uint32_t i = 0; i < len; i++) {
        if ((sim.flash[addr + i] & p[i]) != p[i]) {
            sim.write_without_erase++;
        }
        sim.flash[addr + i] &= p[i];
    }
    sim.flash_writes++;
    return 0;
}

/* BLE model: a queued command takes effect at once unless the test breaks it.
 * ble_queue_fail: the queue rejects; ble_adv_broken: enable never starts advertising;
 * ble_disc_stuck: a link survives the disable (controller never drops it). */
int dw_hal_ble_request(int on)
{
    if (sim.ble_queue_fail) {
        return -1;
    }
    sim.ble_requests++;
    sim.ble_last_req = (uint8_t)(on ? 1 : 2);
    if (!sim.ble_stack) {
        return 0; /* posted, but nothing listens: the state machine must not care */
    }
    sim.ble_on = (uint8_t)(on != 0);
    if (!on && !sim.ble_disc_stuck) {
        sim.ble_connected = 0;
    }
    return 0;
}
int dw_hal_ble_stack_ready(void) { return sim.ble_stack; }
int dw_hal_ble_advertising(void) { return sim.ble_stack && sim.ble_on && !sim.ble_connected && !sim.ble_adv_broken; }
int dw_hal_ble_connected(void) { return sim.ble_stack && sim.ble_connected; }
int dw_hal_bt_defer_state(void) { return sim.defer_state; }
void dw_hal_bt_force_start(void) { sim.defer_forced = 1; }
void dw_hal_breadcrumb(uint8_t bc) { sim.breadcrumb = bc; }
void dw_hal_guard_info(uint8_t *safe, uint8_t *streak, uint8_t *last_bc, uint16_t *wd_resets)
{
    *safe = sim.safe_mode;
    *streak = sim.boot_streak;
    *last_bc = sim.last_bc;
    *wd_resets = sim.wd_resets;
}
int dw_hal_photo_writes_allowed(void) { return sim.photo_writes; }
void dw_hal_wdt_kick(void) { sim.wdt_kicks++; }
void dw_hal_power_off(void) { sim.powered_off = 1; }

void opene87_port_send(uint8_t cmd, const uint8_t *payload, uint16_t len)
{
    sim.tx_cmd = cmd;
    sim.tx_len = len > sizeof sim.tx ? sizeof sim.tx : len;
    memcpy(sim.tx, payload, sim.tx_len);
    sim.tx_count++;
}
