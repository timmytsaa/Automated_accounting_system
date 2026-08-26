# 06 · FreeRTOS 與雙核

> **這章要回答的問題**
> 1. 為什麼 ESP-IDF 不像 Arduino 有一個 `loop()`？
> 2. 兩顆核心怎麼分工？我該把任務放哪一顆？
> 3. 為什麼我的程式跑一跑就被「看門狗」重開機？

**這章是「深度理解系統」的第三個核心。** 搞懂了，你才算會寫 ESP32 程式。

---

## 1. 心智模型的轉換

**Arduino 的世界**：一個 `loop()` 從頭跑到尾，一直重複。要同時做兩件事？
用 `millis()` 自己排時間，寫成狀態機。

**ESP-IDF 的世界**：**沒有主迴圈。有的是一堆任務（task），排程器決定誰跑。**

```
      時間 ──────────────────────────────────────────►
Core 0  │主任務│ Wi-Fi │ IDLE │主任務│ Wi-Fi  │  IDLE   │
Core 1  │ 感測器 │ IDLE  │ 顯示 │ IDLE │ 感測器 │  顯示   │
```

每個任務都可以寫成「無窮迴圈 + 阻塞等待」，**不需要**自己算時間：

```c
void sensor_task(void *arg) {
    while (1) {
        float t = read_temperature();
        xQueueSend(queue, &t, 0);
        vTaskDelay(pdMS_TO_TICKS(1000));   // ★ 這一秒 CPU 讓給別人用
    }
}

void app_main(void) {
    xTaskCreate(sensor_task, "sensor", 4096, NULL, 5, NULL);
    // app_main 可以直接結束，sensor_task 會繼續跑
}
```

⚠️ **關鍵差異**：`vTaskDelay()` 是**讓出 CPU**，`delay()`/忙等迴圈是**霸佔 CPU**。
這個差別就是「看門狗會不會咬你」的分界線。

---

## 2. 任務的基本操作

```c
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// 不指定核心（排程器自己安排，可在兩核之間遷移）
xTaskCreate(fn, "name", 4096, param, 5, &handle);

// 指定核心
xTaskCreatePinnedToCore(fn, "name", 4096, param, 5, &handle, 0);   // 綁 Core 0
xTaskCreatePinnedToCore(fn, "name", 4096, param, 5, &handle, 1);   // 綁 Core 1
xTaskCreatePinnedToCore(fn, "name", 4096, param, 5, &handle, tskNO_AFFINITY);
```

| 參數 | 說明 |
|---|---|
| 堆疊大小 | **bytes**（不是 words，這點跟原版 FreeRTOS 不同） |
| 優先權 | 0（最低，Idle 任務）～ 24（最高）。一般任務用 **1～10** |
| 核心 | `0` / `1` / `tskNO_AFFINITY` |

### 優先權怎麼給

| 優先權 | 給誰 |
|---|---|
| 0 | Idle 任務（系統的） |
| 1 | `main_task`、不急的背景工作 |
| **2–5** | **一般應用任務（大部分用這個）** |
| 5–10 | 需要即時回應的（馬達控制、通訊協定） |
| 18–23 | Wi-Fi / BLE 的內部任務（**不要跟它們搶**） |
| 24 | 系統保留 |

⚠️ **高優先權任務如果不阻塞，低優先權任務永遠跑不到。**
這叫「饑餓」（starvation），是新手第一名的 bug。

### 常用 API

```c
vTaskDelay(pdMS_TO_TICKS(100));        // 延遲 100 ms（會讓出 CPU）
vTaskDelete(NULL);                     // 刪除自己
vTaskSuspend(handle) / vTaskResume(handle);
uxTaskGetStackHighWaterMark(NULL);     // 堆疊剩多少（第 5 章）
xTaskGetTickCount();                   // 目前 tick 數

// 精準週期（不會因為工作耗時而漂移）★推薦
TickType_t last = xTaskGetTickCount();
while (1) {
    do_work();
    vTaskDelayUntil(&last, pdMS_TO_TICKS(100));   // 嚴格每 100ms 一次
}
```

### ⚠️ Tick 的解析度

