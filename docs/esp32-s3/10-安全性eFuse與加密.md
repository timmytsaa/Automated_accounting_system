# 10 · 安全性：eFuse 與加密

> ## 🛑 先讀這段警告
>
> **這一章講的操作大多是「不可逆」的。**
> eFuse 是一次性熔絲——燒下去就永遠改不回來，晶片會變成另一個樣子。
> 燒錯的後果包括：**永久無法用序列埠燒錄、永久無法除錯、板子真的變磚**。
>
> **學習階段的建議：這章只讀不做。**
> 等到你要出貨一個真實產品，而且已經完整讀過官方文件、
> 在**便宜的備用板**上演練過整套流程之後，再來操作。
>
> 讀是安全的：`espefuse.py summary` 只讀不寫，隨便跑。
> 任何 `burn_*` 指令都要當成「按下就無法反悔」。

---

## 1. eFuse 是什麼

eFuse 是晶片內部的一組**一次性可程式化位元**（One-Time Programmable）。

```
   出廠狀態：  0 0 0 0 0 0 0 0
   燒錄之後：  0 1 0 1 1 0 0 0
                ↑     ↑ ↑
             這些位元從 0 變 1，永遠回不去 0
```

裡面存了什麼：

| eFuse 欄位 | 內容 |
|---|---|
| `MAC` | 出廠燒好的 MAC 位址 |
| `WAFER_VERSION` | 晶片版本 |
| ADC / 溫度校正參數 | 出廠校正值（`adc_cali_*` 用的就是這個） |
| `BLOCK_KEY0`~`KEY5` | **給你存金鑰的 6 個 256-bit 區塊** |
| `SECURE_BOOT_EN` | Secure Boot 開關 |
| `SPI_BOOT_CRYPT_CNT` | Flash 加密狀態 |
| `DIS_USB_JTAG` / `DIS_DOWNLOAD_MODE` | **停用除錯 / 停用下載模式** ☠️ |

### 安全的讀取操作

```bash
espefuse.py -p /dev/ttyUSB0 summary          # 看目前狀態（唯讀，安全）
espefuse.py -p /dev/ttyUSB0 adc_info         # 看 ADC 校正參數
```

### ☠️ 絕對不要隨便下的指令

```bash
espefuse.py burn_efuse DIS_DOWNLOAD_MODE 1   # 永遠不能再用序列埠燒錄
espefuse.py burn_efuse DIS_USB_JTAG 1        # 永遠不能用 JTAG 除錯
espefuse.py burn_efuse DIS_FORCE_DOWNLOAD 1  # 拿掉最後的救援手段
```

**這三個是真正的「變磚指令」。** 燒了之後，第 4 章講的「按 BOOT 鍵永遠救得回來」
就不成立了。

---

## 2. ESP32-S3 的安全功能全景

```
┌───────────────────────────────────────────────────────────────┐
│ ① Secure Boot v2 ── 只有「我簽過名」的韌體才能開機               │
│      防止：別人改你的韌體、塞惡意程式進去                        │
├───────────────────────────────────────────────────────────────┤
│ ② Flash Encryption ── Flash 內容全程加密                       │
│      防止：拆掉 Flash 晶片讀出你的程式碼與金鑰                   │
├───────────────────────────────────────────────────────────────┤
│ ③ NVS Encryption ── 設定值（Wi-Fi 密碼等）加密                  │
├───────────────────────────────────────────────────────────────┤
│ ④ DS（數位簽章）週邊 ── TLS 私鑰存在硬體裡，程式讀不到           │
├───────────────────────────────────────────────────────────────┤
│ ⑤ HMAC 週邊 ── 用 eFuse 裡的金鑰做 HMAC，金鑰不出硬體            │
├───────────────────────────────────────────────────────────────┤
│ ⑥ 硬體加速器 ── AES / SHA / RSA / ECC，比軟體快很多             │
└───────────────────────────────────────────────────────────────┘
```

