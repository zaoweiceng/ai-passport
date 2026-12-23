// dash_usb.h - USB Serial/JTAG byte link used for the wired host connection.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Installs the USB Serial/JTAG driver (large RX buffer to absorb config/asset frames).
esp_err_t dash_usb_init(void);

// Reads up to cap bytes. Returns >0 bytes read, 0 on timeout, <0 on error.
int dash_usb_read(uint8_t *buf, size_t cap, uint32_t timeout_ms);

// Writes all bytes (blocking within a short timeout). Returns true on success.
bool dash_usb_write(const uint8_t *data, size_t len);

#ifdef __cplusplus
}
#endif