預設 **`CONFIG_FREERTOS_HZ = 100`**，也就是**一個 tick = 10 ms**。
所以 `vTaskDelay(pdMS_TO_TICKS(1))` 實際上會睡 10 ms！

要更細的解析度：
- `menuconfig → Component config → FreeRTOS → Kernel → Tick rate` 調成 1000（1ms）
  → 代價是排程開銷變大、耗電增加
- 微秒級延遲用 `esp_rom_delay_us(50)`（**忙等，不讓出 CPU，只能用在極短時間**）
- 精準的週期事件用 **`esp_timer`**（見下面第 7 節）

---

## 3. 雙核分工

ESP-IDF 預設的配置：

| | Core 0 (PRO_CPU) | Core 1 (APP_CPU) |
|---|---|---|
| 預設跑什麼 | **Wi-Fi / BLE 協定堆疊**、`main_task` | 比較空 |
| 建議放什麼 | 通訊相關 | **你的運算密集任務** |

### 實務建議

```c
void app_main(void) {
    // 通訊相關留在 Core 0（跟 Wi-Fi 待一起，共用資料不用跨核）
    xTaskCreatePinnedToCore(mqtt_task,    "mqtt",   6144, NULL, 5, NULL, 0);

    // 吃 CPU 的丟 Core 1，不會卡到 Wi-Fi
    xTaskCreatePinnedToCore(dsp_task,     "dsp",    8192, NULL, 6, NULL, 1);
    xTaskCreatePinnedToCore(display_task, "disp",   4096, NULL, 4, NULL, 1);
}
```

⚠️ **不綁核心（`tskNO_AFFINITY`）看起來比較彈性，但要小心**：
任務可能在兩核之間遷移，導致 Cache 失效、時序抖動。
**對時間敏感的任務請綁定核心。**

🔍 **一個容易忽略的事實**：ESP-IDF 的 FreeRTOS 是 **SMP（對稱多處理）版本**，
跟原版單核 FreeRTOS 不完全一樣。上網找的 FreeRTOS 教學，
講到「臨界區」「排程」的部分要注意這個差異。

---

## 4. 任務之間怎麼溝通

⚠️ **絕對不要用「全域變數 + 沒有保護」在任務之間傳資料。**
雙核之下，兩顆 CPU 真的會同時執行，race condition 不是理論問題。

### ① Queue（佇列）— 最常用

```c
QueueHandle_t q = xQueueCreate(10, sizeof(sensor_data_t));

// 生產者
sensor_data_t d = { .temp = 25.3f, .hum = 60.1f };
xQueueSend(q, &d, pdMS_TO_TICKS(100));      // 滿了最多等 100ms

// 消費者（阻塞等待，不吃 CPU）
sensor_data_t r;
if (xQueueReceive(q, &r, portMAX_DELAY) == pdTRUE) {
    printf("溫度 %.1f\n", r.temp);
}
```
Queue **複製資料**（不是傳指標），所以天生執行緒安全。
資料很大時傳指標，但要小心誰負責釋放。

### ② Mutex（互斥鎖）— 保護共享資源

```c
SemaphoreHandle_t mux = xSemaphoreCreateMutex();

if (xSemaphoreTake(mux, portMAX_DELAY) == pdTRUE) {
    shared_resource++;          // 臨界區
    xSemaphoreGive(mux);
}
```
⚠️ **在 ISR 裡不能用 Mutex**（它有優先權繼承機制，會阻塞）。ISR 用 Semaphore。

### ③ Binary Semaphore — ISR 通知任務

```c
SemaphoreHandle_t sem = xSemaphoreCreateBinary();

void IRAM_ATTR gpio_isr(void *arg) {
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(sem, &woken);
    if (woken) portYIELD_FROM_ISR();     // ★ 別漏掉，否則要等下一個 tick
}

void worker(void *arg) {
    while (1) {
        xSemaphoreTake(sem, portMAX_DELAY);   // 被 ISR 叫醒才動
        handle_button_press();
    }
}
```

### ④ Task Notification — 最快的選擇

比 Queue 和 Semaphore 快很多（不用配置額外物件），適合「一對一」通知：

```c
// ISR 或別的任務
xTaskNotifyGive(target_handle);

// 目標任務
ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
```

