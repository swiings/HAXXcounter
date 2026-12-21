#include "ui.h"
#include "bg_image.h"
#include "counter.h"   /* RSSI_MIN, RSSI_MAX */
#include <lvgl.h>
#include "display.h"

/* Outline count fonts (scripts/outline_font.py): a white stroke drawn over a
 * wider dark stroke with identical metrics, so the background shows through. */
extern const lv_font_t font_counter_line,    font_counter_edge;
extern const lv_font_t font_counter_2d_line, font_counter_2d_edge;
extern const lv_font_t font_counter_3d_line, font_counter_3d_edge;
extern const lv_font_t font_counter_4d_line, font_counter_4d_edge;

static const lv_font_t *font_for_count(uint32_t n, bool edge) {
    if (n < 10)   return edge ? &font_counter_edge    : &font_counter_line;
    if (n < 100)  return edge ? &font_counter_2d_edge : &font_counter_2d_line;
    if (n < 1000) return edge ? &font_counter_3d_edge : &font_counter_3d_line;
    return               edge ? &font_counter_4d_edge : &font_counter_4d_line;
}

/* ---- main labels ---- */
static lv_obj_t *g_count_label  = nullptr;
static lv_obj_t *g_count_edge   = nullptr;
static lv_obj_t *g_footer_label = nullptr;
static char      g_count_buf[16];

/* ---- edge gauges: an LED riding in a slot cut along the bezel ----
 * Left = alert threshold as perceived distance (top = far, bottom = close),
 * right = battery (top = full). */
namespace gauge {
constexpr int   R      = 212;   /* slot centreline radius (px) */
constexpr int   SPAN   = 80;    /* degrees of arc per gauge */
constexpr int   SLOT_W = 7;     /* black slot, matches the count font outline */
constexpr int   RIM_W  = 3;     /* white rim each side of the slot */
constexpr int   EDGE_W = 3;     /* dark edge outside the rim */
constexpr int   LED_D  = 35;    /* LED diameter incl. bezel */
/* LVGL angles: 0° = 3 o'clock, clockwise.  Bottom end of each arc: */
constexpr int   LEFT_BOTTOM  = 180 - SPAN / 2;   /* rises clockwise */
constexpr int   RIGHT_BOTTOM = SPAN / 2;         /* rises counter-clockwise */
constexpr int   DRAG_STEP    = 5;                /* dBm detent while dragging */
}
static lv_obj_t *g_rssi_led = nullptr;
static lv_obj_t *g_bat_led  = nullptr;

/* ---- threshold drag: hold the left LED, then slide it along the arc ---- */
static void (*g_threshold_cb)(int dbm) = nullptr;
static int  g_rssi_dbm        = RSSI_DEFAULT;  /* value the LED currently shows */
static bool g_threshold_touch = false;         /* finger went down on the LED */
static bool g_threshold_drag  = false;         /* held long enough — dragging */

/* ---- charging bolt label (hidden until charging) ---- */
static lv_obj_t *g_charge_label = nullptr;

/* ---- RSSI overlay ---- */
static lv_obj_t   *g_rssi_box   = nullptr;
static lv_obj_t   *g_rssi_label = nullptr;
static lv_obj_t   *g_rssi_bar   = nullptr;
static lv_timer_t *g_rssi_timer = nullptr;

/* ---- alert-mode overlay (brief text pop-up on PWR button press) ---- */
static lv_obj_t   *g_alert_box   = nullptr;
static lv_obj_t   *g_alert_label = nullptr;
static lv_timer_t *g_alert_timer = nullptr;

/* ---- screen flash (full-screen orange overlay, toggled by ui_flash_tick) ---- */
static lv_obj_t  *g_flash_overlay = nullptr;
static uint32_t   g_flash_end_ms  = 0;
static uint32_t   g_flash_next_ms = 0;
static bool       g_flash_on      = false;

/* =========================================================================
   Helpers
   ========================================================================= */
