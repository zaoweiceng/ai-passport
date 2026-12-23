// Host tests for dashboard pure-C modules: framing, JSON, config model, metrics, state.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dash_json.h"
#include "dash_menu.h"
#include "dash_model.h"
#include "dash_protocol.h"
#include "dash_state.h"

static int g_failures;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
            g_failures++;                                                           \
        }                                                                           \
    } while (0)

typedef struct {
    int count;
    uint8_t last_type;
    uint8_t last_seq;
    uint16_t last_len;
    uint8_t copy[64];
} frame_sink_t;

static bool on_frame(const dash_frame_t *f, void *user)
{
    frame_sink_t *sink = (frame_sink_t *)user;
    sink->count++;
    sink->last_type = f->type;
    sink->last_seq = f->seq;
    sink->last_len = f->len;
    size_t n = f->len < sizeof(sink->copy) ? f->len : sizeof(sink->copy);
    memcpy(sink->copy, f->payload, n);
    return true;
}

static void test_protocol(void)
{
    CHECK(dash_crc16((const uint8_t *)"123456789", 9) == 0x29B1);
    CHECK(dash_crc32((const uint8_t *)"123456789", 9) == 0xCBF43926u);

    uint8_t frame[128];
    const char *payload = "{\"t\":\"ping\"}";
    size_t n = dash_frame_encode(DASH_FRAME_JSON, 7, (const uint8_t *)payload,
                                 (uint16_t)strlen(payload), frame, sizeof(frame));
    CHECK(n == strlen(payload) + DASH_FRAME_OVERHEAD);
    CHECK(frame[0] == 0xAA && frame[1] == 0x55 && frame[2] == 1 && frame[3] == 1 && frame[4] == 7);

    dash_frame_parser_t parser;
    dash_frame_parser_init(&parser);
    frame_sink_t sink = {0};
    // Feed with noise and log text before, inside and after the frame, one byte at a time.
    const char *noise = "I (1234) dash: log line {\"t\":\"x\"}\r\n";
    uint8_t stream[512];
    size_t slen = 0;
    slen += (size_t)sprintf((char *)stream + slen, "%s", noise);
    memcpy(stream + slen, frame, n);
    slen += n;
    slen += (size_t)sprintf((char *)stream + slen, "%s", "tail\r\n");
    for (size_t i = 0; i < slen; i++) {
        dash_frame_parser_feed(&parser, stream + i, 1, on_frame, &sink);
    }
    CHECK(sink.count == 1);
    CHECK(sink.last_type == DASH_FRAME_JSON && sink.last_seq == 7);
    CHECK(sink.last_len == strlen(payload));
    CHECK(memcmp(sink.copy, payload, strlen(payload)) == 0);

    // Corrupted CRC is dropped, following valid frame still parses.
    uint8_t bad[128];
    memcpy(bad, frame, n);
    bad[n - 1] ^= 0xFF;
    uint8_t two[256];
    memcpy(two, bad, n);
    memcpy(two + n, frame, n);
    dash_frame_parser_init(&parser);
    sink.count = 0;
    dash_frame_parser_feed(&parser, two, n * 2, on_frame, &sink);
    CHECK(sink.count == 1);
    CHECK(parser.frames_dropped >= 1);

    // Max payload check and small output buffer rejection.
    uint8_t big[DASH_FRAME_BUF_SIZE];
    static uint8_t max_payload[DASH_MAX_PAYLOAD];
    memset(max_payload, 0x5A, sizeof(max_payload));
    size_t bn = dash_frame_encode(DASH_FRAME_ASSET_DATA, 1, max_payload, DASH_MAX_PAYLOAD, big,
                                  sizeof(big));
    CHECK(bn == DASH_MAX_PAYLOAD + DASH_FRAME_OVERHEAD);
    CHECK(dash_frame_encode(DASH_FRAME_JSON, 1, max_payload, DASH_MAX_PAYLOAD + 1, big,
                            sizeof(big)) == 0);
    CHECK(dash_frame_encode(DASH_FRAME_JSON, 1, max_payload, 4, big, 8) == 0);

    // Split a max frame into odd chunks.
    dash_frame_parser_init(&parser);
    sink.count = 0;
    size_t off = 0;
    size_t step = 13;
    while (off < bn) {
        size_t chunk = bn - off < step ? bn - off : step;
        dash_frame_parser_feed(&parser, big + off, chunk, on_frame, &sink);
        off += chunk;
        step = step == 13 ? 257 : 13;
    }
    CHECK(sink.count == 1 && sink.last_len == DASH_MAX_PAYLOAD && sink.last_type == DASH_FRAME_ASSET_DATA);
}

