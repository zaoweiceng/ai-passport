// dash_state.h - page rotation and screen power state machines (pure C, host testable).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// --- page rotation ----------------------------------------------------------

typedef struct {
    uint8_t page_count;
    uint8_t page;
    uint32_t rotate_ms;       // 0 disables auto rotation
    uint32_t manual_pause_ms; // pause auto rotation after a manual key step
    int64_t manual_pause_until_ms;
    int64_t next_auto_ms;
} dash_rotation_t;

void dash_rotation_init(dash_rotation_t *r, uint8_t page_count, uint16_t rotate_sec,
                        uint16_t manual_pause_sec, uint8_t start_page, int64_t now_ms);

// Manual key step (+1 / -1, wraps). Returns the new page (unchanged when page_count < 2).
uint8_t dash_rotation_step(dash_rotation_t *r, int dir, int64_t now_ms);

// Host / rule command: jump directly to a page (clamped). Resets the auto timer.
uint8_t dash_rotation_set(dash_rotation_t *r, uint8_t page, int64_t now_ms);

// Advance the auto rotation timers. Returns the (possibly new) page index.
uint8_t dash_rotation_tick(dash_rotation_t *r, int64_t now_ms);

// Keep the current page index valid after a config with fewer pages is applied.
void dash_rotation_reconfig(dash_rotation_t *r, uint8_t page_count, uint16_t rotate_sec,
                            uint16_t manual_pause_sec, int64_t now_ms);

// --- screen power -----------------------------------------------------------

typedef struct {
    uint8_t user_brightness; // 100 / 60 / 30 selected by OK clicks
    uint8_t backlight;       // resolved 0..100 output
    bool screen_on;
    bool auto_off; // screen was turned off by inactivity (not by a long OK press)
    int64_t last_activity_ms;
} dash_power_t;

void dash_power_init(dash_power_t *p, uint8_t brightness, int64_t now_ms);

// User-visible event (button or valid data frame): resets inactivity and wakes
// an auto-off screen according to wake_on_data.
void dash_power_activity(dash_power_t *p, bool is_data, bool wake_on_data, int64_t now_ms);

// OK click: cycle 100 -> 60 -> 30 -> 100, wake the screen. Returns chosen brightness.
uint8_t dash_power_cycle_brightness(dash_power_t *p, int64_t now_ms);

// OK long press: toggle screen on/off manually. Returns the new screen_on state.
bool dash_power_toggle_screen(dash_power_t *p, int64_t now_ms);

// Any key (UP/DOWN/OK) wakes the screen and resets inactivity.
void dash_power_key_wake(dash_power_t *p, int64_t now_ms);

// Apply dim/auto-off timers. Returns true when the effective output changed and
// the caller should push backlight / DISPOFF to the panel.
bool dash_power_tick(dash_power_t *p, uint16_t dim_sec, uint16_t off_sec, int64_t now_ms);

// Force the resolved backlight without timers (used at boot).
void dash_power_apply_immediate(dash_power_t *p, int64_t now_ms);

#ifdef __cplusplus
}
#endif
