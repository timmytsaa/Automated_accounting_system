# 04 · 開機流程與 Flash 佈局

> **這章要回答的問題**
> 1. 從按下 RESET 到 `app_main()` 執行，中間到底發生了什麼？
> 2. Flash 裡面是怎麼切的？我的程式放在哪？
> 3. 開機 log 每一行是什麼意思？

**這章是「深度理解系統」的第一個核心。** 讀完你會有能力看著 log 判斷問題在哪一層。

---

## 1. 全景圖：五個階段

```
  上電 / RESET
      │
      ▼
┌─────────────────────────────────────────────────────────┐
│ 階段 1：ROM Bootloader（第一階段）                        │
│ 位置：晶片內部 384 KB ROM，出廠燒死，永遠改不掉             │
│ 做什麼：                                                 │
│   • 讀 strapping pin（GPIO0 / GPIO46）決定開機模式         │
│   • GPIO0=0 → 進「下載模式」，等 esptool ← 救命稻草        │
│   • GPIO0=1 → 從 Flash offset 0x0 讀第二階段 bootloader   │
│   • 用最基本的 SPI 設定把它載入 SRAM，驗證後跳過去          │
└──────────────────────┬──────────────────────────────────┘
                       ▼
┌─────────────────────────────────────────────────────────┐
│ 階段 2：第二階段 Bootloader                               │
│ 位置：Flash 0x0（⚠️ S3 是 0x0，不是 ESP32 的 0x1000）      │
│ 由 ESP-IDF 編出來，你可以改（bootloader components）        │
│ 做什麼：                                                 │
│   • 重新設定 SPI Flash 的速度 / 模式 / 大小（跑更快）        │
│   • 讀 0x8000 的「分區表」                                │
│   • 讀 otadata 分區，決定這次要跑 ota_0 還是 ota_1         │
│   • 驗證 app image（checksum / SHA256 / 簽章）            │
│   • 設定 MMU，把 app 的 Flash 位址映射到 CPU 位址空間       │
│   • 跳到 app 的進入點                                     │
└──────────────────────┬──────────────────────────────────┘
                       ▼
┌─────────────────────────────────────────────────────────┐
│ 階段 3：應用程式啟動（Core 0）                             │
│   call_start_cpu0()                                     │
│   • 設定 Cache、MMU                                      │
│   • 清空 .bss、複製 .data                                │
│   • 啟動 Core 1（call_start_cpu1）                       │
│   • 初始化堆積（heap）、PSRAM                             │
└──────────────────────┬──────────────────────────────────┘
                       ▼
┌─────────────────────────────────────────────────────────┐
│ 階段 4：系統初始化                                        │
│   跑過一連串用 ESP_SYSTEM_INIT_FN 註冊的初始化函式：         │
│   log、堆積、隨機數、eFuse、brownout 偵測、看門狗、         │
│   時脈、中斷、newlib、VFS、序列埠 console…                 │
└──────────────────────┬──────────────────────────────────┘
                       ▼
┌─────────────────────────────────────────────────────────┐
│ 階段 5：FreeRTOS 接手                                     │
│   • 啟動排程器（兩顆核心各一份）                            │
│   • 建立 main_task（預設優先權 1、堆疊 3584 bytes、Core 0） │
│   • main_task 呼叫 → app_main()  ← 你的程式從這裡開始      │
└─────────────────────────────────────────────────────────┘
```

### ⚠️ 一個很多人不知道的事實

**`app_main()` 是可以 `return` 的**，而且回傳後系統**不會停**。
`main_task` 會自我刪除，但 FreeRTOS 排程器、Wi-Fi、你建立的其他任務繼續跑。

```c
void app_main(void) {
    xTaskCreate(my_worker, "worker", 4096, NULL, 5, NULL);
    // 這裡 return 沒問題，worker 會繼續跑
}
```

這跟 Arduino 的 `loop()` 心智模型完全不同。**ESP-IDF 的世界裡沒有主迴圈，只有任務。**

---

## 2. 逐行拆解開機 log

把 `idf.py monitor` 看到的東西一行一行看懂：

