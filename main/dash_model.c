#include "dash_model.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dash_json.h"
#include "dash_protocol.h"

// Static token scratch: keeps the parser allocation-free on the no-PSRAM target.
static dash_jtok_t s_tokens[DASH_JSON_MAX_TOKENS];

const char *dash_err_code(dash_err_t err)
{
    switch (err) {
        case DASH_OK: return "ok";
        case DASH_ERR_ARG: return "arg";
        case DASH_ERR_JSON: return "json";
        case DASH_ERR_VERSION: return "version";
        case DASH_ERR_LIMIT: return "limit";
        case DASH_ERR_FIELD: return "field";
        case DASH_ERR_TYPE: return "type";
        case DASH_ERR_RANGE: return "range";
        case DASH_ERR_SIZE: return "size";
        default: return "unknown";
    }
}

const char *dash_widget_type_name(uint8_t type)
{
    switch (type) {
        case DASH_WIDGET_GAUGE: return "gauge";
        case DASH_WIDGET_BAR: return "bar";
        case DASH_WIDGET_STAT: return "stat";
        case DASH_WIDGET_TEXT: return "text";
        case DASH_WIDGET_SPARK: return "spark";
        case DASH_WIDGET_CLOCK: return "clock";
        case DASH_WIDGET_STICKER: return "sticker";
        default: return "unknown";
    }
}

const char *dash_size_name(uint8_t size)
{
    switch (size) {
        case DASH_SIZE_SM: return "sm";
        case DASH_SIZE_MD: return "md";
        case DASH_SIZE_LG: return "lg";
        default: return "md";
    }
}

static bool parse_type(const char *name, uint8_t *out)
{
    for (uint8_t i = 0; i < DASH_WIDGET_TYPE_COUNT; i++) {
        if (strcmp(name, dash_widget_type_name(i)) == 0) {
            *out = i;
            return true;
        }
    }
    return false;
}

static bool parse_color_str(const char *value, uint32_t *out)
{
    if (value[0] == '#') value++;
    size_t len = strlen(value);
    if (len != 6) return false;
    uint32_t rgb = 0;
    for (size_t i = 0; i < 6; i++) {
        char ch = value[i];
        uint32_t nibble;
        if (ch >= '0' && ch <= '9') nibble = (uint32_t)(ch - '0');
        else if (ch >= 'a' && ch <= 'f') nibble = (uint32_t)(ch - 'a' + 10);
        else if (ch >= 'A' && ch <= 'F') nibble = (uint32_t)(ch - 'A' + 10);
        else return false;
        rgb = (rgb << 4) | nibble;
    }
    *out = rgb;
    return true;
}

typedef struct {
    const char *json;
    const dash_jtok_t *tok;
    int ntok;
} parser_t;

static int obj_get(const parser_t *p, int obj, const char *key)
{
    return dash_json_obj_get(p->json, p->tok, p->ntok, obj, key);
}

// Reads a string member. Returns false on wrong token type; *present tells whether
// the key exists; *truncated reports clipping (only allowed for text/label fields).
static bool read_string(const parser_t *p, int obj, const char *key, char *out, size_t cap,
                        bool *present, bool *truncated)
{
    *present = false;
    if (truncated) *truncated = false;
    int t = obj_get(p, obj, key);
    if (t < 0) return true;
    *present = true;
    if (p->tok[t].type != DASH_JT_STRING) return false;
    bool trunc = false;
    bool ok = dash_json_strcpy(p->json, &p->tok[t], out, cap, &trunc);
    if (truncated) *truncated = trunc;
    return ok;
}

static bool read_number(const parser_t *p, int obj, const char *key, double *out, bool *present)
{
    *present = false;
    int t = obj_get(p, obj, key);
    if (t < 0) return true;
    *present = true;
    return dash_json_number(p->json, &p->tok[t], out);
}

static bool read_bool(const parser_t *p, int obj, const char *key, bool *out, bool *present)
{
    *present = false;
    int t = obj_get(p, obj, key);
    if (t < 0) return true;
    *present = true;
    return dash_json_bool(p->json, &p->tok[t], out);
}

static bool read_color(const parser_t *p, int obj, const char *key, uint32_t *out, bool *present)
{
    char buf[16];
    bool trunc = false;
    if (!read_string(p, obj, key, buf, sizeof(buf), present, &trunc)) return false;
    if (!*present) return true;
    if (trunc) return false;
    return parse_color_str(buf, out);
}

