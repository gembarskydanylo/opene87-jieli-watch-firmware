/* Button press classification and touch gesture classification. */
#ifndef DW_INPUT_H
#define DW_INPUT_H
#include <stdint.h>

enum {
    DW_EV_NONE,
    DW_EV_BACK,       /* button 1 short */
    DW_EV_BACK_LONG,  /* button 1 held 800 ms (fires while held) */
    DW_EV_NEXT,       /* button 2 short */
    DW_EV_NEXT_LONG,  /* button 2 held 800 ms */
    DW_EV_TAP,
    DW_EV_SWIPE_LEFT,
    DW_EV_SWIPE_RIGHT,
    DW_EV_SWIPE_UP,
    DW_EV_SWIPE_DOWN,
};

#define DW_LONG_PRESS_MS 800u
#define DW_SWIPE_PX 35

typedef struct {
    uint8_t prev;
    uint8_t long_fired;
    uint32_t down_at[2];
} dw_buttons;

/* Feed the raw level (bit0 BACK, bit1 NEXT) every loop; returns one event or NONE. */
int dw_buttons_poll(dw_buttons *b, uint8_t raw, uint32_t now);
int dw_gesture(int dx, int dy);

#endif
