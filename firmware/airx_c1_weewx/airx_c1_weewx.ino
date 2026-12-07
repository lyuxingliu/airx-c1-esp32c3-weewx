#include <Arduino.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <Update.h>
#include <Preferences.h>
#include <U8g2lib.h>
#include <Wire.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>

#include "config.h"
#include "pm3007.h"
#include "security.h"
#include "web_ui.h"

Preferences prefs;
PM3007Sensor sensor;
Security::AuthManager auth;
WebServer server(WEB_SERVER_PORT);
DNSServer dnsServer;
U8G2_SSD1306_72X40_ER_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE, PIN_OLED_SCL, PIN_OLED_SDA);

struct DeviceConfig {
  char     wifiSsid[33]     = {0};
  char     wifiPass[65]     = {0};
  char     weewxHost[129]   = {0};
  uint16_t weewxPort        = DEFAULT_WEEWX_PORT;
  char     weewxPath[129]   = {0};
  char     weewxToken[129]  = {0};
  uint32_t pushIntervalSec  = DEFAULT_PUSH_INTERVAL;
} cfg;

char apSsid[33] = {0};
char deviceHostname[33] = {0};
bool apModeActive = false;
bool mdnsStarted = false;

unsigned long lastPushMs = 0;
unsigned long lastWifiRetryMs = 0;
unsigned long wifiDisconnectedSinceMs = 0;
unsigned long lastLedToggleMs = 0;
unsigned long lastOledMs = 0;
bool ledState = false;

bool updateAvailable = false;
String latestFirmwareVer = "";
String latestFirmwareBinUrl = "";
String updateCheckStatus = "尚未檢查";

bool otaAuthorized = false;
bool otaStarted = false;
bool otaFirstChunk = true;
String otaError = "";

volatile bool   otaJobRunning    = false;
volatile int    otaJobProgress   = 0;
volatile size_t otaJobDownloaded = 0;
volatile size_t otaJobTotal      = 0;
String otaJobState               = "idle";
String otaJobMessage             = "";

String lastWeewxCode = "none";
int    lastWeewxHttp = 0;

bool buttonPressed = false;
unsigned long buttonPressStartMs = 0;
bool passwordResetTriggered = false;
bool factoryResetTriggered = false;

void setStatusLed(bool on) {
  ledState = on;
  digitalWrite(PIN_STATUS_LED, on ? LOW : HIGH);
}

void blinkLed(int count, int onMs, int offMs) {
  for (int i = 0; i < count; i++) {
    setStatusLed(true);  delay(onMs);
    setStatusLed(false); delay(offMs);
  }
}

int      lastOledPm1   = -1;
int      lastOledPm25  = -1;
int      lastOledPm10  = -1;
int      lastOledState = -1;

void drawOled(bool force = false) {
  if (otaStarted) return;
  bool valid = sensor.isValid();
  int wifiSt = (WiFi.status() == WL_CONNECTED) ? 2 : (apModeActive ? 1 : 0);
  int p1 = valid ? static_cast<int>(sensor.getLatestPm1_0()) : -1;
  int p2 = valid ? static_cast<int>(sensor.getLatestRaw())   : -1;
  int p3 = valid ? static_cast<int>(sensor.getLatestPm10())  : -1;
  if (!force && p1 == lastOledPm1 && p2 == lastOledPm25 && p3 == lastOledPm10 && wifiSt == lastOledState) {
    return;
  }
  lastOledPm1 = p1; lastOledPm25 = p2; lastOledPm10 = p3; lastOledState = wifiSt;

  u8g2.clearBuffer();
  if (!valid) {
    u8g2.setFont(u8g2_font_5x7_tf);
    u8g2.drawStr(0, 9, "AIRX-C1->WX");
    u8g2.drawStr(0, 22, "WAIT PM3007");
    if (wifiSt == 2) {
      u8g2.drawStr(0, 36, "WiFi: OK");
    } else if (wifiSt == 1) {
      u8g2.drawStr(0, 36, "AP: Setup");
    } else {
      u8g2.drawStr(0, 36, "WiFi: ...");
    }
  } else {
    u8g2.setFont(u8g2_font_6x10_tf);
    char l1[20], l2[20], l3[20];
    snprintf(l1, sizeof(l1), "PM1.0:%3u", sensor.getLatestPm1_0());
    snprintf(l2, sizeof(l2), "PM2.5:%3u", sensor.getLatestRaw());
    snprintf(l3, sizeof(l3), "PM10 :%3u", sensor.getLatestPm10());
    u8g2.drawStr(0, 10, l1);
    u8g2.drawStr(0, 24, l2);
    u8g2.drawStr(0, 38, l3);
  }
  u8g2.sendBuffer();
}