static bool parse_size(const char *name, uint8_t *out)
{
    if (strcmp(name, "sm") == 0) { *out = DASH_SIZE_SM; return true; }
    if (strcmp(name, "md") == 0) { *out = DASH_SIZE_MD; return true; }
    if (strcmp(name, "lg") == 0) { *out = DASH_SIZE_LG; return true; }
    return false;
}

static bool parse_align(const char *name, uint8_t *out)
{
    if (strcmp(name, "left") == 0) { *out = DASH_ALIGN_LEFT; return true; }
    if (strcmp(name, "center") == 0) { *out = DASH_ALIGN_CENTER; return true; }
    if (strcmp(name, "right") == 0) { *out = DASH_ALIGN_RIGHT; return true; }
    return false;
}

static void parse_style(const parser_t *p, int style_tok, dash_widget_t *w, dash_err_t *err)
{
    w->size = DASH_SIZE_MD;
    w->align = DASH_ALIGN_LEFT;
    w->variant = DASH_VARIANT_DEFAULT;
    w->bg = DASH_BG_CARD;
    w->bg_alpha = -1;
    w->has_accent = false;
    w->has_color = false;
    if (style_tok < 0) return;
    if (p->tok[style_tok].type != DASH_JT_OBJECT) {
        *err = DASH_ERR_FIELD;
        return;
    }
    bool present = false, trunc = false;
    uint32_t color = 0;
    char buf[24];

    if (!read_color(p, style_tok, "accent", &color, &present)) { *err = DASH_ERR_FIELD; return; }
    if (present) { w->has_accent = true; w->accent = color; }
    if (!read_color(p, style_tok, "color", &color, &present)) { *err = DASH_ERR_FIELD; return; }
    if (present) { w->has_color = true; w->color = color; }

    if (!read_string(p, style_tok, "size", buf, sizeof(buf), &present, &trunc)) {
        *err = DASH_ERR_FIELD; return;
    }
    if (present) {
        if (trunc || !parse_size(buf, &w->size)) { *err = DASH_ERR_FIELD; return; }
    }

    if (!read_string(p, style_tok, "align", buf, sizeof(buf), &present, &trunc)) {
        *err = DASH_ERR_FIELD; return;
    }
    if (present) {
        if (trunc || !parse_align(buf, &w->align)) { *err = DASH_ERR_FIELD; return; }
    }

    if (!read_string(p, style_tok, "bg", buf, sizeof(buf), &present, &trunc)) {
        *err = DASH_ERR_FIELD; return;
    }
    if (present) {
        if (trunc) { *err = DASH_ERR_FIELD; return; }
        if (strcmp(buf, "card") == 0) w->bg = DASH_BG_CARD;
        else if (strcmp(buf, "none") == 0) w->bg = DASH_BG_NONE;
        else { *err = DASH_ERR_FIELD; return; }
    }

    double bg_alpha = 0;
    if (!read_number(p, style_tok, "bgAlpha", &bg_alpha, &present)) {
        *err = DASH_ERR_FIELD; return;
    }
    if (present) {
        if (bg_alpha < 0 || bg_alpha > 100) { *err = DASH_ERR_RANGE; return; }
        w->bg_alpha = (int8_t)llround(bg_alpha);
    }

    if (!read_string(p, style_tok, "variant", buf, sizeof(buf), &present, &trunc)) {
        *err = DASH_ERR_FIELD; return;
    }
    if (present) {
        if (trunc) { *err = DASH_ERR_FIELD; return; }
        if (strcmp(buf, "ring") == 0) w->variant = DASH_VARIANT_RING;
        else if (strcmp(buf, "arc") == 0) w->variant = DASH_VARIANT_ARC;
        else if (strcmp(buf, "solid") == 0) w->variant = DASH_VARIANT_SOLID;
        else if (strcmp(buf, "smooth") == 0) w->variant = DASH_VARIANT_SMOOTH;
        else if (strcmp(buf, "seg") == 0) w->variant = DASH_VARIANT_SEG;
        else if (strcmp(buf, "line") == 0) w->variant = DASH_VARIANT_LINE;
        else if (strcmp(buf, "area") == 0) w->variant = DASH_VARIANT_AREA;
        else { *err = DASH_ERR_FIELD; return; }
    }
    if (w->variant != DASH_VARIANT_DEFAULT) {
        bool valid = false;
        switch (w->type) {
            case DASH_WIDGET_GAUGE:
                valid = w->variant == DASH_VARIANT_RING || w->variant == DASH_VARIANT_ARC ||
                        w->variant == DASH_VARIANT_SOLID;
                break;
            case DASH_WIDGET_BAR:
                valid = w->variant == DASH_VARIANT_SMOOTH || w->variant == DASH_VARIANT_SEG;
                break;
            case DASH_WIDGET_SPARK:
                valid = w->variant == DASH_VARIANT_LINE || w->variant == DASH_VARIANT_AREA;
                break;
            default:
                valid = false;
                break;
        }
        if (!valid) { *err = DASH_ERR_FIELD; return; }
    }
}

