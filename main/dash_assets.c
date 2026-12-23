#include "dash_assets.h"

#include <stdio.h>
#include <string.h>

#include "dash_model.h"
#include "dash_protocol.h"
#include "dash_store.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "sdkconfig.h"

static const char *TAG = "dash_assets";

static const esp_partition_t *s_part;
static const uint8_t *s_base;
static esp_partition_mmap_handle_t s_mmap;
static bool s_ready;
static dash_asset_meta_t s_meta[DASH_ASSET_MAX_SLOTS];

typedef struct {
    bool active;
    uint8_t slot;
    char id[DASH_STR_ASSET];
    uint16_t w, h;
    uint8_t fmt;
    uint32_t expected;
    uint32_t written;
    uint32_t crc;
} upload_t;

static upload_t s_up;

static esp_err_t save_meta(void)
{
    return dash_store_save_blob("assets", s_meta, sizeof(s_meta));
}

static int parse_hex8(const char *s, uint32_t *out)
{
    if (!s || !s[0]) return 0;
    if (s[0] == '#') s++;
    uint32_t v = 0;
    int n = 0;
    for (; s[n]; n++) {
        char ch = s[n];
        uint32_t d;
        if (ch >= '0' && ch <= '9') d = (uint32_t)(ch - '0');
        else if (ch >= 'a' && ch <= 'f') d = (uint32_t)(ch - 'a' + 10);
        else if (ch >= 'A' && ch <= 'F') d = (uint32_t)(ch - 'A' + 10);
        else return 0;
        v = (v << 4) | d;
        if (n >= 7) return 0;
    }
    if (n != 8) return 0;
    *out = v;
    return 1;
}

esp_err_t dash_assets_init(void)
{
    memset(s_meta, 0, sizeof(s_meta));
    memset(&s_up, 0, sizeof(s_up));
    s_ready = false;
    s_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "assets");
    if (!s_part || s_part->size < DASH_ASSET_SLOT_SIZE * DASH_ASSET_MAX_SLOTS) {
        ESP_LOGW(TAG, "assets 分区缺失或大小不足，贴图功能不可用");
        return ESP_ERR_NOT_FOUND;
    }
    esp_err_t err = esp_partition_mmap(s_part, 0, DASH_ASSET_SLOT_SIZE * DASH_ASSET_MAX_SLOTS,
                                       ESP_PARTITION_MMAP_DATA, (const void **)&s_base, &s_mmap);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "assets 分区映射失败: %s", esp_err_to_name(err));
        return err;
    }
    size_t len = 0;
    if (dash_store_load_blob("assets", s_meta, sizeof(s_meta), &len) == ESP_OK &&
        len == sizeof(s_meta)) {
        for (int i = 0; i < DASH_ASSET_MAX_SLOTS; i++) {
            dash_asset_meta_t *m = &s_meta[i];
            if (m->used) {
                if (m->slot >= DASH_ASSET_MAX_SLOTS || m->w == 0 || m->w > DASH_ASSET_MAX_DIM ||
                    m->h == 0 || m->h > DASH_ASSET_MAX_DIM || m->size > DASH_ASSET_MAX_BYTES ||
                    m->size != (uint32_t)m->w * m->h * (m->fmt == DASH_ASSET_FMT_RGB565A8 ? 3u : 2u)) {
                    ESP_LOGW(TAG, "忽略损坏的贴图元数据 %d", i);
                    memset(m, 0, sizeof(*m));
                }
            }
        }
    } else {
        memset(s_meta, 0, sizeof(s_meta));
    }
    s_ready = true;
    return ESP_OK;
}

bool dash_assets_get(const char *id, dash_asset_t *out)
{
    if (!s_ready || !id || !out) return false;
    for (int i = 0; i < DASH_ASSET_MAX_SLOTS; i++) {
        const dash_asset_meta_t *m = &s_meta[i];
        if (m->used && strcmp(m->id, id) == 0) {
            out->w = m->w;
            out->h = m->h;
            out->fmt = m->fmt;
            out->size = m->size;
            out->crc32 = m->crc32;
            out->data = s_base + (size_t)m->slot * DASH_ASSET_SLOT_SIZE;
            strncpy(out->id, m->id, sizeof(out->id) - 1);
            out->id[sizeof(out->id) - 1] = '\0';
            return true;
        }
    }
    return false;
}

int dash_assets_list(dash_asset_meta_t *out, int max_count)
{
    int n = 0;
    if (!out) return 0;
    for (int i = 0; i < DASH_ASSET_MAX_SLOTS && n < max_count; i++) {
        if (s_meta[i].used) out[n++] = s_meta[i];
    }
    return n;
}

esp_err_t dash_assets_clear(void)
{
    s_up.active = false;
    memset(s_meta, 0, sizeof(s_meta));
    return save_meta();
}