### ⑤ Event Group — 等待多個條件

```c
EventGroupHandle_t eg = xEventGroupCreate();
#define WIFI_OK  BIT0
#define TIME_OK  BIT1

xEventGroupSetBits(eg, WIFI_OK);
xEventGroupWaitBits(eg, WIFI_OK | TIME_OK, pdFALSE, pdTRUE, portMAX_DELAY);
//                                                    ^^^^^^ 兩個都要
```
ESP-IDF 的 Wi-Fi 範例大量使用這個模式。

### 選擇指南

| 需求 | 用什麼 |
|---|---|
| 傳資料 | **Queue** |
| 保護共享變數 | **Mutex** |
| ISR 通知任務 | **Semaphore 或 Task Notification** |
| 等多個條件 | **Event Group** |
| 高速位元組串流（音訊、UART） | **Ring Buffer / Stream Buffer** |

### ⑥ 臨界區（真的很短的保護）

```c
static portMUX_TYPE my_mux = portMUX_INITIALIZER_UNLOCKED;

taskENTER_CRITICAL(&my_mux);
counter++;                       // ⚠️ 這裡面要極短，不能呼叫任何會阻塞的東西
taskEXIT_CRITICAL(&my_mux);

// ISR 版本
taskENTER_CRITICAL_ISR(&my_mux);
taskEXIT_CRITICAL_ISR(&my_mux);
```
⚠️ 臨界區會**關中斷**並鎖住另一顆核心。裡面放太多東西 → 中斷延遲爆炸 → 看門狗咬你。
**只放幾行指令。**

---

## 5. 中斷處理的鐵律

```c
static QueueHandle_t evt_queue;

void IRAM_ATTR gpio_isr_handler(void *arg) {
    uint32_t gpio_num = (uint32_t)arg;
    BaseType_t woken = pdFALSE;
    xQueueSendFromISR(evt_queue, &gpio_num, &woken);
    if (woken) portYIELD_FROM_ISR();
}

void app_main(void) {
    evt_queue = xQueueCreate(10, sizeof(uint32_t));

    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << 5,
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .intr_type    = GPIO_INTR_NEGEDGE,
    };
    gpio_config(&cfg);
    gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    gpio_isr_handler_add(5, gpio_isr_handler, (void *)5);
}
```

### ISR 裡的五條鐵律

| ❌ 不可以 | ✅ 要改成 |
|---|---|
| `printf()` / `ESP_LOGI()` | 丟進 Queue，讓任務去印 |
| `malloc()` / `free()` | 事先配置好 |
| `vTaskDelay()` / 任何阻塞 | 什麼都不等 |
| 用 Mutex | 用 `xSemaphoreGiveFromISR()` |
| 呼叫不帶 `FromISR` 的 API | 一律用 `xxxFromISR()` 版本 |

**加上：**
- ISR 函式必須標 `IRAM_ATTR`（第 1 章講的 Cache 問題）
- ISR 要**極短**（微秒等級），複雜的事丟給任務做
- ISR 用到的常數字串要 `DRAM_ATTR`

---

## 6. 看門狗：為什麼我的板子一直重開

ESP32-S3 有三種看門狗：

| 看門狗 | 預設超時 | 監視什麼 | 觸發訊息 |
|---|---|---|---|
| **Task WDT (TWDT)** | 5 秒 | Idle 任務有沒有機會跑 | `Task watchdog got triggered` |
| **Interrupt WDT (IWDT)** | 300 ms | 中斷是否被關太久 | `Interrupt wdt timeout on CPU0` |
| **RTC WDT** | — | bootloader 階段整個系統 | 通常是硬體/電源問題 |

### Task WDT：最常遇到的

```
E (10234) task_wdt: Task watchdog got triggered.
E (10234) task_wdt: The following tasks/users did not reset the watchdog in time:
E (10234) task_wdt:  - IDLE0 (CPU 0)
```

**原因**：某個任務長時間不讓出 CPU，害 Idle 任務跑不到。

