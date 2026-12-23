// dash_menu.h - device settings menu state machine (pure C, host testable).
//
// Opened by a long UP press on the dashboard. UP/DOWN move the selection,
// OK activates the selected item and a long UP press closes the menu again.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DASH_MENU_ITEMS 2

typedef struct {
    bool open;
    uint8_t sel;
} dash_menu_t;

typedef enum {
    DASH_MENU_KEY_UP = 0,
    DASH_MENU_KEY_DOWN,
    DASH_MENU_KEY_OK,
} dash_menu_key_t;

typedef enum {
    DASH_MENU_EV_CLICK = 0,
    DASH_MENU_EV_LONG,
} dash_menu_ev_t;

typedef enum {
    DASH_MENU_ACT_NONE = 0,
    DASH_MENU_ACT_PAIR,  // start the BLE pairing window
    DASH_MENU_ACT_CLOSE, // leave the settings screen
} dash_menu_act_t;

void dash_menu_init(dash_menu_t *m);
void dash_menu_open(dash_menu_t *m);
void dash_menu_close(dash_menu_t *m);
dash_menu_act_t dash_menu_key(dash_menu_t *m, dash_menu_key_t key, dash_menu_ev_t ev);

#ifdef __cplusplus
}
#endif