void loadConfig() {
  strlcpy(cfg.wifiSsid,  prefs.getString("wifi_ssid", "").c_str(), sizeof(cfg.wifiSsid));
  strlcpy(cfg.wifiPass,  prefs.getString("wifi_pass", "").c_str(), sizeof(cfg.wifiPass));
  strlcpy(cfg.weewxHost, prefs.getString("wx_host", DEFAULT_WEEWX_HOST).c_str(), sizeof(cfg.weewxHost));
  cfg.weewxPort = prefs.getUShort("wx_port", DEFAULT_WEEWX_PORT);
  strlcpy(cfg.weewxPath, prefs.getString("wx_path", DEFAULT_WEEWX_PATH).c_str(), sizeof(cfg.weewxPath));
  strlcpy(cfg.weewxToken, prefs.getString("wx_token", "").c_str(), sizeof(cfg.weewxToken));
  cfg.pushIntervalSec = prefs.getUInt("wx_int", DEFAULT_PUSH_INTERVAL);
  if (cfg.pushIntervalSec < MIN_PUSH_INTERVAL || cfg.pushIntervalSec > MAX_PUSH_INTERVAL) cfg.pushIntervalSec = DEFAULT_PUSH_INTERVAL;
  if (cfg.weewxPort == 0) cfg.weewxPort = DEFAULT_WEEWX_PORT;
}

void buildDeviceIds() {
  uint8_t mac[6];
  WiFi.macAddress(mac);
  snprintf(deviceHostname, sizeof(deviceHostname), "%s%02X%02X", HOSTNAME_PREFIX, mac[4], mac[5]);
  snprintf(apSsid, sizeof(apSsid), "%s%02X%02X", AP_SSID_PREFIX, mac[4], mac[5]);
}

void startApMode() {
  if (apModeActive) return;
  WiFi.mode(WIFI_AP_STA);
  WiFi.setTxPower(WIFI_POWER_15dBm);
  WiFi.softAP(apSsid, AP_DEFAULT_PASS, 1, 0, 4);
  delay(200);
  dnsServer.start(DNS_PORT, "*", WiFi.softAPIP());
  apModeActive = true;
  Serial.printf("[WiFi] SoftAP: SSID=%s PASS=%s IP=%s\n", apSsid, AP_DEFAULT_PASS, WiFi.softAPIP().toString().c_str());
}

void stopApMode() {
  if (!apModeActive) return;
  dnsServer.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  WiFi.setTxPower(WIFI_POWER_15dBm);
  apModeActive = false;
}

void beginWifiStaAttempt() {
  if (strlen(cfg.wifiSsid) == 0) return;
  WiFi.persistent(false);
  WiFi.mode(apModeActive ? WIFI_AP_STA : WIFI_STA);
  WiFi.setHostname(deviceHostname);
  WiFi.setTxPower(WIFI_POWER_15dBm);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  WiFi.disconnect(false);
  delay(50);
  WiFi.begin(cfg.wifiSsid, cfg.wifiPass);
}

void onWifiConnected() {
  wifiDisconnectedSinceMs = 0;
  if (!mdnsStarted && MDNS.begin(deviceHostname)) {
    MDNS.addService("http", "tcp", WEB_SERVER_PORT);
    mdnsStarted = true;
  }
  stopApMode();
  setStatusLed(false);
  Serial.printf("[WiFi] Connected: %s (%s)\n", deviceHostname, WiFi.localIP().toString().c_str());
}