```
ESP-ROM:esp32s3-20210327          ← ROM 版本（燒死的，不會變）
Build:Mar 27 2021
rst:0x1 (POWERON),boot:0x8 (SPI_FAST_FLASH_BOOT)
```
**`rst:` 是重置原因，`boot:` 是開機模式。這兩個是除錯的第一線索。**

| `rst:` 值 | 意思 |
|---|---|
| `0x1 (POWERON)` | 正常上電 |
| `0x3 (RTC_SW_SYS_RST)` | 軟體 `esp_restart()` |
| `0x5 (DSLEEP)` | **從 deep sleep 醒來** |
| `0x7/0x8 (TG0WDT/TG1WDT_SYS_RST)` | 看門狗超時 |
| `0xc (RTC_SW_CPU_RST)` | Panic 之後重啟 |
| `0xf (BROWNOUT)` | **電壓不足** |

| `boot:` 值 | 意思 |
|---|---|
| `0x8 (SPI_FAST_FLASH_BOOT)` | 正常從 Flash 開機 |
| `0x0 (DOWNLOAD…)` | 進入下載模式（GPIO0 被拉低了） |

```
SPIWP:0xee
mode:DIO, clock div:1
load:0x3fce3808,len:0x44c        ← 把 bootloader 的 .data 段載到 DRAM
load:0x403c9700,len:0xbd8        ← 把 .text 段載到 IRAM
load:0x403cc700,len:0x2a0c
entry 0x403c98d8                  ← 跳過去，第二階段開始
```
🔍 **注意位址**：`0x3fc…` 是 DRAM（資料），`0x403…` 是 IRAM（指令）。
第 5 章會給你完整的位址地圖，看到位址就能知道是哪一區。

```
I (25) boot: ESP-IDF v5.4 2nd stage bootloader
I (25) boot: Multicore bootloader
I (28) boot: chip revision: v0.2
I (32) boot.esp32s3: Boot SPI Speed : 80MHz
I (37) boot.esp32s3: SPI Mode       : DIO
I (41) boot.esp32s3: SPI Flash Size : 8MB   ← ⚠️ 跟實際不符就是 menuconfig 設錯
```
括號裡的 `(25)` 是**開機後經過的毫秒數**，可以拿來看哪一步花最久。

```
I (52) boot: Partition Table:
I (55) boot: ## Label            Usage          Type ST Offset   Length
I (63) boot:  0 nvs              WiFi data        01 02 00009000 00006000
I (70) boot:  1 phy_init         RF data          01 01 0000f000 00001000
I (78) boot:  2 factory          factory app      00 00 00010000 00100000
I (85) boot: End of partition table
```
**這就是你的 Flash 地圖**，下一節細講。

```
I (89) esp_image: segment 0: paddr=00010020 vaddr=3c020020 size=0b2a4h  ...map
I (…)  esp_image: segment 1: paddr=000212cc vaddr=3fc93a00 size=02d0ch  ...load
```
- `paddr` = Flash 上的實體位址，`vaddr` = CPU 看到的虛擬位址
- **`map`** = 用 MMU 映射，**不佔 SRAM**（程式碼、常數走這條）
- **`load`** = 真的複製進 SRAM，**吃掉 RAM**（.data、IRAM 函式走這條）

🔍 **這幾行直接告訴你「我的程式吃掉多少 SRAM」**——把所有 `load` 的 size 加起來就是。

```
I (…) boot: Loaded app from partition at offset 0x10000
I (…) cpu_start: Multicore app
I (…) cpu_start: Pro cpu start user code
I (…) cpu_start: chip revision: v0.2
I (…) heap_init: Initializing. RAM available for dynamic allocation:
I (…) heap_init: At 3FCA0000 len 00040000 (256 KiB): RAM     ← ★ 你真正能用的記憶體
I (…) heap_init: At 600FE100 len 00001EE8 (7 KiB): RTCRAM
I (…) cpu_start: Starting scheduler on PRO CPU.
I (…) cpu_start: Starting scheduler on APP CPU.
```
**`heap_init` 那幾行是每次開機都該掃一眼的**——記憶體不夠時第一個看它。

---

## 3. Flash 佈局

以 8 MB Flash + 預設分區表為例：

