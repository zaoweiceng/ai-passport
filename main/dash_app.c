// dash_app.c - dashboard application: state, protocol dispatch, link plumbing, tick.
#include "dash_app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bsp_battery.h"
#include "bsp_display.h"
#include "dash_assets.h"
#include "dash_ble.h"
#include "dash_default_config.h"
#include "dash_json.h"
#include "dash_menu.h"
#include "dash_model.h"
#include "dash_state.h"
#include "dash_store.h"
#include "dash_themes.h"
#include "dash_ui.h"
#include "dash_usb.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "dash_app";
#define DASH_FW_VERSION "dash-1.0.0"

// --- shared state (guarded by s_lock) ---------------------------------------
static SemaphoreHandle_t s_lock;
static SemaphoreHandle_t s_tx_lock;
static dash_config_t s_cfg;
static dash_tokens_t s_tokens;
static char s_cfg_raw[DASH_CONFIG_MAX_BYTES + 1];
static size_t s_cfg_raw_len;
static char s_cfg_hash[DASH_STR_HASH];
static uint32_t s_cfg_gen;
static dash_metrics_t s_metrics;
static dash_rotation_t s_rot;
static dash_power_t s_power;
static uint8_t s_page;
static uint32_t s_data_seq;
static uint32_t s_asset_gen;

// --- cross-task scalar flags (32-bit aligned, single word) ------------------
static volatile int32_t s_last_rx_ms[DASH_SRC_COUNT];
static volatile int32_t s_last_data_rx_ms;
static volatile int s_battery_pct = -1;
static volatile int s_battery_mv = -1;
static dash_menu_t s_menu;
static bool s_pairing;
static int64_t s_pair_until_ms;

#define DASH_PAIR_WINDOW_MS 120000

// --- protocol task scratch --------------------------------------------------
static dash_frame_parser_t s_usb_parser;
static dash_frame_parser_t s_ble_parser;
static dash_jtok_t s_msg_tok[DASH_JSON_MAX_TOKENS];
static char s_json_a[DASH_MAX_PAYLOAD + 64];
static uint8_t s_tx_frame[DASH_FRAME_BUF_SIZE];
static uint32_t s_tx_seq;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

// --- sending ----------------------------------------------------------------

static void send_frame(dash_src_t src, uint8_t type, const uint8_t *payload, size_t len)
{
    if (src == DASH_SRC_NONE || len > DASH_MAX_PAYLOAD) return;
    uint8_t seq = (uint8_t)(0x80u | (__atomic_fetch_add(&s_tx_seq, 1u, __ATOMIC_RELAXED) & 0x7Fu));
    if (xSemaphoreTake(s_tx_lock, pdMS_TO_TICKS(500)) != pdTRUE) return;
    size_t n = dash_frame_encode(type, seq, payload, (uint16_t)len, s_tx_frame, sizeof(s_tx_frame));
    if (n > 0) {
        if (src == DASH_SRC_USB) (void)dash_usb_write(s_tx_frame, n);
        else if (src == DASH_SRC_BLE) (void)dash_ble_write(s_tx_frame, n);
    }
    xSemaphoreGive(s_tx_lock);
}

static void send_json(dash_src_t src, const char *json)
{
    send_frame(src, DASH_FRAME_JSON, (const uint8_t *)json, strlen(json));
}

static void send_json_all(const char *json)
{
    send_json(DASH_SRC_USB, json);
    if (dash_ble_is_connected()) send_json(DASH_SRC_BLE, json);
}

static void send_nack(dash_src_t src, const char *ref, const char *code)
{
    snprintf(s_json_a, sizeof(s_json_a), "{\"t\":\"nack\",\"ref\":\"%s\",\"code\":\"%s\"}", ref, code);
    send_json(src, s_json_a);
}

static void send_evt_page(uint8_t page, const char *src_name)
{
    char buf[96];
    snprintf(buf, sizeof(buf), "{\"t\":\"evt\",\"k\":\"page\",\"page\":%u,\"src\":\"%s\"}",
             (unsigned)page, src_name);
    send_json_all(buf);
}

// --- token helpers ----------------------------------------------------------

typedef struct {
    const char *js;
    const dash_jtok_t *tok;
    int ntok;
} msg_t;

static int msg_get(const msg_t *m, const char *key)
{
    return dash_json_obj_get(m->js, m->tok, m->ntok, 0, key);
}