void dash_orient_size(uint16_t orient, int16_t *w, int16_t *h)
{
    const bool landscape = (orient == 90 || orient == 270);
    if (w) *w = landscape ? DASH_SCREEN_H : DASH_SCREEN_W;
    if (h) *h = landscape ? DASH_SCREEN_W : DASH_SCREEN_H;
}

void dash_widget_clamp_safe(dash_widget_t *w, int screen_w, int screen_h)
{
    const int max_w = screen_w - 2 * DASH_SAFE_PAD;
    const int max_h = screen_h - 2 * DASH_SAFE_PAD;
    if (w->w > max_w) w->w = (int16_t)max_w;
    if (w->h > max_h) w->h = (int16_t)max_h;
    if (w->x < DASH_SAFE_PAD) w->x = DASH_SAFE_PAD;
    if (w->x > screen_w - DASH_SAFE_PAD - w->w) {
        w->x = (int16_t)(screen_w - DASH_SAFE_PAD - w->w);
    }
    if (w->y < DASH_SAFE_PAD) w->y = DASH_SAFE_PAD;
    if (w->y > screen_h - DASH_SAFE_PAD - w->h) {
        w->y = (int16_t)(screen_h - DASH_SAFE_PAD - w->h);
    }
}

static bool parse_widget(const parser_t *p, int wtok, dash_widget_t *w, int index,
                         int screen_w, int screen_h, dash_err_t *err)
{
    memset(w, 0, sizeof(*w));
    w->opacity = 100;
    w->min = 0.0f;
    w->max = 100.0f;
    w->rot = 0;
    w->z = 0;
    if (p->tok[wtok].type != DASH_JT_OBJECT) { *err = DASH_ERR_FIELD; return false; }

    char type_name[16];
    bool present = false, trunc = false;
    if (!read_string(p, wtok, "type", type_name, sizeof(type_name), &present, &trunc) || !present ||
        trunc) {
        *err = DASH_ERR_FIELD;
        return false;
    }
    if (!parse_type(type_name, &w->type)) { *err = DASH_ERR_TYPE; return false; }

    snprintf(w->id, sizeof(w->id), "w%d", index);
    if (!read_string(p, wtok, "id", w->id, sizeof(w->id), &present, &trunc) ||
        (present && trunc)) {
        *err = DASH_ERR_FIELD;
        return false;
    }

    double num = 0;
    struct { const char *key; int16_t *dst; int lo; int hi; } ints[] = {
        { "x", &w->x, -120, 300 }, { "y", &w->y, -120, 360 },
        { "w", &w->w, 8, DASH_SCREEN_H - 2 * DASH_SAFE_PAD },
        { "h", &w->h, 8, DASH_SCREEN_H - 2 * DASH_SAFE_PAD },
        { "rot", &w->rot, -180, 180 }, { "z", &w->z, -20, 100 },
    };
    for (size_t i = 0; i < sizeof(ints) / sizeof(ints[0]); i++) {
        if (!read_number(p, wtok, ints[i].key, &num, &present)) { *err = DASH_ERR_FIELD; return false; }
        if (!present) {
            if (strcmp(ints[i].key, "w") == 0 || strcmp(ints[i].key, "h") == 0) {
                *err = DASH_ERR_FIELD;
                return false;
            }
            continue;
        }
        if (num < ints[i].lo || num > ints[i].hi) { *err = DASH_ERR_RANGE; return false; }
        *ints[i].dst = (int16_t)llround(num);
    }
    // Keep every widget inside the 3 px edge margin so nothing touches the screen border.
    dash_widget_clamp_safe(w, screen_w, screen_h);

    if (!read_number(p, wtok, "opacity", &num, &present)) { *err = DASH_ERR_FIELD; return false; }
    if (present) {
        if (num < 0 || num > 100) { *err = DASH_ERR_RANGE; return false; }
        w->opacity = (uint8_t)llround(num);
    }

    if (!read_number(p, wtok, "min", &num, &present)) { *err = DASH_ERR_FIELD; return false; }
    if (present) {
        if (!isfinite(num) || num < -1e6 || num > 1e6) { *err = DASH_ERR_RANGE; return false; }
        w->min = (float)num;
    }
    if (!read_number(p, wtok, "max", &num, &present)) { *err = DASH_ERR_FIELD; return false; }
    if (present) {
        if (!isfinite(num) || num < -1e6 || num > 1e6) { *err = DASH_ERR_RANGE; return false; }
        w->max = (float)num;
    }

    if (!read_string(p, wtok, "metric", w->metric, sizeof(w->metric), &present, &trunc) ||
        (present && trunc)) {
        *err = DASH_ERR_FIELD;
        return false;
    }
    if (!read_string(p, wtok, "label", w->label, sizeof(w->label), &present, &trunc)) {
        *err = DASH_ERR_FIELD;
        return false;
    }
    if (!read_string(p, wtok, "unit", w->unit, sizeof(w->unit), &present, &trunc) ||
        (present && trunc)) {
        *err = DASH_ERR_FIELD;
        return false;
    }
    if (!read_string(p, wtok, "text", w->text, sizeof(w->text), &present, &trunc)) {
        *err = DASH_ERR_FIELD;
        return false;
    }
    if (!read_string(p, wtok, "asset", w->asset, sizeof(w->asset), &present, &trunc) ||
        (present && trunc)) {
        *err = DASH_ERR_FIELD;
        return false;
    }

    int style_tok = obj_get(p, wtok, "style");
    parse_style(p, style_tok, w, err);
    if (*err != DASH_OK) return false;

    // Per-type structural rules.
    switch (w->type) {
        case DASH_WIDGET_GAUGE:
        case DASH_WIDGET_BAR:
        case DASH_WIDGET_STAT:
        case DASH_WIDGET_SPARK:
            if (w->metric[0] == '\0') { *err = DASH_ERR_FIELD; return false; }
            if (!(w->max > w->min)) { *err = DASH_ERR_RANGE; return false; }
            break;
        case DASH_WIDGET_TEXT:
            if (w->text[0] == '\0' && w->metric[0] == '\0') { *err = DASH_ERR_FIELD; return false; }
            break;
        case DASH_WIDGET_CLOCK:
            break;
        case DASH_WIDGET_STICKER:
            if (w->asset[0] == '\0') { *err = DASH_ERR_FIELD; return false; }
            break;
        default:
            *err = DASH_ERR_TYPE;
            return false;
    }
    return true;
}

