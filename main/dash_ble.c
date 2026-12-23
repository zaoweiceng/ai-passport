// dash_ble.c - NimBLE peripheral exposing the open dashboard GATT link.
#include "dash_ble.h"

#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_gap.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "os/os_mbuf.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#include "dash_store.h"

static const char *TAG = "dash_ble";

#define BLE_RX_RING_SIZE 8192u
#define BLE_WRITE_MAX_LEN 6144

static const ble_uuid128_t SVC_UUID = BLE_UUID128_INIT(
    0x5c, 0x4b, 0x3a, 0x2f, 0x1e, 0x0d, 0xf0, 0xa5,
    0x21, 0x4e, 0x3a, 0x9c, 0x00, 0x00, 0x1d, 0x6b);
static const ble_uuid128_t RX_UUID = BLE_UUID128_INIT(
    0x5c, 0x4b, 0x3a, 0x2f, 0x1e, 0x0d, 0xf0, 0xa5,
    0x21, 0x4e, 0x3a, 0x9c, 0x01, 0x00, 0x1d, 0x6b);
static const ble_uuid128_t TX_UUID = BLE_UUID128_INIT(
    0x5c, 0x4b, 0x3a, 0x2f, 0x1e, 0x0d, 0xf0, 0xa5,
    0x21, 0x4e, 0x3a, 0x9c, 0x02, 0x00, 0x1d, 0x6b);

static uint8_t s_ring[BLE_RX_RING_SIZE];
static size_t s_ring_head;
static size_t s_ring_count;
static portMUX_TYPE s_ring_mux = portMUX_INITIALIZER_UNLOCKED;

static uint16_t s_tx_handle;
static volatile uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static volatile bool s_connected;
static volatile uint16_t s_mtu = 23;
static volatile uint32_t s_generation;
static volatile bool s_synced;
static volatile bool s_paired;      // persisted: a host connected at least once
static volatile bool s_adv_enabled; // pairing window currently open
static uint8_t s_addr_type;
static TaskHandle_t s_host_task;

static int gap_event(struct ble_gap_event *event, void *arg);
static int start_advertising(void);

// Advertising runs while a host is not connected and either the pairing window
// is open or the device has been paired before (so the host can reconnect).
static void update_advertising(void)
{
    if (!s_synced) return;
    bool want = (s_paired || s_adv_enabled) && !s_connected;
    if (want) {
        if (!ble_gap_adv_active()) (void)start_advertising();
    } else if (ble_gap_adv_active()) {
        (void)ble_gap_adv_stop();
    }
}

static int start_advertising(void)
{
    struct ble_hs_adv_fields fields = {0};
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.uuids128 = &SVC_UUID;
    fields.num_uuids128 = 1;
    fields.uuids128_is_complete = 1;
    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        ESP_LOGW(TAG, "adv fields 失败: %d", rc);
        return rc;
    }

    struct ble_hs_adv_fields rsp = {0};
    rsp.name = (const uint8_t *)DASH_BLE_NAME;
    rsp.name_len = (uint8_t)strlen(DASH_BLE_NAME);
    rsp.name_is_complete = 1;
    rc = ble_gap_adv_rsp_set_fields(&rsp);
    if (rc != 0) {
        ESP_LOGW(TAG, "scan rsp 失败: %d", rc);
        return rc;
    }

    struct ble_gap_adv_params params = {0};
    params.conn_mode = BLE_GAP_CONN_MODE_UND;
    params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    rc = ble_gap_adv_start(s_addr_type, NULL, BLE_HS_FOREVER, &params, gap_event, NULL);
    if (rc != 0) ESP_LOGW(TAG, "adv start 失败: %d", rc);
    return rc;
}

static int gatt_access(uint16_t conn_handle, uint16_t attr_handle,
                       struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;

    uint16_t len = OS_MBUF_PKTLEN(ctxt->om);
    if (len == 0) return 0;
    if (len > BLE_WRITE_MAX_LEN) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;

    uint8_t tmp[256];
    portENTER_CRITICAL(&s_ring_mux);
    bool ok = (BLE_RX_RING_SIZE - s_ring_count) >= len;
    if (ok) {
        size_t tail = (s_ring_head + s_ring_count) % BLE_RX_RING_SIZE;
        uint16_t off = 0;
        while (off < len) {
            uint16_t n = len - off;
            if (n > sizeof(tmp)) n = sizeof(tmp);
            if (os_mbuf_copydata(ctxt->om, off, n, tmp) != 0) {
                ok = false;
                break;
            }
            for (uint16_t i = 0; i < n; i++) {
                s_ring[tail] = tmp[i];
                tail = (tail + 1) % BLE_RX_RING_SIZE;
            }
            off = (uint16_t)(off + n);
        }
        if (ok) s_ring_count += len;
    }
    portEXIT_CRITICAL(&s_ring_mux);
    return ok ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static const struct ble_gatt_svc_def GATT_SVCS[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &SVC_UUID.u,
        .characteristics = (struct ble_gatt_chr_def[]){
            {
                .uuid = &RX_UUID.u,
                .access_cb = gatt_access,
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
            },
            {
                .uuid = &TX_UUID.u,
                .access_cb = gatt_access,
                .flags = BLE_GATT_CHR_F_NOTIFY,
                .val_handle = &s_tx_handle,
            },
            {0},
        },
    },
    {0},
};