static bool msg_str(const msg_t *m, const char *key, char *out, size_t cap)
{
    out[0] = '\0';
    int i = msg_get(m, key);
    if (i < 0 || m->tok[i].type != DASH_JT_STRING) return false;
    bool trunc = false;
    if (!dash_json_strcpy(m->js, &m->tok[i], out, cap, &trunc)) {
        out[0] = '\0';
        return false;
    }
    return true;
}

static bool msg_num(const msg_t *m, const char *key, double *out)
{
    int i = msg_get(m, key);
    if (i < 0 || m->tok[i].type != DASH_JT_PRIMITIVE) return false;
    return dash_json_number(m->js, &m->tok[i], out);
}

// --- config / theme ---------------------------------------------------------

static void resolve_tokens(const dash_config_t *cfg, dash_tokens_t *out)
{
    const dash_theme_t *th = &DASH_THEMES[0];
    for (int i = 0; i < DASH_THEME_COUNT; i++) {
        if (strcmp(DASH_THEMES[i].id, cfg->theme_id) == 0) {
            th = &DASH_THEMES[i];
            break;
        }
    }
    memset(out, 0, sizeof(*out));
    out->bg = th->bg;
    out->card = th->card;
    out->text = th->text;
    out->muted = th->muted;
    out->accent = th->accent;
    out->radius = th->radius;
    out->border = th->border;
    out->card_alpha = th->card_alpha;
    const dash_tokens_t *ov = &cfg->tokens;
    if (ov->has_bg) out->bg = ov->bg;
    if (ov->has_card) out->card = ov->card;
    if (ov->has_text) out->text = ov->text;
    if (ov->has_muted) out->muted = ov->muted;
    if (ov->has_accent) out->accent = ov->accent;
    if (ov->has_radius) out->radius = ov->radius;
    if (ov->has_alpha) {
        out->card_alpha = ov->card_alpha;
        out->has_alpha = true;
    }
}

// --- replies ----------------------------------------------------------------

static void reply_status(dash_src_t src)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int page = s_page;
    int pages = s_cfg.page_count;
    int bright = s_power.user_brightness;
    bool screen_on = s_power.screen_on;
    int metrics_n = s_metrics.count;
    int battery = s_battery_pct;
    int battery_mv = s_battery_mv;
    bool pairing = s_pairing;
    char hash[DASH_STR_HASH];
    snprintf(hash, sizeof(hash), "%s", s_cfg_hash);
    xSemaphoreGive(s_lock);

    dash_asset_meta_t metas[DASH_ASSET_MAX_SLOTS];
    int assets_n = dash_assets_list(metas, DASH_ASSET_MAX_SLOTS);
    if (assets_n < 0) assets_n = 0;

    int32_t usb_age = (int32_t)((int32_t)now_ms() - s_last_rx_ms[DASH_SRC_USB]);
    bool usb_active = usb_age >= 0 && usb_age < 5000;
    bool ble_conn = dash_ble_is_connected();
    bool ble_paired = dash_ble_is_paired();

    snprintf(s_json_a, sizeof(s_json_a),
             "{\"t\":\"status\",\"name\":\"Passport-Dash\",\"model\":\"FoloToy AI Passport\","
             "\"fw\":\"%s\",\"proto\":1,\"battery\":%d,\"battMv\":%d,\"heap\":%u,\"page\":%d,"
             "\"pages\":%d,\"brightness\":%d,\"screen\":%s,\"hash\":\"%s\",\"metrics\":%d,"
             "\"assets\":%d,\"ble\":true,\"bleConn\":%s,\"blePaired\":%s,\"blePairing\":%s,"
             "\"usb\":%s,\"uptime\":%lld}",
             DASH_FW_VERSION, battery, battery_mv, (unsigned)esp_get_free_heap_size(), page,
             pages, bright, screen_on ? "true" : "false", hash, metrics_n, assets_n,
             ble_conn ? "true" : "false", ble_paired ? "true" : "false",
             pairing ? "true" : "false", usb_active ? "true" : "false",
             (long long)(now_ms() / 1000));
    send_json(src, s_json_a);
}

