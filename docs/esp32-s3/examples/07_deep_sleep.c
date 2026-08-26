/*
 * 07_deep_sleep.c — Deep sleep、RTC 記憶體、多重喚醒來源
 *
 * 對應章節：09 低功耗與 ULP
 *
 * 硬體（可選）：按鍵一端接 GPIO5，另一端接 GND。
 *              ⚠️ 喚醒腳位必須在 GPIO0–21 之間（RTC 域）。
 *
 * 驗證重點：
 *   1. RTC_DATA_ATTR 的變數在 deep sleep 之後仍然保留
 *   2. 一般靜態變數會被歸零（因為 deep sleep 後是重新開機）
 *   3. esp_sleep_get_wakeup_cause() 告訴你是誰叫醒的
 *   4. 用電表量 active vs deep sleep 的電流差異
 *      （⚠️ 開發板上的 LED 和 USB 晶片會讓數字遠高於規格書的 7uA）
 */
#include <stdio.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_sleep.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/gpio.h"
#include "driver/rtc_io.h"

static const char *TAG = "sleep";

#define SLEEP_SECONDS   10
#define WAKE_GPIO       GPIO_NUM_5      /* 必須在 GPIO0–21 之間 */

/* ★ 放在 RTC 記憶體：deep sleep 之後仍然保留 */
RTC_DATA_ATTR static int     s_wake_count      = 0;
RTC_DATA_ATTR static int64_t s_total_awake_us  = 0;
RTC_DATA_ATTR static int     s_timer_wakes     = 0;
RTC_DATA_ATTR static int     s_button_wakes    = 0;

/* 一般靜態變數：每次開機都會被 .bss 初始化歸零 */
static int s_normal_var = 0;

static const char *wakeup_cause_text(esp_sleep_wakeup_cause_t c)
{
    switch (c) {
        case ESP_SLEEP_WAKEUP_TIMER:    return "計時器";
        case ESP_SLEEP_WAKEUP_EXT0:     return "EXT0（單一 GPIO）";
        case ESP_SLEEP_WAKEUP_EXT1:     return "EXT1（多個 GPIO）";
        case ESP_SLEEP_WAKEUP_TOUCHPAD: return "觸控";
        case ESP_SLEEP_WAKEUP_ULP:      return "ULP 協處理器";
        case ESP_SLEEP_WAKEUP_GPIO:     return "GPIO（light sleep）";
        case ESP_SLEEP_WAKEUP_UART:     return "UART（light sleep）";
        case ESP_SLEEP_WAKEUP_UNDEFINED:return "正常上電/重置（不是從睡眠醒來）";
        default:                        return "其他";
    }
}

void app_main(void)
{
    int64_t t_start = esp_timer_get_time();

    s_wake_count++;
    s_normal_var++;

    esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    if (cause == ESP_SLEEP_WAKEUP_TIMER)      s_timer_wakes++;
    else if (cause == ESP_SLEEP_WAKEUP_EXT1)  s_button_wakes++;

    printf("\n============================================\n");
    printf("  喚醒原因      : %s\n", wakeup_cause_text(cause));
    printf("  RTC 變數計數  : %d   ← 睡眠後保留 ★\n", s_wake_count);
    printf("  一般變數計數  : %d   ← 每次都是 1（被歸零）\n", s_normal_var);
    printf("  計時器喚醒    : %d 次\n", s_timer_wakes);
    printf("  按鍵喚醒      : %d 次\n", s_button_wakes);
    printf("  累計清醒時間  : %" PRId64 " ms\n", s_total_awake_us / 1000);
    printf("============================================\n");

    if (cause == ESP_SLEEP_WAKEUP_EXT1) {
        uint64_t mask = esp_sleep_get_ext1_wakeup_status();
        printf("  觸發的腳位遮罩: 0x%" PRIx64 "\n", mask);
    }

    /* --- 這裡放你真正的工作：讀感測器、上傳資料… --- */
    ESP_LOGI(TAG, "假裝在工作…");
    vTaskDelay(pdMS_TO_TICKS(2000));

    /* --- 設定喚醒條件（可以同時設多個）--- */
    ESP_ERROR_CHECK(esp_sleep_enable_timer_wakeup(
        (uint64_t)SLEEP_SECONDS * 1000000ULL));

    /* 按鍵接 GND，所以用 ANY_LOW（按下去是低電位） */
    ESP_ERROR_CHECK(rtc_gpio_pullup_en(WAKE_GPIO));
    ESP_ERROR_CHECK(rtc_gpio_pulldown_dis(WAKE_GPIO));
    /* 註：ESP-IDF v5.4 起新增了 esp_sleep_enable_ext1_wakeup_io()，
     *     舊的 esp_sleep_enable_ext1_wakeup() 仍可用但已標為 deprecated。
     *     編譯出現 deprecated 警告時，改用下面這行即可：
     *         esp_sleep_enable_ext1_wakeup_io(1ULL << WAKE_GPIO,
     *                                         ESP_EXT1_WAKEUP_ANY_LOW);
     */
    ESP_ERROR_CHECK(esp_sleep_enable_ext1_wakeup(
        1ULL << WAKE_GPIO, ESP_EXT1_WAKEUP_ANY_LOW));

    s_total_awake_us += esp_timer_get_time() - t_start;

    printf("\n進入 deep sleep %d 秒（或按 GPIO%d 的按鍵提前叫醒）\n\n",
           SLEEP_SECONDS, WAKE_GPIO);
    fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(50));   /* 讓 log 送完再睡 */

    esp_deep_sleep_start();
    /* ★ 這一行之後的程式碼永遠不會執行 */
}
