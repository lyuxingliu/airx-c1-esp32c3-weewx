#pragma once

#include <Arduino.h>

constexpr int PIN_PM3007_RX    = 20;
constexpr int PIN_PM3007_TX    = -1;
constexpr int PIN_OLED_SDA     = 5;
constexpr int PIN_OLED_SCL     = 6;
constexpr int PIN_RESET_BUTTON = 9;
constexpr int PIN_STATUS_LED   = 8;

constexpr unsigned long RESET_PASSWORD_HOLD_MS = 5000;
constexpr unsigned long FACTORY_RESET_HOLD_MS  = 10000;

constexpr const char* DEFAULT_WEB_USER = "admin";
constexpr const char* DEFAULT_WEB_PASS = "AirxC1@2026";

constexpr const char* HOSTNAME_PREFIX  = "AirxC1-";
constexpr const char* AP_SSID_PREFIX   = "AirxC1-Setup-";
constexpr const char* AP_DEFAULT_PASS  = "AirxC11234";

constexpr const char* DEFAULT_WEEWX_HOST     = "192.168.1.100";
constexpr uint16_t    DEFAULT_WEEWX_PORT     = 8089;
constexpr const char* DEFAULT_WEEWX_PATH     = "/api/v1/airxc1";
constexpr uint32_t    DEFAULT_PUSH_INTERVAL  = 60;
constexpr uint32_t    MIN_PUSH_INTERVAL      = 10;
constexpr uint32_t    MAX_PUSH_INTERVAL      = 3600;

constexpr size_t      PBKDF2_ITERATIONS      = 4000;
constexpr size_t      PBKDF2_SALT_LEN        = 16;
constexpr size_t      PBKDF2_HASH_LEN        = 32;
constexpr size_t      SESSION_TOKEN_BYTES    = 32;
constexpr size_t      CSRF_TOKEN_BYTES       = 16;
constexpr unsigned long SESSION_TIMEOUT_MS   = 30UL * 60UL * 1000UL;
constexpr uint8_t     MAX_LOGIN_ATTEMPTS     = 5;
constexpr unsigned long LOGIN_LOCKOUT_MS     = 60UL * 1000UL;
constexpr size_t      MIN_PASSWORD_LEN       = 8;
constexpr size_t      MAX_PASSWORD_LEN       = 64;

constexpr size_t      PM25_AVG_WINDOW        = 5;
constexpr unsigned long SENSOR_STALE_MS      = 60UL * 1000UL;
constexpr unsigned long WIFI_CONNECT_TIMEOUT = 15UL * 1000UL;
constexpr unsigned long WIFI_OFFLINE_AP_MS   = 60UL * 1000UL;
constexpr unsigned long WIFI_RETRY_INTERVAL  = 20UL * 1000UL;
constexpr uint16_t    WEB_SERVER_PORT        = 80;
constexpr uint16_t    DNS_PORT               = 53;

constexpr const char* FIRMWARE_VERSION       = "1.0.0";
// Manual Web OTA is enabled via /api/ota; GitHub Releases URLs for future online check
constexpr const char* GITHUB_RELEASE_API_URL = "https://api.github.com/repos/lyuxingliu/airx-c1-esp32c3-weewx/releases/latest";
constexpr const char* GITHUB_DOWNLOAD_PREFIX = "https://github.com/lyuxingliu/airx-c1-esp32c3-weewx/releases/download/";
constexpr unsigned long UPDATE_CHECK_INTERVAL_MS = 6UL * 60UL * 60UL * 1000UL;