bool connectWifiSta(unsigned long timeoutMs = WIFI_CONNECT_TIMEOUT) {
  if (strlen(cfg.wifiSsid) == 0) { startApMode(); return false; }
  beginWifiStaAttempt();
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - start) < timeoutMs) {
    esp_task_wdt_reset();
    delay(200);
    setStatusLed(!ledState);
  }
  if (WiFi.status() == WL_CONNECTED) { onWifiConnected(); return true; }
  if (wifiDisconnectedSinceMs == 0) wifiDisconnectedSinceMs = millis();
  lastWifiRetryMs = millis();
  return false;
}

bool pushToWeewx(String& outMessage) {
  if (WiFi.status() != WL_CONNECTED) { lastWeewxCode = "no_wifi"; lastWeewxHttp = 0; outMessage = "Wi-Fi not connected"; return false; }
  if (!sensor.isValid()) { lastWeewxCode = "no_sensor"; lastWeewxHttp = 0; outMessage = "No valid sensor reading"; return false; }
  if (!Security::isValidHost(String(cfg.weewxHost)) || !Security::isValidUrlPath(String(cfg.weewxPath))) {
    lastWeewxCode = "bad_cfg"; lastWeewxHttp = 0; outMessage = "Invalid WeeWX host/path"; return false;
  }

  HTTPClient http;
  String url = String("http://") + cfg.weewxHost + ":" + String(cfg.weewxPort) + cfg.weewxPath;
  http.setTimeout(5000);
  http.begin(url);
  http.addHeader("Content-Type", "application/json");
  if (strlen(cfg.weewxToken) > 0) http.addHeader("Authorization", String("Bearer ") + cfg.weewxToken);

  char payload[320];
  snprintf(payload, sizeof(payload),
           "{\"device_id\":\"%s\",\"pm1_0\":%.1f,\"pm2_5\":%.1f,\"pm10\":%.1f,\"pm2_5_raw\":%u,\"rssi\":%d,\"fw\":\"%s\"}",
           deviceHostname, sensor.getPm1_0Average(), sensor.getAverage(), sensor.getPm10Average(),
           static_cast<unsigned>(sensor.getLatestRaw()), WiFi.RSSI(), FIRMWARE_VERSION);

  int code = http.POST(reinterpret_cast<uint8_t*>(payload), strlen(payload));
  http.end();
  lastWeewxHttp = code;
  if (code >= 200 && code < 300) {
    lastWeewxCode = "ok"; outMessage = String("HTTP ") + code;
    Serial.printf("[WeeWX] Push OK (%d): %s\n", code, payload);
    return true;
  }
  lastWeewxCode = "fail"; outMessage = String("HTTP ") + code;
  return false;
}

void sendSecurityHeaders(bool isApi) {
  server.sendHeader("X-Frame-Options", "DENY");
  server.sendHeader("X-Content-Type-Options", "nosniff");
  server.sendHeader("Referrer-Policy", "no-referrer");
  server.sendHeader("Content-Security-Policy", "default-src 'self'; script-src 'self' 'unsafe-inline'; style-src 'self' 'unsafe-inline'; form-action 'self'; frame-ancestors 'none'");
  if (isApi) { server.sendHeader("Cache-Control", "no-store, no-cache, must-revalidate"); server.sendHeader("Pragma", "no-cache"); }
}

void sendJson(int code, const String& body) { sendSecurityHeaders(true); server.send(code, "application/json; charset=utf-8", body); }

bool requireAuth(bool checkCsrf) {
  if (!auth.isSessionValid(server.header("Cookie"))) { sendJson(401, "{\"ok\":false,\"error\":\"尚未登入或連線已逾時\"}"); return false; }
  if (checkCsrf && !auth.isCsrfValid(server.header("X-CSRF-Token"))) { sendJson(403, "{\"ok\":false,\"error\":\"CSRF 驗證失敗\"}"); return false; }
  return true;
}

