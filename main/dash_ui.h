// dash_ui.h - LVGL dashboard renderer (page widgets, status chrome, overlays).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "dash_model.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const dash_config_t *config;   // active configuration (already validated)
    const dash_tokens_t *tokens;   // resolved theme + override tokens
    const dash_metrics_t *metrics; // latest host metrics
    uint8_t page;                  // current page index (clamped)
    uint8_t brightness;            // user brightness 0..100
    bool screen_on;
    bool usb_active;               // recent frame seen on USB
    bool ble_connected;
    bool ble_paired;               // a host has connected before
    bool ble_pairing;              // pairing window currently open
    uint32_t pair_remain_sec;      // remaining pairing window
    int battery_pct;               // -1 when unknown
    int battery_mv;                // -1 when unknown
    bool menu_open;                // device settings screen visible
    uint8_t menu_sel;              // selected settings item
    uint32_t cfg_gen;              // bumped when config / theme changes
    uint32_t asset_gen;            // bumped when stickers change
    uint32_t data_seq;             // bumped when a data message was applied
} dash_ui_input_t;

// Must be called once after bsp_lvgl_init(), with the LVGL lock held.
void dash_ui_init(void);

// Refresh the screen. Call with the LVGL lock held.
void dash_ui_tick(const dash_ui_input_t *in);

#ifdef __cplusplus
}
#endif
