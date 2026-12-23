// dash_usb.c - USB Serial/JTAG byte link (CDC-ACM like, shares the console port).
#include "dash_usb.h"

#include "driver/usb_serial_jtag.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "dash_usb";

#define DASH_USB_RX_BUF 8192
#define DASH_USB_TX_BUF 2048

static SemaphoreHandle_t s_tx_lock;

esp_err_t dash_usb_init(void)
{
    if (!usb_serial_jtag_is_driver_installed()) {
        usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
        cfg.rx_buffer_size = DASH_USB_RX_BUF;
        cfg.tx_buffer_size = DASH_USB_TX_BUF;
        esp_err_t err = usb_serial_jtag_driver_install(&cfg);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "usb_serial_jtag_driver_install 失败: %s", esp_err_to_name(err));
            return err;
        }
    }
    if (!s_tx_lock) {
        s_tx_lock = xSemaphoreCreateMutex();
        if (!s_tx_lock) return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

int dash_usb_read(uint8_t *buf, size_t cap, uint32_t timeout_ms)
{
    if (!buf || cap == 0) return -1;
    if (!usb_serial_jtag_is_driver_installed()) return -1;
    int n = usb_serial_jtag_read_bytes(buf, (uint32_t)cap, pdMS_TO_TICKS(timeout_ms));
    return n < 0 ? -1 : n;
}

bool dash_usb_write(const uint8_t *data, size_t len)
{
    if (!data || len == 0) return true;
    if (!usb_serial_jtag_is_driver_installed()) return false;
    if (!s_tx_lock) return false;
    if (xSemaphoreTake(s_tx_lock, pdMS_TO_TICKS(200)) != pdTRUE) return false;
    size_t off = 0;
    bool ok = true;
    // The driver's TX ring buffer is DASH_USB_TX_BUF bytes and xRingbufferSend
    // only succeeds when the whole request fits at once, so frames larger than
    // the ring (big configs, 4 KiB asset chunks) must be fed in small pieces.
    const size_t chunk = DASH_USB_TX_BUF / 2;
    const int64_t deadline = esp_timer_get_time() + 3000 * 1000;
    while (off < len) {
        size_t want = len - off;
        if (want > chunk) want = chunk;
        int n = usb_serial_jtag_write_bytes(data + off, want, pdMS_TO_TICKS(50));
        if (n > 0) {
            off += (size_t)n;
            continue;
        }
        if (esp_timer_get_time() > deadline) {
            ok = false;
            break;
        }
    }
    xSemaphoreGive(s_tx_lock);
    return ok;
}