void handleRoot() { sendSecurityHeaders(false); server.send_P(200, "text/html; charset=utf-8", WEB_UI_HTML); }

void handleLogin() {
  unsigned long remSec = 0;
  if (auth.isLockedOut(&remSec)) { sendJson(429, String("{\"ok\":false,\"error\":\"請於 ") + remSec + " 秒後再試\"}"); return; }
  if (!auth.verifyCredentials(server.arg("username").c_str(), server.arg("password").c_str())) { sendJson(401, "{\"ok\":false,\"error\":\"帳號或密碼錯誤\"}"); return; }
  auth.createSession();
  server.sendHeader("Set-Cookie", String("SID=") + auth.getSessionToken() + "; Path=/; HttpOnly; SameSite=Strict");
  sendJson(200, "{\"ok\":true}");
}

void handleLogout() {
  if (!requireAuth(true)) return;
  auth.clearSession();
  server.sendHeader("Set-Cookie", "SID=; Path=/; Max-Age=0; HttpOnly; SameSite=Strict");
  sendJson(200, "{\"ok\":true}");
}

void handleStatus() {
  if (!requireAuth(false)) return;
  bool wifiConn = (WiFi.status() == WL_CONNECTED);
  char uptimeBuf[24];
  snprintf(uptimeBuf, sizeof(uptimeBuf), "%llu", static_cast<unsigned long long>(esp_timer_get_time() / 1000000LL));
  String out;
  out.reserve(700);
  out += "{\"ok\":true,\"csrf\":\"" + String(auth.getCsrfToken()) + "\",";
  out += "\"default_password\":" + String(auth.isDefaultPassword() ? "true" : "false") + ",";
  out += "\"sensor_valid\":" + String(sensor.isValid() ? "true" : "false") + ",";
  out += "\"pm1_0_avg\":" + String(sensor.getPm1_0Average(), 1) + ",";
  out += "\"pm25_avg\":" + String(sensor.getAverage(), 1) + ",";
  out += "\"pm10_avg\":" + String(sensor.getPm10Average(), 1) + ",";
  out += "\"pm25_raw\":" + String(sensor.getLatestRaw()) + ",";
  out += "\"quality\":\"" + Security::jsonEscape(PM3007Sensor::getQualityLabel(sensor.getAverage())) + "\",";
  out += "\"last_frame_age\":" + String(sensor.getLastFrameAgeSec()) + ",";
  out += "\"frames\":" + String(sensor.getFrameCount()) + ",\"crc_errors\":" + String(sensor.getChecksumErrors()) + ",";
  out += "\"wifi_connected\":" + String(wifiConn ? "true" : "false") + ",";
  out += "\"wifi_ssid\":\"" + Security::jsonEscape(wifiConn ? WiFi.SSID() : "") + "\",";
  out += "\"ip\":\"" + Security::jsonEscape(wifiConn ? WiFi.localIP().toString() : "") + "\",";
  out += "\"rssi\":" + String(wifiConn ? WiFi.RSSI() : 0) + ",";
  out += "\"ap_ssid\":\"" + Security::jsonEscape(apSsid) + "\",\"hostname\":\"" + Security::jsonEscape(deviceHostname) + "\",";
  out += "\"ap_ip\":\"" + Security::jsonEscape(WiFi.softAPIP().toString()) + "\",";
  out += "\"cfg_wifi_ssid\":\"" + Security::jsonEscape(cfg.wifiSsid) + "\",";
  out += "\"wx_host\":\"" + Security::jsonEscape(cfg.weewxHost) + "\",\"wx_port\":" + String(cfg.weewxPort) + ",";
  out += "\"wx_path\":\"" + Security::jsonEscape(cfg.weewxPath) + "\",\"wx_interval\":" + String(cfg.pushIntervalSec) + ",";
  out += "\"weewx_code\":\"" + lastWeewxCode + "\",\"weewx_http\":" + String(lastWeewxHttp) + ",";
  out += "\"fw\":\"" + String(FIRMWARE_VERSION) + "\",\"latest_fw\":\"\",\"update_available\":false,\"update_status\":\"手動 OTA\",";
  out += "\"uptime_sec\":" + String(uptimeBuf) + "}";
  sendJson(200, out);
}

