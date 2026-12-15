/* Sky Island 2.2 calculator: unit tests + random key fuzz (ASan/UBSan). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../firmware/core/dw_calc.h"

static int checks;
#define CHECK(c) do { checks++; if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static const char *run(const char *keys)
{
    static dw_calc c;
    static char out[DW_CALC_TEXT];
    dw_calc_reset(&c);
    for (const char *k = keys; *k; k++) dw_calc_key(&c, *k);
    dw_calc_text(&c, out);
    return out;
}
#define EQ(keys, want) CHECK(strcmp(run(keys), want) == 0)

int main(void)
{
    EQ("", "0");
    EQ("12+7=", "19");
    EQ("12+7", "7");            /* shows the operand being typed */
    EQ("12+", "12");
    EQ("2+3*4=", "20");         /* left to right, like a desk calculator */
    EQ("10-25=", "-15");
    EQ("1/3=", "0.333");
    EQ("2/4=", "0.5");
    EQ("10/4*2=", "5");
    EQ("7/0=", "ERROR");
    EQ("7/0=5+", "ERROR");      /* stays until C */
    EQ("7/0=C", "0");
    EQ("7/0=C4+4=", "8");
    EQ("5*=", "25");
    EQ("5+-3=", "2");           /* second operator replaces the first */
    EQ("2+3=4", "4");           /* digit after = starts again */
    EQ("2+3=4+1=", "5");
    EQ("2+3=*10=", "50");       /* operator after = continues with the result */
    EQ("0005", "5");
    EQ("1234567890", "123456789"); /* 9 digits */
    EQ("999999999+1=", "ERROR");
    EQ("999999999*999999999=", "ERROR");
    EQ("999999999*1=", "999999999");
    EQ("0-999999999-1=", "ERROR");
    EQ("0-999999999=", "-999999999");
    EQ("1/999999999=", "0");
    EQ("=", "0");
    EQ("5=", "5");
    EQ("5==", "5");
    EQ("1/8=", "0.125");
    EQ("1/8*8=", "1");
    EQ("3-5*2=", "-4");
    EQ("0-1/3=", "-0.333");

    /* fuzz: any key sequence keeps the value in range and the text short */
    srand(7);
    const char keys[] = "0123456789+-*/=C";
    for (int t = 0; t < 200000; t++) {
        dw_calc c;
        dw_calc_reset(&c);
        int n = rand() % 40;
        for (int i = 0; i < n; i++) {
            dw_calc_key(&c, keys[rand() % 16]);
            char out[DW_CALC_TEXT];
            dw_calc_text(&c, out);
            CHECK(strlen(out) <= 15);
            CHECK(c.err || (c.acc <= DW_CALC_MAX && c.acc >= -DW_CALC_MAX && c.cur <= DW_CALC_MAX && c.cur >= 0));
        }
    }
    printf("ALL CALC TESTS PASS (%d checks)\n", checks);
    return 0;
}
