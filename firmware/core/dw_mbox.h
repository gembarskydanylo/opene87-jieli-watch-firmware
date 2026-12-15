/* OpenE87 - one-slot mailbox from the BLE task to the UI task (TEST-004.5).
 *
 * Single producer (BT stack task, dw_mbox_put) and single consumer (UI task,
 * dw_mbox_get/dw_mbox_release). The slot is owned by exactly one side at a time:
 *   full == 0: producer may write cmd/len/data, then publishes with a release store;
 *   full == 1: consumer reads with an acquire load, uses the data in place, and hands
 *              the slot back with a release store only after it is done with it.
 * TEST-004.4 used a plain volatile flag: the compiler may legally move the non-volatile
 * payload stores after the flag store, so the UI could see a half-written request.
 * The fences below forbid that. On the host build they are real C11-style atomics so
 * ThreadSanitizer can check the protocol under true parallelism; the target CPU is
 * single core, where a compiler barrier is sufficient and needs no runtime library.
 *
 * A request that arrives while the slot is full is rejected (-1); the caller answers
 * DWP_E_STATE (busy) so the phone retries. Oversized requests are rejected (-2).
 */
#ifndef DW_MBOX_H
#define DW_MBOX_H
#include <stdint.h>
#include "dw_proto.h"

#if defined(HOST) && defined(DW_MBOX_LEGACY)
/* Negative control for the tests only: TEST-004.4's plain volatile flag. */
#define DW_LOAD_ACQ(p) (*(volatile uint8_t *)(p))
#define DW_STORE_REL(p, v) (*(volatile uint8_t *)(p) = (v))
#define DW_ADD_RELAXED(p, v) __atomic_fetch_add((p), (v), __ATOMIC_RELAXED)
#elif defined(HOST)
#define DW_LOAD_ACQ(p) __atomic_load_n((p), __ATOMIC_ACQUIRE)
#define DW_STORE_REL(p, v) __atomic_store_n((p), (v), __ATOMIC_RELEASE)
#define DW_ADD_RELAXED(p, v) __atomic_fetch_add((p), (v), __ATOMIC_RELAXED)
#else
#define DW_BARRIER() __asm__ __volatile__("" ::: "memory")
#define DW_LOAD_ACQ(p) dw_load_acq_u8(p)
#define DW_STORE_REL(p, v) do { DW_BARRIER(); *(volatile uint8_t *)(p) = (v); DW_BARRIER(); } while (0)
#define DW_ADD_RELAXED(p, v) (*(volatile uint32_t *)(p) += (v))
static inline uint8_t dw_load_acq_u8(const uint8_t *p)
{
    uint8_t v = *(const volatile uint8_t *)p;
    DW_BARRIER();
    return v;
}
#endif

#define DW_MBOX_CAP (DWP_MAX_CHUNK + 16)

typedef struct {
    uint8_t full; /* accessed only through DW_LOAD_ACQ / DW_STORE_REL */
    uint8_t cmd;
    uint16_t len;
    uint8_t data[DW_MBOX_CAP];
    uint32_t accepted, busy_drops, oversize_drops; /* diagnostics */
} dw_mbox;

/* producer (BLE task) */
int dw_mbox_put(dw_mbox *m, uint8_t cmd, const uint8_t *payload, uint16_t len);
/* consumer (UI task): returns 1 and points at the request, which stays valid
 * until dw_mbox_release() */
int dw_mbox_get(dw_mbox *m, uint8_t *cmd, const uint8_t **data, uint16_t *len);
void dw_mbox_release(dw_mbox *m);

#endif