static bool parse_tokens(const parser_t *p, int root, dash_tokens_t *t, dash_err_t *err)
{
    memset(t, 0, sizeof(*t));
    t->border = 0;
    t->card_alpha = 100;
    t->radius = 12;
    int tok = obj_get(p, root, "tokens");
    if (tok < 0) return true;
    if (p->tok[tok].type != DASH_JT_OBJECT) { *err = DASH_ERR_FIELD; return false; }
    bool present = false;
    uint32_t color = 0;
    double num = 0;
    struct { const char *key; bool *has; uint32_t *dst; } colors[] = {
        { "bg", &t->has_bg, &t->bg },       { "card", &t->has_card, &t->card },
        { "text", &t->has_text, &t->text }, { "muted", &t->has_muted, &t->muted },
        { "accent", &t->has_accent, &t->accent },
    };
    for (size_t i = 0; i < sizeof(colors) / sizeof(colors[0]); i++) {
        if (!read_color(p, tok, colors[i].key, &color, &present)) {
            *err = DASH_ERR_FIELD; return false;
        }
        if (present) { *colors[i].has = true; *colors[i].dst = color; }
    }
    if (!read_number(p, tok, "radius", &num, &present)) { *err = DASH_ERR_FIELD; return false; }
    if (present) {
        if (num < 0 || num > 30) { *err = DASH_ERR_RANGE; return false; }
        t->has_radius = true;
        t->radius = (uint8_t)llround(num);
    }
    if (!read_number(p, tok, "border", &num, &present)) { *err = DASH_ERR_FIELD; return false; }
    if (present) {
        if (num != 0 && num != 1) { *err = DASH_ERR_RANGE; return false; }
        t->border = (uint8_t)(num != 0);
    }
    if (!read_number(p, tok, "cardAlpha", &num, &present)) { *err = DASH_ERR_FIELD; return false; }
    if (present) {
        if (num < 0 || num > 100) { *err = DASH_ERR_RANGE; return false; }
        t->has_alpha = true;
        t->card_alpha = (uint8_t)llround(num);
    }
    return true;
}

