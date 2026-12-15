#include "dw_time.h"

/* Howard Hinnant's days_from_civil / civil_from_days, valid far beyond 2106. */
int32_t dw_days_from_civil(int y, unsigned m, unsigned d)
{
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int32_t)doe - 719468;
}

void dw_civil_from_days(int32_t z, int *y, unsigned *m, unsigned *d)
{
    z += 719468;
    const int32_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = (unsigned)(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = (int)yoe + era * 400 + (*m <= 2);
}

uint8_t dw_weekday(int32_t days)
{
    /* 1970-01-01 was a Thursday (ISO 3). */
    int32_t w = (days + 3) % 7;
    return (uint8_t)(w < 0 ? w + 7 : w);
}

/* Day number of the n-th (1..) or last (n = 0) ISO weekday `wd` of a month. */
static int32_t nth_weekday(int y, unsigned m, uint8_t wd, int n)
{
    if (n > 0) {
        int32_t first = dw_days_from_civil(y, m, 1);
        int32_t delta = (wd - dw_weekday(first) + 7) % 7;
        return first + delta + 7 * (n - 1);
    }
    int32_t next = m == 12 ? dw_days_from_civil(y + 1, 1, 1) : dw_days_from_civil(y, m + 1, 1);
    int32_t last = next - 1;
    return last - (dw_weekday(last) - wd + 7) % 7;
}

int dw_dst_active(uint32_t utc, const dw_tz *tz)
{
    int y; unsigned m, d;
    dw_civil_from_days((int32_t)(utc / 86400), &y, &m, &d);
    int64_t t = utc;
    if (tz->dst_rule == DW_DST_EU) {
        /* Last Sunday of March 01:00 UTC .. last Sunday of October 01:00 UTC. */
        int64_t start = (int64_t)nth_weekday(y, 3, 6, 0) * 86400 + 3600;
        int64_t end = (int64_t)nth_weekday(y, 10, 6, 0) * 86400 + 3600;
        return t >= start && t < end;
    }
    if (tz->dst_rule == DW_DST_US) {
        /* Second Sunday of March 02:00 local standard time .. first Sunday of
         * November 02:00 local daylight time (= 01:00 standard). */
        int64_t off = (int64_t)tz->offset_min * 60;
        int64_t start = (int64_t)nth_weekday(y, 3, 6, 2) * 86400 + 7200 - off;
        int64_t end = (int64_t)nth_weekday(y, 11, 6, 1) * 86400 + 3600 - off;
        return t >= start && t < end;
    }
    return 0;
}

void dw_localtime(uint32_t utc, const dw_tz *tz, dw_tm *out)
{
    int dst = dw_dst_active(utc, tz);
    int64_t local = (int64_t)utc + (int64_t)tz->offset_min * 60 + (dst ? 3600 : 0);
    if (local < 0) {
        local = 0;
    }
    int32_t days = (int32_t)(local / 86400);
    uint32_t sod = (uint32_t)(local % 86400);
    int y; unsigned m, d;
    dw_civil_from_days(days, &y, &m, &d);
    out->year = (uint16_t)y;
    out->month = (uint8_t)m;
    out->day = (uint8_t)d;
    out->hour = (uint8_t)(sod / 3600);
    out->min = (uint8_t)(sod / 60 % 60);
    out->sec = (uint8_t)(sod % 60);
    out->wday = dw_weekday(days);
    out->dst = (uint8_t)dst;
}

static unsigned month_days(int y, unsigned m)
{
    static const uint8_t days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    return m == 2 ? 28u + (unsigned)leap : days[m - 1];
}

uint32_t dw_mktime_utc(const dw_tm *t)
{
    if (t->year < 1970 || t->year > 2105 || t->month < 1 || t->month > 12 || t->day < 1 ||
        t->day > month_days(t->year, t->month) || t->hour > 23 || t->min > 59 || t->sec > 59) {
        return 0;
    }
    int32_t days = dw_days_from_civil(t->year, t->month, t->day);
    return (uint32_t)days * 86400u + t->hour * 3600u + t->min * 60u + t->sec;
}

uint32_t dw_local_to_utc(const dw_tm *local, const dw_tz *tz)
{
    uint32_t wall = dw_mktime_utc(local);
    if (!wall) {
        return 0;
    }
    int64_t utc = (int64_t)wall - (int64_t)tz->offset_min * 60;
    /* If DST is active at that instant, the wall clock was one hour ahead. */
    if (dw_dst_active((uint32_t)(utc - 3600), tz)) {
        utc -= 3600;
    }
    return utc < 0 ? 0 : (uint32_t)utc;
}

int dw_tz_valid(const dw_tz *tz)
{
    return tz->offset_min >= -720 && tz->offset_min <= 840 && tz->dst_rule < DW_DST_COUNT;
}

const char *dw_weekday_name(uint8_t wday)
{
    static const char *const n[] = {"MON", "TUE", "WED", "THU", "FRI", "SAT", "SUN"};
    return wday < 7 ? n[wday] : "---";
}

const char *dw_month_name(uint8_t month)
{
    static const char *const n[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN",
                                    "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
    return month >= 1 && month <= 12 ? n[month - 1] : "---";
}

const dw_zone dw_zones[] = {
    {"BRUSSELS", {60, DW_DST_EU}},
    {"KYIV", {120, DW_DST_EU}},
    {"LONDON", {0, DW_DST_EU}},
    {"UTC", {0, DW_DST_NONE}},
    {"NEW YORK", {-300, DW_DST_US}},
    {"LOS ANGELES", {-480, DW_DST_US}},
    {"TOKYO", {540, DW_DST_NONE}},
};
const unsigned dw_zone_count = sizeof dw_zones / sizeof dw_zones[0];

int dw_zone_find(const dw_tz *tz)
{
    for (unsigned i = 0; i < dw_zone_count; i++) {
        if (dw_zones[i].tz.offset_min == tz->offset_min && dw_zones[i].tz.dst_rule == tz->dst_rule) {
            return (int)i;
        }
    }
    return -1;
}
