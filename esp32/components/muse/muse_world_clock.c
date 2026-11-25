/*
 * LOCAL ADDITION (not in the upstream SDK): the world clock page. See
 * muse_world_clock.h.
 */
#include "muse_world_clock.h"

#ifdef MUSE_WORLD_CLOCK

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "muse_wifi.h"
#include "muse_world_clock_time.h"

static const char *TAG = "muse_clock";

extern const lv_image_dsc_t muse_wc_flag_gb, muse_wc_flag_sg, muse_wc_flag_us, muse_wc_flag_de;

/* ---- What it shows: edit here, then rebuild and flash ---- */

static const struct {
    const char *name;               /* drawn in Montserrat 20, or 16 if that's too wide */
    const lv_image_dsc_t *flag;
    muse_wc_zone_t zone;
} ZONES[] = {
    { "London / Lisbon", &muse_wc_flag_gb, {    0, MUSE_WC_DST_EU } },
    { "Singapore",       &muse_wc_flag_sg, {  480, MUSE_WC_DST_NONE } },
    { "New York",        &muse_wc_flag_us, { -300, MUSE_WC_DST_US } },
    { "Germany",         &muse_wc_flag_de, {   60, MUSE_WC_DST_EU } },
    { "San Diego",       &muse_wc_flag_us, { -480, MUSE_WC_DST_US } },
};
#define ROWS ((int)(sizeof(ZONES) / sizeof(ZONES[0])))
_Static_assert(sizeof(ZONES) / sizeof(ZONES[0]) >= 3, "the layout needs a first, a last and a middle row");
#define HOME 1              /* the row the others' offsets are measured from */
#define DAY_FROM_H 8        /* a row is light from 8:00 AM... */
#define DAY_TO_H 18         /* ...until 6:00 PM, local time */

/* ---- Layout, for a 410 x 502 screen ---- */

/*
 * This panel's corners are round, with a radius of about 124 px (measured
 * from a photo; the board file doesn't say), and nothing outside them shows.
 * So the rows are one block inside a black frame, with corners that follow
 * the panel's: CORNER + FRAME is its radius. The first and last rows are
 * taller than the others, and what they show sits in the ROW_H nearest the
 * middle rows, clear of the curve. PAD_L and PAD_R are as small as keeps the
 * first and last rows' flag and AM/PM inside the block's corners.
 */
#define FRAME 14            /* black, all round the block */
#define CORNER 110          /* the block's corner radius */
#define ROW_H 84            /* a middle row; the first and last share what's left */
#define PAD_L 16            /* inside a row, left of the flag */
#define PAD_R 20            /* inside a row, right of AM/PM */
#define FLAG_GAP 8          /* between the flag and the text */
#define TIME_GAP 4          /* the least between the text and the digits */
#define AMPM_GAP 4          /* between the digits and AM/PM */
#define NAME_FONT (&lv_font_montserrat_20)
#define NAME_FONT_SMALL (&lv_font_montserrat_16)   /* for a name too wide for NAME_FONT */
#define SUB_FONT (&lv_font_montserrat_14)
#define TIME_FONT (&lv_font_montserrat_48)
#define AMPM_FONT (&lv_font_montserrat_14)

#define NIGHT_BG 0x000000
#define NIGHT_TEXT 0xFFFFFF
#define NIGHT_DIM 0x8E8E93
#define NIGHT_RULE 0x2A2A2E
#define DAY_BG 0xD6D6D6
#define DAY_TEXT 0x000000
#define DAY_DIM 0x6E6E73
#define DAY_RULE 0xB4B4B4

#define CLOCK_SET_S 1704067200LL   /* 2024: before this the clock was never set */

static struct {
    lv_obj_t *row, *rule, *name, *sub, *time, *ampm;
    int day;                /* how it's coloured: 1 light, 0 dark, -1 not yet */
} s_rows[sizeof(ZONES) / sizeof(ZONES[0])];
static bool s_built;
static bool s_sntp_started;
static int64_t s_shown_minute = -2;   /* minutes since 1970 on screen; -1: no time yet */

static int text_width(const lv_font_t *font, const char *text)
{
    int w = 0;
    for (const char *p = text; *p; p++) {
        w += lv_font_get_glyph_width(font, (uint8_t)p[0], (uint8_t)p[1]);
    }
    return w;
}

static lv_obj_t *make_label(lv_obj_t *parent, const lv_font_t *font)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_label_set_text(l, "");
    return l;
}