static void test_json(void)
{
    const char *js = "{\"a\":1,\"b\":\"x\\n\\u4e2d\",\"c\":[true,null,2.5],\"d\":{\"k\":\"v\"}}";
    dash_jtok_t toks[32];
    int n = dash_json_parse(js, (int)strlen(js), toks, 32);
    CHECK(n > 0);
    CHECK(toks[0].type == DASH_JT_OBJECT && toks[0].size == 4);
    int a = dash_json_obj_get(js, toks, n, 0, "a");
    double d = 0;
    CHECK(a > 0 && dash_json_number(js, &toks[a], &d) && d == 1.0);
    int b = dash_json_obj_get(js, toks, n, 0, "b");
    char buf[32];
    bool trunc = false;
    CHECK(b > 0 && dash_json_strcpy(js, &toks[b], buf, sizeof(buf), &trunc));
    CHECK(strcmp(buf, "x\n中") == 0 && !trunc);
    // Truncation keeps valid UTF-8.
    char small[2];
    CHECK(dash_json_strcpy(js, &toks[b], small, sizeof(small), &trunc));
    CHECK(trunc && strcmp(small, "x") == 0);
    int c = dash_json_obj_get(js, toks, n, 0, "c");
    CHECK(c > 0 && toks[c].type == DASH_JT_ARRAY && toks[c].size == 3);
    CHECK(dash_json_obj_get(js, toks, n, 0, "missing") < 0);

    const char *bad = "{\"a\":}";
    CHECK(dash_json_parse(bad, (int)strlen(bad), toks, 32) < 0);
    const char *trailing = "{\"a\":1} x";
    CHECK(dash_json_parse(trailing, (int)strlen(trailing), toks, 32) < 0);
    const char *deep = "[[[[[[[[[[[[[[[[[[[[1]]]]]]]]]]]]]]]]]]]]";
    CHECK(dash_json_parse(deep, (int)strlen(deep), toks, 32) < 0);
    // Token overflow is reported, not silently truncated.
    CHECK(dash_json_parse(js, (int)strlen(js), toks, 3) == DASH_JSON_ERROR_NOMEM);
}

