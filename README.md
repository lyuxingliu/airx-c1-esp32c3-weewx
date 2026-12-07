# Airx C1 → WeeWX Bridge (ESP32-C3)

透過旁路監聽 **Airx C1 雷射 PM2.5 偵測器**（Marvell 88MW300 + 攀藤 PM3007 雷射粉塵感測器）的 UART 訊號，由 **SuperMini ESP32-C3 (0.42" OLED)** 即時解析並套用 Airx C1 原廠分段曲線校正，同步顯示於板載 OLED 與離線雙語 Web UI，並定期以 HTTP JSON POST 推送至 **WeeWX** 氣象站系統記錄 `PM1.0`、`PM2.5`、`PM10`。

## 功能特色

- **無損旁路監聽**：保留 Airx C1 原廠螢幕、按鍵與開關機功能，ESP32-C3 僅以 `GPIO 20 (UART1 RX)` 被動接收 PM3007 `9600 bps` 封包。
- **與原機螢幕 100% 同步的校正曲線**：完整實作 Airx C1 針對 PM3007 大氣環境值（`ATM`）的分段線性／二次曲線校正：
  - **PM1.0** (`x = ATM_PM1.0`)：`x <= 40` → `floor(0.7x)`；`41..50` → `floor(0.8x)`；`x > 50` → `x`。
  - **PM2.5** (`x = ATM_PM2.5`)：`x <= 40` → `floor(0.8x)`；`41..50` → `floor(0.0173x² - 0.0219x + 3.9979)`；`51..150` → `x`；`x > 150` → `floor(0.0026x² + 0.376x + 36.669)`。
  - **PM10**：維持 `ATM` 原值。
- **板載 0.42" OLED 顯示**：三行即時顯示 `PM1.0`、`PM2.5`、`PM10`。
- **安全離線 Web 管理介面（繁體中文 / English）**：
  - PBKDF2-HMAC-SHA256 密碼儲存、`HttpOnly; SameSite=Strict` Session Cookie、`X-CSRF-Token` 防護、登入失敗鎖定。
  - 支援 Wi-Fi 掃描配網（離線自動開啟 SoftAP `AirxC1-Setup-XXXX`）、WeeWX 推送設定、手動 Web OTA 韌體更新與密碼變更。
- **獨立 WeeWX 服務**：`AirxC1Service` 監聽 `0.0.0.0:8089`（`/api/v1/airxc1`），寫入資料庫欄位 `airx_pm1_0`、`airx_pm2_5`、`airx_pm10`，與既有 `VindriktningService`（Port `8088`、`pm2_5`）完全區隔。

## 目錄結構

```text
airx-c1-esp32c3-weewx/
├── docs/
│   ├── WIRING.md                 # 硬體接線與腳位說明
│   └── SECURITY_AUDIT.md         # 資安檢查報告
├── firmware/
│   ├── airx_c1_weewx/            # ESP32-C3 Arduino 韌體原始碼
│   └── build/
│       ├── airx_c1_weewx.ino.bin        # Web OTA 線上更新用
│       └── airx_c1_weewx.ino.merged.bin # 全新 USB 燒錄用 (0x0)
└── weewx/
    ├── airxc1_service.py         # WeeWX StdService (Port 8089)
    ├── install_airxc1.sh         # WeeWX 自動安裝腳本
    └── weewx_snippet.conf        # weewx.conf 設定參考
```

## 快速開始

### 1. 硬體接線
請參考 [docs/WIRING.md](docs/WIRING.md)，將 PM3007 `TX` 接至 ESP32-C3 `GPIO 20`，並接好 `GND` 與供電。

### 2. 燒錄 ESP32-C3 韌體
- **首次 USB 燒錄**：使用 `esptool` 將 `firmware/build/airx_c1_weewx.ino.merged.bin` 燒錄至 `0x0`。
- **自行編譯（Arduino CLI / IDE）**：開發板選擇 `ESP32C3 Dev Module`，**Partition Scheme 務必選擇 `Minimal SPIFFS (1.9MB APP with OTA/190KB SPIFFS)`**（`PartitionScheme=min_spiffs`）。
- **Web OTA 更新**：登入 Web UI 後，上傳 `firmware/build/airx_c1_weewx.ino.bin`（請勿上傳 `merged.bin`）。

### 3. 初始配網與登入
1. 首次開機連接熱點 `AirxC1-Setup-XXXX`（密碼 `AirxC11234`），開啟 `http://192.168.4.1/`。
2. 預設登入帳號 `admin`、預設密碼 `AirxC1@2026`（登入後請立即修改密碼）。
3. 按住板載 `BOOT` 按鈕（`GPIO 9`）**5 秒**可重置管理密碼，按住 **10 秒**還原出廠設定。

### 4. 安裝 WeeWX 接收服務
在 WeeWX 伺服器（Raspberry Pi / Linux）上執行：
```bash
cd weewx
sudo bash install_airxc1.sh
```
安裝完成後，將終端機顯示的 **WeeWX API Endpoint（Port `8089`，路徑 `/api/v1/airxc1`）** 與 **Bearer Token** 填入 ESP32-C3 Web UI 即可開始記錄。

## 資訊安全
詳細審查項目請見 [docs/SECURITY_AUDIT.md](docs/SECURITY_AUDIT.md)。