static void colour_row(int i, int day)
{
    if (s_rows[i].day == day) return;
    s_rows[i].day = day;
    lv_color_t text = lv_color_hex(day ? DAY_TEXT : NIGHT_TEXT);
    lv_obj_set_style_bg_color(s_rows[i].row, lv_color_hex(day ? DAY_BG : NIGHT_BG), 0);
    lv_obj_set_style_text_color(s_rows[i].name, text, 0);
    lv_obj_set_style_text_color(s_rows[i].time, text, 0);
    lv_obj_set_style_text_color(s_rows[i].ampm, text, 0);
    lv_obj_set_style_text_color(s_rows[i].sub, lv_color_hex(day ? DAY_DIM : NIGHT_DIM), 0);
}

/* A hairline where two rows of one colour meet. */
static void update_rules(void)
{
    for (int i = 1; i < ROWS; i++) {
        bool same = s_rows[i].day == s_rows[i - 1].day;
        lv_obj_set_flag(s_rows[i].rule, LV_OBJ_FLAG_HIDDEN, !same);
        lv_obj_set_style_bg_color(s_rows[i].rule, lv_color_hex(s_rows[i].day ? DAY_RULE : NIGHT_RULE), 0);
    }
}

static void show_no_time(void)
{
    for (int i = 0; i < ROWS; i++) {
        colour_row(i, 0);
        lv_label_set_text(s_rows[i].time, "--:--");
        lv_label_set_text(s_rows[i].ampm, "");
        lv_label_set_text(s_rows[i].sub, "Waiting for the time");
    }
    update_rules();
}