static void test_config(void)
{
    const char *cfg =
        "{\"v\":1,\"name\":\"测试\",\"theme\":\"neon\",\"tokens\":{\"bg\":\"#010203\",\"radius\":8},"
        "\"settings\":{\"rotateSec\":5,\"offSec\":99999,\"wakeOnData\":false},"
        "\"pages\":[{\"id\":\"main\",\"title\":\"主页\",\"widgets\":["
        "{\"type\":\"gauge\",\"x\":10,\"y\":20,\"w\":100,\"h\":90,\"rot\":-15,\"z\":3,"
        "\"metric\":\"cpu.pct\",\"label\":\"CPU\",\"unit\":\"%\",\"min\":0,\"max\":100,"
        "\"opacity\":80,\"style\":{\"accent\":\"#38bdf8\",\"variant\":\"arc\",\"size\":\"lg\",\"bg\":\"card\"}},"
        "{\"type\":\"sticker\",\"x\":100,\"y\":100,\"w\":64,\"h\":64,\"rot\":30,\"asset\":\"a1\"},"
        "{\"type\":\"text\",\"x\":8,\"y\":180,\"w\":200,\"h\":60,\"text\":\"你好，世界\"}"
        "]}]}";
    dash_config_t c;
    dash_err_t err = dash_config_parse(cfg, strlen(cfg), &c);
    CHECK(err == DASH_OK);
    if (err != DASH_OK) return;
    CHECK(strcmp(c.name, "测试") == 0);
    CHECK(strcmp(c.theme_id, "neon") == 0);
    CHECK(c.tokens.has_bg && c.tokens.bg == 0x010203 && c.tokens.has_radius && c.tokens.radius == 8);
    CHECK(c.page_count == 1 && strcmp(c.pages[0].id, "main") == 0 && c.pages[0].widget_count == 3);
    const dash_widget_t *g = dash_page_widget(&c, 0, 0);
    CHECK(g->type == DASH_WIDGET_GAUGE && g->x == 10 && g->rot == -15 && g->z == 3);
    CHECK(g->has_accent && g->accent == 0x38BDF8 && g->variant == DASH_VARIANT_ARC &&
          g->size == DASH_SIZE_LG && g->opacity == 80);
    CHECK(strcmp(g->id, "w0") == 0);
    const dash_widget_t *s = dash_page_widget(&c, 0, 1);
    CHECK(s->type == DASH_WIDGET_STICKER && strcmp(s->asset, "a1") == 0 && s->rot == 30);
    CHECK(c.settings.rotate_sec == 5 && c.settings.off_sec == 3600 && !c.settings.wake_on_data);
    CHECK(c.settings.manual_pause_sec == 20 && c.settings.dim_sec == 30 && c.settings.chrome);

    // Limits and validation errors.
    const char *no_pages = "{\"v\":1,\"pages\":[]}";
    CHECK(dash_config_parse(no_pages, strlen(no_pages), &c) == DASH_ERR_LIMIT);
    const char *bad_ver = "{\"v\":2,\"pages\":[{}]}";
    CHECK(dash_config_parse(bad_ver, strlen(bad_ver), &c) == DASH_ERR_VERSION);
    const char *bad_type = "{\"v\":1,\"pages\":[{\"widgets\":[{\"type\":\"video\",\"w\":10,\"h\":10}]}]}";
    CHECK(dash_config_parse(bad_type, strlen(bad_type), &c) == DASH_ERR_TYPE);
    const char *no_metric = "{\"v\":1,\"pages\":[{\"widgets\":[{\"type\":\"gauge\",\"w\":10,\"h\":10}]}]}";
    CHECK(dash_config_parse(no_metric, strlen(no_metric), &c) == DASH_ERR_FIELD);
    const char *bad_range = "{\"v\":1,\"pages\":[{\"widgets\":[{\"type\":\"bar\",\"w\":400,\"h\":10,\"metric\":\"a\"}]}]}";
    CHECK(dash_config_parse(bad_range, strlen(bad_range), &c) == DASH_ERR_RANGE);
    const char *bad_variant = "{\"v\":1,\"pages\":[{\"widgets\":[{\"type\":\"gauge\",\"w\":20,\"h\":20,\"metric\":\"a\",\"style\":{\"variant\":\"smooth\"}}]}]}";
    CHECK(dash_config_parse(bad_variant, strlen(bad_variant), &c) == DASH_ERR_FIELD);
    const char *bad_minmax = "{\"v\":1,\"pages\":[{\"widgets\":[{\"type\":\"bar\",\"w\":20,\"h\":20,\"metric\":\"a\",\"min\":50,\"max\":10}]}]}";
    CHECK(dash_config_parse(bad_minmax, strlen(bad_minmax), &c) == DASH_ERR_RANGE);
    // Safe-area margin: widgets are clamped 3 px away from every screen edge.
    const char *edge_cfg =
        "{\"v\":1,\"pages\":[{\"widgets\":["
        "{\"type\":\"text\",\"x\":0,\"y\":0,\"w\":240,\"h\":60,\"text\":\"A\"},"
        "{\"type\":\"text\",\"x\":236,\"y\":310,\"w\":64,\"h\":100,\"text\":\"B\"}"
        "]}]}";
    CHECK(dash_config_parse(edge_cfg, strlen(edge_cfg), &c) == DASH_OK);
    const dash_widget_t *e0 = dash_page_widget(&c, 0, 0);
    const dash_widget_t *e1 = dash_page_widget(&c, 0, 1);
    CHECK(e0 && e0->x == 3 && e0->y == 3 && e0->w == 234 && e0->h == 60);
    CHECK(e1 && e1->x == 173 && e1->y == 217 && e1->w == 64 && e1->h == 100);
    // Landscape orientation: 320x240 logical canvas, widgets clamped to its safe area.
    const char *land_cfg =
        "{\"v\":1,\"settings\":{\"orient\":90},\"pages\":[{\"widgets\":["
        "{\"type\":\"text\",\"x\":236,\"y\":230,\"w\":64,\"h\":100,\"text\":\"L\"}"
        "]}]}";
    CHECK(dash_config_parse(land_cfg, strlen(land_cfg), &c) == DASH_OK);
    CHECK(c.settings.orient == 90);
    const dash_widget_t *lw = dash_page_widget(&c, 0, 0);
    CHECK(lw && lw->x == 236 && lw->y == 137);
    const char *bad_orient = "{\"v\":1,\"settings\":{\"orient\":45},\"pages\":[{}]}";
    CHECK(dash_config_parse(bad_orient, strlen(bad_orient), &c) == DASH_ERR_RANGE);
    int16_t ow = 0, oh = 0;
    dash_orient_size(0, &ow, &oh);
    CHECK(ow == 240 && oh == 320);
    dash_orient_size(270, &ow, &oh);
    CHECK(ow == 320 && oh == 240);
    // Up to 8 pages are accepted; a 9th is rejected.
    const char *eight_pages = "{\"v\":1,\"pages\":[{},{},{},{},{},{},{},{}]}";
    CHECK(dash_config_parse(eight_pages, strlen(eight_pages), &c) == DASH_OK &&
          c.page_count == 8);
    const char *many_pages = "{\"v\":1,\"pages\":[{},{},{},{},{},{},{},{},{}]}";
    CHECK(dash_config_parse(many_pages, strlen(many_pages), &c) == DASH_ERR_LIMIT);
    // 16 widgets per page and 32 in total are accepted; the next one is rejected.
    {
        char buf[4600];
        const char *w =
            "{\"type\":\"text\",\"x\":3,\"y\":3,\"w\":20,\"h\":10,\"text\":\"A\"}";
#define APPEND(str) strncat(buf, (str), sizeof(buf) - strlen(buf) - 1)
        // 16 widgets on one page.
        buf[0] = '\0';
        APPEND("{\"v\":1,\"pages\":[{\"id\":\"a\",\"widgets\":[");
        for (int i = 0; i < 16; i++) {
            if (i) APPEND(",");
            APPEND(w);
        }
        APPEND("]}]}");
        CHECK(dash_config_parse(buf, strlen(buf), &c) == DASH_OK);
        CHECK(c.page_count == 1 && c.pages[0].widget_count == 16);
        // A 17th widget on the same page is rejected.
        buf[0] = '\0';
        APPEND("{\"v\":1,\"pages\":[{\"id\":\"a\",\"widgets\":[");
        for (int i = 0; i < 17; i++) {
            if (i) APPEND(",");
            APPEND(w);
        }
        APPEND("]}]}");
        CHECK(dash_config_parse(buf, strlen(buf), &c) == DASH_ERR_LIMIT);
        // Two full pages (32 widgets) are accepted.
        buf[0] = '\0';
        APPEND("{\"v\":1,\"pages\":[{\"id\":\"a\",\"widgets\":[");
        for (int i = 0; i < 16; i++) {
            if (i) APPEND(",");
            APPEND(w);
        }
        APPEND("]},{\"id\":\"b\",\"widgets\":[");
        for (int i = 0; i < 16; i++) {
            if (i) APPEND(",");
            APPEND(w);
        }
        APPEND("]}]}");
        CHECK(dash_config_parse(buf, strlen(buf), &c) == DASH_OK);
        CHECK(c.page_count == 2 && c.pages[0].widget_count == 16 && c.pages[1].widget_count == 16);
        // A 33rd widget across pages is rejected by the total limit.
        buf[0] = '\0';
        APPEND("{\"v\":1,\"pages\":[{\"id\":\"a\",\"widgets\":[");
        for (int i = 0; i < 16; i++) {
            if (i) APPEND(",");
            APPEND(w);
        }
        APPEND("]},{\"id\":\"b\",\"widgets\":[");
        for (int i = 0; i < 16; i++) {
            if (i) APPEND(",");
            APPEND(w);
        }
        APPEND("]},{\"id\":\"c\",\"widgets\":[");
        APPEND(w);
        APPEND("]}]}");
        CHECK(dash_config_parse(buf, strlen(buf), &c) == DASH_ERR_LIMIT);
#undef APPEND
    }
    // Size limit.
    char huge[DASH_CONFIG_MAX_BYTES + 2];
    memset(huge, ' ', sizeof(huge));
    huge[sizeof(huge) - 1] = '\0';
    CHECK(dash_config_parse(huge, sizeof(huge) - 1, &c) == DASH_ERR_SIZE);
}