```
位址          內容                            大小
0x000000  ┌──────────────────────────────┐
          │ 第二階段 Bootloader            │  ~26 KB
0x008000  ├──────────────────────────────┤  ⚠️ S3 的 bootloader 在 0x0！
          │ 分區表 (Partition Table)      │  3 KB (0xC00)
0x009000  ├──────────────────────────────┤
          │ nvs（非揮發性鍵值儲存）         │  24 KB
          │  ‧ Wi-Fi SSID / 密碼           │
          │  ‧ 你自己存的設定值             │
0x00f000  ├──────────────────────────────┤
          │ phy_init（射頻校正資料）        │  4 KB
0x010000  ├──────────────────────────────┤
          │                              │
          │   factory / ota_0             │  1 MB ~ 數 MB
          │   ★ 你的應用程式在這裡          │
          │                              │
          ├──────────────────────────────┤
          │ （可選）ota_1                  │
          ├──────────────────────────────┤
          │ （可選）spiffs / littlefs /    │
          │        fatfs 檔案系統          │
0x800000  └──────────────────────────────┘
```

### 手動燒錄的位址（⚠️ S3 專屬）

```bash
esptool.py -p /dev/ttyUSB0 --chip esp32s3 write_flash \
  0x0     build/bootloader/bootloader.bin \
  0x8000  build/partition_table/partition-table.bin \
  0x10000 build/your_app.bin
```

⚠️ **ESP32 的 bootloader 在 `0x1000`，ESP32-S3 在 `0x0`。**
網路上大量教學是給第一代 ESP32 的，照抄會燒不起來。
（用 `idf.py flash` 就不用煩惱，它自己知道。）

---

## 4. 自訂分區表

預設的 1 MB app 分區很快會不夠用（加了 Wi-Fi + BLE + LVGL 就爆了）。

### 步驟

1. `idf.py menuconfig` → `Partition Table` → 選 `Custom partition table CSV`
2. 在專案根目錄建立 `partitions.csv`

**單一 app（沒有 OTA），8 MB Flash：**

```csv
# Name,     Type, SubType,  Offset,   Size,    Flags
nvs,        data, nvs,      0x9000,   0x6000,
phy_init,   data, phy,      0xf000,   0x1000,
factory,    app,  factory,  0x10000,  3M,
storage,    data, spiffs,   ,         4M,
```

**支援 OTA，8 MB Flash：**

```csv
# Name,     Type, SubType,  Offset,   Size,    Flags
nvs,        data, nvs,      0x9000,   0x4000,
otadata,    data, ota,      0xd000,   0x2000,
phy_init,   data, phy,      0xf000,   0x1000,
ota_0,      app,  ota_0,    0x10000,  3M,
ota_1,      app,  ota_1,    ,         3M,
storage,    data, spiffs,   ,         1M,
```

### 規則（違反就編譯失敗或執行時炸掉）

| 規則 | 說明 |
|---|---|
| app 分區必須對齊 **64 KB (0x10000)** | 因為 MMU 頁大小是 64 KB |
| data 分區對齊 4 KB | Flash 的抹除單位 |
| Offset 留空 = 接在前一個後面 | 建議只有第一個寫死 |
| 總和不能超過 Flash 大小 | menuconfig 的 Flash size 要設對 |
| **OTA 要兩個 app 分區，各放得下完整韌體** | 所以 OTA 的專案至少要 4MB Flash |

驗證你的分區表：

```bash
idf.py partition-table              # 顯示解析後的結果
python $IDF_PATH/components/partition_table/parttool.py \
    -p /dev/ttyUSB0 get_partition_info --partition-name=factory
```

---

## 5. NVS：存設定值的地方

NVS（Non-Volatile Storage）是一個**鍵值資料庫**，存在 `nvs` 分區。
Wi-Fi 的 SSID/密碼就是存在這。

