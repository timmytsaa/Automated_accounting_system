# 08 · Wi-Fi 與 BLE

> **這章要回答的問題**
> 1. Wi-Fi 連線的程式為什麼要寫這麼多行？
> 2. 為什麼我家的 Wi-Fi 連不上？
> 3. BLE 該用哪個協定堆疊？跟 Wi-Fi 可以同時開嗎？

---

## 1. 先講最常見的三個誤會

### ❌ 誤會 1：「我家 Wi-Fi 很快，為什麼 ESP32 連不上？」

**ESP32-S3 只支援 2.4 GHz，不支援 5 GHz。**

很多路由器把 2.4G 和 5G 用同一個 SSID（band steering），
手機自動連 5G，ESP32 就是連不上。解法：
- 路由器把 2.4G 拆成獨立 SSID（例如 `MyWiFi_2G`）
- 或暫時關掉 5G 測試

### ❌ 誤會 2：「ESP32-S3 可以接藍牙耳機」

**不行。S3 只有 BLE 5.0，沒有 Bluetooth Classic**，
所以不支援 A2DP（音樂串流）、HFP（通話）、SPP（序列埠）。
要接藍牙喇叭得用第一代 ESP32。

### ❌ 誤會 3：「Wi-Fi 密碼有中文/特殊字元應該沒差」

SSID 有中文、emoji、或超過 32 bytes 都可能出問題。連不上時先換個純英數的 SSID 測試。

---

## 2. Wi-Fi 的架構

ESP-IDF 的 Wi-Fi 分成三層，**這是為什麼程式碼看起來很囉唆**：

```
   你的應用程式
        ↕ （事件迴圈 esp_event）
   ┌─────────────────────────────────────┐
   │ esp_netif  ── TCP/IP 協定堆疊(LwIP)  │  ← 管 IP、DHCP、DNS
   ├─────────────────────────────────────┤
   │ esp_wifi   ── Wi-Fi 驅動             │  ← 管掃描、連線、認證
   ├─────────────────────────────────────┤
   │ 射頻硬體 + Wi-Fi MAC（跑在 Core 0）   │
   └─────────────────────────────────────┘
```

**關鍵觀念：Wi-Fi 是非同步的。** 你不是「呼叫 connect() 然後等它回來」，
而是「叫它去連，然後在事件回呼裡處理結果」。

```
esp_wifi_start()
    → 事件 WIFI_EVENT_STA_START
        → 你呼叫 esp_wifi_connect()
            → 事件 WIFI_EVENT_STA_CONNECTED  （連上 AP，但還沒有 IP）
                → 事件 IP_EVENT_STA_GOT_IP   （★ 拿到 IP，這時才能開 socket）
            → 或 事件 WIFI_EVENT_STA_DISCONNECTED（失敗，要自己重試）
```

⚠️ **`STA_CONNECTED` 不代表可以用網路**，一定要等 `IP_EVENT_STA_GOT_IP`。
這是新手第一名的 bug。

---

## 3. 最小可用的 Wi-Fi STA 程式

```c
#include "nvs_flash.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "freertos/event_groups.h"

static const char *TAG = "wifi";
static EventGroupHandle_t s_wifi_events;
#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1
static int s_retry = 0;
#define MAX_RETRY 5

static void event_handler(void *arg, esp_event_base_t base,
                          int32_t id, void *data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();

    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *e = data;
        ESP_LOGW(TAG, "斷線，原因碼 %d", e->reason);   // ★ 這個 reason 很重要
        if (s_retry < MAX_RETRY) {
            esp_wifi_connect();
            s_retry++;
        } else {
            xEventGroupSetBits(s_wifi_events, WIFI_FAIL_BIT);
        }

    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = data;
        ESP_LOGI(TAG, "拿到 IP: " IPSTR, IP2STR(&e->ip_info.ip));
        s_retry = 0;
        xEventGroupSetBits(s_wifi_events, WIFI_CONNECTED_BIT);
    }
}

void wifi_init_sta(const char *ssid, const char *pass) {
    // ① NVS 一定要先初始化（Wi-Fi 的校正資料存在裡面）
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    s_wifi_events = xEventGroupCreate();

    // ② 網路介面 + 事件迴圈
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    // ③ Wi-Fi 驅動
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    // ④ 註冊事件
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &event_handler, NULL, NULL));

    // ⑤ 設定與啟動
    wifi_config_t wc = { 0 };
    strncpy((char *)wc.sta.ssid,     ssid, sizeof(wc.sta.ssid) - 1);
    strncpy((char *)wc.sta.password, pass, sizeof(wc.sta.password) - 1);
    wc.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());

    // ⑥ 等結果
    EventBits_t bits = xEventGroupWaitBits(
        s_wifi_events, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
        pdFALSE, pdFALSE, portMAX_DELAY);

    ESP_LOGI(TAG, bits & WIFI_CONNECTED_BIT ? "連線成功" : "連線失敗");
}
```