static void test_metrics(void)
{
    dash_metrics_t m;
    dash_metrics_clear(&m);
    const char *data =
        "{\"t\":\"data\",\"ts\":123,\"v\":{\"cpu.pct\":23.44,\"ram.pct\":61,\"gpu.name\":\"RTX 4090\","
        "\"flag\":true,\"bad\":{\"x\":1},\"clock.time\":\"17:08\"}}";
    uint8_t updated = 0;
    CHECK(dash_metrics_parse_data(data, strlen(data), &m, 1000, &updated) == DASH_OK);
    CHECK(updated == 5 && m.count == 5);
    const dash_metric_t *cpu = dash_metric_find_const(&m, "cpu.pct");
    CHECK(cpu && !cpu->is_str && fabsf(cpu->num - 23.44f) < 0.01f && cpu->stamp_ms == 1000);
    const dash_metric_t *name = dash_metric_find_const(&m, "gpu.name");
    CHECK(name && name->is_str && strcmp(name->str, "RTX 4090") == 0);
    const dash_metric_t *flag = dash_metric_find_const(&m, "flag");
    CHECK(flag && flag->is_str && strcmp(flag->str, "true") == 0);
    // Update in place.
    const char *data2 = "{\"v\":{\"cpu.pct\":50}}";
    CHECK(dash_metrics_parse_data(data2, strlen(data2), &m, 2000, &updated) == DASH_OK);
    CHECK(updated == 1 && m.count == 5 && dash_metric_find_const(&m, "cpu.pct")->num == 50.0f);
    // Malformed and missing v.
    const char *bad = "{\"v\":[1,2]}";
    CHECK(dash_metrics_parse_data(bad, strlen(bad), &m, 3000, &updated) == DASH_ERR_FIELD);
    CHECK(dash_metrics_parse_data("{oops", 5, &m, 3000, &updated) == DASH_ERR_JSON);

    // Overflow is ignored without corrupting existing entries.
    for (int i = 0; i < 40; i++) {
        char k[24];
        snprintf(k, sizeof(k), "k%d", i);
        dash_metric_set_num(&m, k, (float)i, 1);
    }
    CHECK(m.count == DASH_MAX_METRICS);

    // Formatting.
    char buf[16];
    dash_format_number(100.0f, buf, sizeof(buf));
    CHECK(strcmp(buf, "100") == 0);
    dash_format_number(23.44f, buf, sizeof(buf));
    CHECK(strcmp(buf, "23.4") == 0);
    dash_format_number(9.96f, buf, sizeof(buf));
    CHECK(strcmp(buf, "10") == 0);
    dash_format_number(-0.04f, buf, sizeof(buf));
    CHECK(strcmp(buf, "0") == 0);
    dash_format_number(NAN, buf, sizeof(buf));
    CHECK(strcmp(buf, "--") == 0);
    CHECK(dash_value_ratio(50, 0, 100) == 0.5f);
    CHECK(dash_value_ratio(150, 0, 100) == 1.0f);
    CHECK(dash_value_ratio(5, 0, 0) == 0.0f);
}

