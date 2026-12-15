/* Calendar, time zones and daylight saving. Pure integer code, no libc time. */
#ifndef DW_TIME_H
#define DW_TIME_H
#include <stdint.h>

enum { DW_DST_NONE = 0, DW_DST_EU = 1, DW_DST_US = 2, DW_DST_COUNT };

typedef struct {
    int16_t offset_min; /* standard-time offset from UTC, minutes (-720..+840) */
    uint8_t dst_rule;   /* DW_DST_* */
} dw_tz;

typedef struct {
    uint16_t year;
    uint8_t month; /* 1..12 */
    uint8_t day;   /* 1..31 */
    uint8_t hour, min, sec;
    uint8_t wday;  /* 0 = Monday .. 6 = Sunday (ISO) */
    uint8_t dst;   /* 1 while daylight saving applies */
} dw_tm;

/* Earliest accepted time: 2024-01-01 00:00:00 UTC. Anything before is "not set". */
#define DW_TIME_MIN_VALID 1704067200u

int32_t dw_days_from_civil(int y, unsigned m, unsigned d);
void dw_civil_from_days(int32_t z, int *y, unsigned *m, unsigned *d);
uint8_t dw_weekday(int32_t days); /* ISO 0=Mon */
int dw_dst_active(uint32_t utc, const dw_tz *tz);
/* UTC -> local broken-down time. */
void dw_localtime(uint32_t utc, const dw_tz *tz, dw_tm *out);
/* Broken-down UTC -> seconds; returns 0 for invalid fields. */
uint32_t dw_mktime_utc(const dw_tm *t);
/* Local wall time -> UTC (uses the standard offset, then corrects for DST). */
uint32_t dw_local_to_utc(const dw_tm *local, const dw_tz *tz);
int dw_tz_valid(const dw_tz *tz);
const char *dw_weekday_name(uint8_t wday); /* "MON".."SUN" */
const char *dw_month_name(uint8_t month);  /* "JAN".."DEC" */

/* Built-in zone presets for the on-watch settings screen. */
typedef struct { const char *name; dw_tz tz; } dw_zone;
extern const dw_zone dw_zones[];
extern const unsigned dw_zone_count;
int dw_zone_find(const dw_tz *tz); /* index or -1 */

#endif
