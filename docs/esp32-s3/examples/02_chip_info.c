/*
 * 02_chip_info.c — 讓晶片自我介紹
 *
 * 對應章節：01 硬體與系統架構
 *
 * 驗證重點：
 *   1. 核心數、晶片版本、Flash / PSRAM 容量
 *   2. 內部 SRAM 實際可用量（不是規格書的 512KB）
 *   3. float 有硬體 FPU、double 是軟體模擬 → 速度差一個數量級
 */
#include <stdio.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_idf_version.h"
#if CONFIG_SPIRAM
#include "esp_psram.h"
#endif

static void print_chip(void)
{
    esp_chip_info_t info;
    esp_chip_info(&info);

    printf("\n===== 晶片資訊 =====\n");
    printf("型號        : %s\n",
           info.model == CHIP_ESP32S3 ? "ESP32-S3" : "非 ESP32-S3(?)");
    printf("核心數      : %d\n", info.cores);
    printf("晶片版本    : v%d.%d\n", info.revision / 100, info.revision % 100);
    printf("ESP-IDF     : %s\n", esp_get_idf_version());
    printf("功能        : %s%s%s\n",
           (info.features & CHIP_FEATURE_WIFI_BGN)  ? "Wi-Fi " : "",
           (info.features & CHIP_FEATURE_BLE)       ? "BLE "   : "",
           (info.features & CHIP_FEATURE_BT)        ? "BT-Classic " : "(無藍牙Classic) ");

    uint32_t flash_size = 0;
    if (esp_flash_get_size(NULL, &flash_size) == ESP_OK) {
        printf("Flash       : %" PRIu32 " MB (%s)\n", flash_size / (1024 * 1024),
               (info.features & CHIP_FEATURE_EMB_FLASH) ? "模組內建" : "外接");
    }

#if CONFIG_SPIRAM
    printf("PSRAM       : %u KB\n", (unsigned)(esp_psram_get_size() / 1024));
#else
    printf("PSRAM       : 未啟用（menuconfig → ESP PSRAM）\n");
#endif
}

static void print_memory(void)
{
    printf("\n===== 記憶體 =====\n");
    printf("內部 SRAM 可用 : %zu bytes (%zu KB)\n",
           heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
    printf("  └ 最大連續塊 : %zu bytes\n",
           heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    printf("DMA 可用       : %zu bytes\n",
           heap_caps_get_free_size(MALLOC_CAP_DMA));
    printf("PSRAM 可用     : %zu bytes\n",
           heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    printf("開機至今最低點 : %" PRIu32 " bytes\n",
           esp_get_minimum_free_heap_size());
    printf("\n※ 512KB 扣掉 Cache、程式碼、協定堆疊之後，剩這些才是你的。\n");
}

/* volatile 防止編譯器把整個迴圈最佳化掉 */
static void benchmark_float_vs_double(void)
{
    const int N = 200000;
    printf("\n===== float vs double（各 %d 次乘加）=====\n", N);

    volatile float f = 1.0f;
    int64_t t0 = esp_timer_get_time();
    for (int i = 0; i < N; i++) f = f * 1.000001f + 0.5f;
    int64_t t1 = esp_timer_get_time();

    volatile double d = 1.0;
    for (int i = 0; i < N; i++) d = d * 1.000001 + 0.5;
    int64_t t2 = esp_timer_get_time();

    int64_t tf = t1 - t0;
    int64_t td = t2 - t1;
    printf("float  : %8" PRId64 " us  (硬體 FPU)\n", tf);
    printf("double : %8" PRId64 " us  (軟體模擬)\n", td);
    if (tf > 0) printf("→ double 慢了 %.1f 倍。寫感測器運算請一律用 float + sinf/sqrtf\n",
                       (double)td / (double)tf);
}

void app_main(void)
{
    print_chip();
    print_memory();
    benchmark_float_vs_double();

    printf("\n完成。10 秒後印一次記憶體看有沒有洩漏…\n");
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(10000));
        printf("[監控] free heap = %" PRIu32 " bytes\n", esp_get_free_heap_size());
    }
}
