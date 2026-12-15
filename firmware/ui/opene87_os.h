/* OpenE87 - public entry points used by the SDK port and the host tests. */
#ifndef OPENE87_OS_H
#define OPENE87_OS_H
#include <stdint.h>

/* Call once, after lv_init() and display/indev registration. */
void opene87_os_start(void);
/* Call from the UI task loop before lv_timer_handler(). Returns the suggested
 * delay in ms until the next call (10 while awake, 30 while the screen is off). */
uint32_t opene87_os_service(void);
/* 0 while the panel is powered down: the loop must not run LVGL rendering then. */
int opene87_os_render_allowed(void);
/* Phone request from the BLE task. Copied into a one-slot mailbox and handled in the
 * UI task. Returns 0 if accepted, -1 when the mailbox is busy (caller replies busy). */
int opene87_os_rx(uint8_t cmd, const uint8_t *payload, uint16_t len);
int opene87_os_owns_cmd(uint8_t cmd);
/* Implemented by the port: send a reply frame to the phone. */
void opene87_port_send(uint8_t cmd, const uint8_t *payload, uint16_t len);

/* Introspection for tests and the diagnostics screen. */
enum {
    PAGE_CLOCK, PAGE_MENU, PAGE_STOPWATCH, PAGE_TIMER, PAGE_ORBIT, PAGE_SNAKE, PAGE_2048,
    PAGE_PHOTOS, PAGE_SETTINGS, PAGE_PHONE, PAGE_GLIDE, PAGE_XO, PAGE_CALC, PAGE_SHUTDOWN, PAGE_COUNT
};
struct opene87_state;
struct opene87_state *opene87_os_state(void);
void opene87_os_event(int ev, int x, int y); /* inject a DW_EV_* (host tests) */

#endif
