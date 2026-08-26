/*
 * 06_wifi_sta.c — Wi-Fi 連線（含斷線原因碼解讀）
 *
 * 對應章節：08 Wi-Fi 與 BLE
 *
 * ⚠️ 使用前把 WIFI_SSID / WIFI_PASS 改成你家的。
 * ⚠️ ESP32-S3 只支援 2.4GHz，連不上 5GHz 的 SSID。
 *
 * 實驗建議：
 *   1. 正常連線 → 看 IP、RSSI
 *   2. 故意打錯密碼 → reason 應該是 15 (4WAY_HANDSHAKE_TIMEOUT)
 *   3. 故意打錯 SSID → reason 應該是 201 (NO_AP_FOUND)
 */
#include <string.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "nvs_flash.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"

#define WIFI_SSID   "你的WiFi名稱"
#define WIFI_PASS   "你的WiFi密碼"
#define MAX_RETRY   5

static const char *TAG = "wifi_sta";

#define CONNECTED_BIT  BIT0
#define FAIL_BIT       BIT1

static EventGroupHandle_t s_events;
static int s_retry = 0;

/* 常見斷線原因碼，完整表在 esp_wifi_types.h 的 wifi_err_reason_t */
static const char *reason_text(int r)
{
    switch (r) {
        case 1:   return "UNSPECIFIED";
        case 2:   return "AUTH_EXPIRE — 認證逾時，訊號可能太弱";
        case 8:   return "ASSOC_LEAVE — 主動斷線";
        case 15:  return "4WAY_HANDSHAKE_TIMEOUT — ★ 密碼錯誤";
        case 201: return "NO_AP_FOUND — ★ 找不到 SSID（拼錯？5GHz？太遠？）";
        case 202: return "AUTH_FAIL — 認證失敗";
        case 203: return "ASSOC_FAIL — AP 拒絕關聯";
        case 204: return "HANDSHAKE_TIMEOUT — 握手逾時";
        case 205: return "CONNECTION_FAIL";
        default:  return "（查 esp_wifi_types.h 的 wifi_err_reason_t）";
    }
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT) {
        switch (id) {
        case WIFI_EVENT_STA_START:
            ESP_LOGI(TAG, "驅動啟動，開始連線…");
            esp_wifi_connect();
            break;

        case WIFI_EVENT_STA_CONNECTED: {
            wifi_event_sta_connected_t *e = data;
            ESP_LOGI(TAG, "已連上 AP「%.*s」channel=%d（還沒拿到 IP）",
                     e->ssid_len, e->ssid, e->channel);
            break;
        }

        case WIFI_EVENT_STA_DISCONNECTED: {
            wifi_event_sta_disconnected_t *e = data;
            ESP_LOGW(TAG, "斷線 reason=%d : %s", e->reason, reason_text(e->reason));
            if (s_retry < MAX_RETRY) {
                s_retry++;
                ESP_LOGI(TAG, "重試 %d/%d…", s_retry, MAX_RETRY);
                esp_wifi_connect();
            } else {
                xEventGroupSetBits(s_events, FAIL_BIT);
            }
            break;
        }
        default: break;
        }

    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = data;
        ESP_LOGI(TAG, "★ 拿到 IP: " IPSTR, IP2STR(&e->ip_info.ip));
        ESP_LOGI(TAG, "  遮罩    : " IPSTR, IP2STR(&e->ip_info.netmask));
        ESP_LOGI(TAG, "  閘道器  : " IPSTR, IP2STR(&e->ip_info.gw));
        s_retry = 0;
        xEventGroupSetBits(s_events, CONNECTED_BIT);
    }
}

static void wifi_init_sta(void)
{
    s_events = xEventGroupCreate();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &on_event, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &on_event, NULL, NULL));

    wifi_config_t wc = { 0 };
    strncpy((char *)wc.sta.ssid,     WIFI_SSID, sizeof(wc.sta.ssid) - 1);
    strncpy((char *)wc.sta.password, WIFI_PASS, sizeof(wc.sta.password) - 1);
    wc.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "等待連線結果…");
    EventBits_t bits = xEventGroupWaitBits(
        s_events, CONNECTED_BIT | FAIL_BIT, pdFALSE, pdFALSE, portMAX_DELAY);

    if (bits & CONNECTED_BIT) {
        ESP_LOGI(TAG, "=== 連線成功 ===");
    } else {
        ESP_LOGE(TAG, "=== 連線失敗，重試 %d 次後放棄 ===", MAX_RETRY);
        ESP_LOGE(TAG, "檢查清單：");
        ESP_LOGE(TAG, "  1. SSID 是 2.4GHz 嗎？（S3 不支援 5GHz）");
        ESP_LOGE(TAG, "  2. 密碼對嗎？（reason=15 就是密碼錯）");
        ESP_LOGE(TAG, "  3. 距離會不會太遠？");
    }
}

static void status_task(void *arg)
{
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(10000));
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            const char *quality = ap.rssi > -60 ? "很好"
                                : ap.rssi > -70 ? "還可以"
                                : ap.rssi > -80 ? "偏弱" : "太弱，會不穩";
            ESP_LOGI(TAG, "SSID=%s ch=%d RSSI=%d dBm (%s) free_heap=%" PRIu32,
                     ap.ssid, ap.primary, ap.rssi, quality, esp_get_free_heap_size());
        } else {
            ESP_LOGW(TAG, "目前沒有連線");
        }
    }
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();     /* Wi-Fi 需要 NVS 存校正資料 */
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    wifi_init_sta();
    xTaskCreate(status_task, "status", 3072, NULL, 3, NULL);
}
