// dash_ble.h - open (no pairing) BLE GATT link for the wireless host connection.
//
// Service UUID   6B1D0000-9C3A-4E21-A5F0-0D1E2F3A4B5C
//   RX char      6B1D0001-...  write / write-without-response (host -> device)
//   TX char      6B1D0002-...  notify (device -> host)
// The same framed byte-stream protocol as USB runs over these characteristics;
// the host splits frames into MTU-sized writes/notifications.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DASH_BLE_NAME "Passport-Dash"
#define DASH_BLE_SVC_UUID_STR "6b1d0000-9c3a-4e21-a5f0-0d1e2f3a4b5c"
#define DASH_BLE_RX_UUID_STR "6b1d0001-9c3a-4e21-a5f0-0d1e2f3a4b5c"
#define DASH_BLE_TX_UUID_STR "6b1d0002-9c3a-4e21-a5f0-0d1e2f3a4b5c"

#define DASH_BLE_MAX_MTU 247

esp_err_t dash_ble_start(void);

bool dash_ble_is_connected(void);

// True once a host has connected at least once (persisted in NVS as "ble_pair").
// A paired device keeps advertising so the host can reconnect automatically.
bool dash_ble_is_paired(void);

// Enable/disable the pairing window. While enabled the device advertises even
// when never paired; cancelling stops advertising unless it is already paired.
void dash_ble_adv_set(bool enable);

// Terminate the active BLE connection (if any); advertising resumes when paired
// or while the pairing window is enabled.
void dash_ble_disconnect(void);

// Connection generation: increments on every new connection so the protocol task
// can reset its stream parser and drop stale partial frames.
uint32_t dash_ble_generation(void);

// Drains bytes received on the RX characteristic into buf. Returns bytes copied.
size_t dash_ble_read(uint8_t *buf, size_t cap);

// Sends bytes as notifications chunked by the negotiated MTU. Returns false when
// not connected or the transmission could not be queued.
bool dash_ble_write(const uint8_t *data, size_t len);

#ifdef __cplusplus
}
#endif
