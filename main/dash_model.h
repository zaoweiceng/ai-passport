// dash_model.h - dashboard configuration model, validation and metric store.
// Pure C: no ESP-IDF or LVGL dependency so it can be covered by host tests.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DASH_SCREEN_W 240
#define DASH_SCREEN_H 320
#define DASH_SAFE_PAD 3 // blank margin kept on every screen edge
#define DASH_CONFIG_MAX_BYTES 5120u
#define DASH_MAX_PAGES 8
#define DASH_MAX_WIDGETS_PER_PAGE 16
#define DASH_MAX_WIDGETS_TOTAL 32
#define DASH_MAX_METRICS 32
#define DASH_MAX_ASSETS 8
#define DASH_JSON_MAX_TOKENS 2048

#define DASH_STR_ID 16
#define DASH_STR_PAGE_ID 16
#define DASH_STR_TITLE 25
#define DASH_STR_METRIC 24
#define DASH_STR_LABEL 25
#define DASH_STR_UNIT 8
#define DASH_STR_TEXT 97
#define DASH_STR_ASSET 12
#define DASH_STR_VALUE 48
#define DASH_STR_HASH 24

typedef enum {
    DASH_WIDGET_GAUGE = 0,
    DASH_WIDGET_BAR,
    DASH_WIDGET_STAT,
    DASH_WIDGET_TEXT,
    DASH_WIDGET_SPARK,
    DASH_WIDGET_CLOCK,
    DASH_WIDGET_STICKER,
    DASH_WIDGET_TYPE_COUNT,
} dash_widget_type_t;

typedef enum {
    DASH_SIZE_SM = 0,
    DASH_SIZE_MD,
    DASH_SIZE_LG,
} dash_size_t;

typedef enum {
    DASH_ALIGN_LEFT = 0,
    DASH_ALIGN_CENTER,
    DASH_ALIGN_RIGHT,
} dash_align_t;

typedef enum {
    DASH_VARIANT_DEFAULT = 0,
    DASH_VARIANT_RING,
    DASH_VARIANT_ARC,
    DASH_VARIANT_SOLID,
    DASH_VARIANT_SMOOTH,
    DASH_VARIANT_SEG,
    DASH_VARIANT_LINE,
    DASH_VARIANT_AREA,
} dash_variant_t;

typedef enum {
    DASH_BG_NONE = 0,
    DASH_BG_CARD,
} dash_bg_t;

typedef struct {
    bool has_bg, has_card, has_text, has_muted, has_accent;
    uint32_t bg, card, text, muted, accent;
    bool has_radius, has_alpha;
    uint8_t radius;      // 0..30
    uint8_t border;      // 0/1
    uint8_t card_alpha;  // 0..100
} dash_tokens_t;

typedef struct {
    uint16_t rotate_sec;        // 0 = off
    uint16_t manual_pause_sec;  // pause auto rotation after a manual key press
    uint16_t dim_sec;           // 0 = off
    uint16_t off_sec;           // 0 = off
    bool wake_on_data;
    bool chrome;                // status bar + page dots
    uint16_t orient;            // logical screen rotation: 0/90/180/270 degrees clockwise
} dash_settings_t;

typedef struct {
    uint8_t type;      // dash_widget_type_t
    uint8_t size;      // dash_size_t
    uint8_t align;     // dash_align_t
    uint8_t variant;   // dash_variant_t (validated per type)
    uint8_t bg;        // dash_bg_t
    uint8_t opacity;   // 0..100
    int8_t bg_alpha;   // -1 = follow theme cardAlpha, 0..100 = per-widget background opacity
    bool has_accent;
    bool has_color;
    uint32_t accent;
    uint32_t color;
    int16_t x, y, w, h;
    int16_t rot; // -180..180 degrees, clockwise
    int16_t z;
    float min, max;
    char id[DASH_STR_ID];
    char metric[DASH_STR_METRIC];
    char label[DASH_STR_LABEL];
    char unit[DASH_STR_UNIT];
    char text[DASH_STR_TEXT];
    char asset[DASH_STR_ASSET];
} dash_widget_t;

typedef struct {
    char id[DASH_STR_PAGE_ID];
    char title[DASH_STR_TITLE];
    uint8_t widget_start; // index of the first widget in dash_config_t.widgets
    uint8_t widget_count;
} dash_page_t;

