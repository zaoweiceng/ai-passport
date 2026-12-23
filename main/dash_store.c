#include "dash_store.h"

#include <string.h>

#include "dash_default_config.h"
#include "dash_model.h"
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "dash_store";
#define NVS_NS "dash"

esp_err_t dash_store_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS 需要重建 (%s)，擦除后重试", esp_err_to_name(err));
        esp_err_t erase_err = nvs_flash_erase();
        if (erase_err != ESP_OK) return erase_err;
        err = nvs_flash_init();
    }
    return err;
}

static nvs_handle_t open_ns(nvs_open_mode_t mode)
{
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(NVS_NS, mode, &h);
    if (err != ESP_OK) return 0;
    return h;
}

esp_err_t dash_store_load_config(char *out, size_t cap, size_t *len_out, char *hash_out,
                                 size_t hash_cap, bool *used_default)
{
    if (used_default) *used_default = false;
    nvs_handle_t h = open_ns(NVS_READONLY);
    if (h) {
        size_t len = 0;
        esp_err_t err = nvs_get_blob(h, "config", NULL, &len);
        if (err == ESP_OK && len > 0 && len <= cap) {
            err = nvs_get_blob(h, "config", out, &len);
            if (err == ESP_OK) {
                if (len_out) *len_out = len;
                if (hash_out && hash_cap) {
                    hash_out[0] = '\0';
                    size_t hlen = hash_cap;
                    if (nvs_get_str(h, "cfg_hash", hash_out, &hlen) != ESP_OK) {
                        strncpy(hash_out, "saved", hash_cap - 1);
                        hash_out[hash_cap - 1] = '\0';
                    }
                }
                nvs_close(h);
                return ESP_OK;
            }
        }
        nvs_close(h);
    }
    size_t n = strlen(DASH_DEFAULT_CONFIG_JSON);
    if (n > cap) return ESP_ERR_INVALID_SIZE;
    memcpy(out, DASH_DEFAULT_CONFIG_JSON, n + 1);
    if (len_out) *len_out = n;
    if (hash_out && hash_cap) {
        strncpy(hash_out, "default", hash_cap - 1);
        hash_out[hash_cap - 1] = '\0';
    }
    if (used_default) *used_default = true;
    return ESP_OK;
}

esp_err_t dash_store_save_config(const char *json, size_t len, const char *hash)
{
    nvs_handle_t h = open_ns(NVS_READWRITE);
    if (!h) return ESP_FAIL;
    esp_err_t err = nvs_set_blob(h, "config", json, len);
    if (err == ESP_OK && hash && hash[0]) {
        err = nvs_set_str(h, "cfg_hash", hash);
    }
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

uint8_t dash_store_load_u8(const char *key, uint8_t def)
{
    nvs_handle_t h = open_ns(NVS_READONLY);
    if (!h) return def;
    uint8_t v = def;
    if (nvs_get_u8(h, key, &v) != ESP_OK) v = def;
    nvs_close(h);
    return v;
}

void dash_store_save_u8(const char *key, uint8_t value)
{
    nvs_handle_t h = open_ns(NVS_READWRITE);
    if (!h) return;
    if (nvs_set_u8(h, key, value) == ESP_OK) {
        (void)nvs_commit(h);
    }
    nvs_close(h);
}

esp_err_t dash_store_load_blob(const char *key, void *out, size_t cap, size_t *len_out)
{
    nvs_handle_t h = open_ns(NVS_READONLY);
    if (!h) return ESP_FAIL;
    size_t len = 0;
    esp_err_t err = nvs_get_blob(h, key, NULL, &len);
    if (err == ESP_OK && len <= cap) {
        err = nvs_get_blob(h, key, out, &len);
        if (err == ESP_OK && len_out) *len_out = len;
    }
    nvs_close(h);
    return err;
}

esp_err_t dash_store_save_blob(const char *key, const void *data, size_t len)
{
    nvs_handle_t h = open_ns(NVS_READWRITE);
    if (!h) return ESP_FAIL;
    esp_err_t err = nvs_set_blob(h, key, data, len);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}