static bool parse_settings(const parser_t *p, int root, dash_settings_t *s, dash_err_t *err)
{
    s->rotate_sec = 0;
    s->manual_pause_sec = 20;
    s->dim_sec = 30;
    s->off_sec = 60;
    s->wake_on_data = true;
    s->chrome = true;
    s->orient = 0;
    int tok = obj_get(p, root, "settings");
    if (tok < 0) return true;
    if (p->tok[tok].type != DASH_JT_OBJECT) { *err = DASH_ERR_FIELD; return false; }
    bool present = false;
    double num = 0;
    bool b = false;
    struct { const char *key; uint16_t *dst; int hi; } nums[] = {
        { "rotateSec", &s->rotate_sec, 600 }, { "manualPauseSec", &s->manual_pause_sec, 600 },
        { "dimSec", &s->dim_sec, 3600 },      { "offSec", &s->off_sec, 3600 },
    };
    for (size_t i = 0; i < sizeof(nums) / sizeof(nums[0]); i++) {
        if (!read_number(p, tok, nums[i].key, &num, &present)) {
            *err = DASH_ERR_FIELD; return false;
        }
        if (!present) continue;
        if (num < 0) num = 0;
        if (num > nums[i].hi) num = nums[i].hi;
        *nums[i].dst = (uint16_t)llround(num);
    }
    if (!read_bool(p, tok, "wakeOnData", &b, &present)) { *err = DASH_ERR_FIELD; return false; }
    if (present) s->wake_on_data = b;
    if (!read_bool(p, tok, "chrome", &b, &present)) { *err = DASH_ERR_FIELD; return false; }
    if (present) s->chrome = b;
    if (!read_number(p, tok, "orient", &num, &present)) { *err = DASH_ERR_FIELD; return false; }
    if (present) {
        long o = llround(num);
        if (o != 0 && o != 90 && o != 180 && o != 270) { *err = DASH_ERR_RANGE; return false; }
        s->orient = (uint16_t)o;
    }
    return true;
}