static void show_time(int64_t utc_s)
{
    static const char *const DAYS[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    static const char *const MONTHS[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                          "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    muse_wc_local_t home;
    muse_wc_local(utc_s, &ZONES[HOME].zone, &home);
    for (int i = 0; i < ROWS; i++) {
        muse_wc_local_t t;
        muse_wc_local(utc_s, &ZONES[i].zone, &t);
        colour_row(i, t.hour >= DAY_FROM_H && t.hour < DAY_TO_H);

        char text[40];
        snprintf(text, sizeof(text), "%d:%02d", t.hour % 12 ? t.hour % 12 : 12, t.minute);
        lv_label_set_text(s_rows[i].time, text);
        lv_label_set_text(s_rows[i].ampm, t.hour < 12 ? "AM" : "PM");

        int diff = t.offset_min - home.offset_min;   /* from the home zone */
        int n = snprintf(text, sizeof(text), "%s, %s %d", DAYS[t.weekday], MONTHS[t.month - 1], t.day);
        if (i != HOME) {
            int a = diff < 0 ? -diff : diff;
            snprintf(text + n, sizeof(text) - (size_t)n, ", %c%d:%02d", diff < 0 ? '-' : '+', a / 60, a % 60);
        }
        lv_label_set_text(s_rows[i].sub, text);
    }
    update_rules();
}

void muse_world_clock_build(lv_obj_t *tile, int w, int h)
{
    int block_w = w - 2 * FRAME;
    int end_h = (h - 2 * FRAME - (ROWS - 2) * ROW_H) / 2;   /* the first and last rows' height */
    int round_h = end_h + CORNER > 2 * CORNER ? end_h + CORNER : 2 * CORNER;
    int ampm_w = text_width(AMPM_FONT, "AM");
    int pm_w = text_width(AMPM_FONT, "PM");
    if (pm_w > ampm_w) ampm_w = pm_w;
    int time_w = 0;   /* the widest time there is */
    for (int m = 0; m < 12 * 60; m++) {
        char text[8];
        snprintf(text, sizeof(text), "%d:%02d", m / 60 + 1, m % 60);
        int tw = text_width(TIME_FONT, text);
        if (tw > time_w) time_w = tw;
    }
    int flag = ZONES[0].flag->header.w;
    int text_x = PAD_L + flag + FLAG_GAP;
    int text_w = block_w - PAD_R - ampm_w - AMPM_GAP - time_w - TIME_GAP - text_x;   /* room for the name */
    /* The digits' ink is centred in their line, so centring the line centres
     * them; AM/PM sits on the digits' baseline. */
    int time_y = (ROW_H - lv_font_get_line_height(TIME_FONT)) / 2;
    int ampm_y = time_y + lv_font_get_line_height(TIME_FONT) - TIME_FONT->base_line -
                 (lv_font_get_line_height(AMPM_FONT) - AMPM_FONT->base_line);

    /* The first and last rows carry the block's rounded corners. LVGL rounds
     * all four corners of an object, and no more than half its height, so
     * each is round_h tall and runs on under the middle rows, which are made
     * after it and cover the corners that shouldn't show. */
    for (int n = 0; n < ROWS; n++) {
        int i = n == 0 ? 0 : n == 1 ? ROWS - 1 : n - 1;
        bool first = i == 0, last = i == ROWS - 1;
        /* Where the row's ROW_H of content starts, down the screen. */
        int band_y = FRAME + end_h - ROW_H + i * ROW_H;
        int obj_y = first ? FRAME : last ? band_y + end_h - round_h : band_y;
        int oy = band_y - obj_y;   /* the same, inside the row's object */

        lv_obj_t *row = lv_obj_create(tile);
        lv_obj_remove_style_all(row);
        lv_obj_set_pos(row, FRAME, obj_y);
        lv_obj_set_size(row, block_w, first || last ? round_h : ROW_H);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        if (first || last) lv_obj_set_style_radius(row, CORNER, 0);
        /* Touches fall through to the page strip, so a swipe anywhere turns the page. */
        lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        s_rows[i].row = row;
        s_rows[i].day = -1;

        lv_obj_t *rule = lv_obj_create(row);
        lv_obj_remove_style_all(rule);
        lv_obj_set_pos(rule, PAD_L, oy);
        lv_obj_set_size(rule, block_w - PAD_L - PAD_R, 1);
        lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, 0);
        lv_obj_remove_flag(rule, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(rule, LV_OBJ_FLAG_HIDDEN);
        s_rows[i].rule = rule;

        lv_obj_t *img = lv_image_create(row);
        lv_image_set_src(img, ZONES[i].flag);
        lv_obj_set_pos(img, PAD_L, oy + (ROW_H - flag) / 2);

        const lv_font_t *name_font = text_width(NAME_FONT, ZONES[i].name) <= text_w ? NAME_FONT : NAME_FONT_SMALL;
        int name_h = lv_font_get_line_height(name_font);
        int name_y = (ROW_H - (name_h + 2 + lv_font_get_line_height(SUB_FONT))) / 2;
        s_rows[i].name = make_label(row, name_font);
        lv_label_set_text(s_rows[i].name, ZONES[i].name);
        lv_obj_set_pos(s_rows[i].name, text_x, oy + name_y);
        s_rows[i].sub = make_label(row, SUB_FONT);
        lv_obj_set_pos(s_rows[i].sub, text_x, oy + name_y + name_h + 2);

        /* The digits end where AM/PM begins, whatever the time's width. */
        s_rows[i].time = make_label(row, TIME_FONT);
        lv_obj_align(s_rows[i].time, LV_ALIGN_TOP_RIGHT, -(PAD_R + ampm_w + AMPM_GAP), oy + time_y);
        s_rows[i].ampm = make_label(row, AMPM_FONT);
        lv_obj_align(s_rows[i].ampm, LV_ALIGN_TOP_RIGHT, -PAD_R, oy + ampm_y);
    }
    s_built = true;
    s_shown_minute = -2;
    muse_world_clock_tick();
}

bool muse_world_clock_home_now(muse_wc_local_t *out)
{
    int64_t now = (int64_t)time(NULL);
    if (now <= CLOCK_SET_S) {
        return false;
    }
    muse_wc_local(now, &ZONES[HOME].zone, out);
    return true;
}

void muse_world_clock_tick(void)
{
    if (!s_built) return;
    if (!s_sntp_started && muse_wifi_connected()) {
        /* Nothing else sets the clock but the apps runtime, and that only once
         * an app asks for the time. Whichever starts SNTP first, the other's
         * start fails harmlessly. */
        s_sntp_started = true;
        esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
        cfg.start = true;
        esp_err_t err = esp_netif_sntp_init(&cfg);
        ESP_LOGI(TAG, "network time: %s", err == ESP_OK ? "started" : esp_err_to_name(err));
    }
    /* This runs on LVGL's task, whose stack once overflowed (see the board
     * file). Log how much of it has never been used, each time that shrinks. */
    static uint32_t checked_ms;
    static unsigned stack_low = UINT32_MAX;
    uint32_t ms = lv_tick_get();
    /* (The first call comes from the task that builds the screen: not that one.) */
    if ((ms - checked_ms >= 5000 || stack_low == UINT32_MAX) && strcmp(pcTaskGetName(NULL), "lvgl") == 0) {
        checked_ms = ms;
        unsigned unused = (unsigned)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t));
        if (unused < stack_low) {
            stack_low = unused;
            ESP_LOGI(TAG, "lvgl task stack: %u bytes never used", unused);
        }
    }
    int64_t now = (int64_t)time(NULL);
    int64_t minute = now > CLOCK_SET_S ? now / 60 : -1;
    if (minute == s_shown_minute) return;
    s_shown_minute = minute;
    if (minute < 0) {
        show_no_time();
    } else {
        show_time(now);
    }
}

#endif /* MUSE_WORLD_CLOCK */