**這三者是不同層次的保護，通常一起開**：
- 只開 Secure Boot → 別人不能改你的韌體，但**可以讀出來抄走**
- 只開 Flash Encryption → 別人讀不到，但**可以換成自己的韌體**
- 兩個都開 → 才算完整

---

## 3. Secure Boot v2

### 原理

```
   你的電腦（安全的地方）             ESP32-S3
   ┌────────────────┐              ┌──────────────────────┐
   │ 私鑰 (secret)  │              │ eFuse: 公鑰的雜湊值   │
   │      ↓ 簽名     │              │       ↑              │
   │  bootloader.bin│─── 燒錄 ────►│  開機時驗證簽章       │
   │  app.bin       │              │  對 → 執行           │
   └────────────────┘              │  錯 → 拒絕開機       │
                                   └──────────────────────┘
```

ESP32-S3 的 Secure Boot v2 使用 **RSA-3072**（新版 IDF 也支援 ECDSA）簽章。
eFuse 裡存的是**公鑰的雜湊值**（不是公鑰本身），所以佔用空間小。

### 流程概要

```bash
# 1. 產生簽章金鑰（★ 這個檔案遺失 = 你再也無法更新產品的韌體）
espsecure.py generate_signing_key --version 2 secure_boot_key.pem

# 2. menuconfig 開啟
#    Security features → [*] Enable hardware Secure Boot in bootloader
#                        Secure Boot signing key: secure_boot_key.pem

# 3. 建置並燒錄（第一次燒錄時會燒 eFuse）
idf.py build
idf.py -p /dev/ttyUSB0 bootloader-flash flash
```

### ☠️ Secure Boot 的不可逆後果

一旦啟用：
- **沒有簽章的韌體永遠開不起來**
- **私鑰遺失 = 這批產品永遠無法更新**（沒有後門，Espressif 也救不了）
- bootloader 無法再更新（它的雜湊值被鎖在 eFuse 裡）

**私鑰管理是這整件事最重要的部分**：離線備份、多份、加密保存。

---

## 4. Flash Encryption

用 AES-XTS 把 Flash 內容加密，金鑰存在 eFuse 且 **CPU 讀不出來**——
只有 Flash 控制器在讀取時能用它解密。

### 🔑 兩種模式，差別非常大

| | **Development 模式** | **Release 模式** |
|---|---|---|
| 可以重新燒錄明文韌體 | ✅ 可以（有次數限制） | **❌ 永遠不行** |
| 金鑰能否讀出 | 可以（僅開發用） | 不行 |
| 適用 | **學習、開發** | 出貨產品 |
| 可逆 | 有限次數 | **完全不可逆** |

⚠️ **如果你只是想「試試看」，一定要選 Development 模式。**
選到 Release 模式之後，那塊板子就只能透過**已簽章的 OTA** 更新，
序列埠燒錄永遠失效。很多人就是在這裡把開發板玩死的。

```
menuconfig → Security features
   [*] Enable flash encryption on boot
       Enable usage mode → Development (NOT SECURE)   ← 學習時選這個
```

### 加密之後有什麼變化

- `idf.py flash` 燒進去的東西會被自動加密（開發模式）
- **手動用 esptool 燒明文檔案 → 開不起來**，要先用
  `espsecure.py encrypt_flash_data` 加密
- 讀回來的 Flash 內容是密文（`esptool.py read_flash` 讀到的是亂碼——這是正常的）
- **OTA 仍然可以正常運作**（IDF 會處理加解密）
- 效能有一點點影響（Flash 讀取多一道解密，但有硬體加速，影響很小）

---

## 5. 實務上該怎麼保護你的東西

大多數人不需要 Secure Boot。但**這幾件事現在就該做**：

### ① 不要把密鑰寫死在原始碼裡

