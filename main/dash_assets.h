// dash_assets.h - sticker (bitmap) asset store backed by the raw "assets" partition.
//
// Partition layout: 8 fixed 64 KiB slots. Pixel data only (no header); the asset
// metadata table lives in NVS so a power loss during upload leaves the slot
// unreferenced and the previous presentation intact.
//
// Pixel formats:
//   0 = RGB565   (w*h*2 bytes, little-endian 16-bit pixels)
//   1 = RGB565A8 (w*h*2 bytes colour plane followed by w*h bytes alpha plane)
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "dash_model.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DASH_ASSET_MAX_SLOTS 8
#define DASH_ASSET_MAX_DIM 160
#define DASH_ASSET_MAX_BYTES 65472u
#define DASH_ASSET_SLOT_SIZE 0x10000u
#define DASH_ASSET_FMT_RGB565 0
#define DASH_ASSET_FMT_RGB565A8 1

typedef struct {
    char id[DASH_STR_ASSET];
    uint16_t w;
    uint16_t h;
    uint8_t fmt;
    uint8_t used;
    uint8_t slot;
    uint8_t reserved;
    uint32_t size;
    uint32_t crc32;
} dash_asset_meta_t;

typedef struct {
    char id[DASH_STR_ASSET];
    uint16_t w, h;
    uint8_t fmt;
    const uint8_t *data; // points into the flash-mapped asset partition
    uint32_t size;
    uint32_t crc32;
} dash_asset_t;

esp_err_t dash_assets_init(void);

// Looks up a committed asset. Returns true and fills *out when present.
bool dash_assets_get(const char *id, dash_asset_t *out);

// Fills ids of committed assets; returns count.
int dash_assets_list(dash_asset_meta_t *out, int max_count);

// Removes all committed assets (slots become reusable; metadata cleared).
esp_err_t dash_assets_clear(void);

// Upload sequence: begin -> write* -> end. Only one upload at a time.
esp_err_t dash_assets_begin(const char *id, uint16_t w, uint16_t h, uint8_t fmt, uint32_t size);
esp_err_t dash_assets_write(uint32_t offset, const uint8_t *data, size_t len);
esp_err_t dash_assets_end(const char *expected_hash_hex, uint32_t *out_crc32);
void dash_assets_abort(void);

#ifdef __cplusplus
}
#endif
