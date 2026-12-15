#include "dw_input.h"

int dw_buttons_poll(dw_buttons *b, uint8_t raw, uint32_t now)
{
    int ev = DW_EV_NONE;
    for (int i = 0; i < 2 && ev == DW_EV_NONE; i++) {
        uint8_t bit = (uint8_t)(1u << i);
        int was = b->prev & bit, is = raw & bit;
        if (is && !was) {
            b->down_at[i] = now;
            b->long_fired &= (uint8_t)~bit;
            b->prev |= bit;
        } else if (is && !(b->long_fired & bit) && now - b->down_at[i] >= DW_LONG_PRESS_MS) {
            b->long_fired |= bit;
            ev = i ? DW_EV_NEXT_LONG : DW_EV_BACK_LONG;
        } else if (!is && was) {
            b->prev &= (uint8_t)~bit;
            if (!(b->long_fired & bit)) {
                ev = i ? DW_EV_NEXT : DW_EV_BACK;
            }
        }
    }
    return ev;
}

int dw_gesture(int dx, int dy)
{
    int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
    if (ax < DW_SWIPE_PX && ay < DW_SWIPE_PX) {
        return DW_EV_TAP;
    }
    if (ax >= ay) {
        return dx < 0 ? DW_EV_SWIPE_LEFT : DW_EV_SWIPE_RIGHT;
    }
    return dy < 0 ? DW_EV_SWIPE_UP : DW_EV_SWIPE_DOWN;
}