static int gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    switch (event->type) {
        case BLE_GAP_EVENT_CONNECT:
            if (event->connect.status == 0) {
                s_conn_handle = event->connect.conn_handle;
                s_mtu = 23;
                s_connected = true;
                s_generation++;
                if (!s_paired) {
                    s_paired = true;
                    dash_store_save_u8("ble_pair", 1);
                }
                portENTER_CRITICAL(&s_ring_mux);
                s_ring_head = 0;
                s_ring_count = 0;
                portEXIT_CRITICAL(&s_ring_mux);
                ESP_LOGI(TAG, "已连接 handle=%u", (unsigned)s_conn_handle);
            } else {
                s_connected = false;
                update_advertising();
            }
            break;
        case BLE_GAP_EVENT_DISCONNECT:
            s_connected = false;
            s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
            s_generation++;
            ESP_LOGI(TAG, "连接断开 reason=%d", event->disconnect.reason);
            update_advertising();
            break;
        case BLE_GAP_EVENT_ADV_COMPLETE:
            if (!s_connected) update_advertising();
            break;
        case BLE_GAP_EVENT_MTU:
            s_mtu = event->mtu.value;
            ESP_LOGI(TAG, "MTU 协商为 %u", (unsigned)s_mtu);
            break;
        default:
            break;
    }
    return 0;
}

static void on_reset(int reason)
{
    s_connected = false;
    s_synced = false;
    ESP_LOGW(TAG, "host reset: %d", reason);
}

static void on_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    if (rc == 0) rc = ble_hs_id_infer_auto(0, &s_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "BLE 地址初始化失败: %d", rc);
        return;
    }
    s_synced = true;
    update_advertising();
}

static void host_task(void *arg)
{
    (void)arg;
    nimble_port_run();
    vTaskDelete(NULL);
}

esp_err_t dash_ble_start(void)
{
    // BLE stays off until the user opens the pairing window from the device
    // settings page; once a host has connected the flag persists across boots.
    s_paired = dash_store_load_u8("ble_pair", 0) != 0;
    s_adv_enabled = false;
    s_connected = false;
    s_synced = false;

    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init 失败: %s", esp_err_to_name(err));
        return err;
    }
    ble_svc_gap_init();
    ble_svc_gatt_init();
    (void)ble_svc_gap_device_name_set(DASH_BLE_NAME);
    (void)ble_att_set_preferred_mtu(DASH_BLE_MAX_MTU);

    int rc = ble_gatts_count_cfg(GATT_SVCS);
    if (rc == 0) rc = ble_gatts_add_svcs(GATT_SVCS);
    if (rc != 0) {
        ESP_LOGE(TAG, "GATT 服务注册失败: %d", rc);
        return ESP_FAIL;
    }

    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.sync_cb = on_sync;

    if (xTaskCreatePinnedToCore(host_task, "dash_ble", 4096, NULL,
                                configMAX_PRIORITIES - 4, &s_host_task, 0) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

bool dash_ble_is_connected(void)
{
    return s_connected;
}

bool dash_ble_is_paired(void)
{
    return s_paired;
}

void dash_ble_adv_set(bool enable)
{
    s_adv_enabled = enable;
    update_advertising();
}

void dash_ble_disconnect(void)
{
    uint16_t conn = s_conn_handle;
    if (s_connected && conn != BLE_HS_CONN_HANDLE_NONE) {
        (void)ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
    }
}

uint32_t dash_ble_generation(void)
{
    return s_generation;
}

size_t dash_ble_read(uint8_t *buf, size_t cap)
{
    if (!buf || cap == 0) return 0;
    size_t n = 0;
    portENTER_CRITICAL(&s_ring_mux);
    while (n < cap && s_ring_count > 0) {
        buf[n++] = s_ring[s_ring_head];
        s_ring_head = (s_ring_head + 1) % BLE_RX_RING_SIZE;
        s_ring_count--;
    }
    portEXIT_CRITICAL(&s_ring_mux);
    return n;
}

bool dash_ble_write(const uint8_t *data, size_t len)
{
    if (!data || len == 0) return true;
    if (!s_connected || !s_synced) return false;
    uint16_t conn = s_conn_handle;
    if (conn == BLE_HS_CONN_HANDLE_NONE) return false;
    uint16_t mtu = s_mtu;
    if (mtu < 23) mtu = 23;
    size_t chunk = (size_t)mtu - 3u;
    if (chunk == 0) chunk = 20;

    size_t off = 0;
    while (off < len) {
        size_t n = len - off;
        if (n > chunk) n = chunk;
        struct os_mbuf *om = ble_hs_mbuf_from_flat(data + off, (uint16_t)n);
        if (!om) return false;
        // ble_gatts_notify_custom takes ownership of the mbuf on success and failure.
        int rc = ble_gatts_notify_custom(conn, s_tx_handle, om);
        if (rc != 0) return false;
        off += n;
    }
    return true;
}
