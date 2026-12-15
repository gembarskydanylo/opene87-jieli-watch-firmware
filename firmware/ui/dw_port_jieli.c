/* OpenE87 - JieLi AC707N (BR35) SDK port, e87 badge profile.
 *
 * Built only inside the isolated build VM together with the SDK at d0167685 +
 * badge-menu.patch. NOT validated on hardware. Every function maps to an API the
 * badge firmware itself already uses (see lvgl_main.c / qix_raw_flash.c), except
 * rtc_read_time/rtc_write_time (SDK rtc.h, board_init calls rtc_dev_init when
 * TCFG_APP_RTC_EN) and syscfg_read/write (VM user ids 48/49, free in user_cfg_id.h).
 *
 * Lives next to lvgl_main.c in the SDK tree (apps/common/ui/lvgl_v8/), so "lvgl.h"
 * and "opene87_os.h" resolve from the same directory; the core sits in apps/common/ui/core.
 */
#ifdef CONFIG_OPENE87_OS
#include "system/includes.h"
#include "asm/charge.h"
#include "key_driver.h"
#include "rtc/rtc.h"
#include "syscfg_id.h"
#include "lvgl.h"
#include "opene87_os.h"
#include "../core/dw_hal.h"
#include "../core/dw_photo.h"
#include "../core/dw_time.h"
#include "../core/dw_guard.h"

#define DW_CFG_ID_BASE 48 /* user VM ids 48 (settings) and 49 (records) */
#define DW_FLASH_LO 0x280000u
#define DW_FLASH_HI 0x33E000u
/* TEST-004.5 locked photo writes until the PID 1638 flash map was confirmed.
 * Sky Island 2.2 unlocks them (owner's request, 14.12.2026). Evidence on THIS unit:
 *  - the image's own layout (UFW JLFS) ends at 0x114000: CODE+VM+BTIF+EXIF; nothing of
 *    the running firmware lives above it;
 *  - two single-bank Qix OTAs (TEST-004.2 on 13.12, Sky Island 2.1 on 14.12) erased and
 *    rewrote [0x17E000, ~0x286000) as staging and the watch booted both times, so that
 *    span is scratch and the flash is >= 4 MB (a 2 MB part would have wrapped onto the
 *    boot code at 0x200000 and bricked it);
 *  - the photo window [0x280000, 0x33E000) sits inside the SDK's E87 scratch region
 *    [0x17E000, 0x3BE000) (qix_raw_flash.c map); writes outside it are refused below.
 * Consequence: the next OTA's staging erase overwrites the start of slot 0, so photos
 * may need re-uploading after a firmware update (CRC check drops a damaged slot). */
#define OPENE87_PHOTO_FLASH_UNLOCK 1
#ifdef OPENE87_PHOTO_FLASH_UNLOCK
#define DW_PHOTO_WRITES 1
#else
#define DW_PHOTO_WRITES 0
#endif

extern u32 timer_get_ms(void);
extern u8 get_vbat_percent(void);
extern int lcd_drv_backlight_ctrl(u8 percent);
extern int lcd_sleep_ctrl(u8 enter);
extern void lcd_reinit_wait_finish(void);
extern void badge_touch_set_enable(u8 en);
extern volatile u8 g_badge_adkey_kv;
extern int tzflash_read(void *buf, u32 len, u32 offset);
extern int tzflash_write(const void *buf, u32 len, u32 offset);
extern int tzflash_ioctl(u32 cmd, u32 arg);
extern u8 bt_rcsp_ble_conn_num(void);
extern void wdt_clear(void);
extern u8 bt_ble_get_adv_enable(void);
extern u8 opene87_ble_stack_ready(void);                      /* ble_rcsp_server.c (OpenE87 patch) */
extern int opene87_core_ble_request(int on);                  /* opene87_core_jieli.c */
extern int opene87_core_defer_state(void);
extern void opene87_core_force_bt(void);
extern const dw_bootrec *opene87_core_bootrec(void);
extern void opene87_core_mark_poweroff(void);
extern volatile u8 opene87_bc;
extern void opene87_qix_send(u8 cmd, const u8 *p, u16 len);  /* qix_ota_server.c */
extern void sys_enter_soft_poweroff(int reason);

uint32_t dw_hal_ms(void) { return timer_get_ms(); }

int dw_hal_rtc_read(uint32_t *utc)
{
    struct sys_time t;
    rtc_read_time(&t);
    dw_tm tm = {t.year, t.month, t.day, t.hour, t.min, t.sec, 0, 0};
    uint32_t v = dw_mktime_utc(&tm); /* the RTC holds UTC in OpenE87 */
    if (!v || v < DW_TIME_MIN_VALID) {
        return -1;
    }
    *utc = v;
    return 0;
}

void dw_hal_rtc_write(uint32_t utc)
{
    static const dw_tz z = {0, DW_DST_NONE};
    dw_tm tm;
    dw_localtime(utc, &z, &tm);
    struct sys_time t;
    t.year = tm.year;
    t.month = tm.month;
    t.day = tm.day;
    t.hour = tm.hour;
    t.min = tm.min;
    t.sec = tm.sec;
    rtc_write_time(&t);
}