完整可編譯版本：[`examples/06_wifi_sta.c`](examples/06_wifi_sta.c)

---

## 4. 斷線原因碼對照表（除錯神器）

`wifi_event_sta_disconnected_t.reason` 直接告訴你為什麼連不上：

| 代碼 | 名稱 | 意思 | 怎麼修 |
|---|---|---|---|
| 2 | `AUTH_EXPIRE` | 認證逾時 | 訊號太弱、太遠 |
| **15** | **`4WAY_HANDSHAKE_TIMEOUT`** | **密碼錯** | 檢查密碼（最常見） |
| **201** | **`NO_AP_FOUND`** | **找不到 SSID** | 拼錯、5GHz、或太遠 |
| 202 | `AUTH_FAIL` | 認證失敗 | 密碼或加密方式不符 |
| 203 | `ASSOC_FAIL` | 關聯失敗 | AP 拒絕（MAC 過濾？連線數滿了？） |
| 204 | `HANDSHAKE_TIMEOUT` | 握手逾時 | 訊號差 |
| 8 | `ASSOC_LEAVE` | 主動斷線 | 你自己呼叫了 disconnect |

**看到 201 就先確認是不是 5GHz。看到 15 就是密碼打錯。** 不用瞎猜。

---

## 5. 省電模式

```c
esp_wifi_set_ps(WIFI_PS_MIN_MODEM);   // 預設，省電但延遲較高
esp_wifi_set_ps(WIFI_PS_NONE);        // 不省電，延遲最低（做即時控制時用）
esp_wifi_set_ps(WIFI_PS_MAX_MODEM);   // 最省電，延遲最高
```

| 模式 | 平均電流（概略） | 延遲 |
|---|---|---|
| `NONE` | ~100 mA | 最低 |
| `MIN_MODEM`（預設） | ~30 mA | 中 |
| `MAX_MODEM` | ~20 mA | 高（可能數百 ms） |

⚠️ **做 UDP 即時控制、遊戲手把、機器人時務必設 `WIFI_PS_NONE`**，
否則你會發現延遲高得莫名其妙。

還可以降發射功率省電（範圍 8~84，單位 0.25 dBm）：
```c
esp_wifi_set_max_tx_power(44);        // 11 dBm
```

---

## 6. Wi-Fi 常見問題

### 剛開 Wi-Fi 就重開機

```
Brownout detector was triggered
```
Wi-Fi 發射瞬間電流可衝到 400 mA 以上。解法見第 3 章的 Step 4。

### 記憶體不夠

Wi-Fi 協定堆疊本身就吃 50~100 KB。省的方法：

```
menuconfig → Component config → Wi-Fi
   Max number of WiFi static RX buffers    : 10 → 6
   Max number of WiFi dynamic RX buffers   : 32 → 16
   Type of WiFi TX buffers                 : Dynamic
   Max number of WiFi static TX buffers    : 16 → 8
```

### 連得上但很慢 / 常斷

- 訊號強度：`esp_wifi_sta_get_ap_info(&ap)` 看 `ap.rssi`
  （**> -60 dBm 很好，< -75 dBm 就不穩了**）
- 板載 PCB 天線旁邊不要有金屬、不要塞在鐵盒裡
- 通道壅塞：換到 1 / 6 / 11 其中一個
- 有 PSRAM 的板子把 Wi-Fi 緩衝區放 PSRAM 可以改善

### 要讓使用者自己設定 Wi-Fi？

不要把密碼寫死在程式裡。用 **Wi-Fi Provisioning**：
- `wifi_provisioning` 元件（支援 SoftAP 或 BLE 配網，官方 App 可用）
- 或自己做：開 AP 模式 → 跑一個網頁伺服器 → 使用者填表單 → 存 NVS

---

## 7. BLE：選 NimBLE 還是 Bluedroid

| | **NimBLE** | Bluedroid |
|---|---|---|
| 記憶體佔用 | **少約 40~60 KB** | 多 |
| 支援 | 只有 BLE | BLE（S3 上 Classic 無效） |
| ESP-IDF 建議 | **新專案首選** | 相容舊程式 |

```
menuconfig → Component config → Bluetooth
   [*] Bluetooth
       Host → NimBLE - BLE only
```

### BLE 的核心概念（先搞懂再看程式）

