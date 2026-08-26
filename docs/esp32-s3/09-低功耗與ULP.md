# 09 · 低功耗與 ULP

> **這章要回答的問題**
> 1. 四種睡眠模式差在哪？我該用哪個？
> 2. 為什麼我照著做，量到的電流卻是規格書的 100 倍？
> 3. ULP 協處理器是什麼？什麼時候值得用？

**如果你的專案要用電池，這章決定它能撐一天還是撐一年。**

---

## 1. 電流消耗全景

| 狀態 | 晶片電流（規格書） | 說明 |
|---|---|---|
| **Active**（Wi-Fi 發射） | 240 ~ 350 mA（尖峰更高） | 最耗電 |
| **Active**（純運算 240MHz） | ~40 mA | |
| **Modem-sleep** | ~20 ~ 30 mA | 射頻關閉、CPU 還在 |
| **Light-sleep** | **~240 µA** | CPU 暫停，RAM 保留 |
| **Deep-sleep**（RTC 開） | **~7 µA** | 只剩 RTC 域 |
| **Deep-sleep**（RTC 關） | **~1 µA** | 幾乎全關 |

### ⚠️ 為什麼你量到的是 20 mA 而不是 7 µA

**規格書講的是「晶片」，你手上的是「開發板」。** 開發板上還有：

| 元件 | 耗電 |
|---|---|
| 電源 LED | **3 ~ 10 mA** ← 最大兇手 |
| USB 轉序列晶片（CP2102 / CH343） | 5 ~ 20 mA |
| LDO 穩壓器的靜態電流 | 幾 µA ~ 幾 mA（劣質的更多） |
| 上拉電阻、其他外接元件 | 依設計 |

**所以 DevKitC-1 在 deep sleep 實測通常是 10~25 mA，比規格書多三個數量級。**

**這不是你的程式壞掉。** 真的要做低功耗產品：
- 開發階段：接受這個數字，只比較「相對」改善
- 產品階段：**用模組自己設計電路板**（拿掉 LED 和 USB 晶片），或
- 折衷：把開發板上的電源 LED **用烙鐵拆掉**（最有效的單一改善）

量測工具：便宜的 USB 電流表看不到 µA。要看真實數字需要
Nordic PPK2、Otii Arc 之類的電流量測儀，或自己用精密電阻 + 示波器。

---

## 2. 四種睡眠模式

```
Active ──────────────────────────────────► 全速跑
   │
   ├─► Modem-sleep    射頻關 / CPU 開 / 一切都在
   │      喚醒：立即        用途：Wi-Fi 連線中的空檔（IDF 自動做）
   │
   ├─► Light-sleep    CPU 暫停 / RAM 保留 / 週邊時脈停
   │      喚醒：~1 ms，程式從原地繼續  用途：需要快速恢復
   │
   ├─► Deep-sleep     數位域斷電 / 只剩 RTC / RAM 內容消失
   │      喚醒：重新開機（跑 bootloader）  用途：長時間待機 ★最常用
   │
   └─► Hibernation    連 RTC 週邊都關，只剩計時器
          喚醒：重新開機       用途：極端省電
```

### 關鍵差異：醒來後從哪裡繼續

| | Light-sleep | Deep-sleep |
|---|---|---|
| 醒來後 | **從 `esp_light_sleep_start()` 的下一行繼續** | **從頭開機，重跑 `app_main()`** |
| RAM 內容 | 保留 | **消失**（除了 RTC RAM） |
| 恢復時間 | ~1 ms | ~200-300 ms（要跑 bootloader） |
| Wi-Fi 連線 | 可保持 | 斷掉，要重連（**很耗電**） |

🔍 **這個差異決定了設計方向**：
如果你每 5 秒要傳一次資料，deep sleep 反而更耗電——
因為每次醒來重連 Wi-Fi 要花 2~5 秒的高電流，比睡覺省的還多。
**間隔小於 30 秒用 light sleep，大於幾分鐘才用 deep sleep。**

---

## 3. Deep-sleep 實作

```c
#include "esp_sleep.h"
#include "esp_log.h"

RTC_DATA_ATTR static int s_boot_count = 0;   // ★ deep sleep 也保留

void app_main(void) {
    s_boot_count++;
    ESP_LOGI("SLEEP", "第 %d 次醒來", s_boot_count);

    // 查是什麼把我叫醒的
    switch (esp_sleep_get_wakeup_cause()) {
        case ESP_SLEEP_WAKEUP_TIMER:  ESP_LOGI("SLEEP", "計時器"); break;
        case ESP_SLEEP_WAKEUP_EXT0:   ESP_LOGI("SLEEP", "單一 GPIO"); break;
        case ESP_SLEEP_WAKEUP_EXT1:   ESP_LOGI("SLEEP", "多個 GPIO"); break;
        case ESP_SLEEP_WAKEUP_TOUCHPAD: ESP_LOGI("SLEEP", "觸控"); break;
        case ESP_SLEEP_WAKEUP_ULP:    ESP_LOGI("SLEEP", "ULP"); break;
        default:                      ESP_LOGI("SLEEP", "正常上電"); break;
    }

    do_the_work();                 // 讀感測器、傳資料…

    // 設定喚醒條件（可以同時設多個）
    esp_sleep_enable_timer_wakeup(60ULL * 1000000);          // 60 秒（單位 µs）
    esp_sleep_enable_ext1_wakeup(1ULL << GPIO_NUM_5,
                                 ESP_EXT1_WAKEUP_ANY_LOW);   // GPIO5 拉低也醒

    ESP_LOGI("SLEEP", "睡了");
    esp_deep_sleep_start();        // ★ 這行之後的程式永遠不會執行
}
```

