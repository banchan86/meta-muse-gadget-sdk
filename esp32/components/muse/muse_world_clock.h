/*
 * LOCAL ADDITION (not in the upstream SDK): a world clock on a swipe page of
 * its own, the page before Settings. Five zones, one row each: a flag, the
 * place, the date and how far the zone is from the home zone, and the time.
 * A row is light from 8 AM to 6 PM there and dark otherwise. The rows are one
 * block with rounded corners, inside a black frame that keeps them clear of
 * the edges and corners of the glass.
 *
 * It is part of the firmware, not an app, so it shows beside the page's app
 * (the Timer) without taking the apps runtime's one slot. The clock is set
 * from the network (SNTP), which the page starts once Wi-Fi is up.
 *
 * The zones, the home zone and the day's hours are at the top of
 * muse_world_clock.c. The flags are muse_world_clock_flags.c, made by
 * tools/muse/gen_world_clock_flags.py.
 */
#pragma once

#include <stdbool.h>
#include "sdkconfig.h"
#include "lvgl.h"
#include "muse_world_clock_time.h"

/* It needs the 48 px digits, which the apps build has, and its place in the
 * page strip, which the latest-reply page's boards use differently. */
#if LV_FONT_MONTSERRAT_48 && LV_FONT_MONTSERRAT_28 && LV_FONT_MONTSERRAT_20 && LV_FONT_MONTSERRAT_16 && \
    LV_FONT_MONTSERRAT_14 && !CONFIG_MUSE_LATEST_REPLY
#define MUSE_WORLD_CLOCK 1

/* The UI, when it builds its pages (LVGL's task): builds the rows in tile,
 * which is w by h pixels. */
void muse_world_clock_build(lv_obj_t *tile, int w, int h);
/* The UI (LVGL's task), a few times a second: redraws the rows when the
 * minute changes, and starts the network clock once Wi-Fi is up. */
void muse_world_clock_tick(void);
/* The date and time now in the home zone (the page's HOME row), for the
 * face's idle clock. False until the clock has been set from the network. */
bool muse_world_clock_home_now(muse_wc_local_t *out);
#endif
