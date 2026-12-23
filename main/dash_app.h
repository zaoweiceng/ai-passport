// dash_app.h - dashboard application logic: protocol handling, state, links.
#pragma once

#include <stdbool.h>

#include "bsp_button.h"
#include "dash_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    DASH_SRC_NONE = 0,
    DASH_SRC_USB,
    DASH_SRC_BLE,
    DASH_SRC_COUNT,
} dash_src_t;

// Loads stored config, initialises links and starts the protocol task.
void dash_app_init(void);

// Called from the input task for every button event.
void dash_app_handle_key(bsp_btn_t btn, bsp_btn_ev_t ev);

// Called from the protocol task for every decoded frame.
void dash_app_handle_frame(dash_src_t src, const dash_frame_t *frame);

// Called from the main task roughly every 40 ms.
void dash_app_tick(void);

#ifdef __cplusplus
}
#endif