### 喚醒來源一覽

| 來源 | API | 限制 |
|---|---|---|
| 計時器 | `esp_sleep_enable_timer_wakeup(us)` | 最常用 |
| 單一 GPIO | `esp_sleep_enable_ext0_wakeup(pin, level)` | **只能一隻**，需 RTC 週邊供電 |
| 多個 GPIO | `esp_sleep_enable_ext1_wakeup(mask, mode)` | **推薦**，最省電 |
| 觸控 | `esp_sleep_enable_touchpad_wakeup()` | GPIO1–14 |
| ULP | `esp_sleep_enable_ulp_wakeup()` | 見下一節 |
| UART | `esp_sleep_enable_uart_wakeup(n)` | 只有 light sleep |
| Wi-Fi / BLE | — | 只有 light sleep |

⚠️ **喚醒用的 GPIO 一定要在 GPIO0–21 之間**（RTC 域，見第 2 章）。

### Deep-sleep 前的檢查清單

```c
// ① 鎖住輸出腳位，避免睡眠中浮動（例如繼電器誤動作）
gpio_hold_en(GPIO_NUM_2);
gpio_deep_sleep_hold_en();

// ② 明確關掉不需要的電源域，榨出最後幾 µA
esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH,    ESP_PD_OPTION_OFF);
esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_SLOW_MEM,  ESP_PD_OPTION_OFF);
esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_FAST_MEM,  ESP_PD_OPTION_OFF);
// ⚠️ 如果你用了 RTC_DATA_ATTR 或 ULP，就不能關對應的記憶體域！

// ③ 睡前確保資料寫進 NVS
nvs_commit(handle);
```

---

## 4. Light-sleep 實作

```c
#include "esp_sleep.h"

void loop_with_light_sleep(void) {
    while (1) {
        do_quick_work();

        esp_sleep_enable_timer_wakeup(5 * 1000000);   // 5 秒
        esp_light_sleep_start();                      // 睡

        // ★ 醒來從這行繼續，所有變數都還在，Wi-Fi 連線也還在
        ESP_LOGI("TAG", "醒了，繼續");
    }
}
```

### 自動 Light-sleep（Power Management）

更聰明的做法：讓 IDF 自己決定什麼時候睡。

```c
#include "esp_pm.h"

esp_pm_config_t pm = {
    .max_freq_mhz       = 240,
    .min_freq_mhz       = 80,
    .light_sleep_enable = true,     // 系統閒置時自動進 light sleep
};
ESP_ERROR_CHECK(esp_pm_configure(&pm));
```
搭配 `menuconfig → Power Management → [*] Support for power management`。

需要暫時保證全速時，取得一個「鎖」：

```c
esp_pm_lock_handle_t lock;
esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "critical", &lock);

esp_pm_lock_acquire(lock);
time_critical_operation();      // 這段期間不會降頻也不會睡
esp_pm_lock_release(lock);
```

⚠️ **開了動態調頻之後，很多依賴固定時脈的東西會出問題**——
特別是自己寫的位元操作（bit-banging）驅動、精準的延遲。
用到這類程式碼的地方要拿 `ESP_PM_APB_FREQ_MAX` 鎖。

---

## 5. ULP 協處理器：睡覺時還能工作的小 CPU

ESP32-S3 有**兩個** ULP：

| | **ULP-FSM** | **ULP-RISC-V** |
|---|---|---|
| 架構 | 簡易狀態機 | 32-bit RISC-V |
| 程式語言 | 組合語言 | **C 語言** ★ |
| 速度 | 慢 | 較快（~17.5 MHz） |
| 建議 | 舊專案 | **新專案用這個** |

**共同點**：程式放在 **RTC SLOW 記憶體（8 KB）**，主 CPU 睡覺時它還在跑，
耗電是幾十 µA 等級。

### 典型應用場景

```
沒有 ULP：
   每 10 秒醒來 → 開機(200ms, 40mA) → 讀 ADC → 判斷 → 沒事 → 睡
   → 大部分時間浪費在「醒來只為了發現沒事」

有 ULP：
   ULP 每 100ms 讀一次 ADC（只花 µA）
   → 只有超過門檻時才叫醒主 CPU
   → 主 CPU 可能好幾小時都不用醒
```