```
   Peripheral（周邊，通常是 ESP32）      Central（中央，通常是手機）
        │                                      │
        │ ── 廣播 Advertising ───────────────► │  「我在這裡，我叫 XXX」
        │ ◄────────────── 連線 Connect ─────── │
        │                                      │
   ┌────┴──────────────────────────┐          │
   │ GATT Server                    │          │
   │  Service（服務）0x181A 環境感測 │◄────────►│ 讀 / 寫 / 訂閱
   │   └ Characteristic（特徵值）    │          │
   │       0x2A6E 溫度  [讀][通知]   │          │
   │       0x2A6F 濕度  [讀]         │          │
   └───────────────────────────────┘          │
```

| 名詞 | 白話 |
|---|---|
| **Service** | 一組相關功能的集合（像資料夾） |
| **Characteristic** | 實際的資料項（像檔案），有值和權限 |
| **UUID** | 識別碼。16-bit 是標準的（0x2A6E=溫度），128-bit 是自訂的 |
| **Notify** | 資料變了主動推給手機（不用一直輪詢，**省電關鍵**） |
| **MTU** | 單次傳輸最大位元組。預設 23，可協商到 517 |

### BLE 5.0 帶來什麼

| 功能 | 好處 |
|---|---|
| **2M PHY** | 傳輸速率翻倍 |
| **Coded PHY** | 距離可達 4 倍（犧牲速率），適合戶外 |
| **Extended Advertising** | 廣播封包可以更大（>31 bytes） |

**起手式**：直接拿官方範例改，不要從零寫：
```bash
cp -r $IDF_PATH/examples/bluetooth/nimble/bleprph .
```

---

## 8. ESP-NOW：不用路由器的輕量通訊

如果只是「兩塊 ESP32 互傳資料」，**不要用 Wi-Fi + TCP，用 ESP-NOW**：

| | ESP-NOW | Wi-Fi + TCP |
|---|---|---|
| 需要路由器 | ❌ 不用 | ✅ 要 |
| 連線建立 | 不用連線，直接發 | 要握手 |
| 延遲 | **~1 ms** | 數十 ms |
| 單筆上限 | 250 bytes | 不限 |
| 距離 | 可達數百公尺（空曠） | 依路由器 |
| 省電 | **很適合電池裝置** | 耗電 |

```c
#include "esp_now.h"

static void on_recv(const esp_now_recv_info_t *info,
                    const uint8_t *data, int len) {
    ESP_LOGI("NOW", "收到 %d bytes: %.*s", len, len, data);
}

void espnow_init(void) {
    // 前置：要先 esp_wifi_init + esp_wifi_start（模式設 WIFI_MODE_STA）
    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_register_recv_cb(on_recv));

    esp_now_peer_info_t peer = {
        .peer_addr = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF},   // 廣播位址
        .channel   = 0,
        .encrypt   = false,
    };
    ESP_ERROR_CHECK(esp_now_add_peer(&peer));

    const char *msg = "hello";
    esp_now_send(peer.peer_addr, (const uint8_t *)msg, strlen(msg));
}
```

⚠️ **兩端的 Wi-Fi 通道必須一樣**。一端有連 AP 時，另一端要設成同一個通道。

---

## 9. Wi-Fi 與 BLE 共存

S3 只有**一組 2.4 GHz 射頻**，Wi-Fi 和 BLE 是**分時共用**的。

同時開的後果：
- 兩邊的吞吐量都會下降
- BLE 的連線間隔可能被拉長
- 記憶體吃掉 150 KB 以上

```
menuconfig → Component config → Wi-Fi → [*] Software controls WiFi/Bluetooth coexistence
```

**實務建議**：能不同時開就不要。常見做法是「用 BLE 配網 → 拿到 Wi-Fi 憑證 → 關掉 BLE」。

---

## 動手驗證

1. **連上你家 Wi-Fi**，印出 IP、RSSI、閘道器。
2. **故意打錯密碼**，看 `reason` 是不是 15。故意打錯 SSID，看是不是 201。
3. **量測 RSSI**：拿著板子走到房間各角落，記錄 RSSI 變化。
4. **HTTP 請求**：用 `esp_http_client` 抓一個網頁回來印出。
5. **BLE 廣播**：跑 `bleprph` 範例，用手機的 **nRF Connect** App 掃描並連線，
   讀寫特徵值。（nRF Connect 是 BLE 開發的必備工具）
6. **ESP-NOW**：如果你有兩塊 ESP32，做一個「按 A 板的按鈕，B 板的 LED 亮」。

---

📖 **對應官方文件**
- ESP-IDF Programming Guide → *API Guides → Wi-Fi Driver*（**斷線原因碼完整表在這**）
- ESP-IDF Programming Guide → *API Reference → Network → Wi-Fi / ESP-NOW*
- ESP-IDF Programming Guide → *API Guides → Bluetooth → NimBLE*
- `$IDF_PATH/examples/wifi/` 和 `examples/bluetooth/nimble/`

**下一章**：[09 低功耗與 ULP](09-低功耗與ULP.md)
