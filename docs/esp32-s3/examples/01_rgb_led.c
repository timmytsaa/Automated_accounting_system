/*
 * 01_rgb_led.c — 板載 WS2812 全彩 LED
 *
 * 對應章節：03 開發環境與第一次燒錄
 *
 * 需要元件：idf.py add-dependency "espressif/led_strip^3.0.0"
 *
 * ⚠️ 腳位：DevKitC-1 v1.0 → GPIO48，v1.1 → GPIO38
 *          板子背面絲印看版本；不確定就兩個都試。
 *
 * ⚠️ led_strip 2.x 的設定欄位不同：
 *      2.x: .led_pixel_format = LED_PIXEL_FORMAT_GRB
 *      3.x: .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB
 */
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "led_strip.h"

static const char *TAG = "rgb";

#define LED_GPIO   38      /* ← v1.0 板改成 48 */
#define LED_COUNT  1

static led_strip_handle_t s_strip;

static void strip_init(void)
{
    led_strip_config_t strip_cfg = {
        .strip_gpio_num = LED_GPIO,
        .max_leds       = LED_COUNT,
        .led_model      = LED_MODEL_WS2812,
        .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB,
        .flags.invert_out = false,
    };
    led_strip_rmt_config_t rmt_cfg = {
        .clk_src        = RMT_CLK_SRC_DEFAULT,
        .resolution_hz  = 10 * 1000 * 1000,   /* 10 MHz → 0.1 us 解析度 */
        .mem_block_symbols = 64,
        .flags.with_dma = false,
    };
    ESP_ERROR_CHECK(led_strip_new_rmt_device(&strip_cfg, &rmt_cfg, &s_strip));
    ESP_ERROR_CHECK(led_strip_clear(s_strip));
    ESP_LOGI(TAG, "WS2812 初始化完成，GPIO%d", LED_GPIO);
}

/* HSV → RGB，方便做彩虹漸變。h:0-360, s/v:0-1 */
static void hsv_to_rgb(float h, float s, float v,
                       uint8_t *r, uint8_t *g, uint8_t *b)
{
    float c = v * s;
    float x = c * (1.0f - fabsf(fmodf(h / 60.0f, 2.0f) - 1.0f));
    float m = v - c;
    float rf, gf, bf;

    if      (h <  60) { rf = c; gf = x; bf = 0; }
    else if (h < 120) { rf = x; gf = c; bf = 0; }
    else if (h < 180) { rf = 0; gf = c; bf = x; }
    else if (h < 240) { rf = 0; gf = x; bf = c; }
    else if (h < 300) { rf = x; gf = 0; bf = c; }
    else              { rf = c; gf = 0; bf = x; }

    *r = (uint8_t)((rf + m) * 255);
    *g = (uint8_t)((gf + m) * 255);
    *b = (uint8_t)((bf + m) * 255);
}

void app_main(void)
{
    strip_init();

    float hue = 0.0f;
    while (1) {
        uint8_t r, g, b;
        /* ⚠️ 亮度只開到 0.15，滿亮很刺眼而且很耗電 */
        hsv_to_rgb(hue, 1.0f, 0.15f, &r, &g, &b);

        ESP_ERROR_CHECK(led_strip_set_pixel(s_strip, 0, r, g, b));
        ESP_ERROR_CHECK(led_strip_refresh(s_strip));   /* ★ 沒 refresh 不會亮 */

        hue += 2.0f;
        if (hue >= 360.0f) hue = 0.0f;

        vTaskDelay(pdMS_TO_TICKS(30));
    }
}