static void reply_config(dash_src_t src)
{
    char hash[DASH_STR_HASH];
    int n = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(hash, sizeof(hash), "%s", s_cfg_hash);
    n = snprintf(s_json_a, sizeof(s_json_a), "{\"t\":\"config.current\",\"hash\":\"%s\",\"cfg\":", hash);
    if (n > 0 && (size_t)n + s_cfg_raw_len + 2 < sizeof(s_json_a)) {
        memcpy(s_json_a + n, s_cfg_raw, s_cfg_raw_len);
        n += (int)s_cfg_raw_len;
        s_json_a[n++] = '}';
        s_json_a[n] = '\0';
    } else {
        s_json_a[0] = '\0';
    }
    xSemaphoreGive(s_lock);
    if (s_json_a[0]) send_json(src, s_json_a);
    else send_nack(src, "getconfig", "limit");
}

// --- message handlers -------------------------------------------------------

static void handle_config(dash_src_t src, const msg_t *m)
{
    int cfg_i = msg_get(m, "cfg");
    if (cfg_i < 0 || m->tok[cfg_i].type != DASH_JT_OBJECT) {
        send_nack(src, "config", "field");
        return;
    }
    const dash_jtok_t *ct = &m->tok[cfg_i];
    size_t clen = (size_t)(ct->end - ct->start);
    if (clen == 0 || clen > DASH_CONFIG_MAX_BYTES) {
        send_nack(src, "config", "size");
        return;
    }
    char hash[DASH_STR_HASH];
    if (!msg_str(m, "hash", hash, sizeof(hash)) || !hash[0]) snprintf(hash, sizeof(hash), "local");

    int64_t now = now_ms();
    uint8_t page, pages;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    // Parse directly into the live config to avoid keeping a second full copy
    // in RAM; on any error the last good raw config is parsed back in place.
    dash_err_t err = dash_config_parse(m->js + ct->start, clen, &s_cfg);
    if (err != DASH_OK) {
        dash_err_t rerr = dash_config_parse(s_cfg_raw, s_cfg_raw_len, &s_cfg);
        xSemaphoreGive(s_lock);
        if (rerr != DASH_OK) ESP_LOGE(TAG, "旧配置恢复失败: %s", dash_err_code(rerr));
        ESP_LOGW(TAG, "配置校验失败: %s", dash_err_code(err));
        send_nack(src, "config", dash_err_code(err));
        return;
    }
    memcpy(s_cfg_raw, m->js + ct->start, clen);
    s_cfg_raw[clen] = '\0';
    s_cfg_raw_len = clen;
    snprintf(s_cfg_hash, sizeof(s_cfg_hash), "%s", hash);
    resolve_tokens(&s_cfg, &s_tokens);
    s_cfg_gen++;
    dash_rotation_reconfig(&s_rot, s_cfg.page_count, s_cfg.settings.rotate_sec,
                           s_cfg.settings.manual_pause_sec, now);
    s_page = s_rot.page;
    page = s_page;
    pages = s_cfg.page_count;
    xSemaphoreGive(s_lock);

    esp_err_t serr = dash_store_save_config(s_cfg_raw, s_cfg_raw_len, s_cfg_hash);
    if (serr != ESP_OK) ESP_LOGW(TAG, "配置保存失败: %s", esp_err_to_name(serr));
    dash_store_save_u8("page", page);

    snprintf(s_json_a, sizeof(s_json_a),
             "{\"t\":\"config.applied\",\"ok\":true,\"hash\":\"%s\",\"page\":%u,\"pages\":%u}",
             s_cfg_hash, (unsigned)page, (unsigned)pages);
    send_json(src, s_json_a);
    send_evt_page(page, "config");
}

static void handle_page(dash_src_t src, const msg_t *m)
{
    int64_t now = now_ms();
    bool have = false;
    int target = 0;
    double d = 0;
    if (msg_num(m, "n", &d)) {
        have = true;
        target = d < 0 ? 0 : (int)d;
    } else {
        char pid[DASH_STR_PAGE_ID];
        if (msg_str(m, "id", pid, sizeof(pid)) && pid[0]) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            for (uint8_t i = 0; i < s_cfg.page_count; i++) {
                if (strcmp(s_cfg.pages[i].id, pid) == 0) {
                    have = true;
                    target = i;
                    break;
                }
            }
            xSemaphoreGive(s_lock);
        }
    }
    if (!have) {
        send_nack(src, "page", "field");
        return;
    }
    uint8_t page, pages;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    page = dash_rotation_set(&s_rot, (uint8_t)target, now);
    s_page = page;
    pages = s_cfg.page_count;
    xSemaphoreGive(s_lock);
    (void)pages;

    snprintf(s_json_a, sizeof(s_json_a), "{\"t\":\"ack\",\"ref\":\"page\",\"page\":%u}",
             (unsigned)page);
    send_json(src, s_json_a);
    send_evt_page(page, "host");
    dash_store_save_u8("page", page);
}