static void test_state(void)
{
    dash_rotation_t r;
    dash_rotation_init(&r, 3, 5, 10, 0, 1000);
    CHECK(dash_rotation_tick(&r, 5999) == 0);
    CHECK(dash_rotation_tick(&r, 6000) == 1);

    // Manual step wraps and pauses auto rotation for 10 s.
    CHECK(dash_rotation_step(&r, -1, 7000) == 0);
    CHECK(dash_rotation_step(&r, -1, 7000) == 2);
    CHECK(dash_rotation_tick(&r, 12000) == 2); // still paused (until 17000)
    CHECK(dash_rotation_tick(&r, 17000) == 0); // auto resumes and advances (next_auto 12000 <= now)
    CHECK(dash_rotation_tick(&r, 21999) == 0);
    CHECK(dash_rotation_tick(&r, 22000) == 1);

    // Host set clamps and resets the auto timer.
    CHECK(dash_rotation_set(&r, 9, 23000) == 2);
    CHECK(dash_rotation_tick(&r, 27999) == 2);
    CHECK(dash_rotation_tick(&r, 28000) == 0);

    // Single page never rotates.
    dash_rotation_init(&r, 1, 5, 10, 0, 0);
    CHECK(dash_rotation_tick(&r, 60000) == 0 && dash_rotation_step(&r, 1, 60000) == 0);

    // Disabled auto rotation.
    dash_rotation_init(&r, 3, 0, 10, 0, 0);
    CHECK(dash_rotation_tick(&r, 100000) == 0);

    // Reconfig clamps the current page.
    dash_rotation_init(&r, 4, 5, 10, 3, 0);
    dash_rotation_reconfig(&r, 2, 5, 10, 0);
    CHECK(r.page == 1);

    // Power state machine.
    dash_power_t p;
    dash_power_init(&p, 100, 0);
    CHECK(p.backlight == 100 && p.screen_on);
    CHECK(!dash_power_tick(&p, 30, 60, 29999));
    CHECK(dash_power_tick(&p, 30, 60, 30000) && p.backlight == 25 && p.screen_on);
    // Dimmed, still on; auto-off at 60 s.
    CHECK(dash_power_tick(&p, 30, 60, 60000) && !p.screen_on && p.auto_off && p.backlight == 0);
    // Data wakes an auto-off screen when wake_on_data is enabled.
    dash_power_activity(&p, true, true, 61000);
    CHECK(p.screen_on && !p.auto_off && p.backlight == 100 && p.last_activity_ms == 61000);
    // ... but not when disabled.
    CHECK(dash_power_tick(&p, 30, 60, 122000) && !p.screen_on && p.auto_off);
    dash_power_activity(&p, true, false, 123000);
    CHECK(!p.screen_on);
    // Any key wakes.
    dash_power_key_wake(&p, 124000);
    CHECK(p.screen_on && p.backlight == 100);

    // Brightness cycle 100 -> 60 -> 30 -> 100.
    CHECK(dash_power_cycle_brightness(&p, 125000) == 60);
    CHECK(dash_power_cycle_brightness(&p, 126000) == 30);
    CHECK(dash_power_cycle_brightness(&p, 127000) == 100);
    // Manual screen off is not auto-woken by data, only by a key.
    CHECK(dash_power_toggle_screen(&p, 128000) == false);
    dash_power_activity(&p, true, true, 129000);
    CHECK(!p.screen_on && !p.auto_off);
    CHECK(dash_power_toggle_screen(&p, 130000) == true);
    // Times below dim/off thresholds are never active when timers disabled.
    CHECK(!dash_power_tick(&p, 0, 0, 100000000));
    CHECK(p.screen_on && p.backlight == 100);
}

