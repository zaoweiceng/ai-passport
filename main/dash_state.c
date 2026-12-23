#include "dash_state.h"

#include <string.h>

#define DASH_DIM_BRIGHTNESS 25

static uint8_t resolve_backlight(const dash_power_t *p, uint16_t dim_sec, int64_t now_ms)
{
    if (!p->screen_on) return 0;
    int64_t idle = now_ms - p->last_activity_ms;
    if (idle < 0) idle = 0;
    if (dim_sec > 0 && idle >= (int64_t)dim_sec * 1000) {
        uint8_t dim = DASH_DIM_BRIGHTNESS;
        return p->user_brightness < dim ? p->user_brightness : dim;
    }
    return p->user_brightness;
}

void dash_rotation_init(dash_rotation_t *r, uint8_t page_count, uint16_t rotate_sec,
                        uint16_t manual_pause_sec, uint8_t start_page, int64_t now_ms)
{
    memset(r, 0, sizeof(*r));
    r->page_count = page_count ? page_count : 1;
    r->page = start_page < r->page_count ? start_page : 0;
    r->rotate_ms = (uint32_t)rotate_sec * 1000u;
    r->manual_pause_ms = (uint32_t)manual_pause_sec * 1000u;
    r->manual_pause_until_ms = 0;
    r->next_auto_ms = now_ms + r->rotate_ms;
}

static uint8_t clamp_page(const dash_rotation_t *r, uint8_t page)
{
    if (r->page_count == 0) return 0;
    return page < r->page_count ? page : (uint8_t)(r->page_count - 1);
}

uint8_t dash_rotation_step(dash_rotation_t *r, int dir, int64_t now_ms)
{
    if (r->page_count < 2) {
        r->manual_pause_until_ms = now_ms + r->manual_pause_ms;
        r->next_auto_ms = now_ms + r->rotate_ms;
        return r->page;
    }
    int next = (int)r->page + dir;
    int count = (int)r->page_count;
    next %= count;
    if (next < 0) next += count;
    r->page = (uint8_t)next;
    r->manual_pause_until_ms = now_ms + r->manual_pause_ms;
    r->next_auto_ms = now_ms + r->rotate_ms;
    return r->page;
}

uint8_t dash_rotation_set(dash_rotation_t *r, uint8_t page, int64_t now_ms)
{
    r->page = clamp_page(r, page);
    r->next_auto_ms = now_ms + r->rotate_ms;
    return r->page;
}

uint8_t dash_rotation_tick(dash_rotation_t *r, int64_t now_ms)
{
    if (r->rotate_ms == 0 || r->page_count < 2) return r->page;
    if (now_ms < r->manual_pause_until_ms) return r->page;
    if (now_ms < r->next_auto_ms) return r->page;
    r->page = (uint8_t)((r->page + 1u) % r->page_count);
    r->next_auto_ms = now_ms + r->rotate_ms;
    return r->page;
}

void dash_rotation_reconfig(dash_rotation_t *r, uint8_t page_count, uint16_t rotate_sec,
                            uint16_t manual_pause_sec, int64_t now_ms)
{
    r->page_count = page_count ? page_count : 1;
    r->rotate_ms = (uint32_t)rotate_sec * 1000u;
    r->manual_pause_ms = (uint32_t)manual_pause_sec * 1000u;
    if (r->page >= r->page_count) r->page = (uint8_t)(r->page_count - 1);
    r->next_auto_ms = now_ms + r->rotate_ms;
}

void dash_power_init(dash_power_t *p, uint8_t brightness, int64_t now_ms)
{
    memset(p, 0, sizeof(*p));
    p->user_brightness = brightness > 100 ? 100 : brightness;
    p->screen_on = true;
    p->auto_off = false;
    p->last_activity_ms = now_ms;
    p->backlight = p->user_brightness;
}

void dash_power_apply_immediate(dash_power_t *p, int64_t now_ms)
{
    p->backlight = p->screen_on ? p->user_brightness : 0;
    p->last_activity_ms = now_ms;
}

void dash_power_activity(dash_power_t *p, bool is_data, bool wake_on_data, int64_t now_ms)
{
    p->last_activity_ms = now_ms;
    if (!p->screen_on && p->auto_off && is_data && wake_on_data) {
        p->screen_on = true;
        p->auto_off = false;
        p->backlight = resolve_backlight(p, 0, now_ms);
    } else if (!p->screen_on && !is_data) {
        p->screen_on = true;
        p->auto_off = false;
        p->backlight = resolve_backlight(p, 0, now_ms);
    }
}

uint8_t dash_power_cycle_brightness(dash_power_t *p, int64_t now_ms)
{
    if (p->user_brightness > 60) p->user_brightness = 60;
    else if (p->user_brightness > 30) p->user_brightness = 30;
    else p->user_brightness = 100;
    p->screen_on = true;
    p->auto_off = false;
    p->last_activity_ms = now_ms;
    p->backlight = p->user_brightness;
    return p->user_brightness;
}

bool dash_power_toggle_screen(dash_power_t *p, int64_t now_ms)
{
    if (p->screen_on) {
        p->screen_on = false;
        p->auto_off = false;
        p->backlight = 0;
    } else {
        p->screen_on = true;
        p->auto_off = false;
        p->last_activity_ms = now_ms;
        p->backlight = p->user_brightness;
    }
    return p->screen_on;
}

void dash_power_key_wake(dash_power_t *p, int64_t now_ms)
{
    p->last_activity_ms = now_ms;
    if (!p->screen_on) {
        p->screen_on = true;
        p->auto_off = false;
        p->backlight = p->user_brightness;
    }
}

bool dash_power_tick(dash_power_t *p, uint16_t dim_sec, uint16_t off_sec, int64_t now_ms)
{
    int64_t idle = now_ms - p->last_activity_ms;
    if (idle < 0) idle = 0;
    bool changed = false;
    if (p->screen_on && off_sec > 0 && idle >= (int64_t)off_sec * 1000) {
        p->screen_on = false;
        p->auto_off = true;
        changed = true;
    }
    uint8_t next = resolve_backlight(p, dim_sec, now_ms);
    if (next != p->backlight) {
        p->backlight = next;
        changed = true;
    }
    return changed;
}
