// dash_menu.c - device settings menu state machine.
#include "dash_menu.h"

#include <string.h>

void dash_menu_init(dash_menu_t *m)
{
    if (!m) return;
    memset(m, 0, sizeof(*m));
}

void dash_menu_open(dash_menu_t *m)
{
    if (!m) return;
    m->open = true;
    m->sel = 0;
}

void dash_menu_close(dash_menu_t *m)
{
    if (!m) return;
    m->open = false;
    m->sel = 0;
}

dash_menu_act_t dash_menu_key(dash_menu_t *m, dash_menu_key_t key, dash_menu_ev_t ev)
{
    if (!m || !m->open) return DASH_MENU_ACT_NONE;
    if (ev == DASH_MENU_EV_LONG) {
        if (key == DASH_MENU_KEY_UP) {
            dash_menu_close(m);
            return DASH_MENU_ACT_CLOSE;
        }
        return DASH_MENU_ACT_NONE;
    }
    switch (key) {
        case DASH_MENU_KEY_UP:
            m->sel = (uint8_t)(m->sel == 0 ? DASH_MENU_ITEMS - 1 : m->sel - 1);
            return DASH_MENU_ACT_NONE;
        case DASH_MENU_KEY_DOWN:
            m->sel = (uint8_t)((m->sel + 1) % DASH_MENU_ITEMS);
            return DASH_MENU_ACT_NONE;
        case DASH_MENU_KEY_OK:
            if (m->sel == 0) return DASH_MENU_ACT_PAIR;
            dash_menu_close(m);
            return DASH_MENU_ACT_CLOSE;
        default:
            return DASH_MENU_ACT_NONE;
    }
}
