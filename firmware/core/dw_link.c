#include "dw_link.h"
#include <string.h>

void dw_link_init(dw_link *l)
{
    memset(l, 0, sizeof *l);
    l->state = DW_LINK_OFF;
}

static void enter(dw_link *l, uint8_t st, uint32_t now)
{
    l->state = st;
    l->since = now;
    l->gap = 0;
}

void dw_link_want(dw_link *l, int on, uint32_t now)
{
    uint8_t w = (uint8_t)(on != 0);
    if (w == l->want) {
        return;
    }
    l->want = w;
    l->fails = 0;
    l->stop_tries = 0;
    l->retry_at = now;
}

static uint32_t backoff_ms(uint8_t fails)
{
    uint32_t b = 1000u;
    for (uint8_t i = 1; i < fails && b < DW_LINK_BACKOFF_MAX_MS; i++) {
        b *= 2u;
    }
    return b > DW_LINK_BACKOFF_MAX_MS ? DW_LINK_BACKOFF_MAX_MS : b;
}

static int start(dw_link *l, uint32_t now)
{
    enter(l, DW_LINK_STARTING, now);
    l->starts++;
    return DW_LINK_CMD_ON;
}

static int stop(dw_link *l, uint32_t now)
{
    enter(l, DW_LINK_STOPPING, now);
    l->stops++;
    return DW_LINK_CMD_OFF;
}

static void start_failed(dw_link *l, uint32_t now)
{
    l->fails++;
    if (l->fails >= DW_LINK_MAX_FAILS) {
        enter(l, DW_LINK_FAULT, now);
        l->faults++;
        l->retry_at = now + DW_LINK_FAULT_RETRY_MS;
    } else {
        enter(l, DW_LINK_BACKOFF, now);
        l->retry_at = now + backoff_ms(l->fails);
    }
}

/* now - t >= 0 in wrap-safe arithmetic */
static int reached(uint32_t now, uint32_t t) { return (int32_t)(now - t) >= 0; }

int dw_link_step(dw_link *l, uint32_t now, int stack_ready, int adv_on, int connected)
{
    if (!l->want) {
        switch (l->state) {
        case DW_LINK_OFF:
            /* The stack re-enabled the radio behind our back (auto-advertise on a
             * disconnect event): turn it off again, without blocking. */
            if (stack_ready && (adv_on || connected)) {
                return stop(l, now);
            }
            return DW_LINK_CMD_NONE;
        case DW_LINK_WAIT_STACK:
        case DW_LINK_BACKOFF:
            enter(l, DW_LINK_OFF, now);
            return DW_LINK_CMD_NONE;
        case DW_LINK_STOPPING:
            if (!stack_ready || (!adv_on && !connected)) {
                enter(l, DW_LINK_OFF, now);
                l->stop_tries = 0;
                return DW_LINK_CMD_NONE;
            }
            if (now - l->since >= DW_LINK_STOP_TIMEOUT_MS) {
                l->timeouts++;
                if (l->stop_tries < DW_LINK_STOP_RETRIES) {
                    l->stop_tries++;
                    return stop(l, now);
                }
                enter(l, DW_LINK_FAULT, now);
                l->faults++;
                l->retry_at = now + DW_LINK_FAULT_RETRY_MS;
            }
            return DW_LINK_CMD_NONE;
        case DW_LINK_FAULT:
            if (!stack_ready || (!adv_on && !connected)) {
                enter(l, DW_LINK_OFF, now);
                l->stop_tries = 0;
                return DW_LINK_CMD_NONE;
            }
            if (reached(now, l->retry_at)) {
                l->retry_at = now + DW_LINK_FAULT_RETRY_MS;
                l->stops++;
                return DW_LINK_CMD_OFF; /* keep asking, stay in FAULT */
            }
            return DW_LINK_CMD_NONE;
        default: /* STARTING, ADVERTISING, CONNECTED */
            if (!stack_ready) {
                enter(l, DW_LINK_OFF, now);
                return DW_LINK_CMD_NONE;
            }
            l->stop_tries = 0;
            return stop(l, now);
        }
    }

    /* wanted on */
    if (!stack_ready) {
        if (l->state != DW_LINK_WAIT_STACK && l->state != DW_LINK_FAULT) {
            enter(l, DW_LINK_WAIT_STACK, now);
        }
        return DW_LINK_CMD_NONE;
    }
    switch (l->state) {
    case DW_LINK_OFF:
    case DW_LINK_WAIT_STACK:
        return start(l, now);
    case DW_LINK_STOPPING:
        /* wanted again while a stop is in flight: wait for it to settle (or time
         * out) so on/off commands never interleave in the stack */
        if ((!adv_on && !connected) || now - l->since >= DW_LINK_STOP_TIMEOUT_MS) {
            return start(l, now);
        }
        return DW_LINK_CMD_NONE;
    case DW_LINK_STARTING:
        if (connected) {
            enter(l, DW_LINK_CONNECTED, now);
            l->fails = 0;
        } else if (adv_on) {
            enter(l, DW_LINK_ADVERTISING, now);
            l->fails = 0;
        } else if (now - l->since >= DW_LINK_START_TIMEOUT_MS) {
            l->timeouts++;
            start_failed(l, now);
        }
        return DW_LINK_CMD_NONE;
    case DW_LINK_ADVERTISING:
        if (connected) {
            enter(l, DW_LINK_CONNECTED, now);
        } else if (adv_on) {
            l->gap = 0;
        } else if (!l->gap) {
            l->gap = 1;
            l->since = now;
        } else if (now - l->since >= DW_LINK_ADV_GRACE_MS) {
            return start(l, now); /* advertising was lost: re-enable */
        }
        return DW_LINK_CMD_NONE;
    case DW_LINK_CONNECTED:
        if (!connected) {
            /* link dropped (phone left / aborted connect): the stack normally
             * re-advertises by itself; ADVERTISING's grace re-enables it if not */
            enter(l, DW_LINK_ADVERTISING, now);
            l->gap = (uint8_t)!adv_on;
        }
        return DW_LINK_CMD_NONE;
    case DW_LINK_BACKOFF:
    case DW_LINK_FAULT:
        if (connected) {
            enter(l, DW_LINK_CONNECTED, now);
            l->fails = 0;
            return DW_LINK_CMD_NONE;
        }
        if (reached(now, l->retry_at)) {
            uint8_t fails = l->fails;
            int cmd = start(l, now);
            l->fails = fails;
            return cmd;
        }
        return DW_LINK_CMD_NONE;
    }
    return DW_LINK_CMD_NONE;
}

void dw_link_cmd_failed(dw_link *l, uint32_t now)
{
    l->cmd_errors++;
    if (l->state == DW_LINK_STARTING) {
        start_failed(l, now);
    } else if (l->state == DW_LINK_STOPPING) {
        l->since = now - DW_LINK_STOP_TIMEOUT_MS; /* retry on the next step */
    } else if (l->state == DW_LINK_FAULT) {
        l->retry_at = now + 1000u;
    }
}

const char *dw_link_state_name(uint8_t state)
{
    static const char *const n[] = {"OFF", "WAIT_STACK", "STARTING", "ADVERTISING",
                                    "CONNECTED", "STOPPING", "BACKOFF", "FAULT"};
    return state < sizeof n / sizeof n[0] ? n[state] : "?";
}
