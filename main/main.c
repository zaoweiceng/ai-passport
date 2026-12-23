// main/main.c - FoloToy AI Passport 副屏仪表盘固件入口。
//
// 设备端只负责渲染主机下发的声明式配置与实时指标：
//   - 主任务(dash_app_tick): LVGL 渲染、页面轮播、电源/亮度状态机
//   - dash_proto 任务: USB Serial/JTAG 与 BLE 帧协议解析与消息分发
//   - dash_input 任务: 按键事件(UP/DOWN 翻页、OK 单击调亮度、OK 长按息屏/亮屏)
#include "bsp_battery.h"
#include "bsp_button.h"
#include "bsp_display.h"
#include "bsp_i2c.h"
#include "dash_app.h"
#include "dash_store.h"
#include "dash_ui.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "main";

#define INPUT_QUEUE_DEPTH 8

typedef struct {
    bsp_btn_t btn;
    bsp_btn_ev_t ev;
} input_event_t;

static QueueHandle_t s_input_queue;
static volatile bool s_input_ready;

// 按键回调运行在 esp_timer 任务里：只入队，立即返回。
static void on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user)
{
    (void)user;
    if (!s_input_ready || !s_input_queue) return;
    const input_event_t in = { .btn = btn, .ev = ev };
    (void)xQueueSend(s_input_queue, &in, 0);
}

static void input_task(void *arg)
{
    (void)arg;
    input_event_t in;
    for (;;) {
        if (xQueueReceive(s_input_queue, &in, portMAX_DELAY) == pdTRUE) {
            dash_app_handle_key(in.btn, in.ev);
        }
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "FoloToy AI Passport 副屏仪表盘启动");

    if (dash_store_init() != ESP_OK) {
        ESP_LOGE(TAG, "NVS 初始化失败，配置与贴图将不会被保存");
    }

    bsp_i2c_init();
    if (bsp_display_init() != ESP_OK || !bsp_lvgl_init()) {
        ESP_LOGE(TAG, "显示/LVGL 初始化失败，检查 SPI 与背光引脚");
        return;
    }
    bsp_display_backlight(100);

    if (bsp_lvgl_lock(1000)) {
        dash_ui_init();
        bsp_lvgl_unlock();
    } else {
        ESP_LOGW(TAG, "无法获取 LVGL 锁，界面可能无法刷新");
    }

    if (bsp_battery_init() != ESP_OK) {
        ESP_LOGW(TAG, "电量计不可用，状态栏电量将显示 --");
    }

    s_input_queue = xQueueCreate(INPUT_QUEUE_DEPTH, sizeof(input_event_t));
    if (s_input_queue &&
        xTaskCreate(input_task, "dash_input", 4096, NULL, 5, NULL) == pdPASS) {
        if (bsp_button_init(on_key, NULL) == ESP_OK) {
            s_input_ready = true;
        } else {
            ESP_LOGE(TAG, "按键初始化失败");
        }
    } else {
        ESP_LOGE(TAG, "按键任务创建失败");
    }

    dash_app_init();

    for (;;) {
        dash_app_tick();
        vTaskDelay(pdMS_TO_TICKS(40));
    }
}
