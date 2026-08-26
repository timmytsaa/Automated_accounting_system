/*
 * 04_memory_report.c — 記憶體報表與 PSRAM 速度實測
 *
 * 對應章節：05 記憶體系統深入
 *
 * 驗證重點：
 *   1. 內部 SRAM / PSRAM / DMA / RTC 各剩多少
 *   2. 「總剩餘量」與「最大連續塊」的差別（碎片化）
 *   3. PSRAM 實測比內部 SRAM 慢幾倍
 *   4. 各種 ATTR 把變數放到哪一區（看位址就知道）
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_attr.h"
#include "esp_system.h"

static const char *TAG = "mem";

/* 用不同的屬性標記，觀察它們的位址落在哪一區 */
static DRAM_ATTR      int  s_in_dram      = 1;
static RTC_DATA_ATTR  int  s_in_rtc       = 2;
static const char           s_in_flash[]  = "我在 Flash 的 .rodata";

static void IRAM_ATTR func_in_iram(void) { __asm__ __volatile__("nop"); }
static void           func_in_flash(void) { __asm__ __volatile__("nop"); }

static const char *region_of(const void *p)
{
    uintptr_t a = (uintptr_t)p;
    if (a >= 0x3C000000 && a <= 0x3DFFFFFF) return "外部記憶體(資料) Flash常數/PSRAM";
    if (a >= 0x3FC88000 && a <= 0x3FCFFFFF) return "內部 SRAM (DRAM)";
    if (a >= 0x40000000 && a <= 0x4005FFFF) return "內部 ROM";
    if (a >= 0x40370000 && a <= 0x403DFFFF) return "內部 SRAM (IRAM)";
    if (a >= 0x42000000 && a <= 0x43FFFFFF) return "外部記憶體(指令) Flash程式碼";
    if (a >= 0x50000000 && a <= 0x50001FFF) return "RTC SLOW RAM";
    if (a >= 0x600FE000 && a <= 0x600FFFFF) return "RTC FAST RAM";
    return "未知";
}

static void report_regions(void)
{
    printf("\n===== 變數/函式落在哪一區 =====\n");
    #define SHOW(p) printf("  %-22s %p  %s\n", #p, (const void *)(p), region_of((const void *)(p)))
    SHOW(&s_in_dram);
    SHOW(&s_in_rtc);
    SHOW(s_in_flash);
    SHOW(func_in_iram);
    SHOW(func_in_flash);
    #undef SHOW
}

static void report_heap(void)
{
    struct { const char *name; uint32_t caps; } regions[] = {
        { "內部 SRAM (INTERNAL)", MALLOC_CAP_INTERNAL },
        { "PSRAM    (SPIRAM)  ", MALLOC_CAP_SPIRAM   },
        { "DMA 可用            ", MALLOC_CAP_DMA      },
        { "RTC RAM             ", MALLOC_CAP_RTCRAM   },
        { "預設 (malloc 用)    ", MALLOC_CAP_DEFAULT  },
    };

    printf("\n===== 堆積狀態 =====\n");
    printf("%-22s %12s %12s\n", "區域", "總剩餘", "最大連續塊");
    for (size_t i = 0; i < sizeof(regions) / sizeof(regions[0]); i++) {
        printf("%-22s %12zu %12zu\n", regions[i].name,
               heap_caps_get_free_size(regions[i].caps),
               heap_caps_get_largest_free_block(regions[i].caps));
    }
    printf("\n※ 「總剩餘」很大但「最大連續塊」很小 = 碎片化，\n");
    printf("   這時候大的 malloc 會失敗，即使總量看起來夠。\n");
}

/* 對一塊記憶體做順序寫入 + 讀取，回傳耗時（微秒） */
static int64_t bench_block(uint8_t *buf, size_t size)
{
    int64_t t0 = esp_timer_get_time();
    memset(buf, 0xA5, size);
    volatile uint32_t sum = 0;
    for (size_t i = 0; i < size; i += 4) sum += *(volatile uint32_t *)(buf + i);
    (void)sum;
    return esp_timer_get_time() - t0;
}

static void bench_psram_vs_sram(void)
{
    const size_t SIZE = 64 * 1024;   /* 64 KB，內部 SRAM 放得下 */

    uint8_t *internal = heap_caps_malloc(SIZE, MALLOC_CAP_INTERNAL);
    uint8_t *psram    = heap_caps_malloc(SIZE, MALLOC_CAP_SPIRAM);

    printf("\n===== 速度實測（%u KB 寫入 + 讀取）=====\n", (unsigned)(SIZE / 1024));

    if (!internal) {
        ESP_LOGE(TAG, "內部 SRAM 配置失敗");
    } else {
        int64_t t = bench_block(internal, SIZE);
        printf("內部 SRAM : %6" PRId64 " us  (%.1f MB/s)\n",
               t, (double)SIZE / t);
    }

    if (!psram) {
        printf("PSRAM     : 無法配置（未啟用 PSRAM，或容量不足）\n");
        printf("            → menuconfig → Component config → ESP PSRAM\n");
    } else {
        int64_t t = bench_block(psram, SIZE);
        printf("PSRAM     : %6" PRId64 " us  (%.1f MB/s)\n",
               t, (double)SIZE / t);
        if (internal) {
            int64_t ti = bench_block(internal, SIZE);
            if (ti > 0) printf("→ PSRAM 慢了約 %.1f 倍\n", (double)t / (double)ti);
        }
    }

    free(internal);
    free(psram);
}

void app_main(void)
{
    report_regions();
    report_heap();
    bench_psram_vs_sram();

    printf("\n===== 開始監控（每 5 秒）=====\n");
    printf("提示：把下面 leak_demo 的註解拿掉，可以看到記憶體洩漏長什麼樣。\n\n");

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        printf("free=%9" PRIu32 "  最低水位=%9" PRIu32 "\n",
               esp_get_free_heap_size(), esp_get_minimum_free_heap_size());

        /* --- 洩漏示範：拿掉註解就會看到 free 一路下降直到當機 ---
        void *leak = malloc(4096);
        (void)leak;
        */
    }
}
