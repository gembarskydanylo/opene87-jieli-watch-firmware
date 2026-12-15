/* OpenE87 - non-blocking Bluetooth LE link state machine (TEST-004.5).
 *
 * Replaces the direct ble_on()/ble_off() calls from the UI task. In TEST-004.2..004.4
 * the UI task called into the BT stack itself, and ble_off() waited up to 1.5 s for the
 * controller to drop a link. Here the UI only states what it wants; dw_link_step() runs
 * every UI loop pass, never waits, and returns at most one command, which the port
 * queues to another task (app_core on JieLi). Every transition has a timeout, failed
 * starts back off (1, 2, 4, 8 s), and repeated failures end in FAULT, which retries
 * slowly instead of blocking or spinning.
 *
 * Inputs are sampled each step: stack_ready (BLE stack initialised: false while the
 * SDK keeps the watch in charge-only idle mode), adv_on (advertising enabled in the
 * stack) and connected (at least one LE link).
 */
#ifndef DW_LINK_H
#define DW_LINK_H
#include <stdint.h>

enum {
    DW_LINK_OFF,        /* radio off, nothing wanted */
    DW_LINK_WAIT_STACK, /* wanted, but the BLE stack is not running yet */
    DW_LINK_STARTING,   /* enable command queued, waiting for advertising */
    DW_LINK_ADVERTISING,
    DW_LINK_CONNECTED,
    DW_LINK_STOPPING,   /* disable command queued, waiting for adv off + link down */
    DW_LINK_BACKOFF,    /* a start failed, next try at retry_at */
    DW_LINK_FAULT       /* too many failures: slow retry, UI shows an error */
};
enum { DW_LINK_CMD_NONE, DW_LINK_CMD_ON, DW_LINK_CMD_OFF };

#define DW_LINK_START_TIMEOUT_MS 3000u
#define DW_LINK_STOP_TIMEOUT_MS 3000u
#define DW_LINK_ADV_GRACE_MS 2000u   /* adv may pause briefly around a disconnect */
#define DW_LINK_BACKOFF_MAX_MS 8000u
#define DW_LINK_MAX_FAILS 5u
#define DW_LINK_FAULT_RETRY_MS 30000u
#define DW_LINK_STOP_RETRIES 2u

typedef struct {
    uint8_t state, want, fails, stop_tries;
    uint32_t since;    /* entry time of the current state (or of the adv gap) */
    uint32_t retry_at; /* BACKOFF / FAULT */
    uint8_t gap;       /* ADVERTISING: adv seen off, since = start of the gap */
    /* diagnostics */
    uint16_t starts, stops, timeouts, cmd_errors, faults;
} dw_link;

void dw_link_init(dw_link *l);
/* The UI's wish. Changing it resets the failure count. */
void dw_link_want(dw_link *l, int on, uint32_t now);
/* One step. Returns DW_LINK_CMD_* for the caller to queue (never executes it). */
int dw_link_step(dw_link *l, uint32_t now, int stack_ready, int adv_on, int connected);
/* The command returned by the last step could not be queued. */
void dw_link_cmd_failed(dw_link *l, uint32_t now);
const char *dw_link_state_name(uint8_t state);

#endif