static void handle_data(dash_src_t src, const dash_frame_t *frame)
{
    (void)src;
    int64_t now = now_ms();
    uint8_t updated = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    dash_err_t err = dash_metrics_parse_data((const char *)frame->payload, frame->len, &s_metrics,
                                             (uint32_t)now, &updated);
    if (err == DASH_OK && updated > 0) {
        s_data_seq++;
        s_last_data_rx_ms = (int32_t)now;
        dash_power_activity(&s_power, true, s_cfg.settings.wake_on_data, now);
    }
    xSemaphoreGive(s_lock);
}

static void handle_asset_begin(dash_src_t src, const msg_t *m)
{
    char id[DASH_STR_ASSET];
    double w = 0, h = 0, fmt = 0, size = 0;
    if (!msg_str(m, "id", id, sizeof(id)) || !id[0] || !msg_num(m, "w", &w) ||
        !msg_num(m, "h", &h) || !msg_num(m, "fmt", &fmt) || !msg_num(m, "size", &size) ||
        w < 1 || w > DASH_ASSET_MAX_DIM || h < 1 || h > DASH_ASSET_MAX_DIM || fmt < 0 || fmt > 1 ||
        size < 1 || size > DASH_ASSET_MAX_BYTES) {
        send_nack(src, "asset.begin", "field");
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = dash_assets_begin(id, (uint16_t)w, (uint16_t)h, (uint8_t)fmt, (uint32_t)size);
    xSemaphoreGive(s_lock);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "asset.begin 失败: %s", esp_err_to_name(err));
        send_nack(src, "asset.begin", err == ESP_ERR_INVALID_SIZE ? "size" : "asset");
        return;
    }
    snprintf(s_json_a, sizeof(s_json_a), "{\"t\":\"ack\",\"ref\":\"asset.begin\",\"id\":\"%s\"}", id);
    send_json(src, s_json_a);
}

static void handle_asset_data(dash_src_t src, const dash_frame_t *frame)
{
    if (frame->len < 5) {
        send_nack(src, "asset.data", "short");
        return;
    }
    const uint8_t *p = frame->payload;
    uint32_t off = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
                   ((uint32_t)p[3] << 24);
    esp_err_t err = dash_assets_write(off, p + 4, frame->len - 4);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "asset.data 写入失败 off=%u: %s", (unsigned)off, esp_err_to_name(err));
        xSemaphoreTake(s_lock, portMAX_DELAY);
        dash_assets_abort();
        xSemaphoreGive(s_lock);
        send_nack(src, "asset.data", "write");
    }
}

static void handle_asset_end(dash_src_t src, const msg_t *m)
{
    char crc[16];
    if (!msg_str(m, "crc", crc, sizeof(crc)) || !crc[0]) {
        send_nack(src, "asset.end", "field");
        return;
    }
    uint32_t out_crc = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = dash_assets_end(crc, &out_crc);
    if (err == ESP_OK) s_asset_gen++;
    xSemaphoreGive(s_lock);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "asset.end 失败: %s", esp_err_to_name(err));
        send_nack(src, "asset.end", err == ESP_ERR_INVALID_CRC ? "crc" : "asset");
        return;
    }
    snprintf(s_json_a, sizeof(s_json_a), "{\"t\":\"asset.end\",\"ok\":true,\"crc\":\"%08x\"}",
             (unsigned)out_crc);
    send_json(src, s_json_a);
}

static void handle_asset_list(dash_src_t src)
{
    dash_asset_meta_t metas[DASH_ASSET_MAX_SLOTS];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int n = dash_assets_list(metas, DASH_ASSET_MAX_SLOTS);
    xSemaphoreGive(s_lock);
    if (n < 0) n = 0;
    int off = snprintf(s_json_a, sizeof(s_json_a), "{\"t\":\"asset.list\",\"items\":[");
    for (int i = 0; i < n && off > 0 && (size_t)off + 96 < sizeof(s_json_a); i++) {
        off += snprintf(s_json_a + off, sizeof(s_json_a) - (size_t)off,
                        "%s{\"id\":\"%s\",\"w\":%u,\"h\":%u,\"fmt\":%u,\"size\":%u}",
                        i ? "," : "", metas[i].id, (unsigned)metas[i].w, (unsigned)metas[i].h,
                        (unsigned)metas[i].fmt, (unsigned)metas[i].size);
    }
    if (off > 0 && (size_t)off + 4 < sizeof(s_json_a)) {
        snprintf(s_json_a + off, sizeof(s_json_a) - (size_t)off, "]}");
        send_json(src, s_json_a);
    } else {
        send_nack(src, "asset.list", "limit");
    }
}