void handleScan() {
  if (!requireAuth(false)) return;
  int n = WiFi.scanNetworks(false, false);
  String out = "{\"ok\":true,\"networks\":[";
  int emitted = 0;
  for (int i = 0; i < n && emitted < 20; i++) {
    String ssid = WiFi.SSID(i);
    if (ssid.length() == 0) continue;
    if (emitted++ > 0) out += ",";
    out += "{\"ssid\":\"" + Security::jsonEscape(ssid) + "\",\"rssi\":" + String(WiFi.RSSI(i)) + ",\"enc\":" + String(WiFi.encryptionType(i) != WIFI_AUTH_OPEN ? "true" : "false") + "}";
  }
  out += "]}";
  WiFi.scanDelete();
  sendJson(200, out);
}

void handleSaveWifi() {
  if (!requireAuth(true)) return;
  String ssid = server.arg("ssid"), pass = server.arg("password");
  if (ssid.length() == 0 || ssid.length() > 32) { sendJson(400, "{\"ok\":false,\"error\":\"SSID 長度異常\"}"); return; }
  if (pass.length() > 0 && (pass.length() < 8 || pass.length() > 63)) { sendJson(400, "{\"ok\":false,\"error\":\"密碼長度須為 8~63\"}"); return; }
  strlcpy(cfg.wifiSsid, ssid.c_str(), sizeof(cfg.wifiSsid));
  prefs.putString("wifi_ssid", cfg.wifiSsid);
  if (pass.length() > 0) { strlcpy(cfg.wifiPass, pass.c_str(), sizeof(cfg.wifiPass)); prefs.putString("wifi_pass", cfg.wifiPass); }
  sendJson(200, "{\"ok\":true,\"message\":\"Wi-Fi 設定已儲存，正在連線...\"}");
  delay(300);
  connectWifiSta(12000);
}

void handleSaveWeewx() {
  if (!requireAuth(true)) return;
  String host = server.arg("host"), path = server.arg("path"), token = server.arg("token");
  int port = server.arg("port").toInt();
  long interval = server.arg("interval").toInt();
  if (!Security::isValidHost(host) || port < 1 || port > 65535 || !Security::isValidUrlPath(path) || interval < (long)MIN_PUSH_INTERVAL || interval > (long)MAX_PUSH_INTERVAL) {
    sendJson(400, "{\"ok\":false,\"error\":\"WeeWX 參數格式錯誤\"}"); return;
  }
  strlcpy(cfg.weewxHost, host.c_str(), sizeof(cfg.weewxHost));
  cfg.weewxPort = (uint16_t)port;
  strlcpy(cfg.weewxPath, path.c_str(), sizeof(cfg.weewxPath));
  cfg.pushIntervalSec = (uint32_t)interval;
  prefs.putString("wx_host", cfg.weewxHost); prefs.putUShort("wx_port", cfg.weewxPort);
  prefs.putString("wx_path", cfg.weewxPath); prefs.putUInt("wx_int", cfg.pushIntervalSec);
  if (token.length() > 0) { strlcpy(cfg.weewxToken, token.c_str(), sizeof(cfg.weewxToken)); prefs.putString("wx_token", cfg.weewxToken); }
  sendJson(200, "{\"ok\":true,\"message\":\"WeeWX 設定已儲存\"}");
}

void handlePushNow() {
  if (!requireAuth(true)) return;
  String msg;
  bool ok = pushToWeewx(msg);
  sendJson(ok ? 200 : 502, String("{\"ok\":") + (ok ? "true" : "false") + ",\"message\":\"推送結果: " + Security::jsonEscape(msg) + "\"}");
}

