/*
 * LOCAL ADDITION (not in the upstream SDK): local time in a zone, for the
 * world clock page. See muse_world_clock_time.h.
 */
#include "muse_world_clock_time.h"

/* Days since 1970-01-01 for a date in the Gregorian calendar. */
static int64_t days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int yoe = (int)(y - era * 400);
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static void civil_from_days(int64_t z, int *y, int *m, int *d)
{
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int doe = (int)(z - era * 146097);
    int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = (int)(yoe + era * 400) + (*m <= 2);
}

static int weekday_of(int64_t days)   /* 0 Sunday; 1970-01-01 was a Thursday */
{
    return (int)(((days + 4) % 7 + 7) % 7);
}

static int64_t floor_div(int64_t a, int64_t b)
{
    return a / b - (a % b < 0);
}

/* Days since 1970 of the nth Sunday of a month (n from 1), or its last (n 0;
 * for months of 31 days, which March and October are). */
static int64_t sunday(int year, int month, int n)
{
    if (n == 0) {
        int64_t last = days_from_civil(year, month, 31);
        return last - weekday_of(last);
    }
    int64_t first = days_from_civil(year, month, 1);
    return first + (7 - weekday_of(first)) % 7 + 7 * (n - 1);
}

static int daylight(int64_t utc_s, const muse_wc_zone_t *zone)
{
    int y, m, d;
    civil_from_days(floor_div(utc_s, 86400), &y, &m, &d);   /* no rule changes near New Year */
    if (zone->dst == MUSE_WC_DST_EU) {
        return utc_s >= sunday(y, 3, 0) * 86400 + 3600 && utc_s < sunday(y, 10, 0) * 86400 + 3600;
    }
    if (zone->dst == MUSE_WC_DST_US) {
        /* 02:00 standard time in March, 02:00 daylight time in November. */
        int64_t start = sunday(y, 3, 2) * 86400 + 2 * 3600 - (int64_t)zone->std_min * 60;
        int64_t end = sunday(y, 11, 1) * 86400 + 2 * 3600 - (int64_t)(zone->std_min + 60) * 60;
        return utc_s >= start && utc_s < end;
    }
    return 0;
}

void muse_wc_local(int64_t utc_s, const muse_wc_zone_t *zone, muse_wc_local_t *out)
{
    out->offset_min = zone->std_min + (daylight(utc_s, zone) ? 60 : 0);
    int64_t local = utc_s + (int64_t)out->offset_min * 60;
    int64_t days = floor_div(local, 86400);
    int secs = (int)(local - days * 86400);
    civil_from_days(days, &out->year, &out->month, &out->day);
    out->weekday = weekday_of(days);
    out->hour = secs / 3600;
    out->minute = secs / 60 % 60;
}