```c
#include "nvs_flash.h"
#include "nvs.h"

void save_and_load(void) {
    // 初始化（app_main 開頭幾乎一定要做）
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
        err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());   // 版本不合就清掉重來
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    nvs_handle_t h;
    ESP_ERROR_CHECK(nvs_open("myapp", NVS_READWRITE, &h));

    // 寫
    ESP_ERROR_CHECK(nvs_set_i32(h, "boot_count", 42));
    ESP_ERROR_CHECK(nvs_set_str(h, "device_name", "客廳溫溼度計"));
    ESP_ERROR_CHECK(nvs_commit(h));           // ⚠️ 忘了 commit 就不會真的寫進去

    // 讀
    int32_t count = 0;
    err = nvs_get_i32(h, "boot_count", &count);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        count = 0;                            // 第一次開機，正常
    }
    nvs_close(h);
}
```

### NVS 三個要知道的重點

**① `idf.py flash` 不會清掉 NVS，`idf.py erase-flash` 會。**
所以「換了程式但 Wi-Fi 密碼還在」是正常的。要恢復出廠設定就用 `erase-flash`。

**② NVS 有寫入次數限制。** Flash 的抹除壽命大約 10 萬次。
NVS 有做磨損平均，但**不要在迴圈裡每秒 `nvs_set`**——幾天就會把 Flash 寫壞。
高頻資料請寫 RTC RAM 或 RAM，累積一段時間再落地。

**③ NVS 不是檔案系統。** 要存檔案（HTML、圖片、字型）用 SPIFFS / LittleFS / FATFS。

---

## 6. OTA：韌體空中更新

```
      ┌──────────┐          ┌──────────┐
      │  ota_0   │◄────────►│  ota_1   │
      │ (執行中)  │  下次開機 │ (新韌體)  │
      └──────────┘          └──────────┘
             ▲                    ▲
             └────────┬───────────┘
                 ┌────┴─────┐
                 │ otadata  │  ← bootloader 讀這裡決定跑哪個
                 └──────────┘
```

流程：
1. 目前跑在 `ota_0`
2. 下載新韌體寫進 `ota_1`（`esp_ota_begin` / `esp_ota_write` / `esp_ota_end`）
3. `esp_ota_set_boot_partition(ota_1)` → 更新 otadata
4. 重開 → bootloader 讀 otadata → 跑 `ota_1`

### 🛡️ 一定要開的保險：Rollback

沒開 rollback 的 OTA 是在玩火——推了一版連不上 Wi-Fi 的韌體，
裝在天花板上的裝置就永遠拿不回來了。

`menuconfig` → `Bootloader config` → `[*] Enable app rollback support`

開了之後，新韌體第一次開機是 **PENDING_VERIFY** 狀態。你必須主動說「我沒問題」：

```c
#include "esp_ota_ops.h"

void app_main(void) {
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(running, &state) == ESP_OK &&
        state == ESP_OTA_IMG_PENDING_VERIFY) {

        if (self_test_ok()) {                     // 例如：能連上 Wi-Fi + 打通伺服器
            esp_ota_mark_app_valid_cancel_rollback();
        } else {
            esp_ota_mark_app_invalid_rollback_and_reboot();  // 自動退回舊版
        }
    }
    // ...
}
```

**沒呼叫 `mark_app_valid` 就重開機的話，bootloader 會自動回滾到舊版本。**

---

## 動手驗證

1. **看懂自己的 log**：把你的開機 log 存下來，逐行對照上面的說明註解一遍。
2. **改分區表**：把 app 分區改成 2M，重新編譯燒錄，看 log 的分區表有沒有變。
3. **NVS 開機計數器**（經典練習）：

```c
// 每次開機 +1 並印出來。重燒程式後數字應該保留；
// 跑 idf.py erase-flash 之後應該歸零。
```
完整程式見 [`examples/03_nvs_boot_counter.c`](examples/03_nvs_boot_counter.c)。

4. **故意讓它進下載模式**：按住 BOOT 再按 RST，看 log 印什麼，
   跟正常開機的 `boot:` 值比對。

---

📖 **對應官方文件**
- ESP-IDF Programming Guide → *API Guides → Application Startup Flow* ← **這篇一定要讀**
- ESP-IDF Programming Guide → *API Guides → Bootloader*
- ESP-IDF Programming Guide → *API Guides → Partition Tables*
- ESP-IDF Programming Guide → *API Reference → System → Over The Air Updates (OTA)*

**下一章**：[05 記憶體系統深入](05-記憶體系統深入.md)