void handleChangePassword() {
  if (!requireAuth(true)) return;
  String curPass = server.arg("current_password"), newPass = server.arg("new_password");
  if (newPass.length() < MIN_PASSWORD_LEN || newPass.length() > MAX_PASSWORD_LEN) { sendJson(400, "{\"ok\":false,\"error\":\"新密碼須為 8~64 字元\"}"); return; }
  if (!auth.verifyCredentials(auth.getUsername(), curPass.c_str())) { sendJson(401, "{\"ok\":false,\"error\":\"目前密碼錯誤\"}"); return; }
  if (!auth.changePassword(newPass.c_str(), false)) { sendJson(500, "{\"ok\":false,\"error\":\"更新失敗\"}"); return; }
  auth.createSession();
  server.sendHeader("Set-Cookie", String("SID=") + auth.getSessionToken() + "; Path=/; HttpOnly; SameSite=Strict");
  sendJson(200, "{\"ok\":true,\"message\":\"密碼已更新\"}");
}

void handleOtaUpload() {
  esp_task_wdt_reset();
  HTTPUpload& upload = server.upload();
  if (upload.status == UPLOAD_FILE_START) {
    otaAuthorized = false; otaStarted = false; otaFirstChunk = true; otaError = "";
    if (!auth.isSessionValid(server.header("Cookie")) || !auth.isCsrfValid(server.header("X-CSRF-Token"))) { otaError = "未授權"; return; }
    otaAuthorized = true;
  } else if (upload.status == UPLOAD_FILE_WRITE && otaAuthorized && otaError.length() == 0) {
    if (otaFirstChunk) {
      otaFirstChunk = false;
      if (upload.currentSize < 1 || upload.buf[0] != 0xE9 || !Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) { otaError = "無效韌體檔"; return; }
      otaStarted = true;
    }
    if (otaStarted && Update.write(upload.buf, upload.currentSize) != upload.currentSize) { otaError = "寫入失敗"; Update.abort(); otaStarted = false; }
  } else if (upload.status == UPLOAD_FILE_END && otaAuthorized && otaStarted && otaError.length() == 0) {
    if (!Update.end(true)) otaError = "校驗失敗";
  } else if (upload.status == UPLOAD_FILE_ABORTED && otaStarted) { Update.abort(); otaStarted = false; otaError = "已中斷"; }
}

void handleOtaDone() {
  bool authOk = otaAuthorized;
  bool startedOk = otaStarted;
  String err = otaError;
  otaAuthorized = false;
  otaStarted = false;
  otaFirstChunk = true;
  otaError = "";
  if (!authOk) { sendJson(401, "{\"ok\":false,\"error\":\"未授權\"}"); return; }
  if (err.length() > 0 || !startedOk) { sendJson(400, "{\"ok\":false,\"error\":\"" + Security::jsonEscape(err) + "\"}"); return; }
  sendJson(200, "{\"ok\":true,\"message\":\"更新完成，正在重啟...\"}");
  delay(400); ESP.restart();
}

void handleReboot() { if (!requireAuth(true)) return; sendJson(200, "{\"ok\":true}"); delay(300); ESP.restart(); }