dash_err_t dash_config_parse(const char *json, size_t len, dash_config_t *out)
{
    if (!json || !out) return DASH_ERR_ARG;
    if (len == 0 || len > DASH_CONFIG_MAX_BYTES) return DASH_ERR_SIZE;
    memset(out, 0, sizeof(*out));
    int ntok = dash_json_parse(json, (int)len, s_tokens, DASH_JSON_MAX_TOKENS);
    if (ntok < 0) return DASH_ERR_JSON;
    if (s_tokens[0].type != DASH_JT_OBJECT) return DASH_ERR_JSON;
    parser_t p = { .json = json, .tok = s_tokens, .ntok = ntok };

    bool present = false, trunc = false;
    double num = 0;
    if (!read_number(&p, 0, "v", &num, &present)) return DASH_ERR_FIELD;
    if (present && (int)llround(num) != 1) return DASH_ERR_VERSION;

    strcpy(out->theme_id, "dark-glass");
    if (!read_string(&p, 0, "name", out->name, sizeof(out->name), &present, &trunc)) {
        return DASH_ERR_FIELD;
    }
    if (!read_string(&p, 0, "theme", out->theme_id, sizeof(out->theme_id), &present, &trunc) ||
        (present && trunc)) {
        return DASH_ERR_FIELD;
    }

    dash_err_t err = DASH_OK;
    if (!parse_tokens(&p, 0, &out->tokens, &err)) return err;
    if (!parse_settings(&p, 0, &out->settings, &err)) return err;
    int16_t screen_w = DASH_SCREEN_W, screen_h = DASH_SCREEN_H;
    dash_orient_size(out->settings.orient, &screen_w, &screen_h);

    int pages_tok = obj_get(&p, 0, "pages");
    if (pages_tok < 0 || s_tokens[pages_tok].type != DASH_JT_ARRAY) return DASH_ERR_FIELD;
    int page_count = s_tokens[pages_tok].size;
    if (page_count < 1 || page_count > DASH_MAX_PAGES) return DASH_ERR_LIMIT;
    out->page_count = (uint8_t)page_count;

    int total_widgets = 0;
    for (int pi = 0; pi < page_count; pi++) {
        int ptok = dash_json_child(s_tokens, ntok, pages_tok, pi);
        if (ptok < 0 || s_tokens[ptok].type != DASH_JT_OBJECT) return DASH_ERR_FIELD;
        dash_page_t *page = &out->pages[pi];
        snprintf(page->id, sizeof(page->id), "p%d", pi);
        if (!read_string(&p, ptok, "id", page->id, sizeof(page->id), &present, &trunc) ||
            (present && trunc)) {
            return DASH_ERR_FIELD;
        }
        if (!read_string(&p, ptok, "title", page->title, sizeof(page->title), &present, &trunc)) {
            return DASH_ERR_FIELD;
        }
        int wtok = obj_get(&p, ptok, "widgets");
        if (wtok < 0) {
            if (page->title[0] == '\0') {
                // allow an empty page for a plain background page
            }
            page->widget_start = (uint8_t)total_widgets;
            page->widget_count = 0;
            continue;
        }
        if (s_tokens[wtok].type != DASH_JT_ARRAY) return DASH_ERR_FIELD;
        int wc = s_tokens[wtok].size;
        if (wc < 0 || wc > DASH_MAX_WIDGETS_PER_PAGE) return DASH_ERR_LIMIT;
        if (total_widgets + wc > DASH_MAX_WIDGETS_TOTAL) return DASH_ERR_LIMIT;
        page->widget_start = (uint8_t)total_widgets;
        page->widget_count = (uint8_t)wc;
        for (int wi = 0; wi < wc; wi++) {
            int one = dash_json_child(s_tokens, ntok, wtok, wi);
            if (one < 0) return DASH_ERR_FIELD;
            err = DASH_OK;
            if (!parse_widget(&p, one, &out->widgets[total_widgets + wi], wi, screen_w, screen_h,
                              &err)) {
                return err;
            }
        }
        total_widgets += wc;
    }
    out->widget_total = (uint8_t)total_widgets;
    return DASH_OK;
}

// --- metrics ----------------------------------------------------------------

void dash_metrics_clear(dash_metrics_t *metrics)
{
    if (metrics) memset(metrics, 0, sizeof(*metrics));
}

dash_metric_t *dash_metric_find(dash_metrics_t *metrics, const char *key)
{
    if (!metrics || !key) return NULL;
    for (uint8_t i = 0; i < metrics->count; i++) {
        if (strcmp(metrics->items[i].key, key) == 0) return &metrics->items[i];
    }
    return NULL;
}

const dash_metric_t *dash_metric_find_const(const dash_metrics_t *metrics, const char *key)
{
    return dash_metric_find((dash_metrics_t *)metrics, key);
}

static dash_metric_t *metric_slot(dash_metrics_t *metrics, const char *key)
{
    dash_metric_t *m = dash_metric_find(metrics, key);
    if (m) return m;
    if (metrics->count >= DASH_MAX_METRICS) return NULL;
    m = &metrics->items[metrics->count++];
    memset(m, 0, sizeof(*m));
    strncpy(m->key, key, sizeof(m->key) - 1);
    return m;
}

void dash_metric_set_num(dash_metrics_t *metrics, const char *key, float value, uint32_t now_ms)
{
    if (!metrics || !key || !key[0] || strlen(key) >= DASH_STR_METRIC) return;
    dash_metric_t *m = metric_slot(metrics, key);
    if (!m) return;
    m->is_str = 0;
    m->num = isfinite(value) ? value : 0.0f;
    m->str[0] = '\0';
    m->stamp_ms = now_ms;
}

