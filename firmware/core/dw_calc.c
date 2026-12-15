#include "dw_calc.h"

void dw_calc_reset(dw_calc *c)
{
    c->acc = c->cur = 0;
    c->op = 0;
    c->entering = c->has_acc = c->digits = c->err = 0;
}

static int64_t mag(int64_t v) { return v < 0 ? -v : v; }

/* 0 on success, -1 on overflow or division by zero. */
static int apply(int64_t a, char op, int64_t b, int64_t *r)
{
    int64_t v;
    switch (op) {
    case '+': v = a + b; break;
    case '-': v = a - b; break;
    case '*':
        /* |a*b/S| <= MAX  <=>  |a*b| <= MAX*S (~1e15, fits int64) */
        if (a != 0 && mag(b) > DW_CALC_MAX * DW_CALC_SCALE / mag(a)) return -1;
        v = a * b / DW_CALC_SCALE;
        break;
    case '/':
        if (b == 0) return -1;
        v = a * DW_CALC_SCALE / b; /* |a*S| <= ~1e15 */
        break;
    default: v = b; break;
    }
    if (mag(v) > DW_CALC_MAX) return -1;
    *r = v;
    return 0;
}

int dw_calc_key(dw_calc *c, char k)
{
    if (k == 'C') {
        dw_calc_reset(c);
        return 1;
    }
    if (c->err) return 0;
    if (k >= '0' && k <= '9') {
        if (!c->entering) {
            if (!c->op) c->has_acc = 0; /* typing after '=' starts a new calculation */
            c->cur = 0;
            c->digits = 0;
            c->entering = 1;
        }
        if (c->digits >= DW_CALC_MAX_DIGITS) return 0;
        c->cur = c->cur * 10 + (int64_t)(k - '0') * DW_CALC_SCALE;
        if (c->cur) c->digits++;
        return 1;
    }
    if (k == '+' || k == '-' || k == '*' || k == '/') {
        if (c->entering) {
            if (c->has_acc && c->op) {
                if (apply(c->acc, c->op, c->cur, &c->acc)) { c->err = 1; return 1; }
            } else {
                c->acc = c->cur;
            }
            c->has_acc = 1;
            c->entering = 0;
        } else if (!c->has_acc) {
            c->acc = c->cur;
            c->has_acc = 1;
        }
        c->op = k; /* a second operator replaces the first */
        return 1;
    }
    if (k == '=') {
        if (!c->op || !c->has_acc) {
            if (c->entering) { c->acc = c->cur; c->has_acc = 1; c->entering = 0; }
            return 0;
        }
        int64_t rhs = c->entering ? c->cur : c->acc; /* "5 * =" squares, like a desk calculator */
        if (apply(c->acc, c->op, rhs, &c->acc)) { c->err = 1; return 1; }
        c->op = 0;
        c->entering = 0;
        c->has_acc = 1;
        return 1;
    }
    return 0;
}

void dw_calc_text(const dw_calc *c, char *buf)
{
    if (c->err) {
        const char *e = "ERROR";
        int i = 0;
        while ((buf[i] = e[i]) != 0) i++;
        return;
    }
    int64_t v = c->entering || !c->has_acc ? c->cur : c->acc;
    char tmp[DW_CALC_TEXT];
    int n = 0, neg = v < 0;
    uint64_t u = (uint64_t)(neg ? -v : v);
    uint64_t ip = u / DW_CALC_SCALE, fp = u % DW_CALC_SCALE;
    int dec = 3;
    while (dec > 0 && fp % 10 == 0) { fp /= 10; dec--; }
    for (int i = 0; i < dec; i++) { tmp[n++] = (char)('0' + fp % 10); fp /= 10; }
    if (dec) tmp[n++] = '.';
    do { tmp[n++] = (char)('0' + ip % 10); ip /= 10; } while (ip);
    if (neg) tmp[n++] = '-';
    for (int i = 0; i < n; i++) buf[i] = tmp[n - 1 - i];
    buf[n] = 0;
}
