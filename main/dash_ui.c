// dash_ui.c - LVGL renderer: one screen rebuilt per page / config, values updated per tick.
#include "dash_ui.h"

#include <stdio.h>
#include <string.h>

#include "dash_assets.h"
#include "dash_menu.h"
#include "lvgl.h"

extern const lv_font_t dash_font_12;
extern const lv_font_t dash_font_16;
extern const lv_font_t dash_font_24;
extern const lv_font_t dash_font_40;

#define UI_BAR_POINTS 32

typedef struct {
    uint8_t src_idx;
    uint8_t type;
    lv_obj_t *box;
    lv_obj_t *arc;
    lv_obj_t *bar;
    lv_obj_t *chart;
    lv_chart_series_t *series;
    lv_obj_t *value_lbl;
    lv_obj_t *label_lbl;
    lv_obj_t *sub_lbl;
    lv_obj_t *text_lbl;
    lv_obj_t *img;
    int32_t last_arc;
    int32_t last_bar;
    char last_text[128];
    uint32_t last_data_seq;
    uint32_t last_push_tick;
} ui_widget_t;

static lv_obj_t *s_screen;
static lv_obj_t *s_src_dot, *s_src_lbl, *s_title_lbl, *s_bat_lbl;
static lv_obj_t *s_dots[DASH_MAX_PAGES];
static uint8_t s_dot_count;
static lv_obj_t *s_overlay, *s_overlay_bar, *s_overlay_lbl;
static uint32_t s_overlay_until;
static int s_shown_brightness = -1;
static char s_src_text[16];
static char s_bat_text[16];

static bool s_menu_active;
static uint8_t s_menu_sel_built;
static uint32_t s_menu_cfg_gen;
static lv_obj_t *s_menu_bt_sub;
static lv_obj_t *s_menu_bat_lbl;
static char s_menu_bt_text[96];
static char s_menu_bat_text[48];

static bool s_built;
static bool s_rot_applied;
static uint16_t s_rot_orient;
static uint32_t s_built_cfg_gen;
static uint32_t s_built_asset_gen;
static uint8_t s_built_page;

static ui_widget_t s_w[DASH_MAX_WIDGETS_PER_PAGE];
static uint8_t s_wn;
static lv_image_dsc_t s_dsc[DASH_MAX_WIDGETS_PER_PAGE];

static lv_text_align_t align_of(uint8_t a)
{
    if (a == DASH_ALIGN_CENTER) return LV_TEXT_ALIGN_CENTER;
    if (a == DASH_ALIGN_RIGHT) return LV_TEXT_ALIGN_RIGHT;
    return LV_TEXT_ALIGN_LEFT;
}

static lv_obj_t *make_label(lv_obj_t *parent, const lv_font_t *font, uint32_t color,
                            lv_text_align_t align)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_remove_style_all(l);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_obj_set_style_text_align(l, align, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
    lv_label_set_text(l, "");
    return l;
}

static bool text_changed(lv_obj_t *l, char *cache, size_t cap, const char *txt)
{
    if (strcmp(cache, txt) == 0) return false;
    snprintf(cache, cap, "%s", txt);
    lv_label_set_text(l, txt);
    return true;
}

static void format_value(const dash_widget_t *w, const dash_metric_t *m, char *out, size_t cap)
{
    if (!m) {
        snprintf(out, cap, "--");
        return;
    }
    if (m->is_str) {
        snprintf(out, cap, "%s", m->str);
        return;
    }
    char num[32];
    dash_format_number(m->num, num, sizeof(num));
    if (w->unit[0] == '\0') {
        snprintf(out, cap, "%s", num);
    } else if (strcmp(w->unit, "%") == 0) {
        snprintf(out, cap, "%s%%", num);
    } else {
        snprintf(out, cap, "%s %s", num, w->unit);
    }
}

static int ratio_permille(const dash_widget_t *w, const dash_metric_t *m)
{
    if (!m || m->is_str) return 0;
    float r = dash_value_ratio(m->num, w->min, w->max);
    if (r < 0.0f) r = 0.0f;
    if (r > 1.0f) r = 1.0f;
    return (int)(r * 1000.0f + 0.5f);
}

// --- widget builders --------------------------------------------------------