uint8_t dw_hal_battery_percent(void)
{
    u8 p = get_vbat_percent();
    return p > 100 ? 255 : p;
}

uint8_t dw_hal_charging(void) { return get_charge_online_flag(); }

void dw_hal_backlight(uint8_t percent) { lcd_drv_backlight_ctrl(percent); }

void dw_hal_display_sleep(int sleep)
{
    /* Same sequence as the proven badge lock/wake (lvgl_main.c badge_lock_enter/wake).
     * lcd_reinit_wait_finish() pends on the lcd_init task's semaphore WITHOUT a timeout
     * (lcd_drive.c); the breadcrumb names it if the software watchdog ever fires here. */
    u8 bc = opene87_bc;
    if (sleep) {
        opene87_bc = DW_BC_LCD_SLEEP;
        /* Audit A1: let a DMA flush that is still in flight finish before the panel loses power
         * (bounded: at most 20 ticks, then power down anyway). */
        lv_disp_t *d = lv_disp_get_default();
        for (int i = 0; d && d->driver && d->driver->draw_buf && d->driver->draw_buf->flushing && i < 20; i++) {
            os_time_dly(1);
        }
        badge_touch_set_enable(0);
        lcd_sleep_ctrl(1);
    } else {
        opene87_bc = DW_BC_LCD_WAKE;
        lcd_sleep_ctrl(0);
        lcd_reinit_wait_finish();
        badge_touch_set_enable(1);
    }
    opene87_bc = bc;
}

uint8_t dw_hal_buttons(void)
{
    u8 kv = g_badge_adkey_kv; /* level, refreshed by the 10 ms key scan */
    if (kv == KEY_AD_NUM0) return 1;
    if (kv == KEY_AD_NUM1) return 2;
    if (kv == KEY_AD_NUM2) return 3; /* both */
    return 0;
}

int dw_hal_store_read(uint8_t id, void *buf, uint16_t len)
{
    return id > 1 ? -1 : syscfg_read(DW_CFG_ID_BASE + id, buf, len);
}

int dw_hal_store_write(uint8_t id, const void *buf, uint16_t len)
{
    u8 bc = opene87_bc;
    opene87_bc = DW_BC_STORE;
    int r = id > 1 ? -1 : syscfg_write(DW_CFG_ID_BASE + id, buf, len);
    opene87_bc = bc;
    return r;
}

int dw_hal_flash_read(uint32_t addr, void *buf, uint32_t len)
{
    return tzflash_read(buf, len, addr) < 0 ? -1 : 0;
}

/* Writes are confined to the photo slots, whatever the caller asks. */
static int photo_range(uint32_t addr, uint32_t len)
{
    return addr >= DW_FLASH_LO && addr + len <= DW_FLASH_HI && addr + len >= addr;
}

int dw_hal_photo_writes_allowed(void) { return DW_PHOTO_WRITES; }

int dw_hal_flash_erase_4k(uint32_t addr)
{
    if (!DW_PHOTO_WRITES || (addr & 0xFFF) || !photo_range(addr, 0x1000)) {
        return -1;
    }
    opene87_bc = DW_BC_FLASH;
    int r = tzflash_ioctl(200 /* IOCTL_ERASE_SECTOR */, addr) ? -1 : 0;
    opene87_bc = DW_BC_PROTO;
    return r;
}

int dw_hal_flash_write(uint32_t addr, const void *buf, uint32_t len)
{
    if (!DW_PHOTO_WRITES || !photo_range(addr, len)) {
        return -1;
    }
    opene87_bc = DW_BC_FLASH;
    int r = tzflash_write(buf, len, addr) < 0 ? -1 : 0;
    opene87_bc = DW_BC_PROTO;
    return r;
}

int dw_hal_ble_request(int on) { return opene87_core_ble_request(on); }
int dw_hal_ble_stack_ready(void) { return opene87_ble_stack_ready(); }
int dw_hal_ble_advertising(void) { return opene87_ble_stack_ready() && bt_ble_get_adv_enable(); }
int dw_hal_ble_connected(void) { return opene87_ble_stack_ready() && bt_rcsp_ble_conn_num() > 0; }
int dw_hal_bt_defer_state(void) { return opene87_core_defer_state(); }
void dw_hal_bt_force_start(void) { opene87_core_force_bt(); }
void dw_hal_breadcrumb(uint8_t bc) { opene87_bc = bc; }

void dw_hal_guard_info(uint8_t *safe, uint8_t *streak, uint8_t *last_bc, uint16_t *wd_resets)
{
    const dw_bootrec *r = opene87_core_bootrec();
    *safe = r->safe;
    *streak = r->streak;
    *last_bc = r->last_bc;
    *wd_resets = r->wd_resets;
}

void dw_hal_wdt_kick(void) { wdt_clear(); }

void dw_hal_power_off(void)
{
    opene87_bc = DW_BC_POWEROFF;
    opene87_core_mark_poweroff();
    sys_enter_soft_poweroff(0 /* POWEROFF_NORMAL */);
}

void opene87_port_send(uint8_t cmd, const uint8_t *payload, uint16_t len) { opene87_qix_send(cmd, payload, len); }

#endif /* CONFIG_OPENE87_OS */
