#pragma once

#include <Arduino.h>
#include "config.h"

#define AIRX_USE_CALIBRATION true

class PM3007Sensor {
public:
  void begin(HardwareSerial& serial, int rxPin, int txPin = -1) {
    _serial = &serial;
    _serial->begin(9600, SERIAL_8N1, rxPin, txPin);
    _idx = 0;
    _sampleCount = 0;
    _samplePos = 0;
    _valid = false;
    _latestPm1_0 = _latestPm2_5 = _latestPm10 = 0;
    _lastFrameMs = 0;
    _frameCount = 0;
    _checksumErrors = 0;
  }

  bool poll() {
    if (!_serial) return false;
    bool gotNewReading = false;

    while (_serial->available() > 0) {
      uint8_t b = static_cast<uint8_t>(_serial->read());
      if (_idx == 0) {
        if (b == 0x42) _buf[_idx++] = b;
      } else if (_idx == 1) {
        if (b == 0x4D) {
          _buf[_idx++] = b;
        } else {
          _idx = (b == 0x42) ? 1 : 0;
          if (_idx == 1) _buf[0] = 0x42;
        }
      } else {
        _buf[_idx++] = b;
        if (_idx >= FRAME_LEN) {
          _idx = 0;
          if (verifyChecksum()) {
            uint16_t raw1_0 = (static_cast<uint16_t>(_buf[10]) << 8) | _buf[11];
            uint16_t raw2_5 = (static_cast<uint16_t>(_buf[12]) << 8) | _buf[13];
            uint16_t raw10  = (static_cast<uint16_t>(_buf[14]) << 8) | _buf[15];
            if (raw2_5 <= 2000) {
#if AIRX_USE_CALIBRATION
              recordSample(calibratePm1_0(raw1_0), calibratePm2_5(raw2_5), raw10);
#else
              recordSample(raw1_0, raw2_5, raw10);
#endif
              gotNewReading = true;
            }
          } else {
            _checksumErrors++;
          }
        }
      }
    }
    return gotNewReading;
  }

  bool isValid() const {
    return _valid && (millis() - _lastFrameMs <= SENSOR_STALE_MS);
  }

  uint16_t getLatestRaw() const { return _latestPm2_5; }
  uint16_t getLatestPm1_0() const { return _latestPm1_0; }
  uint16_t getLatestPm10() const { return _latestPm10; }

  float getAverage() const { return calcAvg(_pm25Samples); }
  float getPm1_0Average() const { return calcAvg(_pm10Samples); }
  float getPm10Average() const { return calcAvg(_pm100Samples); }

  unsigned long getLastFrameAgeSec() const {
    return _valid ? (millis() - _lastFrameMs) / 1000UL : 0;
  }

  uint32_t getFrameCount() const { return _frameCount; }
  uint32_t getChecksumErrors() const { return _checksumErrors; }

  static const char* getQualityLabel(float pm25) {
    if (pm25 <= 12.0f) return "Good";
    if (pm25 <= 35.4f) return "Moderate";
    if (pm25 <= 55.4f) return "Unhealthy (Sensitive)";
    if (pm25 <= 150.4f) return "Unhealthy";
    return "Hazardous";
  }

private:
  static constexpr size_t FRAME_LEN = 32;

  static uint16_t calibratePm1_0(uint16_t x) {
    if (x <= 40) return static_cast<uint16_t>(x * 0.7);
    if (x <= 50) return static_cast<uint16_t>(x * 0.8);
    return x;
  }

  static uint16_t calibratePm2_5(uint16_t x) {
    double d = static_cast<double>(x);
    if (x <= 40)  return static_cast<uint16_t>(d * 0.8);
    if (x <= 50)  return static_cast<uint16_t>((0.0173 * d - 0.0219) * d + 3.9979);
    if (x <= 150) return x;
    return static_cast<uint16_t>((0.0026 * d + 0.376) * d + 36.669);
  }

  bool verifyChecksum() const {
    uint16_t sum = 0;
    for (size_t i = 0; i < 30; i++) sum += _buf[i];
    uint16_t cs = (static_cast<uint16_t>(_buf[30]) << 8) | _buf[31];
    return (sum == cs);
  }

  float calcAvg(const uint16_t* arr) const {
    if (_sampleCount == 0) return 0.0f;
    uint32_t sum = 0;
    for (size_t i = 0; i < _sampleCount; i++) sum += arr[i];
    return static_cast<float>(sum) / static_cast<float>(_sampleCount);
  }

  void recordSample(uint16_t pm1_0, uint16_t pm2_5, uint16_t pm10) {
    _latestPm1_0 = pm1_0;
    _latestPm2_5 = pm2_5;
    _latestPm10  = pm10;
    _pm10Samples[_samplePos]  = pm1_0;
    _pm25Samples[_samplePos]  = pm2_5;
    _pm100Samples[_samplePos] = pm10;
    _samplePos = (_samplePos + 1) % PM25_AVG_WINDOW;
    if (_sampleCount < PM25_AVG_WINDOW) _sampleCount++;
    _valid = true;
    _lastFrameMs = millis();
    _frameCount++;
  }

  HardwareSerial* _serial = nullptr;
  uint8_t  _buf[FRAME_LEN] = {0};
  size_t   _idx = 0;
  uint16_t _pm10Samples[PM25_AVG_WINDOW] = {0};
  uint16_t _pm25Samples[PM25_AVG_WINDOW] = {0};
  uint16_t _pm100Samples[PM25_AVG_WINDOW] = {0};
  size_t   _sampleCount = 0;
  size_t   _samplePos = 0;
  uint16_t _latestPm1_0 = 0, _latestPm2_5 = 0, _latestPm10 = 0;
  bool     _valid = false;
  unsigned long _lastFrameMs = 0;
  uint32_t _frameCount = 0;
  uint32_t _checksumErrors = 0;
};