適合：水位偵測、震動偵測、按鈕長按判斷、脈衝計數、簡易資料記錄。

### ULP-RISC-V 起手式

```
menuconfig → Component config → Ultra Low Power (ULP) Co-processor
   [*] Enable Ultra Low Power (ULP) Co-processor
       ULP Co-processor type → ULP RISC-V
       RTC slow memory reserved for coprocessor : 4096
```

專案結構：
```
your_project/
├── main/
│   ├── main.c
│   └── CMakeLists.txt
└── ulp/
    └── ulp_main.c        ← ULP 的程式（獨立編譯）
```

**共享變數**：ULP 和主 CPU 透過 RTC SLOW 記憶體共用變數，
主程式用 `ulp_` 前綴存取（由建置系統自動產生符號）：

```c
// ulp/ulp_main.c
#include "ulp_riscv_utils.h"
#include "ulp_riscv_adc_ulp_core.h"

int32_t threshold = 2000;   // 主 CPU 可以寫這個
int32_t last_value = 0;     // 主 CPU 可以讀這個

int main(void) {
    last_value = ulp_riscv_adc_read_channel(ADC_UNIT_1, 3);
    if (last_value > threshold) {
        ulp_riscv_wakeup_main_processor();   // 叫醒老大
    }
    return 0;    // 回傳後 ULP 進入睡眠，等下一個週期
}
```

```c
// main/main.c
extern uint32_t ulp_threshold;
extern uint32_t ulp_last_value;

ulp_threshold = 2000;
ulp_riscv_load_binary(ulp_main_bin_start,
                      ulp_main_bin_end - ulp_main_bin_start);
ulp_set_wakeup_period(0, 100 * 1000);        // ULP 每 100 ms 跑一次
ulp_riscv_run();
esp_sleep_enable_ulp_wakeup();
esp_deep_sleep_start();
```

⚠️ **ULP 的限制很多**：不能用 `printf`、不能動態配置記憶體、
只能存取 RTC 域的週邊（RTC GPIO、RTC I2C、ADC）、程式必須塞進幾 KB。
**先確認你真的需要它**——大部分專案調整睡眠週期就夠了。

📁 官方範例：`$IDF_PATH/examples/system/ulp/ulp_riscv/`

---

## 6. 電池續航估算

假設 2000 mAh 鋰電池、每 10 分鐘上傳一次資料：

```
每個週期：
  醒來 + 連 Wi-Fi + 上傳 :  3 秒 × 120 mA = 360 mA·s = 0.1 mAh
  deep sleep（實際板子）  : 597 秒 × 0.02 mA ≈ 0.0033 mAh
  ────────────────────────────────────────────
  每小時 6 個週期 ≈ 0.62 mAh/小時
  續航 ≈ 2000 / 0.62 ≈ 3200 小時 ≈ 134 天
```

**同樣的電池，如果不睡（一直 30 mA）：2000/30 ≈ 67 小時 ≈ 2.8 天。**
差 48 倍。

### 最有效的三個省電手段（按投報率排序）

1. **拉長上傳間隔** — 線性改善，最容易
2. **縮短連線時間** — 用靜態 IP 省掉 DHCP、快取 BSSID 和通道跳過掃描：
   ```c
   wc.sta.bssid_set = true;
   memcpy(wc.sta.bssid, saved_bssid, 6);
   wc.sta.channel = saved_channel;   // 省掉全通道掃描，可省 1~2 秒
   ```
3. **改用 ESP-NOW 或 BLE 取代 Wi-Fi** — 連線成本低一個數量級

---

## 動手驗證

1. **開機計數器**：用 `RTC_DATA_ATTR` 做一個「睡 10 秒醒一次並計數」的程式，
   確認變數真的保留（見 [`examples/07_deep_sleep.c`](examples/07_deep_sleep.c)）。
2. **按鈕喚醒**：接一個按鈕到 GPIO5，用 `ext1` 喚醒。確認 GPIO39 叫不醒（驗證第 2 章的規則）。
3. **量電流**：用萬用電表串在電源路徑上，比較 active / light sleep / deep sleep。
   （量不到 µA 沒關係，重點是看到「數量級」的差異。）
4. **拆 LED 實驗**（進階）：如果你有第二塊板子且不心疼，
   把電源 LED 拆掉再量一次 deep sleep 電流，你會嚇一跳。
5. **計算你的專案能撐多久**：套用上面的公式算一次。

---

📖 **對應官方文件**
- ESP-IDF Programming Guide → *API Reference → System → Sleep Modes* ← **必讀**
- ESP-IDF Programming Guide → *API Reference → System → Power Management*
- ESP-IDF Programming Guide → *API Guides → ULP Coprocessor (RISC-V)*
- 《ESP32-S3 Datasheet》第 4.7 節 Current Consumption

**下一章**：[10 安全性：eFuse 與加密](10-安全性eFuse與加密.md)