typedef struct {
    char name[DASH_STR_TITLE]; // document name
    char theme_id[DASH_STR_ID];
    dash_tokens_t tokens;
    dash_settings_t settings;
    uint8_t page_count;
    uint8_t widget_total;
    dash_page_t pages[DASH_MAX_PAGES];
    // Widgets of all pages live in one flat pool of DASH_MAX_WIDGETS_TOTAL slots
    // (pages reference a contiguous slice). Storing 16 slots per page would
    // cost ~3x the RAM for the same limits on this no-PSRAM target.
    dash_widget_t widgets[DASH_MAX_WIDGETS_TOTAL];
} dash_config_t;

// Widget accessor: page is a 0-based page index, idx the 0-based widget slot on
// that page. Returns NULL when the index is out of range.
static inline dash_widget_t *dash_page_widget(dash_config_t *cfg, uint8_t page, int idx)
{
    if (!cfg || page >= cfg->page_count || page >= DASH_MAX_PAGES) return NULL;
    const dash_page_t *pg = &cfg->pages[page];
    if (idx < 0 || idx >= (int)pg->widget_count) return NULL;
    const int pos = (int)pg->widget_start + idx;
    if (pos >= DASH_MAX_WIDGETS_TOTAL) return NULL;
    return &cfg->widgets[pos];
}

static inline const dash_widget_t *dash_page_widget_const(const dash_config_t *cfg, uint8_t page,
                                                           int idx)
{
    return dash_page_widget((dash_config_t *)cfg, page, idx);
}

typedef enum {
    DASH_OK = 0,
    DASH_ERR_ARG,
    DASH_ERR_JSON,
    DASH_ERR_VERSION,
    DASH_ERR_LIMIT,
    DASH_ERR_FIELD,
    DASH_ERR_TYPE,
    DASH_ERR_RANGE,
    DASH_ERR_SIZE,
} dash_err_t;

const char *dash_err_code(dash_err_t err);
const char *dash_widget_type_name(uint8_t type);
const char *dash_size_name(uint8_t size);

// Logical screen size for a rotation setting (90/270 are landscape 320x240).
void dash_orient_size(uint16_t orient, int16_t *w, int16_t *h);

// Clamp a widget's box so it stays fully inside the screen inset by DASH_SAFE_PAD
// on all four sides. Oversized widgets are shrunk to the usable area first.
void dash_widget_clamp_safe(dash_widget_t *w, int screen_w, int screen_h);

// Parse and validate a config document. The JSON token scratch buffer is static,
// so this function is not re-entrant (the application parses from one task only).
dash_err_t dash_config_parse(const char *json, size_t len, dash_config_t *out);

// --- metric store -----------------------------------------------------------
typedef struct {
    char key[DASH_STR_METRIC];
    uint8_t is_str;
    float num;
    char str[DASH_STR_VALUE];
    uint32_t stamp_ms;
} dash_metric_t;

typedef struct {
    uint8_t count;
    dash_metric_t items[DASH_MAX_METRICS];
} dash_metrics_t;

void dash_metrics_clear(dash_metrics_t *metrics);
dash_metric_t *dash_metric_find(dash_metrics_t *metrics, const char *key);
const dash_metric_t *dash_metric_find_const(const dash_metrics_t *metrics, const char *key);
void dash_metric_set_num(dash_metrics_t *metrics, const char *key, float value, uint32_t now_ms);
void dash_metric_set_str(dash_metrics_t *metrics, const char *key, const char *value,
                         uint32_t now_ms);

// Parse a {"v":{...}} data message. Returns DASH_OK or DASH_ERR_*.
// *updated receives the number of metrics applied.
dash_err_t dash_metrics_parse_data(const char *json, size_t len, dash_metrics_t *metrics,
                                   uint32_t now_ms, uint8_t *updated);

// Format a number for on-screen display: integral values without decimals,
// otherwise one decimal place; clamps NaN to "--".
void dash_format_number(float value, char *out, size_t cap);

// Clamp helper.
float dash_clampf(float value, float lo, float hi);
// 0..1 ratio of value within [min,max]; returns 0 for invalid ranges.
float dash_value_ratio(float value, float min, float max);

#ifdef __cplusplus
}
#endif
