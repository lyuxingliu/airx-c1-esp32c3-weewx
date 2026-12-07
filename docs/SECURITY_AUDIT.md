# ESP32-C3 韌體與 WeeWX 服務資訊安全檢查報告 (Security Audit)

針對本專案之 SuperMini ESP32-C3 韌體（`firmware/airx_c1_weewx/`）與 WeeWX 接收服務（`weewx/airxc1_service.py`），依據 **OWASP IoT Top 10** 與嵌入式 C/C++ 安全規範進行靜態程式碼審查與開源發佈前密鑰掃描。

## 1. 機密資訊與開源發佈檢查（Secret & Artifact Scan）

| 檢查項目 | 狀態 | 結果說明 |
| :--- | :---: | :--- |
| **硬編碼 Wi-Fi SSID / 密碼** | PASS | `config.h` 與 `.ino` 中無任何真實 Wi-Fi SSID 或密碼；所有 Wi-Fi 憑證僅於執行期寫入 NVS。 |
| **硬編碼內網 IP / Bearer Token** | PASS | `DEFAULT_WEEWX_HOST` 僅保留範例占位符 `192.168.1.100`，`weewxToken` 預設為空字串 `""`。 |
| **逆向工程產物隔離** | PASS | 本開源儲存庫嚴格排除原廠韌體備份（`backups/`）、解密二進位檔（`mcufw_sram0_*.bin`）與反組譯文字檔（`sram0_full_dis.txt`），並列入 `.gitignore`。 |
| **GitHub Releases 連結一致性** | PASS | `config.h` 與 `web_ui.h` 已更新為本專案儲存庫路徑 `lyuxingliu/airx-c1-esp32c3-weewx`。 |

## 2. 應用程式與通訊安全審查

| 檢查項目 | 狀態 | 實作機制與程式碼位置 |
| :--- | :---: | :--- |
| **密碼雜湊儲存（非明文）** | PASS | `security.h` 透過 `mbedtls_md` 實作 RFC 2104 HMAC-SHA256 與 RFC 2898 PBKDF2-HMAC-SHA256（4,000 次迭代 + 16-byte 硬體真亂數 Salt `esp_fill_random()`）儲存於 NVS。 |
| **時序攻擊防護（Constant-Time Compare）** | PASS | `Security::secureCompareBytes()` 與 `secureCompareStr()` 以固定時間 XOR 比對密碼雜湊、Session Token 與 CSRF Token。 |
| **Session 管理與 Cookie 安全屬性** | PASS | 登入成功後產生 256-bit（32 bytes）隨機 Session ID，設定 `HttpOnly; SameSite=Strict`，具 30 分鐘閒置逾時；登出或改密時立即作廢／輪換。 |
| **跨站請求偽造防護（CSRF）** | PASS | 所有變更狀態的 `POST` API（`/api/wifi`, `/api/weewx`, `/api/password`, `/api/push`, `/api/check_update`, `/api/ota`, `/api/reboot`, `/api/logout`）皆強制驗證 `X-CSRF-Token` Header。 |
| **暴力破解防護（Rate Limiting）** | PASS | `AuthManager::verifyCredentials()` 連續失敗 5 次鎖定 60 秒（HTTP `429`）。 |
| **預設密碼警示** | PASS | 初始帳號 `admin` / 預設密碼 `AirxC1@2026`，未變更前 Web UI 頂部持續顯示資安警告橫幅。 |
| **硬體按鈕安全重置** | PASS | 僅能實體長按 ESP32-C3 `BOOT`（`GPIO 9`）5 秒重置密碼或 10 秒還原出廠設定。 |
| **XSS 與注入防護** | PASS | `web_ui.h` 動態資料全部使用 `textContent`／`value` 渲染（零 `innerHTML`）；後端輸出經 `Security::jsonEscape()` 跳脫；已設定 `Content-Security-Policy`、`X-Frame-Options: DENY`、`X-Content-Type-Options: nosniff`、`Referrer-Policy: no-referrer`。 |
| **輸入驗證與 SSRF 防護** | PASS | `isValidHost()` 與 `isValidUrlPath()` 拒絕 CR/LF、空白與協定前綴；Port（1–65535）與推送間隔（10–3600s）皆於後端驗證。 |
| **敏感資訊遮罩** | PASS | `/api/status` 絕不回傳已儲存的 Wi-Fi 密碼、WeeWX API Token 或密碼雜湊。 |
| **Web OTA 安全強化** | PASS | `/api/ota` 驗證 Session + CSRF Token、檢查 ESP32 檔頭 Magic Byte（`0xE9`），並於 `handleOtaDone()` 結束後清除授權狀態旗標。 |
| **WeeWX 接收端安全** | PASS | `airxc1_service.py` 使用 `hmac.compare_digest` 固定時間比對 Bearer Token、限制 Payload ≤ 2048 bytes、檢查 `pm1_0`/`pm2_5`/`pm10` 數值範圍（0–2000）並以白名單正則驗證裝置欄位前綴。 |

## 3. 部署建議

1. 首次登入 Web UI 後請立即修改預設管理密碼（`AirxC1@2026`）。
2. 請務必於 WeeWX 端與 ESP32-C3 設定一致的隨機 Bearer API Token（`install_airxc1.sh` 會自動產生 48 碼十六進位亂數 Token）。
3. 建議將 ESP32-C3 與 WeeWX 置於受信任的區網或 IoT VLAN，切勿將 Port 80 或 Port 8089 直接暴露於公網。
