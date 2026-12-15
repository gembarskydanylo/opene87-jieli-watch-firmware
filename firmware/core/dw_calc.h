/* OpenE87 - pocket calculator (Sky Island 2.2).
 * Immediate-execution, left to right, like a basic desk calculator. Fixed point with
 * DW_CALC_SCALE (3 decimals), no floating point. Range +-999 999 999; anything outside,
 * and division by zero, shows ERROR until C. */
#ifndef DW_CALC_H
#define DW_CALC_H
#include <stdint.h>

#define DW_CALC_SCALE 1000
#define DW_CALC_MAX_DIGITS 9
#define DW_CALC_MAX ((int64_t)999999999 * DW_CALC_SCALE)
#define DW_CALC_TEXT 16

typedef struct {
    int64_t acc, cur;  /* scaled by DW_CALC_SCALE */
    char op;           /* pending '+', '-', '*', '/' or 0 */
    uint8_t entering;  /* digits are being typed into cur */
    uint8_t has_acc;   /* acc holds a left operand or the last result */
    uint8_t digits;
    uint8_t err;
} dw_calc;

void dw_calc_reset(dw_calc *c);
/* k: '0'..'9', '+', '-', '*', '/', '=', 'C'. Returns 1 when the display changed. */
int dw_calc_key(dw_calc *c, char k);
/* Writes the number shown (or "ERROR"), at most DW_CALC_TEXT bytes with the NUL. */
void dw_calc_text(const dw_calc *c, char *buf);
#endif
