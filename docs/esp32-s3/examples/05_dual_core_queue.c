/*
 * 05_dual_core_queue.c — 雙核 + Queue + ADC
 *
 * 對應章節：06 FreeRTOS 與雙核
 *
 * 架構：
 *   Core 1: sensor_task  每 100ms 讀 ADC(GPIO4) → 丟進 Queue
 *   Core 0: display_task 從 Queue 取出 → 算移動平均 → 印出
 *   Core 0: monitor_task 每 5 秒印各任務的堆疊剩餘量
 *
 * 硬體（可選）：10k 電位器中腳接 GPIO4，兩端接 3V3 與 GND。
 *              沒接也能跑，只是讀到浮動雜訊。
 *
 * 驗證重點：
 *   1. xPortGetCoreID() 證明兩個任務真的在不同核心
 *   2. Queue 是跨核安全的
 *   3. uxTaskGetStackHighWaterMark 看堆疊夠不夠
 *   4. 把 DEMO_WATCHDOG 改成 1，看看看門狗怎麼咬你
 */
#include <stdio.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"

#define DEMO_WATCHDOG   0        /* 改成 1 會故意觸發 Task Watchdog */

/* ADC1_CHANNEL_3 == GPIO4（見第 7 章的通道對照表） */
#define ADC_CHAN        ADC_CHANNEL_3
#define ADC_ATTEN       ADC_ATTEN_DB_12   /* IDF < 5.2 請改成 ADC_ATTEN_DB_11 */

static const char *TAG = "dual";

typedef struct {
    int      raw;
    int      millivolt;
    int64_t  timestamp_us;
} sample_t;

static QueueHandle_t            s_queue;
static adc_oneshot_unit_handle_t s_adc1;
static adc_cali_handle_t         s_cali;
static TaskHandle_t              s_sensor_handle, s_display_handle;

static void adc_setup(void)
{
    adc_oneshot_unit_init_cfg_t unit = { .unit_id = ADC_UNIT_1 };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&unit, &s_adc1));

    adc_oneshot_chan_cfg_t chan = {
        .atten    = ADC_ATTEN,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(s_adc1, ADC_CHAN, &chan));

    /* ESP32-S3 使用曲線擬合校正法 */
    adc_cali_curve_fitting_config_t cali = {
        .unit_id  = ADC_UNIT_1,
        .atten    = ADC_ATTEN,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    if (adc_cali_create_scheme_curve_fitting(&cali, &s_cali) != ESP_OK) {
        ESP_LOGW(TAG, "ADC 校正不可用，mV 值會不準");
        s_cali = NULL;
    }
}

/* 跑在 Core 1 */
static void sensor_task(void *arg)
{
    ESP_LOGI(TAG, "sensor_task 跑在 Core %d", xPortGetCoreID());

    TickType_t last = xTaskGetTickCount();
    while (1) {
        /* 取 16 次平均降低雜訊（第 7 章的 ADC 建議） */
        int sum = 0;
        for (int i = 0; i < 16; i++) {
            int raw = 0;
            adc_oneshot_read(s_adc1, ADC_CHAN, &raw);
            sum += raw;
        }

        sample_t s = {
            .raw          = sum / 16,
            .millivolt    = 0,
            .timestamp_us = esp_timer_get_time(),
        };
        if (s_cali) adc_cali_raw_to_voltage(s_cali, s.raw, &s.millivolt);

        if (xQueueSend(s_queue, &s, 0) != pdTRUE) {
            ESP_LOGW(TAG, "Queue 滿了，丟棄一筆");
        }

        /* vTaskDelayUntil：嚴格 100ms 一次，不會因為運算耗時而漂移 */
        vTaskDelayUntil(&last, pdMS_TO_TICKS(100));
    }
}

/* 跑在 Core 0 */
static void display_task(void *arg)
{
    ESP_LOGI(TAG, "display_task 跑在 Core %d", xPortGetCoreID());

    #define WINDOW 8
    int  window[WINDOW] = {0};
    int  idx = 0, filled = 0;
    int  count = 0;

    while (1) {
        sample_t s;
        if (xQueueReceive(s_queue, &s, portMAX_DELAY) != pdTRUE) continue;

        window[idx] = s.millivolt;
        idx = (idx + 1) % WINDOW;
        if (filled < WINDOW) filled++;

        int sum = 0;
        for (int i = 0; i < filled; i++) sum += window[i];
        int avg = sum / filled;

        /* 每 10 筆印一次，避免 log 洗版拖慢系統（第 11 章第 10 點） */
        if (++count % 10 == 0) {
            int64_t latency = esp_timer_get_time() - s.timestamp_us;
            printf("raw=%4d  mV=%4d  移動平均=%4d mV  跨核延遲=%3" PRId64 " us\n",
                   s.raw, s.millivolt, avg, latency);
        }

#if DEMO_WATCHDOG
        /* 故意霸佔 CPU：Task Watchdog 大約 5 秒後會咬你 */
        if (count == 50) {
            printf("\n*** 故意進入無窮迴圈，等看門狗… ***\n");
            while (1) { }
        }
#endif
    }
}

static void monitor_task(void *arg)
{
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        printf("[堆疊] sensor 剩 %u bytes, display 剩 %u bytes, "
               "Queue 內有 %u 筆\n",
               (unsigned)(uxTaskGetStackHighWaterMark(s_sensor_handle) * sizeof(StackType_t)),
               (unsigned)(uxTaskGetStackHighWaterMark(s_display_handle) * sizeof(StackType_t)),
               (unsigned)uxQueueMessagesWaiting(s_queue));
        printf("        ↑ 小於 512 bytes 就該把堆疊調大了\n");
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "app_main 跑在 Core %d", xPortGetCoreID());

    adc_setup();
    s_queue = xQueueCreate(20, sizeof(sample_t));
    configASSERT(s_queue);

    /* 感測（會被 ADC 阻塞）放 Core 1，顯示放 Core 0 */
    xTaskCreatePinnedToCore(sensor_task,  "sensor",  3072, NULL, 5, &s_sensor_handle,  1);
    xTaskCreatePinnedToCore(display_task, "display", 3072, NULL, 4, &s_display_handle, 0);
    xTaskCreatePinnedToCore(monitor_task, "monitor", 3072, NULL, 1, NULL,              0);

    /* app_main 可以直接返回，上面的任務會繼續跑（第 4 章） */
}