void handleNotFound() {
  if (apModeActive) { server.sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/", true); server.send(302, "text/plain", ""); return; }
  sendJson(404, "{\"ok\":false,\"error\":\"Not Found\"}");
}

void setupWebServer() {
  const char* headerKeys[] = {"Cookie", "X-CSRF-Token"};
  server.collectHeaders(headerKeys, 2);
  server.on("/", HTTP_GET, handleRoot);
  server.on("/api/login", HTTP_POST, handleLogin);
  server.on("/api/logout", HTTP_POST, handleLogout);
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/scan", HTTP_GET, handleScan);
  server.on("/api/wifi", HTTP_POST, handleSaveWifi);
  server.on("/api/weewx", HTTP_POST, handleSaveWeewx);
  server.on("/api/push", HTTP_POST, handlePushNow);
  server.on("/api/check_update", HTTP_POST, [](){ if (requireAuth(true)) sendJson(200, "{\"ok\":true,\"message\":\"Airx-C1 自訂版請使用手動上傳 OTA\"}"); });
  server.on("/api/ota_progress", HTTP_GET, [](){ if (requireAuth(false)) sendJson(200, "{\"ok\":true,\"state\":\"idle\",\"progress\":0}"); });
  server.on("/api/ota", HTTP_POST, handleOtaDone, handleOtaUpload);
  server.on("/api/password", HTTP_POST, handleChangePassword);
  server.on("/api/reboot", HTTP_POST, handleReboot);
  server.onNotFound(handleNotFound);
  server.begin();
}

void pollResetButton() {
  bool pressed = (digitalRead(PIN_RESET_BUTTON) == LOW);
  unsigned long now = millis();
  if (pressed) {
    if (!buttonPressed) { buttonPressed = true; buttonPressStartMs = now; passwordResetTriggered = false; factoryResetTriggered = false; }
    else {
      unsigned long heldMs = now - buttonPressStartMs;
      if (!passwordResetTriggered && heldMs >= RESET_PASSWORD_HOLD_MS) { passwordResetTriggered = true; auth.resetPasswordToDefault(); blinkLed(6, 80, 80); }
      if (!factoryResetTriggered && heldMs >= FACTORY_RESET_HOLD_MS) { factoryResetTriggered = true; prefs.clear(); blinkLed(12, 50, 50); delay(200); ESP.restart(); }
    }
  } else { buttonPressed = false; }
}

void setup() {
  Serial.begin(115200);
  delay(800);
  pinMode(PIN_RESET_BUTTON, INPUT_PULLUP);
  pinMode(PIN_STATUS_LED, OUTPUT);
  setStatusLed(true);

  u8g2.setBusClock(400000);
  u8g2.begin();
  drawOled(true);

  esp_task_wdt_config_t wdtCfg = { .timeout_ms = 30000, .idle_core_mask = 0, .trigger_panic = true };
  if (esp_task_wdt_reconfigure(&wdtCfg) != ESP_OK) esp_task_wdt_init(&wdtCfg);
  esp_task_wdt_add(NULL);

  prefs.begin("airxc1", false);
  loadConfig();
  auth.begin(prefs);
  sensor.begin(Serial1, PIN_PM3007_RX, PIN_PM3007_TX);

  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setTxPower(WIFI_POWER_15dBm);
  WiFi.setSleep(false);
  buildDeviceIds();
  WiFi.setHostname(deviceHostname);
  connectWifiSta();
  setupWebServer();
}

void loop() {
  esp_task_wdt_reset();
  sensor.poll();
  pollResetButton();
  if (apModeActive) dnsServer.processNextRequest();
  server.handleClient();

  unsigned long now = millis();
  if (WiFi.status() == WL_CONNECTED) {
    if (wifiDisconnectedSinceMs != 0 || apModeActive || !mdnsStarted) onWifiConnected();
    setStatusLed(false);
  } else if (strlen(cfg.wifiSsid) == 0) {
    startApMode();
  } else {
    if (wifiDisconnectedSinceMs == 0) { wifiDisconnectedSinceMs = now; lastWifiRetryMs = now; }
    if (!apModeActive && (now - wifiDisconnectedSinceMs >= WIFI_OFFLINE_AP_MS)) startApMode();
    unsigned long retryGap = apModeActive ? 60000UL : WIFI_RETRY_INTERVAL;
    if ((!apModeActive || WiFi.softAPgetStationNum() == 0) && (now - lastWifiRetryMs >= retryGap)) {
      lastWifiRetryMs = now;
      beginWifiStaAttempt();
    }
    if (now - lastLedToggleMs >= 500) { lastLedToggleMs = now; setStatusLed(!ledState); }
  }

  if (WiFi.status() == WL_CONNECTED && sensor.isValid() && (now - lastPushMs >= cfg.pushIntervalSec * 1000UL)) {
    lastPushMs = now;
    String msg;
    pushToWeewx(msg);
  }

  if (now - lastOledMs >= 500) {
    lastOledMs = now;
    drawOled();
  }
}