static void build_gauge(ui_widget_t *rt, const dash_widget_t *w, const dash_tokens_t *t,
                        lv_obj_t *box)
{
    int W = w->w, H = w->h;
    int side = W < H ? W : H;
    uint32_t accent = w->has_accent ? w->accent : t->accent;
    bool semi = (w->variant == DASH_VARIANT_ARC);

    lv_obj_t *arc = lv_arc_create(box);
    lv_obj_remove_flag(arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(arc, side, side);
    lv_obj_center(arc);
    lv_obj_remove_style(arc, NULL, LV_PART_KNOB);
    lv_obj_set_style_bg_opa(arc, 0, 0);
    lv_obj_set_style_border_width(arc, 0, 0);
    lv_obj_set_style_pad_all(arc, 0, 0);
    lv_arc_set_range(arc, 0, 1000);
    lv_arc_set_mode(arc, LV_ARC_MODE_NORMAL);
    if (semi) lv_arc_set_bg_angles(arc, 180, 0);
    else lv_arc_set_bg_angles(arc, 135, 45);

    int aw = w->size == DASH_SIZE_LG ? 10 : (w->size == DASH_SIZE_SM ? 5 : 7);
    if (side < 72 && aw > 5) aw = 5;
    lv_obj_set_style_arc_width(arc, aw, LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, lv_color_hex(t->muted), LV_PART_MAIN);
    lv_obj_set_style_arc_opa(arc, 70, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, aw, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(arc, lv_color_hex(accent), LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(arc, 255, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_INDICATOR);
    lv_arc_set_value(arc, 0);
    rt->arc = arc;
    rt->last_arc = -1;

    const lv_font_t *vf = side >= 92 ? &dash_font_24 : &dash_font_16;
    lv_obj_t *v = make_label(box, vf, w->has_color ? w->color : t->text, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_width(v, side - 2 * aw - 6);
    lv_obj_align(v, LV_ALIGN_CENTER, 0, semi ? -side / 10 : -5);
    rt->value_lbl = v;

    if (w->label[0]) {
        lv_obj_t *l = make_label(box, &dash_font_12, t->muted, LV_TEXT_ALIGN_CENTER);
        lv_obj_set_width(l, side - aw);
        lv_obj_align(l, LV_ALIGN_CENTER, 0, semi ? side / 4 : (side >= 80 ? 14 : 12));
        lv_label_set_text(l, w->label);
        rt->label_lbl = l;
    }
}

static void build_bar(ui_widget_t *rt, const dash_widget_t *w, const dash_tokens_t *t,
                      lv_obj_t *box)
{
    int W = w->w, H = w->h;
    int pad = 6;
    uint32_t accent = w->has_accent ? w->accent : t->accent;
    const lv_font_t *vf = w->size == DASH_SIZE_LG ? &dash_font_24
                          : (w->size == DASH_SIZE_SM ? &dash_font_12 : &dash_font_16);
    int row_h = w->size == DASH_SIZE_LG ? 28 : 18;

    if (w->label[0] && W >= 104) {
        lv_obj_t *l = make_label(box, &dash_font_12, t->muted, LV_TEXT_ALIGN_LEFT);
        lv_obj_set_width(l, W - 2 * pad - 76);
        lv_obj_set_pos(l, pad, pad + (row_h - 16) / 2 - 1);
        lv_label_set_text(l, w->label);
        rt->label_lbl = l;
    }
    lv_obj_t *v = make_label(box, vf, w->has_color ? w->color : t->text, LV_TEXT_ALIGN_RIGHT);
    lv_obj_set_width(v, 72);
    lv_obj_set_pos(v, W - pad - 72, pad + (row_h - 20) / 2 - 1);
    rt->value_lbl = v;

    int bar_h = H - 2 * pad - row_h;
    if (bar_h > 12) bar_h = 12;
    if (bar_h < 4) bar_h = 4;
    lv_obj_t *bar = lv_bar_create(box);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(bar, W - 2 * pad, bar_h);
    lv_obj_set_pos(bar, pad, H - pad - bar_h);
    lv_bar_set_range(bar, 0, 1000);
    lv_bar_set_value(bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_pad_all(bar, 0, 0);
    lv_obj_set_style_border_width(bar, 0, 0);
    int radius = (w->variant == DASH_VARIANT_SOLID) ? 2
                 : (w->variant == DASH_VARIANT_SEG ? 1 : bar_h / 2);
    lv_obj_set_style_radius(bar, radius, LV_PART_MAIN);
    lv_obj_set_style_radius(bar, radius, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(bar, lv_color_hex(t->muted), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bar, 60, LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar, lv_color_hex(accent), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(bar, 255, LV_PART_INDICATOR);
    rt->bar = bar;
    rt->last_bar = -1;
}

static void build_stat(ui_widget_t *rt, const dash_widget_t *w, const dash_tokens_t *t,
                       lv_obj_t *box)
{
    int W = w->w, H = w->h;
    int pad = 4;
    lv_text_align_t ta = align_of(w->align);
    uint32_t vcolor = w->has_color ? w->color : t->text;

    const lv_font_t *cands[3];
    int hs[3];
    int n = 0;
    if (w->size == DASH_SIZE_LG) {
        cands[n] = &dash_font_40; hs[n++] = 46;
        cands[n] = &dash_font_24; hs[n++] = 30;
        cands[n] = &dash_font_16; hs[n++] = 20;
    } else if (w->size == DASH_SIZE_MD) {
        cands[n] = &dash_font_24; hs[n++] = 30;
        cands[n] = &dash_font_16; hs[n++] = 20;
        cands[n] = &dash_font_12; hs[n++] = 14;
    } else {
        cands[n] = &dash_font_16; hs[n++] = 20;
        cands[n] = &dash_font_12; hs[n++] = 14;
    }
    bool has_label = w->label[0] != '\0';
    int label_h = has_label ? 14 : 0;
    int avail = H - 2 * pad - label_h;
    int pick = n - 1;
    for (int i = 0; i < n; i++) {
        if (hs[i] <= avail) {
            pick = i;
            break;
        }
    }
    const lv_font_t *vf = cands[pick];
    int vh = hs[pick];

    if (has_label) {
        lv_obj_t *l = make_label(box, &dash_font_12, t->muted, ta);
        lv_obj_set_width(l, W - 2 * pad);
        lv_obj_set_pos(l, pad, pad - 1);
        lv_label_set_text(l, w->label);
        rt->label_lbl = l;
    }
    lv_obj_t *v = make_label(box, vf, vcolor, ta);
    lv_obj_set_width(v, W - 2 * pad);
    int y = has_label ? (H - pad - vh) : ((H - vh) / 2);
    if (y < pad + label_h - 2) y = pad + label_h - 2;
    lv_obj_set_pos(v, pad, y);
    rt->value_lbl = v;
}

static void build_text(ui_widget_t *rt, const dash_widget_t *w, const dash_tokens_t *t,
                       lv_obj_t *box)
{
    int pad = 4;
    const lv_font_t *f = w->size == DASH_SIZE_LG ? &dash_font_24
                         : (w->size == DASH_SIZE_SM ? &dash_font_12 : &dash_font_16);
    lv_obj_t *l = make_label(box, f, w->has_color ? w->color : t->text, align_of(w->align));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, w->w - 2 * pad);
    lv_obj_set_pos(l, pad, pad);
    lv_label_set_text(l, w->text);
    rt->text_lbl = l;
    snprintf(rt->last_text, sizeof(rt->last_text), "%s", w->text);
}

static void build_spark(ui_widget_t *rt, const dash_widget_t *w, const dash_tokens_t *t,
                        lv_obj_t *box)
{
    int W = w->w, H = w->h, pad = 6;
    uint32_t accent = w->has_accent ? w->accent : t->accent;
    int top = pad;
    bool title = w->label[0] != '\0' && H >= 46;
    if (title) {
        lv_obj_t *l = make_label(box, &dash_font_12, t->muted, LV_TEXT_ALIGN_LEFT);
        lv_obj_set_pos(l, pad, pad - 2);
        lv_obj_set_width(l, W - 2 * pad - 58);
        lv_label_set_text(l, w->label);
        rt->label_lbl = l;
        lv_obj_t *v = make_label(box, &dash_font_12, w->has_color ? w->color : t->text,
                                 LV_TEXT_ALIGN_RIGHT);
        lv_obj_set_width(v, 80);
        lv_obj_set_pos(v, W - pad - 80, pad - 2);
        rt->value_lbl = v;
        top = pad + 15;
    }
    int chh = H - top - pad;
    if (chh < 16) {
        top = 2;
        chh = H - 4;
    }
    lv_obj_t *ch = lv_chart_create(box);
    lv_obj_remove_flag(ch, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(ch, pad, top);
    lv_obj_set_size(ch, W - 2 * pad, chh);
    lv_chart_set_type(ch, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(ch, UI_BAR_POINTS);
    lv_chart_set_div_line_count(ch, 0, 0);
    lv_obj_set_style_pad_all(ch, 0, 0);
    lv_obj_set_style_border_width(ch, 0, 0);
    lv_obj_set_style_bg_opa(ch, 0, 0);
    lv_obj_set_style_line_width(ch, 2, LV_PART_ITEMS);
    lv_obj_set_style_line_rounded(ch, true, LV_PART_ITEMS);
    lv_obj_set_style_size(ch, 0, 0, LV_PART_INDICATOR);
    lv_chart_set_axis_range(ch, LV_CHART_AXIS_PRIMARY_Y, 0, 1000);
    lv_chart_set_update_mode(ch, LV_CHART_UPDATE_MODE_SHIFT);
    lv_chart_series_t *ser = lv_chart_add_series(ch, lv_color_hex(accent),
                                                 LV_CHART_AXIS_PRIMARY_Y);
    if (ser) {
        for (int i = 0; i < UI_BAR_POINTS; i++) lv_chart_set_next_value(ch, ser, 0);
    }
    lv_chart_refresh(ch);
    rt->chart = ch;
    rt->series = ser;
    rt->last_data_seq = 0;
    rt->last_push_tick = 0;
}

static void build_clock(ui_widget_t *rt, const dash_widget_t *w, const dash_tokens_t *t,
                        lv_obj_t *box)
{
    int W = w->w, H = w->h, pad = 4;
    const lv_font_t *vf = &dash_font_24;
    if (w->size == DASH_SIZE_LG) vf = H >= 56 ? &dash_font_40 : &dash_font_24;
    else if (w->size == DASH_SIZE_SM) vf = &dash_font_16;

    lv_obj_t *v = make_label(box, vf, w->has_color ? w->color : t->text, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_width(v, W - 2 * pad);
    lv_obj_align(v, LV_ALIGN_TOP_MID, 0, pad);
    lv_label_set_text(v, "--:--");
    rt->value_lbl = v;

    lv_obj_t *s = make_label(box, &dash_font_12, t->muted, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_width(s, W - 2 * pad);
    lv_obj_align(s, LV_ALIGN_BOTTOM_MID, 0, -pad);
    if (w->label[0]) lv_label_set_text(s, w->label);
    rt->sub_lbl = s;
}

static void build_sticker(ui_widget_t *rt, const dash_widget_t *w, const dash_tokens_t *t,
                          lv_obj_t *box, int slot)
{
    dash_asset_t a;
    if (w->asset[0] && dash_assets_get(w->asset, &a)) {
        lv_image_dsc_t *d = &s_dsc[slot];
        memset(d, 0, sizeof(*d));
        d->header.magic = LV_IMAGE_HEADER_MAGIC;
        d->header.cf = (a.fmt == DASH_ASSET_FMT_RGB565A8) ? LV_COLOR_FORMAT_RGB565A8
                                                          : LV_COLOR_FORMAT_RGB565;
        d->header.w = (uint32_t)a.w;
        d->header.h = (uint32_t)a.h;
        d->header.stride = (uint32_t)a.w * 2u;
        d->data = a.data;
        d->data_size = a.size;

        lv_obj_t *img = lv_image_create(box);
        lv_obj_remove_flag(img, LV_OBJ_FLAG_CLICKABLE);
        lv_image_set_src(img, d);
        lv_obj_set_size(img, w->w, w->h);
        lv_obj_set_pos(img, 0, 0);
        lv_image_set_inner_align(img, LV_IMAGE_ALIGN_STRETCH);
        rt->img = img;
    } else {
        lv_obj_t *l = make_label(box, &dash_font_12, t->muted, LV_TEXT_ALIGN_CENTER);
        lv_obj_set_width(l, w->w - 8);
        lv_obj_center(l);
        lv_label_set_text(l, "贴图缺失");
    }
}

static void build_widget(const dash_widget_t *w, const dash_tokens_t *t, int src_idx, int slot)
{
    ui_widget_t *rt = &s_w[slot];
    memset(rt, 0, sizeof(*rt));
    rt->src_idx = (uint8_t)src_idx;
    rt->type = w->type;
    snprintf(rt->last_text, sizeof(rt->last_text), "\x01");

    lv_obj_t *box = lv_obj_create(s_screen);
    lv_obj_remove_style_all(box);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(box, w->x, w->y);
    lv_obj_set_size(box, w->w, w->h);
    if (w->bg == DASH_BG_CARD) {
        lv_obj_set_style_bg_color(box, lv_color_hex(t->card), 0);
        uint32_t bg_alpha = w->bg_alpha >= 0 ? (uint32_t)w->bg_alpha : (uint32_t)t->card_alpha;
        lv_obj_set_style_bg_opa(box, (lv_opa_t)(bg_alpha * 255u / 100u), 0);
        int r = t->radius;
        int lim = (w->w < w->h ? w->w : w->h) / 2;
        if (r > lim) r = lim;
        lv_obj_set_style_radius(box, r, 0);
        if (t->border) {
            lv_obj_set_style_border_width(box, 1, 0);
            lv_obj_set_style_border_color(
                box, lv_color_mix(lv_color_hex(t->accent), lv_color_hex(t->card), 215), 0);
            lv_obj_set_style_border_opa(box, 255, 0);
        }
    }
    // Only sticker images fill the whole box and could spill over rounded
    // corners. Clipping children to a rounded corner makes LVGL allocate an
    // ARGB8888 layer per redraw for the top/bottom rows (216 px wide => ~14 KB),
    // which is slow and fails once the heap is fragmented; gauge/bar/stat/text
    // children never reach the corners, so they are left unclipped.
    if (w->bg == DASH_BG_CARD && w->type == DASH_WIDGET_STICKER) {
        lv_obj_set_style_clip_corner(box, true, 0);
    }
    if (w->rot != 0) {
        lv_obj_set_style_transform_pivot_x(box, w->w / 2, 0);
        lv_obj_set_style_transform_pivot_y(box, w->h / 2, 0);
        lv_obj_set_style_transform_rotation(box, (int32_t)w->rot * 10, 0);
    }
    if (w->opacity < 100) {
        lv_obj_set_style_opa(box, (lv_opa_t)((uint32_t)w->opacity * 255u / 100u), 0);
    }
    rt->box = box;

    switch (w->type) {
        case DASH_WIDGET_GAUGE: build_gauge(rt, w, t, box); break;
        case DASH_WIDGET_BAR: build_bar(rt, w, t, box); break;
        case DASH_WIDGET_STAT: build_stat(rt, w, t, box); break;
        case DASH_WIDGET_TEXT: build_text(rt, w, t, box); break;
        case DASH_WIDGET_SPARK: build_spark(rt, w, t, box); break;
        case DASH_WIDGET_CLOCK: build_clock(rt, w, t, box); break;
        case DASH_WIDGET_STICKER: build_sticker(rt, w, t, box, slot); break;
        default: break;
    }
    s_wn = (uint8_t)(slot + 1);
}

// --- rebuild ----------------------------------------------------------------

static void apply_orientation(uint16_t orient)
{
    if (s_rot_applied && s_rot_orient == orient) return;
    lv_display_t *disp = lv_display_get_default();
    if (!disp) return;
    lv_display_rotation_t rot = LV_DISPLAY_ROTATION_0;
    if (orient == 90) rot = LV_DISPLAY_ROTATION_90;
    else if (orient == 180) rot = LV_DISPLAY_ROTATION_180;
    else if (orient == 270) rot = LV_DISPLAY_ROTATION_270;
    // Hardware rotation through MADCTL; LVGL swaps the logical resolution to
    // 320x240 for 90/270 and resizes the active screen.
    lv_display_set_rotation(disp, rot);
    s_rot_orient = orient;
    s_rot_applied = true;
}

static void rebuild(const dash_ui_input_t *in)
{
    const dash_config_t *cfg = in->config;
    const dash_tokens_t *t = in->tokens;
    uint8_t pc = cfg->page_count ? cfg->page_count : 1;
    if (pc > DASH_MAX_PAGES) pc = DASH_MAX_PAGES;
    uint8_t page = in->page < pc ? in->page : (uint8_t)(pc - 1);
    const dash_page_t *pg = &cfg->pages[page];
    apply_orientation(cfg->settings.orient);
    int16_t screen_w = DASH_SCREEN_W, screen_h = DASH_SCREEN_H;
    dash_orient_size(cfg->settings.orient, &screen_w, &screen_h);

    lv_obj_clean(s_screen);
    memset(s_w, 0, sizeof(s_w));
    s_wn = 0;
    s_dot_count = 0;
    s_src_dot = s_src_lbl = s_title_lbl = s_bat_lbl = NULL;
    s_overlay = s_overlay_bar = s_overlay_lbl = NULL;
    for (int i = 0; i < DASH_MAX_PAGES; i++) s_dots[i] = NULL;
    s_src_text[0] = '\0';
    s_bat_text[0] = '\0';

    lv_obj_set_style_bg_color(s_screen, lv_color_hex(t->bg), 0);
    lv_obj_set_style_bg_opa(s_screen, LV_OPA_COVER, 0);

    if (cfg->settings.chrome) {
        s_src_dot = lv_obj_create(s_screen);
        lv_obj_remove_style_all(s_src_dot);
        lv_obj_remove_flag(s_src_dot, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(s_src_dot, 6, 6);
        lv_obj_set_pos(s_src_dot, 10, 9);
        lv_obj_set_style_radius(s_src_dot, 3, 0);
        lv_obj_set_style_bg_opa(s_src_dot, 255, 0);
        lv_obj_set_style_bg_color(s_src_dot, lv_color_hex(t->muted), 0);

        s_src_lbl = make_label(s_screen, &dash_font_12, t->muted, LV_TEXT_ALIGN_LEFT);
        lv_obj_set_pos(s_src_lbl, 20, 3);
        lv_obj_set_width(s_src_lbl, 48);

        s_title_lbl = make_label(s_screen, &dash_font_12, t->muted, LV_TEXT_ALIGN_CENTER);
        lv_obj_set_pos(s_title_lbl, (screen_w - 112) / 2, 3);
        lv_obj_set_width(s_title_lbl, 112);
        lv_label_set_text(s_title_lbl, pg->title);

        s_bat_lbl = make_label(s_screen, &dash_font_12, t->muted, LV_TEXT_ALIGN_RIGHT);
        lv_obj_set_pos(s_bat_lbl, screen_w - 10 - 52, 3);
        lv_obj_set_width(s_bat_lbl, 52);
    }

    uint8_t n = pg->widget_count;
    if (n > DASH_MAX_WIDGETS_PER_PAGE) n = DASH_MAX_WIDGETS_PER_PAGE;
    int wbase = (int)pg->widget_start;
    if (wbase + n > DASH_MAX_WIDGETS_TOTAL) {
        n = wbase < DASH_MAX_WIDGETS_TOTAL ? (uint8_t)(DASH_MAX_WIDGETS_TOTAL - wbase) : 0;
    }
    uint8_t order[DASH_MAX_WIDGETS_PER_PAGE];
    for (uint8_t i = 0; i < n; i++) order[i] = i;
    for (uint8_t i = 1; i < n; i++) {
        uint8_t key = order[i];
        int j = (int)i - 1;
        while (j >= 0 && cfg->widgets[wbase + order[j]].z > cfg->widgets[wbase + key].z) {
            order[j + 1] = order[j];
            j--;
        }
        order[j + 1] = key;
    }
    for (uint8_t i = 0; i < n; i++) {
        build_widget(&cfg->widgets[wbase + order[i]], t, order[i], i);
    }

    if (cfg->settings.chrome && pc > 1) {
        int gap = 12;
        int x0 = screen_w / 2 - (pc * gap) / 2 + (gap - 6) / 2;
        for (uint8_t i = 0; i < pc; i++) {
            lv_obj_t *d = lv_obj_create(s_screen);
            lv_obj_remove_style_all(d);
            lv_obj_remove_flag(d, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_size(d, 6, 6);
            lv_obj_set_pos(d, x0 + i * gap, screen_h - 13);
            lv_obj_set_style_radius(d, 3, 0);
            lv_obj_set_style_bg_opa(d, 255, 0);
            lv_obj_set_style_bg_color(d, lv_color_hex(i == page ? t->accent : t->muted), 0);
            s_dots[i] = d;
        }
        s_dot_count = pc;
    }

    // Brightness overlay (hidden until the brightness changes).
    s_overlay = lv_obj_create(s_screen);
    lv_obj_remove_style_all(s_overlay);
    lv_obj_remove_flag(s_overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(s_overlay, 150, 42);
    lv_obj_align(s_overlay, LV_ALIGN_BOTTOM_MID, 0, -24);
    lv_obj_set_style_bg_color(s_overlay, lv_color_hex(t->card), 0);
    lv_obj_set_style_bg_opa(s_overlay, 240, 0);
    lv_obj_set_style_radius(s_overlay, 12, 0);
    lv_obj_set_style_border_width(s_overlay, 1, 0);
    lv_obj_set_style_border_color(s_overlay, lv_color_hex(t->accent), 0);
    lv_obj_set_style_border_opa(s_overlay, 255, 0);

    s_overlay_lbl = make_label(s_overlay, &dash_font_16, t->text, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_width(s_overlay_lbl, 134);
    lv_obj_align(s_overlay_lbl, LV_ALIGN_TOP_MID, 0, 3);

    s_overlay_bar = lv_bar_create(s_overlay);
    lv_obj_remove_flag(s_overlay_bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(s_overlay_bar, 126, 6);
    lv_obj_align(s_overlay_bar, LV_ALIGN_BOTTOM_MID, 0, -8);
    lv_bar_set_range(s_overlay_bar, 0, 100);
    lv_obj_set_style_pad_all(s_overlay_bar, 0, 0);
    lv_obj_set_style_border_width(s_overlay_bar, 0, 0);
    lv_obj_set_style_radius(s_overlay_bar, 3, LV_PART_MAIN);
    lv_obj_set_style_radius(s_overlay_bar, 3, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_overlay_bar, lv_color_hex(t->muted), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_overlay_bar, 70, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_overlay_bar, lv_color_hex(t->accent), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_overlay_bar, 255, LV_PART_INDICATOR);
    lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
    s_overlay_until = 0;
    s_shown_brightness = (int)in->brightness;

    s_built = true;
    s_built_cfg_gen = in->cfg_gen;
    s_built_asset_gen = in->asset_gen;
    s_built_page = page;
}

// --- per-tick value updates -------------------------------------------------

static void update_values(const dash_ui_input_t *in)
{
    const dash_config_t *cfg = in->config;
    uint8_t pc = cfg->page_count ? cfg->page_count : 1;
    if (pc > DASH_MAX_PAGES) pc = DASH_MAX_PAGES;
    uint8_t page = in->page < pc ? in->page : (uint8_t)(pc - 1);
    const dash_page_t *pg = &cfg->pages[page];

    for (uint8_t i = 0; i < s_wn; i++) {
        ui_widget_t *rt = &s_w[i];
        if (rt->src_idx >= pg->widget_count) continue;
        const dash_widget_t *w = &cfg->widgets[pg->widget_start + rt->src_idx];
        const dash_metric_t *m = w->metric[0]
                                     ? dash_metric_find_const(in->metrics, w->metric)
                                     : NULL;
        char val[72];
        format_value(w, m, val, sizeof(val));

        switch (rt->type) {
            case DASH_WIDGET_GAUGE: {
                if (rt->arc && m && !m->is_str) {
                    int v = ratio_permille(w, m);
                    if (v != rt->last_arc) {
                        lv_arc_set_value(rt->arc, v);
                        rt->last_arc = v;
                    }
                }
                if (rt->value_lbl) text_changed(rt->value_lbl, rt->last_text,
                                                sizeof(rt->last_text), val);
                break;
            }
            case DASH_WIDGET_BAR: {
                if (rt->bar && m && !m->is_str) {
                    int v = ratio_permille(w, m);
                    if (v != rt->last_bar) {
                        lv_bar_set_value(rt->bar, v, LV_ANIM_OFF);
                        rt->last_bar = v;
                    }
                }
                if (rt->value_lbl) text_changed(rt->value_lbl, rt->last_text,
                                                sizeof(rt->last_text), val);
                break;
            }
            case DASH_WIDGET_STAT:
                if (rt->value_lbl) text_changed(rt->value_lbl, rt->last_text,
                                                sizeof(rt->last_text), val);
                break;
            case DASH_WIDGET_TEXT:
                if (rt->text_lbl && w->metric[0]) {
                    text_changed(rt->text_lbl, rt->last_text, sizeof(rt->last_text), val);
                }
                break;
            case DASH_WIDGET_SPARK: {
                if (rt->value_lbl) {
                    text_changed(rt->value_lbl, rt->last_text, sizeof(rt->last_text), val);
                }
                if (rt->chart && rt->series && in->data_seq != rt->last_data_seq) {
                    uint32_t now = lv_tick_get();
                    if (rt->last_push_tick == 0 || lv_tick_elaps(rt->last_push_tick) >= 200) {
                        int v = 0;
                        if (m && !m->is_str) v = ratio_permille(w, m);
                        lv_chart_set_next_value(rt->chart, rt->series, v);
                        lv_chart_refresh(rt->chart);
                        rt->last_push_tick = now ? now : 1;
                        rt->last_data_seq = in->data_seq;
                    }
                }
                break;
            }
            case DASH_WIDGET_CLOCK: {
                if (rt->value_lbl) {
                    char tbuf[80];
                    if (m) snprintf(tbuf, sizeof(tbuf), "%s", val);
                    else snprintf(tbuf, sizeof(tbuf), "--:--");
                    text_changed(rt->value_lbl, rt->last_text, sizeof(rt->last_text), tbuf);
                }
                if (rt->sub_lbl) {
                    const dash_metric_t *d = dash_metric_find_const(in->metrics, "clock.date");
                    if (d && d->is_str && d->str[0]) lv_label_set_text(rt->sub_lbl, d->str);
                }
                break;
            }
            default:
                break;
        }
    }
}

static void update_chrome(const dash_ui_input_t *in)
{
    if (!in->config->settings.chrome) return;
    const dash_tokens_t *t = in->tokens;
    if (s_src_lbl && s_src_dot) {
        const char *src;
        bool online = false;
        if (in->usb_active) {
            src = "USB";
            online = true;
        } else if (in->ble_connected) {
            src = "蓝牙";
            online = true;
        } else {
            src = "离线";
        }
        if (strcmp(s_src_text, src) != 0) {
            snprintf(s_src_text, sizeof(s_src_text), "%s", src);
            lv_label_set_text(s_src_lbl, src);
        }
        lv_obj_set_style_bg_color(s_src_dot, lv_color_hex(online ? t->accent : t->muted), 0);
        lv_obj_set_style_text_color(s_src_lbl, lv_color_hex(online ? t->text : t->muted), 0);
    }
    if (s_bat_lbl) {
        char b[12];
        if (in->battery_pct >= 0) snprintf(b, sizeof(b), "%d%%", in->battery_pct);
        else snprintf(b, sizeof(b), "--");
        if (strcmp(s_bat_text, b) != 0) {
            snprintf(s_bat_text, sizeof(s_bat_text), "%s", b);
            lv_label_set_text(s_bat_lbl, b);
        }
        lv_obj_set_style_text_color(
            s_bat_lbl,
            lv_color_hex(in->battery_pct >= 0 && in->battery_pct <= 15 ? 0xF43F5E : t->muted), 0);
    }
    for (uint8_t i = 0; i < s_dot_count; i++) {
        if (!s_dots[i]) continue;
        lv_obj_set_style_bg_color(s_dots[i],
                                  lv_color_hex(i == in->page ? t->accent : t->muted), 0);
    }
}

static void update_overlay(const dash_ui_input_t *in)
{
    if (!s_overlay) return;
    if ((int)in->brightness != s_shown_brightness) {
        s_shown_brightness = (int)in->brightness;
        char b[24];
        snprintf(b, sizeof(b), "亮度 %d%%", (int)in->brightness);
        lv_label_set_text(s_overlay_lbl, b);
        lv_bar_set_value(s_overlay_bar, in->brightness, LV_ANIM_OFF);
        lv_obj_remove_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
        s_overlay_until = lv_tick_get() + 1500u;
        if (s_overlay_until == 0) s_overlay_until = 1;
    } else if (!lv_obj_has_flag(s_overlay, LV_OBJ_FLAG_HIDDEN) &&
               (int32_t)(lv_tick_get() - s_overlay_until) >= 0) {
        lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
    }
}

void dash_ui_init(void)
{
    s_screen = lv_screen_active();
    lv_obj_remove_style_all(s_screen);
    lv_obj_remove_flag(s_screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(s_screen, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_screen, LV_OPA_COVER, 0);
    s_rot_applied = true;
    s_rot_orient = 0;
    s_built = false;
}

// --- settings menu ----------------------------------------------------------

static void format_menu_battery(const dash_ui_input_t *in, char *out, size_t cap)
{
    if (in->battery_pct >= 0) {
        snprintf(out, cap, "电量 %d%%", in->battery_pct);
    } else {
        snprintf(out, cap, "电量 --");
    }
}

static void build_menu(const dash_ui_input_t *in)
{
    const dash_config_t *cfg = in->config;
    const dash_tokens_t *t = in->tokens;
    apply_orientation(cfg->settings.orient);
    int16_t sw = DASH_SCREEN_W, sh = DASH_SCREEN_H;
    dash_orient_size(cfg->settings.orient, &sw, &sh);
    int W = (int)sw, H = (int)sh;

    lv_obj_clean(s_screen);
    memset(s_w, 0, sizeof(s_w));
    s_wn = 0;
    s_built = false;
    s_dot_count = 0;
    s_src_dot = s_src_lbl = s_title_lbl = s_bat_lbl = NULL;
    s_overlay = s_overlay_bar = s_overlay_lbl = NULL;
    for (int i = 0; i < DASH_MAX_PAGES; i++) s_dots[i] = NULL;
    s_src_text[0] = '\0';
    s_bat_text[0] = '\0';
    s_menu_bt_sub = NULL;
    s_menu_bat_lbl = NULL;
    s_menu_bt_text[0] = '\0';
    s_menu_bat_text[0] = '\0';

    lv_obj_set_style_bg_color(s_screen, lv_color_hex(t->bg), 0);
    lv_obj_set_style_bg_opa(s_screen, LV_OPA_COVER, 0);

    // Header: accent bar, title and live battery/voltage readout.
    lv_obj_t *bar = lv_obj_create(s_screen);
    lv_obj_remove_style_all(bar);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(bar, 4, 18);
    lv_obj_set_pos(bar, 12, 12);
    lv_obj_set_style_radius(bar, 2, 0);
    lv_obj_set_style_bg_opa(bar, 255, 0);
    lv_obj_set_style_bg_color(bar, lv_color_hex(t->accent), 0);

    lv_obj_t *title = make_label(s_screen, &dash_font_16, t->text, LV_TEXT_ALIGN_LEFT);
    lv_obj_set_pos(title, 22, 11);
    lv_obj_set_width(title, 80);
    lv_label_set_text(title, "设置");

    s_menu_bat_lbl = make_label(s_screen, &dash_font_12, t->muted, LV_TEXT_ALIGN_RIGHT);
    lv_obj_set_pos(s_menu_bat_lbl, W - 12 - 150, 14);
    lv_obj_set_width(s_menu_bat_lbl, 150);
    format_menu_battery(in, s_menu_bat_text, sizeof(s_menu_bat_text));
    lv_label_set_text(s_menu_bat_lbl, s_menu_bat_text);

    static const char *const names[DASH_MENU_ITEMS] = { "蓝牙配对", "返回仪表盘" };
    static const char *const subs[DASH_MENU_ITEMS] = { "", "长按上键也可返回" };
    int row_x = 12;
    int row_w = W - 24;
    int row_h = 52;
    int gap = 8;
    int y0 = 42;
    uint32_t card_alpha = t->card_alpha > 0 ? t->card_alpha : 100;
    for (uint8_t i = 0; i < DASH_MENU_ITEMS; i++) {
        bool sel = in->menu_sel == i;
        lv_obj_t *row = lv_obj_create(s_screen);
        lv_obj_remove_style_all(row);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_pos(row, row_x, y0 + (int)i * (row_h + gap));
        lv_obj_set_size(row, row_w, row_h);
        lv_obj_set_style_radius(row, 12, 0);
        lv_obj_set_style_bg_color(
            row, sel ? lv_color_mix(lv_color_hex(t->accent), lv_color_hex(t->card), 220)
                     : lv_color_hex(t->card),
            0);
        lv_obj_set_style_bg_opa(row, (lv_opa_t)(card_alpha * 255u / 100u), 0);
        if (sel) {
            lv_obj_set_style_border_width(row, 2, 0);
            lv_obj_set_style_border_color(row, lv_color_hex(t->accent), 0);
            lv_obj_set_style_border_opa(row, 255, 0);
        }

        lv_obj_t *name = make_label(row, &dash_font_16, sel ? t->accent : t->text,
                                    LV_TEXT_ALIGN_LEFT);
        lv_obj_set_pos(name, 14, 7);
        lv_obj_set_width(name, row_w - 28);
        lv_label_set_text(name, names[i]);

        lv_obj_t *sub = make_label(row, &dash_font_12, t->muted, LV_TEXT_ALIGN_LEFT);
        lv_obj_set_pos(sub, 14, 29);
        lv_obj_set_width(sub, row_w - 28);
        if (i == 0) s_menu_bt_sub = sub;
        else lv_label_set_text(sub, subs[i]);
    }

    lv_obj_t *f1 = make_label(s_screen, &dash_font_12, t->muted, LV_TEXT_ALIGN_LEFT);
    lv_obj_set_pos(f1, 14, H - 36);
    lv_label_set_text(f1, "上下键选择 · OK 确认");
    lv_obj_t *f2 = make_label(s_screen, &dash_font_12, t->muted, LV_TEXT_ALIGN_LEFT);
    lv_obj_set_pos(f2, 14, H - 19);
    lv_label_set_text(f2, "长按上键退出设置");

    s_menu_active = true;
    s_menu_sel_built = in->menu_sel;
    s_menu_cfg_gen = in->cfg_gen;
}

static void update_menu(const dash_ui_input_t *in)
{
    if (s_menu_bt_sub) {
        char sub[96];
        if (in->ble_connected) {
            snprintf(sub, sizeof(sub), "已连接 · 按 OK 重新配对");
        } else if (in->ble_pairing) {
            uint32_t sec = in->pair_remain_sec;
            if (sec > 5999) sec = 5999;
            snprintf(sub, sizeof(sub), "配对中 %u:%02u · 请拔掉数据线", (unsigned)(sec / 60),
                     (unsigned)(sec % 60));
        } else if (in->ble_paired) {
            snprintf(sub, sizeof(sub), "已配对 · 等待电脑连接");
        } else {
            snprintf(sub, sizeof(sub), "按 OK 开始配对（2 分钟）");
        }
        if (strcmp(s_menu_bt_text, sub) != 0) {
            snprintf(s_menu_bt_text, sizeof(s_menu_bt_text), "%s", sub);
            lv_label_set_text(s_menu_bt_sub, sub);
        }
    }
    if (s_menu_bat_lbl) {
        char bat[48];
        format_menu_battery(in, bat, sizeof(bat));
        if (strcmp(s_menu_bat_text, bat) != 0) {
            snprintf(s_menu_bat_text, sizeof(s_menu_bat_text), "%s", bat);
            lv_label_set_text(s_menu_bat_lbl, bat);
        }
    }
}

void dash_ui_tick(const dash_ui_input_t *in)
{
    if (!s_screen || !in || !in->config || !in->tokens || !in->metrics) return;
    if (in->menu_open) {
        if (!s_menu_active || in->cfg_gen != s_menu_cfg_gen || in->menu_sel != s_menu_sel_built) {
            build_menu(in);
        }
        update_menu(in);
        return;
    }
    if (s_menu_active) {
        s_menu_active = false;
        s_menu_bt_sub = s_menu_bat_lbl = NULL;
        s_menu_bt_text[0] = '\0';
        s_menu_bat_text[0] = '\0';
        s_built = false;
    }
    if (!s_built || in->cfg_gen != s_built_cfg_gen || in->asset_gen != s_built_asset_gen ||
        in->page != s_built_page) {
        rebuild(in);
    }
    if (!s_built) return;
    update_values(in);
    update_chrome(in);
    update_overlay(in);
}
