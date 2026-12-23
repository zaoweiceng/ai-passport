// dash_store.h - NVS persistence for the dashboard configuration and settings.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Initialises NVS (erasing and retrying only on version/space failures).
esp_err_t dash_store_init(void);

// Loads the stored config JSON into out. When no valid stored config exists,
// copies the built-in default config and sets *used_default=true.
esp_err_t dash_store_load_config(char *out, size_t cap, size_t *len_out, char *hash_out,
                                 size_t hash_cap, bool *used_default);

esp_err_t dash_store_save_config(const char *json, size_t len, const char *hash);

// Generic small integer settings (page, brightness, etc.). Missing keys yield def.
uint8_t dash_store_load_u8(const char *key, uint8_t def);
void dash_store_save_u8(const char *key, uint8_t value);

// Raw blob helpers used by the asset metadata table.
esp_err_t dash_store_load_blob(const char *key, void *out, size_t cap, size_t *len_out);
esp_err_t dash_store_save_blob(const char *key, const void *data, size_t len);

#ifdef __cplusplus
}
#endif