// --- frame dispatch ---------------------------------------------------------

void dash_app_handle_frame(dash_src_t src, const dash_frame_t *frame)
{
    if (!s_lock || !frame) return;
    if (src <= DASH_SRC_NONE || src >= DASH_SRC_COUNT) return;
    s_last_rx_ms[src] = (int32_t)now_ms();

    if (frame->type == DASH_FRAME_ASSET_DATA) {
        handle_asset_data(src, frame);
        return;
    }
    if (frame->type != DASH_FRAME_JSON || frame->len == 0) return;

    const char *js = (const char *)frame->payload;
    int ntok = dash_json_parse(js, (int)frame->len, s_msg_tok, DASH_JSON_MAX_TOKENS);
    if (ntok < 0 || s_msg_tok[0].type != DASH_JT_OBJECT) return;
    msg_t m = { .js = js, .tok = s_msg_tok, .ntok = ntok };

    char tname[24];
    if (!msg_str(&m, "t", tname, sizeof(tname)) || !tname[0]) return;

    if (strcmp(tname, "hello") == 0) {
        snprintf(s_json_a, sizeof(s_json_a),
                 "{\"t\":\"hello\",\"ok\":true,\"v\":1,\"proto\":1,\"name\":\"Passport-Dash\","
                 "\"model\":\"FoloToy AI Passport\",\"fw\":\"%s\"}",
                 DASH_FW_VERSION);
        send_json(src, s_json_a);
    } else if (strcmp(tname, "ping") == 0) {
        char ts[24] = "0";
        int ti = msg_get(&m, "ts");
        if (ti >= 0 && m.tok[ti].type == DASH_JT_PRIMITIVE) {
            size_t l = (size_t)(m.tok[ti].end - m.tok[ti].start);
            if (l > 0 && l < sizeof(ts) && (js[m.tok[ti].start] == '-' ||
                                            (js[m.tok[ti].start] >= '0' && js[m.tok[ti].start] <= '9'))) {
                memcpy(ts, js + m.tok[ti].start, l);
                ts[l] = '\0';
            }
        }
        snprintf(s_json_a, sizeof(s_json_a), "{\"t\":\"pong\",\"ts\":%s}", ts);
        send_json(src, s_json_a);
    } else if (strcmp(tname, "getstatus") == 0) {
        reply_status(src);
    } else if (strcmp(tname, "getconfig") == 0) {
        reply_config(src);
    } else if (strcmp(tname, "config") == 0) {
        handle_config(src, &m);
    } else if (strcmp(tname, "page") == 0) {
        handle_page(src, &m);
    } else if (strcmp(tname, "data") == 0) {
        handle_data(src, frame);
    } else if (strcmp(tname, "asset.begin") == 0) {
        handle_asset_begin(src, &m);
    } else if (strcmp(tname, "asset.end") == 0) {
        handle_asset_end(src, &m);
    } else if (strcmp(tname, "asset.abort") == 0) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        dash_assets_abort();
        xSemaphoreGive(s_lock);
        snprintf(s_json_a, sizeof(s_json_a), "{\"t\":\"ack\",\"ref\":\"asset.abort\"}");
        send_json(src, s_json_a);
    } else if (strcmp(tname, "asset.clear") == 0) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        esp_err_t err = dash_assets_clear();
        if (err == ESP_OK) s_asset_gen++;
        xSemaphoreGive(s_lock);
        if (err == ESP_OK) {
            snprintf(s_json_a, sizeof(s_json_a), "{\"t\":\"ack\",\"ref\":\"asset.clear\"}");
            send_json(src, s_json_a);
        } else {
            send_nack(src, "asset.clear", "asset");
        }
    } else if (strcmp(tname, "asset.list") == 0) {
        handle_asset_list(src);
    } else if (strcmp(tname, "ack") == 0 || strcmp(tname, "nack") == 0 ||
               strcmp(tname, "pong") == 0 || strcmp(tname, "evt") == 0 ||
               strcmp(tname, "status") == 0 || strcmp(tname, "data.ack") == 0) {
        // host acknowledgements / telemetry: nothing to do
    } else {
        send_nack(src, "msg", "unsupported");
    }
}

