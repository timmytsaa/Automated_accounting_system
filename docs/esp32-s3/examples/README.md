# 範例程式

這些是教材各章引用的完整範例。**每一支都是一個 ESP-IDF 專案的 `main/main.c`**。

## 怎麼用

```bash
. ~/esp/esp-idf/export.sh

idf.py create-project my_test
cd my_test
cp /path/to/docs/esp32-s3/examples/02_chip_info.c main/main.c

idf.py set-target esp32s3
idf.py -p /dev/ttyUSB0 flash monitor
```

## 環境

- **ESP-IDF v5.4 以上**（部分 API 在 v5.2 之前不同，程式內有註記）
- 目標晶片：`esp32s3`

## 清單

| 檔案 | 內容 | 額外需求 | 章節 |
|---|---|---|---|
| `01_rgb_led.c` | 板載 WS2812 全彩 LED 呼吸效果 | `led_strip` 元件 | [03](../03-開發環境與第一次燒錄.md) |
| `02_chip_info.c` | 印出晶片資訊、記憶體、float vs double 速度 | — | [01](../01-硬體與系統架構.md) |
| `03_nvs_boot_counter.c` | NVS 開機計數器 | — | [04](../04-開機流程與Flash佈局.md) |
| `04_memory_report.c` | 四種記憶體報表 + PSRAM 速度實測 | PSRAM（可選） | [05](../05-記憶體系統深入.md) |
| `05_dual_core_queue.c` | 雙核 + Queue + ADC + 看門狗示範 | 電位器接 GPIO4（可選） | [06](../06-FreeRTOS與雙核.md) |
| `06_wifi_sta.c` | Wi-Fi 連線，含斷線原因碼解讀 | Wi-Fi | [08](../08-Wi-Fi與BLE.md) |
| `07_deep_sleep.c` | Deep sleep + RTC 記憶體 + 多重喚醒源 | 按鍵接 GPIO5（可選） | [09](../09-低功耗與ULP.md) |

## 需要額外元件的範例

`01_rgb_led.c`：
```bash
idf.py add-dependency "espressif/led_strip^3.0.0"
```
