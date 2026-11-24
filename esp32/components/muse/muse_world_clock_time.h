/*
 * LOCAL ADDITION (not in the upstream SDK): local time in a zone, for the
 * world clock page (muse_world_clock.c). Plain C with no firmware in it, so
 * it builds and is checked on a computer too.
 */
#pragma once

#include <stdint.h>

/* Which daylight-saving rule a zone follows. */
enum {
    MUSE_WC_DST_NONE,   /* none: Singapore */
    MUSE_WC_DST_EU,     /* last Sunday of March to last Sunday of October, changing at 01:00 UTC */
    MUSE_WC_DST_US,     /* second Sunday of March to first Sunday of November, changing at 02:00 local */
};

typedef struct {
    int16_t std_min;    /* standard time's offset from UTC, in minutes: -300 for New York */
    uint8_t dst;        /* a MUSE_WC_DST_ rule; daylight time is an hour ahead */
} muse_wc_zone_t;

typedef struct {
    int year, month, day;   /* month 1 to 12, day 1 to 31 */
    int weekday;            /* 0 Sunday to 6 Saturday */
    int hour, minute;       /* hour 0 to 23 */
    int offset_min;         /* the zone's offset from UTC now, daylight saving included */
} muse_wc_local_t;

/* The local date and time in a zone at utc_s seconds since 1970 (UTC). */
void muse_wc_local(int64_t utc_s, const muse_wc_zone_t *zone, muse_wc_local_t *out);
