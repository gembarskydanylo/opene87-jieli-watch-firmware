/* OpenE87 - app_core side of the JieLi port (TEST-004.5). EXPERIMENTAL, DO-NOT-FLASH.
 *
 * Runs outside the UI task so that a blocked UI can be detected and the Bluetooth
 * stack is only driven from the task the SDK itself uses for it:
 *   - opene87_core_init()      app_core, once at boot (called from app_main.c): boot-loop
 *                            record, deferred-BT decision, 1 s service timer.
 *   - opene87_core_tick()      app_core, every second (sys_timer): deferred BT start,
 *                            stability bookkeeping.
 *   - opene87_wd_isr()         hardware timer ISR, every second: software watchdog.
 *   - opene87_wd_save()        app_core, queued from the ISR: records the cause, resets.
 *   - opene87_core_ble_request() UI task: queues a BLE on/off to app_core, never waits.
 * All calls map to SDK APIs already used by the stock firmware for the same purpose
 * (idle.c for the mode switch, chgbox_det.c for queueing from an ISR, idle.c for the
 * VM flush before a reset).
 */
#ifdef CONFIG_OPENE87_OS
#include "system/includes.h"
#include "asm/charge.h"
#include "app_main.h"
#include "app_msg.h"
#include "gpadc.h"
#include "../core/dw_guard.h"

#define DW_CFG_ID_GUARD 43 /* user VM id 43: unused in user_cfg_id.h (41..43 free) */

/* Same measurement as the SDK's check_vbat_low_power() (battery_level.c get_vbat_voltage,
 * a static there): PMU VBAT channel through its divider, in mV. */
static u16 opene87_vbat_mv(void)
{
    return (u16)(adc_get_voltage(AD_CH_PMU_VBAT) * AD_CH_PMU_VBAT_DIV);
}
extern u32 adc_check_vbat_lowpower();
extern u8 get_ota_status();
extern u8 get_vm_ram_storage_enable(void);
extern u8 get_vm_ram_storage_in_irq_enable(void);
extern void opene87_port_ble_apply(int on); /* lvgl_main.c (owns the static BLE intent) */
extern u32 timer_get_ms(void);

volatile u32 opene87_heartbeat;   /* UI loop pass counter */
volatile u8 opene87_bc;           /* UI breadcrumb (DW_BC_*) */
static volatile u8 force_req;   /* UI: recovery asked for Bluetooth */
static volatile u8 core_ready, wd_armed;
static dw_bootrec rec;
static dw_wd wd;
static dw_btdefer defer;
static u8 stable_done;

static void rec_write(void)
{
    syscfg_write(DW_CFG_ID_GUARD, &rec, sizeof rec);
}

void opene87_core_init(int charge_idle)
{
    int ok = syscfg_read(DW_CFG_ID_GUARD, &rec, sizeof rec) == sizeof rec;
    if (dw_boot_begin(&rec, ok)) {
        rec_write();
    }
    dw_wd_init(&wd, dw_boot_wd_limit(&rec));
    dw_btdefer_init(&defer, charge_idle, app_var.poweroff_tone_v, rec.safe, timer_get_ms());
    printf("opene87: boot streak=%d safe=%d last=%d/%s defer=%d\n", rec.streak, rec.safe,
           rec.last_cause, dw_bc_name(rec.last_bc), defer.state);
    extern void opene87_core_tick(void *priv);
    sys_timer_add(NULL, opene87_core_tick, 1000);
    core_ready = 1;
}

void opene87_core_tick(void *priv)
{
    u32 now = timer_get_ms();
    if (!stable_done && dw_boot_stable(&rec, now)) {
        rec_write();
    }
    if (now >= DW_GUARD_STABLE_MS) {
        stable_done = 1;
    }
    if (force_req) {
        dw_btdefer_force(&defer);
    }
    if (defer.state == DW_DEFER_WAITING &&
        dw_btdefer_step(&defer, now, get_charge_online_flag(), opene87_vbat_mv(),
                        adc_check_vbat_lowpower() != 0)) {
        /* Same transition the SDK performs for a long power-key press in idle mode
         * (mode/idle/idle.c idle_key_poweron_deal). */
        printf("opene87: deferred BT start, vbat=%d mV\n", defer.last_mv);
        app_var.goto_poweroff_flag = 0;
        app_var.play_poweron_tone = 0;
        app_send_message(APP_MSG_GOTO_MODE, APP_MODE_BT);
    }
}

/* app_core, queued by the watchdog ISR: record why, then reset. */
static void opene87_wd_save(void)
{
    dw_boot_mark(&rec, DW_CAUSE_WATCHDOG, opene87_bc);
    rec_write();
    if (get_vm_ram_storage_enable() || get_vm_ram_storage_in_irq_enable()) {
        vm_flush2flash(1);
    }
    printf("opene87: watchdog reset, UI stuck in %s\n", dw_bc_name(opene87_bc));
    cpu_reset();
}

/* Hardware timer ISR (usr_timer, 1 s): reads two words, never blocks. */
static void opene87_wd_isr(void *priv)
{
    int a = dw_wd_tick(&wd, opene87_heartbeat, get_ota_status());
    if (a == DW_WD_SAVE) {
        int msg[2] = {(int)opene87_wd_save, 0};
        os_taskq_post_type("app_core", Q_CALLBACK, 2, msg); /* allowed from IRQ, see chgbox_det.c */
    } else if (a == DW_WD_RESET) {
        cpu_reset(); /* app_core did not save in time: it is stuck too */
    }
}

/* UI task, right before its endless loop. */
void opene87_core_wd_arm(void)
{
    if (!wd_armed) {
        wd_armed = 1;
        if (!core_ready) {
            dw_wd_init(&wd, DW_WD_HARD_S);
        }
        usr_timer_add(NULL, opene87_wd_isr, 1000, 0);
    }
}

static void ble_apply_cb(int on)
{
    opene87_port_ble_apply(on);
}

/* UI task: queue, never wait. Returns 0 when queued. */
int opene87_core_ble_request(int on)
{
    int msg[3] = {(int)ble_apply_cb, 1, on ? 1 : 0};
    return os_taskq_post_type("app_core", Q_CALLBACK, 3, msg) == OS_NO_ERR ? 0 : -1;
}

void opene87_core_force_bt(void) { force_req = 1; }
int opene87_core_defer_state(void) { return defer.state; }
u16 opene87_core_defer_mv(void) { return defer.last_mv; }
const dw_bootrec *opene87_core_bootrec(void) { return &rec; }

/* UI task: controlled power off. */
void opene87_core_mark_poweroff(void)
{
    dw_boot_mark(&rec, DW_CAUSE_POWEROFF, DW_BC_POWEROFF);
    rec_write();
}

#endif /* CONFIG_OPENE87_OS */