void dash_metric_set_str(dash_metrics_t *metrics, const char *key, const char *value,
                         uint32_t now_ms)
{
    if (!metrics || !key || !key[0] || strlen(key) >= DASH_STR_METRIC || !value) return;
    dash_metric_t *m = metric_slot(metrics, key);
    if (!m) return;
    m->is_str = 1;
    m->num = 0;
    // Truncate at a UTF-8 boundary.
    size_t max = sizeof(m->str) - 1;
    size_t len = strlen(value);
    if (len > max) {
        len = max;
        while (len > 0 && ((unsigned char)value[len] & 0xC0) == 0x80) len--;
    }
    memcpy(m->str, value, len);
    m->str[len] = '\0';
    m->stamp_ms = now_ms;
}

dash_err_t dash_metrics_parse_data(const char *json, size_t len, dash_metrics_t *metrics,
                                   uint32_t now_ms, uint8_t *updated)
{
    if (updated) *updated = 0;
    if (!json || len == 0 || len > DASH_MAX_PAYLOAD || !metrics) return DASH_ERR_ARG;
    int ntok = dash_json_parse(json, (int)len, s_tokens, DASH_JSON_MAX_TOKENS);
    if (ntok < 0) return DASH_ERR_JSON;
    if (s_tokens[0].type != DASH_JT_OBJECT) return DASH_ERR_JSON;
    parser_t p = { .json = json, .tok = s_tokens, .ntok = ntok };
    int vtok = obj_get(&p, 0, "v");
    if (vtok < 0 || s_tokens[vtok].type != DASH_JT_OBJECT) return DASH_ERR_FIELD;

    uint8_t count = 0;
    int pos = vtok + 1;
    for (int i = 0; i < s_tokens[vtok].size; i++) {
        int key = pos;
        int val = dash_json_skip(s_tokens, ntok, key);
        if (key >= ntok || val >= ntok) break;
        const dash_jtok_t *kt = &s_tokens[key];
        if (kt->type != DASH_JT_STRING) break;
        size_t klen = (size_t)(kt->end - kt->start);
        if (klen > 0 && klen < DASH_STR_METRIC) {
            char kbuf[DASH_STR_METRIC];
            memcpy(kbuf, json + kt->start, klen);
            kbuf[klen] = '\0';
            if (s_tokens[val].type == DASH_JT_PRIMITIVE) {
                double d = 0;
                bool b = false;
                if (dash_json_number(json, &s_tokens[val], &d)) {
                    dash_metric_set_num(metrics, kbuf, (float)d, now_ms);
                    count++;
                } else if (dash_json_bool(json, &s_tokens[val], &b)) {
                    dash_metric_set_str(metrics, kbuf, b ? "true" : "false", now_ms);
                    count++;
                }
            } else if (s_tokens[val].type == DASH_JT_STRING) {
                char vbuf[DASH_STR_VALUE];
                bool trunc = false;
                if (dash_json_strcpy(json, &s_tokens[val], vbuf, sizeof(vbuf), &trunc)) {
                    dash_metric_set_str(metrics, kbuf, vbuf, now_ms);
                    count++;
                }
            }
        }
        pos = dash_json_skip(s_tokens, ntok, val);
    }
    if (updated) *updated = count;
    return DASH_OK;
}

// --- numeric helpers --------------------------------------------------------

float dash_clampf(float value, float lo, float hi)
{
    if (value < lo) return lo;
    if (value > hi) return hi;
    return value;
}

float dash_value_ratio(float value, float min, float max)
{
    if (!(max > min) || !isfinite(value)) return 0.0f;
    return dash_clampf((value - min) / (max - min), 0.0f, 1.0f);
}

void dash_format_number(float value, char *out, size_t cap)
{
    if (!out || cap == 0) return;
    if (!isfinite(value)) {
        snprintf(out, cap, "--");
        return;
    }
    float a = fabsf(value);
    if (a >= 100.0f) {
        snprintf(out, cap, "%.0f", (double)value);
        return;
    }
    float rounded = roundf(value * 10.0f) / 10.0f;
    if (fabsf(rounded) < 0.05f) rounded = 0.0f;
    if (fabsf(rounded - roundf(rounded)) < 0.05f) {
        snprintf(out, cap, "%.0f", (double)rounded);
    } else {
        snprintf(out, cap, "%.1f", (double)rounded);
    }
}