static lv_obj_t *make_label_backdrop(lv_obj_t *parent,
                                     lv_align_t align, int32_t y_ofs) {
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_set_style_bg_color(box, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(box, LV_OPA_60, LV_PART_MAIN);
    lv_obj_set_style_border_width(box, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(box, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(box, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(box, 6,  LV_PART_MAIN);
    lv_obj_set_size(box, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_align(box, align, 0, y_ofs);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    return box;
}

/* Draw both gauge slots: dark edge, white rim, then the black slot on top —
 * the same black/white technique as the count font outline. */
static void gauge_slots_draw_cb(lv_event_t *e) {
    using namespace gauge;
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    const lv_point_t c = {DISPLAY_WIDTH / 2, DISPLAY_HEIGHT / 2};
    const struct { int w; lv_color_t col; } bands[] = {
        {SLOT_W + 2 * (RIM_W + EDGE_W), lv_color_black()},
        {SLOT_W + 2 * RIM_W,            lv_color_make(176, 175, 154)},  /* metal rim */
        {SLOT_W,                        lv_color_black()},
    };
    const uint16_t arcs[][2] = {
        {LEFT_BOTTOM, LEFT_BOTTOM + SPAN},
        {360 - RIGHT_BOTTOM, RIGHT_BOTTOM},
    };
    lv_draw_arc_dsc_t dsc;
    lv_draw_arc_dsc_init(&dsc);
    dsc.rounded = 1;
    for (const auto &a : arcs) {
        for (const auto &b : bands) {
            dsc.width = b.w;
            dsc.color = b.col;
            /* radius is the outer edge; width grows inward */
            lv_draw_arc(ctx, &dsc, &c, R + b.w / 2, a[0], a[1]);
        }
    }
}

/* A dim round LED in a metal bezel.  Hidden until its first update. */
static lv_obj_t *make_gauge_led(lv_obj_t *parent, lv_color_t col) {
    lv_obj_t *led = lv_obj_create(parent);
    lv_obj_remove_style_all(led);
    lv_obj_set_size(led, gauge::LED_D, gauge::LED_D);
    lv_obj_set_style_radius(led, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(led, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(led, lv_color_lighten(col, LV_OPA_20), LV_PART_MAIN);
    lv_obj_set_style_bg_grad_color(led, lv_color_darken(col, LV_OPA_40), LV_PART_MAIN);
    lv_obj_set_style_bg_grad_dir(led, LV_GRAD_DIR_VER, LV_PART_MAIN);
    lv_obj_set_style_border_width(led, 4, LV_PART_MAIN);
    lv_obj_set_style_border_color(led, lv_color_hex(0x8C939C), LV_PART_MAIN);
    lv_obj_set_style_outline_width(led, 2, LV_PART_MAIN);
    lv_obj_set_style_outline_color(led, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_outline_opa(led, LV_OPA_COVER, LV_PART_MAIN);
    /* Lit up while being dragged */
    lv_obj_set_style_bg_color(led, lv_color_lighten(col, LV_OPA_50), LV_STATE_USER_1);
    lv_obj_set_style_bg_grad_color(led, col, LV_STATE_USER_1);
    lv_obj_clear_flag(led, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(led, LV_OBJ_FLAG_HIDDEN);
    return led;
}

/* Move an LED to fraction t (0 = bottom, 1 = top) of its arc. */
static void place_gauge_led(lv_obj_t *led, float t, bool left) {
    using namespace gauge;
    t = constrain(t, 0.0f, 1.0f);
    float deg = left ? LEFT_BOTTOM + t * SPAN : RIGHT_BOTTOM - t * SPAN;
    float rad = deg * (float)M_PI / 180.0f;
    lv_obj_set_pos(led, DISPLAY_WIDTH  / 2 + lroundf(R * cosf(rad)) - LED_D / 2,
                        DISPLAY_HEIGHT / 2 + lroundf(R * sinf(rad)) - LED_D / 2);
    lv_obj_clear_flag(led, LV_OBJ_FLAG_HIDDEN);
}

/* Threshold as perceived distance: lower dBm reaches farther, so sits higher. */
static float rssi_to_t(int dbm) {
    return (float)(RSSI_MAX - dbm) / (float)(RSSI_MAX - RSSI_MIN);
}

/* Map a touch point to the threshold under it on the left arc, snapped to DRAG_STEP. */
static int point_to_rssi(const lv_point_t &p) {
    using namespace gauge;
    float deg = atan2f(p.y - DISPLAY_HEIGHT / 2, p.x - DISPLAY_WIDTH / 2) * 180.0f / (float)M_PI;
    if (deg < 0) deg += 360.0f;
    float t = constrain((deg - LEFT_BOTTOM) / SPAN, 0.0f, 1.0f);
    int dbm = lroundf((RSSI_MAX - t * (RSSI_MAX - RSSI_MIN)) / DRAG_STEP) * DRAG_STEP;
    return constrain(dbm, RSSI_MIN, RSSI_MAX);
}

static void on_rssi_led_event(lv_event_t *e) {
    switch (lv_event_get_code(e)) {
    case LV_EVENT_PRESSED:
        g_threshold_touch = true;
        break;
    case LV_EVENT_LONG_PRESSED:
        g_threshold_drag = true;
        lv_obj_add_state(g_rssi_led, LV_STATE_USER_1);
        break;
    case LV_EVENT_PRESSING: {
        if (!g_threshold_drag) break;
        lv_point_t p;
        lv_indev_get_point(lv_indev_get_act(), &p);
        int dbm = point_to_rssi(p);
        if (dbm != g_rssi_dbm) {
            g_rssi_dbm = dbm;
            place_gauge_led(g_rssi_led, rssi_to_t(dbm), true);
        }
        break;
    }
    case LV_EVENT_RELEASED:
    case LV_EVENT_PRESS_LOST:
        if (g_threshold_drag) {
            lv_obj_clear_state(g_rssi_led, LV_STATE_USER_1);
            if (g_threshold_cb) g_threshold_cb(g_rssi_dbm);
        }
        g_threshold_drag  = false;
        g_threshold_touch = false;
        break;
    default:
        break;
    }
}

/* =========================================================================
   Generic overlay builder (shared between RSSI and battery popups)
   ========================================================================= */
static lv_obj_t *make_overlay_box(lv_obj_t *parent) {
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_set_style_bg_color(box, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(box, LV_OPA_80, LV_PART_MAIN);
    lv_obj_set_style_border_width(box, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(box, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_all(box, 16, LV_PART_MAIN);
    lv_obj_set_size(box, 280, LV_SIZE_CONTENT);
    lv_obj_center(box);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(box, LV_OBJ_FLAG_HIDDEN);
    return box;
}

static lv_obj_t *make_overlay_bar(lv_obj_t *parent, int min_v, int max_v,
                                   lv_color_t fill_col) {
    lv_obj_t *bar = lv_bar_create(parent);
    lv_obj_set_size(bar, 240, 18);
    lv_obj_align(bar, LV_ALIGN_TOP_MID, 0, 36);
    lv_bar_set_range(bar, min_v, max_v);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x404040), LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar, fill_col, LV_PART_INDICATOR);
    return bar;
}

static lv_obj_t *make_overlay_end_label(lv_obj_t *parent, const char *text,
                                         lv_align_t align) {
    lv_obj_t *lbl = lv_label_create(parent);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_22, LV_PART_MAIN);
    lv_obj_set_style_text_color(lbl, lv_color_hex(0x808080), LV_PART_MAIN);
    lv_obj_align(lbl, align, 0, 62);
    return lbl;
}

/* =========================================================================
   RSSI overlay
   ========================================================================= */
static void rssi_overlay_create() {
    lv_obj_t *scr = lv_scr_act();
    g_rssi_box = make_overlay_box(scr);

    g_rssi_label = lv_label_create(g_rssi_box);
    lv_obj_set_style_text_font(g_rssi_label, &lv_font_montserrat_22, LV_PART_MAIN);
    lv_obj_set_style_text_color(g_rssi_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_width(g_rssi_label, LV_SIZE_CONTENT);
    lv_obj_align(g_rssi_label, LV_ALIGN_TOP_MID, 0, 0);

    /* far (-95, loose) on left → close (-60, tight) on right */
    g_rssi_bar = make_overlay_bar(g_rssi_box, RSSI_MIN, RSSI_MAX,
                                   lv_color_hex(0x4080FF));
    make_overlay_end_label(g_rssi_box, "far",   LV_ALIGN_TOP_LEFT);
    make_overlay_end_label(g_rssi_box, "close", LV_ALIGN_TOP_RIGHT);
}

static void rssi_hide_cb(lv_timer_t * /*t*/) {
    if (g_rssi_box) lv_obj_add_flag(g_rssi_box, LV_OBJ_FLAG_HIDDEN);
    g_rssi_timer = nullptr;
}

/* =========================================================================
   Alert-mode overlay (text pop-up, same pattern as RSSI/battery overlays)
   ========================================================================= */
static void alert_hide_cb(lv_timer_t * /*t*/) {
    if (g_alert_box) lv_obj_add_flag(g_alert_box, LV_OBJ_FLAG_HIDDEN);
    g_alert_timer = nullptr;
}

static void alert_overlay_create(lv_obj_t *scr) {
    g_alert_box = make_overlay_box(scr);

    g_alert_label = lv_label_create(g_alert_box);
    lv_obj_set_style_text_font(g_alert_label, &lv_font_montserrat_22, LV_PART_MAIN);
    lv_obj_set_style_text_color(g_alert_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_width(g_alert_label, LV_SIZE_CONTENT);
    lv_obj_center(g_alert_label);
}

/* =========================================================================
   Public API
   ========================================================================= */
void ui_init() {
    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_opa(scr, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);   /* drags belong to the gauge */

    /* Background image */
    lv_obj_t *bg = lv_img_create(scr);
    lv_img_set_src(bg, &bg_image);
    lv_obj_set_pos(bg, 0, 0);
    lv_obj_set_size(bg, DISPLAY_WIDTH, DISPLAY_HEIGHT);

    /* Edge gauges — slots drawn on a full-screen layer, LEDs on top */
    lv_obj_t *slots = lv_obj_create(scr);
    lv_obj_remove_style_all(slots);
    lv_obj_set_size(slots, DISPLAY_WIDTH, DISPLAY_HEIGHT);
    lv_obj_clear_flag(slots, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(slots, gauge_slots_draw_cb, LV_EVENT_DRAW_MAIN, nullptr);
    g_rssi_led = make_gauge_led(scr, lv_color_hex(0x178A55));   /* emerald */
    lv_obj_add_flag(g_rssi_led, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(g_rssi_led, LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_set_ext_click_area(g_rssi_led, 10);
    lv_obj_add_event_cb(g_rssi_led, on_rssi_led_event, LV_EVENT_ALL, nullptr);
    g_bat_led  = make_gauge_led(scr, lv_color_hex(0xB34A0F));   /* burnt orange */

    /* Header */
    lv_obj_t *title_box = make_label_backdrop(scr, LV_ALIGN_TOP_MID, 40);
    lv_obj_t *title = lv_label_create(title_box);
    lv_label_set_text_fmt(title, "HAXXcounter %s", HAXXCOUNTER_VERSION);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_22, LV_PART_MAIN);
    lv_obj_set_style_text_color(title, lv_color_hex(0xC0C0FF), LV_PART_MAIN);
    lv_obj_center(title);

    /* Count — dark edge layer first, white outline on top */
    g_count_edge = lv_label_create(scr);
    lv_label_set_text(g_count_edge, "0");
    lv_obj_set_style_text_font(g_count_edge, font_for_count(0, true), LV_PART_MAIN);
    lv_obj_set_style_text_color(g_count_edge, lv_color_black(), LV_PART_MAIN);
    lv_obj_center(g_count_edge);

    g_count_label = lv_label_create(scr);
    lv_label_set_text(g_count_label, "0");
    lv_obj_set_style_text_font(g_count_label, font_for_count(0, false), LV_PART_MAIN);
    lv_obj_set_style_text_color(g_count_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_center(g_count_label);

    /* Footer */
    lv_obj_t *footer_box = make_label_backdrop(scr, LV_ALIGN_BOTTOM_MID, -40);
    g_footer_label = lv_label_create(footer_box);
    lv_label_set_text(g_footer_label, "all devices");
    lv_obj_set_style_text_font(g_footer_label, &lv_font_montserrat_22, LV_PART_MAIN);
    lv_obj_set_style_text_color(g_footer_label, lv_color_hex(0x80C0FF), LV_PART_MAIN);
    lv_obj_center(g_footer_label);

    /* Charging bolt — hidden until charging */
    g_charge_label = lv_label_create(scr);
    lv_label_set_text(g_charge_label, LV_SYMBOL_CHARGE);
    lv_obj_set_style_text_font(g_charge_label, &lv_font_montserrat_22, LV_PART_MAIN);
    lv_obj_set_style_text_color(g_charge_label, lv_color_hex(0x00DFDF), LV_PART_MAIN);
    lv_obj_align(g_charge_label, LV_ALIGN_TOP_RIGHT, -5, 10);
    lv_obj_add_flag(g_charge_label, LV_OBJ_FLAG_HIDDEN);

    /* Screen-flash overlay — full-screen orange rect, hidden until alert fires.
     * Created last so it is above all other UI elements. */
    g_flash_overlay = lv_obj_create(scr);
    lv_obj_set_size(g_flash_overlay, DISPLAY_WIDTH, DISPLAY_HEIGHT);
    lv_obj_set_pos(g_flash_overlay, 0, 0);
    lv_obj_set_style_bg_color(g_flash_overlay, lv_color_hex(0xFF6600), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(g_flash_overlay, LV_OPA_50, LV_PART_MAIN);
    lv_obj_set_style_border_width(g_flash_overlay, 0, LV_PART_MAIN);
    lv_obj_add_flag(g_flash_overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(g_flash_overlay, LV_OBJ_FLAG_SCROLLABLE);

    /* Alert-mode text overlay — created last for correct z-order */
    alert_overlay_create(scr);
}

void ui_set_count(uint32_t count) {
    static uint32_t shown = UINT32_MAX;
    if (!g_count_label || count == shown) return;   /* skip needless redraws */
    shown = count;
    snprintf(g_count_buf, sizeof(g_count_buf), "%lu", (unsigned long)count);
    lv_obj_set_style_text_font(g_count_edge, font_for_count(count, true), LV_PART_MAIN);
    lv_label_set_text(g_count_edge, g_count_buf);
    lv_obj_center(g_count_edge);
    lv_obj_set_style_text_font(g_count_label, font_for_count(count, false), LV_PART_MAIN);
    lv_label_set_text(g_count_label, g_count_buf);
    lv_obj_center(g_count_label);
}

void ui_set_footer(const char *text) {
    if (!g_footer_label) return;
    lv_label_set_text(g_footer_label, text);
    lv_obj_center(g_footer_label);
}

void ui_show_rssi_overlay(int dbm) {
    if (!g_rssi_box) rssi_overlay_create();
    char buf[24];
    snprintf(buf, sizeof(buf), "signal: %d dBm", dbm);
    lv_label_set_text(g_rssi_label, buf);
    lv_bar_set_value(g_rssi_bar, dbm, LV_ANIM_ON);
    lv_obj_clear_flag(g_rssi_box, LV_OBJ_FLAG_HIDDEN);
    if (g_rssi_timer) lv_timer_reset(g_rssi_timer);
    else {
        g_rssi_timer = lv_timer_create(rssi_hide_cb, 2000, nullptr);
        lv_timer_set_repeat_count(g_rssi_timer, 1);
    }
}

void ui_update_rssi_indicator(int dbm) {
    if (!g_rssi_led || g_threshold_drag) return;   /* finger owns it mid-drag */
    g_rssi_dbm = dbm;
    place_gauge_led(g_rssi_led, rssi_to_t(dbm), true);
}

void ui_on_threshold_set(void (*cb)(int dbm)) {
    g_threshold_cb = cb;
}

bool ui_threshold_touch_active() {
    return g_threshold_touch;
}

void ui_update_battery_indicator(int pct, bool charging) {
    if (g_bat_led && pct >= 0) place_gauge_led(g_bat_led, pct / 100.0f, false);

    if (g_charge_label) {
        if (charging) lv_obj_clear_flag(g_charge_label, LV_OBJ_FLAG_HIDDEN);
        else          lv_obj_add_flag  (g_charge_label, LV_OBJ_FLAG_HIDDEN);
    }
}

void ui_trigger_flash() {
    if (!g_flash_overlay) return;
    lv_obj_move_foreground(g_flash_overlay);   /* ensure it's above all overlays */
    g_flash_end_ms  = millis() + 1500u;
    g_flash_next_ms = millis();
    g_flash_on      = true;
    lv_obj_clear_flag(g_flash_overlay, LV_OBJ_FLAG_HIDDEN);
}

void ui_flash_tick() {
    if (!g_flash_overlay || g_flash_end_ms == 0) return;

    const uint32_t now = millis();
    if (now >= g_flash_end_ms) {
        g_flash_end_ms = 0;
        g_flash_on     = false;
        lv_obj_add_flag(g_flash_overlay, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if (now >= g_flash_next_ms) {
        g_flash_next_ms = now + 200u;
        g_flash_on      = !g_flash_on;
        if (g_flash_on) lv_obj_clear_flag(g_flash_overlay, LV_OBJ_FLAG_HIDDEN);
        else            lv_obj_add_flag  (g_flash_overlay, LV_OBJ_FLAG_HIDDEN);
    }
}

void ui_show_alert_overlay(const char *text, uint32_t duration_ms) {
    if (!g_alert_box) return;
    lv_obj_move_foreground(g_alert_box);
    lv_label_set_text(g_alert_label, text);
    lv_obj_clear_flag(g_alert_box, LV_OBJ_FLAG_HIDDEN);
    if (g_alert_timer) {
        lv_timer_set_period(g_alert_timer, duration_ms);
        lv_timer_reset(g_alert_timer);
    } else {
        g_alert_timer = lv_timer_create(alert_hide_cb, duration_ms, nullptr);
        lv_timer_set_repeat_count(g_alert_timer, 1);
    }
}