```c
// ❌ 會被咬
void bad_task(void *arg) {
    while (1) {
        do_something();       // 沒有任何阻塞或延遲
    }
}

// ✅ 正確
void good_task(void *arg) {
    while (1) {
        do_something();
        vTaskDelay(pdMS_TO_TICKS(10));    // 讓出 CPU
    }
}

// ✅ 真的需要長時間運算時，主動餵狗
void heavy_task(void *arg) {
    esp_task_wdt_add(NULL);               // 把自己加入監視
    while (1) {
        for (int i = 0; i < 1000000; i++) {
            heavy_compute(i);
            if (i % 10000 == 0) esp_task_wdt_reset();   // 餵狗
        }
        vTaskDelay(1);
    }
}
```

⚠️ **不要用「關掉看門狗」來解決問題。**
看門狗在對你說「你的設計有問題」——它在正式產品裡是救命的。

### Interrupt WDT：更嚴重

代表中斷被關太久，通常是：
- 臨界區裡面塞了太多東西
- ISR 寫得太長
- 某段程式呼叫了會關中斷的 Flash 操作

---

## 7. `esp_timer`：比 FreeRTOS Timer 更好的選擇

需要精準的週期性回呼時，**用 `esp_timer` 而不是 FreeRTOS 的 software timer**——
解析度到微秒級，而且不受 tick rate 限制：

```c
#include "esp_timer.h"

static void timer_cb(void *arg) {
    // ⚠️ 預設在 esp_timer 任務裡執行（不是 ISR），可以做一般的事但要快
}

void app_main(void) {
    const esp_timer_create_args_t args = {
        .callback = timer_cb,
        .name     = "periodic",
        // .dispatch_method = ESP_TIMER_ISR,   // 需要極低延遲時才用（限制同 ISR）
    };
    esp_timer_handle_t t;
    ESP_ERROR_CHECK(esp_timer_create(&args, &t));
    ESP_ERROR_CHECK(esp_timer_start_periodic(t, 50000));   // 每 50 ms（單位 µs）
}

// 高解析度時間戳（開機以來的微秒數）
int64_t now = esp_timer_get_time();
```

---

## 8. 除錯：看看系統裡有哪些任務

打開 `menuconfig → Component config → FreeRTOS → Kernel`：
- `[*] Enable FreeRTOS trace facility`
- `[*] Enable FreeRTOS stats formatting functions`
- `[*] Enable FreeRTOS to collect run time stats`

```c
char buf[1024];
vTaskList(buf);
printf("任務名稱\t狀態\t優先權\t剩餘堆疊\t編號\n%s\n", buf);

vTaskGetRunTimeStats(buf);
printf("任務名稱\t執行時間\t百分比\n%s\n", buf);
```

**這是找出「誰在吃 CPU」最直接的方法。**

---

## 動手驗證

1. **雙核實驗**：建立兩個任務分別綁 Core 0 和 Core 1，
   各自印出 `xPortGetCoreID()`，確認它們真的在不同核心。
2. **看門狗實驗**：故意寫一個 `while(1){}` 的任務，看 TWDT 幾秒後咬你、印什麼。
3. **優先權實驗**：建立優先權 10 和優先權 2 的兩個任務，
   高優先權的**不加** `vTaskDelay`，觀察低優先權的完全跑不到。
   再加上 `vTaskDelay(1)`，看它立刻活過來。
4. **Queue 練習**：Core 1 的任務每 100ms 讀一次 ADC 丟進 Queue，
   Core 0 的任務取出來算移動平均並印出（見 [`examples/05_dual_core_queue.c`](examples/05_dual_core_queue.c)）。
5. **量測抖動**：用 `esp_timer_get_time()` 記錄 `vTaskDelay(pdMS_TO_TICKS(10))`
   實際睡了多久，跑 1000 次看分佈。你會親眼看到 tick 解析度的影響。

---

📖 **對應官方文件**
- ESP-IDF Programming Guide → *API Reference → System → FreeRTOS (IDF)* ← **SMP 差異在這**
- ESP-IDF Programming Guide → *API Reference → System → Watchdogs*
- ESP-IDF Programming Guide → *API Reference → System → High Resolution Timer (esp_timer)*
- FreeRTOS 官方教材《Mastering the FreeRTOS Real Time Kernel》（免費 PDF，概念部分通用）

**下一章**：[07 週邊實戰](07-週邊實戰.md)