static void test_menu(void)
{
    dash_menu_t m;
    dash_menu_init(&m);
    CHECK(!m.open);
    // Keys are ignored while the menu is closed.
    CHECK(dash_menu_key(&m, DASH_MENU_KEY_OK, DASH_MENU_EV_CLICK) == DASH_MENU_ACT_NONE);

    dash_menu_open(&m);
    CHECK(m.open && m.sel == 0);
    // UP wraps to the last item, DOWN wraps back to the first.
    CHECK(dash_menu_key(&m, DASH_MENU_KEY_UP, DASH_MENU_EV_CLICK) == DASH_MENU_ACT_NONE);
    CHECK(m.sel == DASH_MENU_ITEMS - 1);
    CHECK(dash_menu_key(&m, DASH_MENU_KEY_DOWN, DASH_MENU_EV_CLICK) == DASH_MENU_ACT_NONE);
    CHECK(m.sel == 0);
    // OK on the first item requests pairing without closing the menu.
    CHECK(dash_menu_key(&m, DASH_MENU_KEY_OK, DASH_MENU_EV_CLICK) == DASH_MENU_ACT_PAIR);
    CHECK(m.open && m.sel == 0);
    // OK on the second item closes the menu.
    CHECK(dash_menu_key(&m, DASH_MENU_KEY_DOWN, DASH_MENU_EV_CLICK) == DASH_MENU_ACT_NONE);
    CHECK(m.sel == 1);
    CHECK(dash_menu_key(&m, DASH_MENU_KEY_OK, DASH_MENU_EV_CLICK) == DASH_MENU_ACT_CLOSE);
    CHECK(!m.open);

    // Long UP closes the menu; long OK/DOWN are ignored.
    dash_menu_open(&m);
    CHECK(dash_menu_key(&m, DASH_MENU_KEY_DOWN, DASH_MENU_EV_LONG) == DASH_MENU_ACT_NONE);
    CHECK(dash_menu_key(&m, DASH_MENU_KEY_OK, DASH_MENU_EV_LONG) == DASH_MENU_ACT_NONE);
    CHECK(m.open);
    CHECK(dash_menu_key(&m, DASH_MENU_KEY_UP, DASH_MENU_EV_LONG) == DASH_MENU_ACT_CLOSE);
    CHECK(!m.open && m.sel == 0);
}

int main(void)
{
    test_protocol();
    test_json();
    test_config();
    test_metrics();
    test_state();
    test_menu();
    if (g_failures) {
        fprintf(stderr, "test_dash_core: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("test_dash_core: PASS\n");
    return 0;
}