// --- keys -------------------------------------------------------------------

void dash_app_handle_key(bsp_btn_t btn, bsp_btn_ev_t ev)
{
    if (!s_lock) return;
    int64_t now = now_ms();
    int page_evt = -1;
    int bright_evt = -1;
    int screen_evt = -1;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_menu.open) {
        dash_power_key_wake(&s_power, now);
        if (ev == BSP_BTN_CLICK || ev == BSP_BTN_LONG) {
            dash_menu_key_t k;
            bool valid = true;
            if (btn == BSP_BTN_UP) k = DASH_MENU_KEY_UP;
            else if (btn == BSP_BTN_DOWN) k = DASH_MENU_KEY_DOWN;
            else if (btn == BSP_BTN_OK) k = DASH_MENU_KEY_OK;
            else valid = false;
            if (valid) {
                dash_menu_act_t act = dash_menu_key(
                    &s_menu, k, ev == BSP_BTN_LONG ? DASH_MENU_EV_LONG : DASH_MENU_EV_CLICK);
                if (act == DASH_MENU_ACT_PAIR) {
                    s_pairing = true;
                    s_pair_until_ms = now + DASH_PAIR_WINDOW_MS;
                    if (dash_ble_is_connected()) dash_ble_disconnect();
                    dash_ble_adv_set(true);
                }
            }
        }
    } else if (ev == BSP_BTN_CLICK && (btn == BSP_BTN_UP || btn == BSP_BTN_DOWN)) {
        dash_power_key_wake(&s_power, now);
        uint8_t p = dash_rotation_step(&s_rot, btn == BSP_BTN_UP ? -1 : 1, now);
        if (p != s_page) {
            s_page = p;
            page_evt = (int)p;
        }
    } else if (ev == BSP_BTN_CLICK && btn == BSP_BTN_OK) {
        if (!s_power.screen_on) {
            dash_power_key_wake(&s_power, now);
        } else {
            bright_evt = dash_power_cycle_brightness(&s_power, now);
        }
    } else if (ev == BSP_BTN_LONG && btn == BSP_BTN_OK) {
        screen_evt = dash_power_toggle_screen(&s_power, now) ? 1 : 0;
    } else if (ev == BSP_BTN_LONG && btn == BSP_BTN_UP) {
        dash_menu_open(&s_menu);
        dash_power_key_wake(&s_power, now);
    } else if (ev == BSP_BTN_PRESS) {
        dash_power_key_wake(&s_power, now);
    }
    xSemaphoreGive(s_lock);

    if (page_evt >= 0) {
        send_evt_page((uint8_t)page_evt, "key");
        dash_store_save_u8("page", (uint8_t)page_evt);
    }
    if (bright_evt >= 0) {
        char buf[80];
        snprintf(buf, sizeof(buf), "{\"t\":\"evt\",\"k\":\"brightness\",\"value\":%d}", bright_evt);
        send_json_all(buf);
        dash_store_save_u8("brightness", (uint8_t)bright_evt);
    }
    if (screen_evt >= 0) {
        char buf[72];
        snprintf(buf, sizeof(buf), "{\"t\":\"evt\",\"k\":\"screen\",\"on\":%s}",
                 screen_evt ? "true" : "false");
        send_json_all(buf);
    }
}

// --- tick -------------------------------------------------------------------