esp_err_t dash_assets_begin(const char *id, uint16_t w, uint16_t h, uint8_t fmt, uint32_t size)
{
    if (!s_ready) return ESP_ERR_NOT_FOUND;
    if (!id || !id[0] || strlen(id) >= DASH_STR_ASSET) return ESP_ERR_INVALID_ARG;
    if (w == 0 || h == 0 || w > DASH_ASSET_MAX_DIM || h > DASH_ASSET_MAX_DIM) {
        return ESP_ERR_INVALID_ARG;
    }
    if (fmt != DASH_ASSET_FMT_RGB565 && fmt != DASH_ASSET_FMT_RGB565A8) {
        return ESP_ERR_INVALID_ARG;
    }
    uint32_t need = (uint32_t)w * (uint32_t)h * (fmt == DASH_ASSET_FMT_RGB565A8 ? 3u : 2u);
    if (need != size || size == 0 || size > DASH_ASSET_MAX_BYTES) return ESP_ERR_INVALID_SIZE;

    // Reuse the slot already holding this id, otherwise pick a free slot.
    int slot = -1;
    for (int i = 0; i < DASH_ASSET_MAX_SLOTS; i++) {
        if (s_meta[i].used && strcmp(s_meta[i].id, id) == 0) {
            slot = s_meta[i].slot;
            break;
        }
    }
    if (slot < 0) {
        bool taken[DASH_ASSET_MAX_SLOTS] = { 0 };
        for (int i = 0; i < DASH_ASSET_MAX_SLOTS; i++) {
            if (s_meta[i].used) taken[s_meta[i].slot] = true;
        }
        for (int i = 0; i < DASH_ASSET_MAX_SLOTS; i++) {
            if (!taken[i]) {
                slot = i;
                break;
            }
        }
    }
    if (slot < 0) return ESP_ERR_NO_MEM;

    size_t off = (size_t)slot * DASH_ASSET_SLOT_SIZE;
    esp_err_t err = esp_partition_erase_range(s_part, off, DASH_ASSET_SLOT_SIZE);
    if (err != ESP_OK) return err;

    memset(&s_up, 0, sizeof(s_up));
    s_up.active = true;
    s_up.slot = (uint8_t)slot;
    strncpy(s_up.id, id, sizeof(s_up.id) - 1);
    s_up.w = w;
    s_up.h = h;
    s_up.fmt = fmt;
    s_up.expected = size;
    return ESP_OK;
}

esp_err_t dash_assets_write(uint32_t offset, const uint8_t *data, size_t len)
{
    if (!s_up.active) return ESP_ERR_INVALID_STATE;
    if (!data || len == 0 || offset != s_up.written || offset + len > s_up.expected) {
        return ESP_ERR_INVALID_ARG;
    }
    size_t off = (size_t)s_up.slot * DASH_ASSET_SLOT_SIZE + offset;
    esp_err_t err = esp_partition_write(s_part, off, data, len);
    if (err != ESP_OK) return err;
    s_up.crc = dash_crc32_update(s_up.crc, data, len);
    s_up.written += (uint32_t)len;
    return ESP_OK;
}

esp_err_t dash_assets_end(const char *expected_hash_hex, uint32_t *out_crc32)
{
    if (!s_up.active) return ESP_ERR_INVALID_STATE;
    if (s_up.written != s_up.expected) {
        s_up.active = false;
        return ESP_ERR_INVALID_SIZE;
    }
    uint32_t crc = s_up.crc;
    uint32_t expected_crc = 0;
    if (parse_hex8(expected_hash_hex, &expected_crc) && expected_crc != crc) {
        s_up.active = false;
        ESP_LOGW(TAG, "贴图校验失败: 期望 %08lx 实际 %08lx", (unsigned long)expected_crc,
                 (unsigned long)crc);
        return ESP_ERR_INVALID_CRC;
    }
    // Remove a previous entry with the same id (possibly on another slot).
    for (int i = 0; i < DASH_ASSET_MAX_SLOTS; i++) {
        if (s_meta[i].used && strcmp(s_meta[i].id, s_up.id) == 0) {
            memset(&s_meta[i], 0, sizeof(s_meta[i]));
        }
    }
    int idx = -1;
    for (int i = 0; i < DASH_ASSET_MAX_SLOTS; i++) {
        if (!s_meta[i].used) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        s_up.active = false;
        return ESP_ERR_NO_MEM;
    }
    dash_asset_meta_t *m = &s_meta[idx];
    memset(m, 0, sizeof(*m));
    strncpy(m->id, s_up.id, sizeof(m->id) - 1);
    m->w = s_up.w;
    m->h = s_up.h;
    m->fmt = s_up.fmt;
    m->used = 1;
    m->slot = s_up.slot;
    m->size = s_up.expected;
    m->crc32 = crc;
    esp_err_t err = save_meta();
    if (err != ESP_OK) {
        memset(m, 0, sizeof(*m));
        s_up.active = false;
        return err;
    }
    if (out_crc32) *out_crc32 = crc;
    char hash[16];
    snprintf(hash, sizeof(hash), "%08lx", (unsigned long)crc);
    ESP_LOGI(TAG, "贴图 %s 已保存 (%ux%u, %lu 字节, crc %s)", s_up.id, s_up.w, s_up.h,
             (unsigned long)s_up.expected, hash);
    s_up.active = false;
    return ESP_OK;
}

void dash_assets_abort(void)
{
    s_up.active = false;
}
