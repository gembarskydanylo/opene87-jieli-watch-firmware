#ifndef DW_PORT_HOST_H
#define DW_PORT_HOST_H
#include <stdint.h>
#include "../core/dw_hal.h"

typedef struct {
    uint32_t ms;
    uint32_t rtc_utc, rtc_set_ms;
    uint8_t rtc_ok, battery, charging, backlight, display_sleep, buttons;
    uint8_t ble_on, ble_connected, powered_off, fail_flash;
    uint8_t ble_stack, ble_queue_fail, ble_adv_broken, ble_disc_stuck, ble_last_req;
    uint32_t ble_requests;
    uint8_t defer_state, defer_forced, breadcrumb, safe_mode, boot_streak, last_bc, photo_writes;
    uint16_t wd_resets;
    uint8_t store[2][64];
    uint16_t store_len[2];
    uint8_t flash[4u << 20];
    uint32_t store_writes, erases, flash_writes, flash_reads, write_without_erase;
    uint32_t rtc_writes, wdt_kicks, backlight_calls;
    uint8_t tx_cmd, tx[64];
    uint16_t tx_len;
    uint32_t tx_count;
} host_sim_t;

extern host_sim_t sim;
void host_sim_reset(void);
void opene87_port_send(uint8_t cmd, const uint8_t *payload, uint16_t len);

#endif
