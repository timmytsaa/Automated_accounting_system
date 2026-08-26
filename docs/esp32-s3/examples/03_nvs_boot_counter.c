/*
 * 03_nvs_boot_counter.c — NVS 開機計數器
 *
 * 對應章節：04 開機流程與 Flash 佈局
 *
 * 驗證重點：
 *   1. idf.py flash      → 數字「會」保留（NVS 分區沒被動到）
 *   2. idf.py erase-flash→ 數字「歸零」（整顆 Flash 被清掉）
 *   3. 忘記 nvs_commit() 就不會真的寫進去
 */
#include <stdio.h>
#include <string.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_random.h"

static const char *TAG       = "nvs_demo";
static const char *NAMESPACE = "demo";
static const char *KEY_COUNT = "boot_count";
static const char *KEY_NAME  = "dev_name";

static esp_err_t nvs_setup(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS 需要重建（版本不合或沒有空頁），清除中…");
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    return err;
}

static void print_nvs_stats(void)
{
    nvs_stats_t st;
    if (nvs_get_stats(NULL, &st) == ESP_OK) {
        ESP_LOGI(TAG, "NVS 使用量: %d / %d entries (可用 %d, namespace %d 個)",
                 (int)st.used_entries, (int)st.total_entries,
                 (int)st.free_entries, (int)st.namespace_count);
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_setup());

    nvs_handle_t h;
    ESP_ERROR_CHECK(nvs_open(NAMESPACE, NVS_READWRITE, &h));

    /* ---- 讀 ---- */
    int32_t count = 0;
    esp_err_t err = nvs_get_i32(h, KEY_COUNT, &count);
    switch (err) {
        case ESP_OK:
            ESP_LOGI(TAG, "讀到既有值：%" PRIi32, count);
            break;
        case ESP_ERR_NVS_NOT_FOUND:
            ESP_LOGW(TAG, "第一次執行，還沒有這個鍵（這是正常的）");
            break;
        default:
            ESP_LOGE(TAG, "讀取失敗：%s", esp_err_to_name(err));
            break;
    }

    /* ---- 寫 ---- */
    count++;
    ESP_ERROR_CHECK(nvs_set_i32(h, KEY_COUNT, count));

    char name[32] = {0};
    size_t len = sizeof(name);
    if (nvs_get_str(h, KEY_NAME, name, &len) != ESP_OK) {
        snprintf(name, sizeof(name), "esp32s3-%02x", (unsigned)(esp_random() & 0xFF));
        ESP_ERROR_CHECK(nvs_set_str(h, KEY_NAME, name));
        ESP_LOGI(TAG, "產生新的裝置名稱：%s", name);
    }

    /* ★ 沒有 commit，上面的 set 都不會真的落到 Flash */
    ESP_ERROR_CHECK(nvs_commit(h));
    nvs_close(h);

    printf("\n========================================\n");
    printf("  這是第 %" PRIi32 " 次開機\n", count);
    printf("  裝置名稱：%s\n", name);
    printf("========================================\n");
    printf("試試看：\n");
    printf("  1. 按 RST 重開      → 數字 +1\n");
    printf("  2. idf.py flash     → 數字仍然保留\n");
    printf("  3. idf.py erase-flash → 數字歸零，名稱也重新產生\n\n");

    print_nvs_stats();

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}