```c
// ❌ 這樣寫，任何人 dump 你的 Flash 就拿到金鑰了
const char *API_KEY = "sk-abc123...";
```

```c
// ✅ 存在 NVS，並開啟 NVS 加密
nvs_get_str(handle, "api_key", buf, &len);
```

### ② 開啟 NVS 加密

```
menuconfig → Component config → NVS → [*] Enable NVS encryption
```
需要搭配一個 `nvs_keys` 分區。注意：**NVS 加密的安全性建立在 Flash 加密之上**——
沒開 Flash 加密的話，金鑰分區本身還是明文。

### ③ 憑證用 DS 週邊

要做雙向 TLS（mTLS）時，裝置私鑰**不要**放在程式碼或檔案系統裡。
用 **Digital Signature 週邊**：私鑰加密後存在 eFuse，
簽章運算在硬體裡完成，**程式碼永遠拿不到明文私鑰**。

### ④ 生產階段關掉 JTAG 與序列埠下載

（僅限出貨產品，見前面的警告。）

### ⑤ OTA 一定要驗簽 + 用 HTTPS

```
menuconfig → Bootloader config
   [*] Enable app rollback support
   [*] Verify app signature on update      ← 即使不開完整 Secure Boot 也可以只開這個
```

---

## 6. 硬體加密加速器（安全的免費午餐）

這個不用燒 eFuse，直接就能用，而且**預設就在用**：

| 加速器 | 用途 | 加速倍數（概略） |
|---|---|---|
| **AES** | 對稱加密 | 10~20× |
| **SHA** | 雜湊 | 5~10× |
| **RSA** | 公鑰運算 | 顯著 |
| **ECC** | 橢圓曲線 | 顯著 |
| **RNG** | 硬體亂數 | — |

mbedTLS（IDF 的 TLS 函式庫）會自動使用它們，
所以 **HTTPS 在 ESP32-S3 上比你想像的快**。

⚠️ **硬體亂數的注意事項**：`esp_random()` 只有在
**Wi-Fi 或 BLE 已啟動**時才是密碼學等級的真亂數。
在那之前它的熵不足，不可用於產生金鑰。

---

## 7. 學習階段的安全實驗（都是安全的）

這些不會燒 eFuse，可以放心做：

1. **`espefuse.py summary`** — 看看你的板子目前的 eFuse 狀態，
   認識每個欄位。（**只讀**）
2. **用 AES 加解密一段文字**：
   ```c
   #include "mbedtls/aes.h"
   ```
   比較「開硬體加速」和「純軟體」的速度差。
3. **算 SHA-256**：用 `mbedtls/sha256.h` 對一段資料做雜湊。
4. **HTTPS 請求**：用 `esp_http_client` 打一個 `https://` 網址，
   觀察 TLS 握手花多少時間、吃多少堆疊（提示：至少 8 KB）。
5. **把 API key 從程式碼搬到 NVS**，練習正確的做法。

---

## 8. 決策指南

| 你的情況 | 該做什麼 |
|---|---|
| 學習、做玩具專案 | **什麼都不要燒**。密鑰放 NVS 就好 |
| 自用的家庭自動化 | 同上 + HTTPS + OTA 驗簽 |
| 少量出貨給朋友 | 考慮 Flash Encryption（Release） |
| 商業產品 | Secure Boot v2 + Flash Encryption + DS 週邊 + 完整的金鑰管理流程 |

---

📖 **對應官方文件**
- ESP-IDF Programming Guide → *Security → Secure Boot V2* ← **動手前完整讀完**
- ESP-IDF Programming Guide → *Security → Flash Encryption* ← **特別注意兩種模式的差別**
- ESP-IDF Programming Guide → *API Reference → System → eFuse Manager*
- ESP-IDF Programming Guide → *Security → ESP32-S3 Security Guide*（產品化檢查清單）

**下一章**：[11 除錯與效能調校](11-除錯與效能.md)