void dash_app_tick(void)
{
    if (!s_lock) return;
    int64_t now = now_ms();

    static int64_t last_battery_us = -1000000000LL;
    if (now - last_battery_us >= 10000) {
        last_battery_us = now;
        s_battery_pct = bsp_battery_soc();
        int mv = bsp_battery_mv();
        if (mv > 0) s_battery_mv = mv;
    }

    bool page_changed = false;
    uint8_t new_page = 0;
    uint8_t brightness;
    bool screen_on;

    if (!bsp_lvgl_lock(200)) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);

    uint8_t before = s_rot.page;
    uint8_t after = dash_rotation_tick(&s_rot, now);
    if (after != before) {
        s_page = after;
        page_changed = true;
        new_page = after;
    }

    bool ble_conn_now = dash_ble_is_connected();
    if (s_pairing) {
        if (ble_conn_now) {
            s_pairing = false;
        } else if (now >= s_pair_until_ms) {
            s_pairing = false;
            dash_ble_adv_set(false);
        }
    }
    if (s_menu.open) dash_power_key_wake(&s_power, now);

    bool was_on = s_power.screen_on;
    (void)dash_power_tick(&s_power, s_cfg.settings.dim_sec, s_cfg.settings.off_sec, now);
    (void)was_on;

    brightness = s_power.user_brightness;
    screen_on = s_power.screen_on;

    dash_ui_input_t in;
    memset(&in, 0, sizeof(in));
    in.config = &s_cfg;
    in.tokens = &s_tokens;
    in.metrics = &s_metrics;
    in.page = s_page;
    in.brightness = brightness;
    in.screen_on = screen_on;
    int32_t usb_age = (int32_t)((int32_t)now - s_last_rx_ms[DASH_SRC_USB]);
    in.usb_active = usb_age >= 0 && usb_age < 5000;
    in.ble_connected = ble_conn_now;
    in.ble_paired = dash_ble_is_paired();
    in.ble_pairing = s_pairing;
    in.pair_remain_sec = (s_pairing && s_pair_until_ms > now)
                             ? (uint32_t)((s_pair_until_ms - now + 999) / 1000)
                             : 0;
    in.battery_pct = s_battery_pct;
    in.battery_mv = s_battery_mv;
    in.menu_open = s_menu.open;
    in.menu_sel = s_menu.sel;
    in.cfg_gen = s_cfg_gen;
    in.asset_gen = s_asset_gen;
    in.data_seq = s_data_seq;
    dash_ui_tick(&in);

    xSemaphoreGive(s_lock);
    bsp_lvgl_unlock();

    static int applied_disp = -1;
    static int applied_bl = -1;
    if (applied_disp != (int)screen_on) {
        esp_lcd_panel_handle_t panel = bsp_display_panel();
        if (panel) (void)esp_lcd_panel_disp_on_off(panel, screen_on);
        applied_disp = (int)screen_on;
        if (!screen_on) {
            bsp_display_backlight(0);
            applied_bl = 0;
        }
    }
    if (screen_on && applied_bl != (int)brightness) {
        bsp_display_backlight(brightness);
        applied_bl = (int)brightness;
    }

    if (page_changed) {
        send_evt_page(new_page, "auto");
        dash_store_save_u8("page", new_page);
    }
    static uint32_t hb;
    if (++hb % 125u == 0u) {
        ESP_LOGI("dash_hb", "app t=%lu heap=%u page=%u batt=%d/%d usb=%ld ble=%d scr=%d",
                 (unsigned long)(now_ms() / 1000), (unsigned)esp_get_free_heap_size(),
                 (unsigned)s_page, (int)s_battery_pct, (int)s_battery_mv, (long)usb_age,
                 (int)ble_conn_now, (int)screen_on);
    }
}

// --- protocol task ----------------------------------------------------------

static bool on_frame(const dash_frame_t *frame, void *user)
{
    dash_src_t src = (dash_src_t)(intptr_t)user;
    dash_app_handle_frame(src, frame);
    return true;
}

static void proto_task(void *arg)
{
    (void)arg;
    dash_frame_parser_init(&s_usb_parser);
    dash_frame_parser_init(&s_ble_parser);
    uint32_t ble_gen_seen = dash_ble_generation();
    uint8_t buf[256];
    int64_t last_getdata = 0;

    for (;;) {
        uint32_t gen = dash_ble_generation();
        if (gen != ble_gen_seen) {
            ble_gen_seen = gen;
            dash_frame_parser_reset(&s_ble_parser);
        }

        size_t n;
        int drained = 0;
        while (drained < 8192 && (n = dash_ble_read(buf, sizeof(buf))) > 0) {
            dash_frame_parser_feed(&s_ble_parser, buf, n, on_frame, (void *)(intptr_t)DASH_SRC_BLE);
            drained += (int)n;
        }

        int r = dash_usb_read(buf, sizeof(buf), 15);
        if (r > 0) {
            dash_frame_parser_feed(&s_usb_parser, buf, (size_t)r, on_frame,
                                   (void *)(intptr_t)DASH_SRC_USB);
        } else if (r < 0) {
            vTaskDelay(pdMS_TO_TICKS(50));
        }

        int64_t now = now_ms();
        if (now - last_getdata >= 1000) {
            last_getdata = now;
            int32_t usb_age = (int32_t)((int32_t)now - s_last_rx_ms[DASH_SRC_USB]);
            bool usb_there = usb_age >= 0 && usb_age < 5000;
            if ((usb_there || dash_ble_is_connected()) &&
                (now - (int64_t)s_last_data_rx_ms) >= 1000) {
                send_json_all("{\"t\":\"getdata\"}");
            }
        }
    }
}

// --- init -------------------------------------------------------------------

static bool load_config_from_store(void)
{
    bool used_default = false;
    esp_err_t err = dash_store_load_config(s_cfg_raw, sizeof(s_cfg_raw) - 1, &s_cfg_raw_len,
                                           s_cfg_hash, sizeof(s_cfg_hash), &used_default);
    if (err != ESP_OK) {
        s_cfg_raw_len = strlen(DASH_DEFAULT_CONFIG_JSON);
        memcpy(s_cfg_raw, DASH_DEFAULT_CONFIG_JSON, s_cfg_raw_len + 1);
        snprintf(s_cfg_hash, sizeof(s_cfg_hash), "default");
        used_default = true;
    }
    if (s_cfg_raw_len >= sizeof(s_cfg_raw)) s_cfg_raw_len = sizeof(s_cfg_raw) - 1;
    s_cfg_raw[s_cfg_raw_len] = '\0';

    dash_err_t perr = dash_config_parse(s_cfg_raw, s_cfg_raw_len, &s_cfg);
    if (perr != DASH_OK) {
        ESP_LOGW(TAG, "已保存配置解析失败 (%s)，回退默认配置", dash_err_code(perr));
        s_cfg_raw_len = strlen(DASH_DEFAULT_CONFIG_JSON);
        memcpy(s_cfg_raw, DASH_DEFAULT_CONFIG_JSON, s_cfg_raw_len + 1);
        snprintf(s_cfg_hash, sizeof(s_cfg_hash), "default");
        s_cfg_raw[s_cfg_raw_len] = '\0';
        perr = dash_config_parse(s_cfg_raw, s_cfg_raw_len, &s_cfg);
        if (perr != DASH_OK) {
            ESP_LOGE(TAG, "默认配置解析失败: %s", dash_err_code(perr));
            return false;
        }
        used_default = true;
    }
    if (used_default) ESP_LOGI(TAG, "使用默认配置");
    return true;
}

void dash_app_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_tx_lock = xSemaphoreCreateMutex();
    if (!s_lock || !s_tx_lock) {
        ESP_LOGE(TAG, "互斥量创建失败");
        return;
    }
    for (int i = 0; i < DASH_SRC_COUNT; i++) s_last_rx_ms[i] = INT32_MIN / 2;
    s_last_data_rx_ms = INT32_MIN / 2;

    if (!load_config_from_store()) {
        memset(&s_cfg, 0, sizeof(s_cfg));
        s_cfg.page_count = 1;
    }
    resolve_tokens(&s_cfg, &s_tokens);
    dash_metrics_clear(&s_metrics);

    int64_t now = now_ms();
    uint8_t start_page = dash_store_load_u8("page", 0);
    dash_rotation_init(&s_rot, s_cfg.page_count, s_cfg.settings.rotate_sec,
                       s_cfg.settings.manual_pause_sec, start_page, now);
    s_page = s_rot.page;

    uint8_t bright = dash_store_load_u8("brightness", 100);
    if (bright != 100 && bright != 60 && bright != 30) bright = 100;
    dash_power_init(&s_power, bright, now);
    dash_menu_init(&s_menu);
    s_pairing = false;
    s_pair_until_ms = 0;

    esp_err_t aerr = dash_assets_init();
    if (aerr != ESP_OK) ESP_LOGW(TAG, "贴图资源不可用: %s", esp_err_to_name(aerr));

    esp_err_t uerr = dash_usb_init();
    if (uerr != ESP_OK) ESP_LOGW(TAG, "USB 链路不可用: %s", esp_err_to_name(uerr));

    esp_err_t berr = dash_ble_start();
    if (berr != ESP_OK) ESP_LOGW(TAG, "BLE 链路不可用: %s", esp_err_to_name(berr));

    if (xTaskCreate(proto_task, "dash_proto", 6144, NULL, 6, NULL) != pdPASS) {
        ESP_LOGE(TAG, "协议任务创建失败");
    }
    ESP_LOGI(TAG, "就绪: pages=%u hash=%s", (unsigned)s_cfg.page_count, s_cfg_hash);
}
