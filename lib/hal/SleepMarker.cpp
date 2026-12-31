#include "SleepMarker.h"

#include <BoardConfig.h>

#if FREEINK_DEVICE_X4PRO && !defined(SIMULATOR)

#include <Arduino.h>
#include <I2cBusLock.h>
#include <Wire.h>
#include <driver/gpio.h>
#include <esp_system.h>

#include <cstdio>

namespace {
// The BM8563 (PCF8563 register set) has no RAM, so the marker sits in the
// minute-alarm register: with bit 7 set the alarm is off and the chip ignores the rest.
constexpr uint8_t REG_CONTROL_STATUS2 = 0x01;
constexpr uint8_t ALARM_INTERRUPT = 0x02;  // AIE
constexpr uint8_t REG_MINUTE_ALARM = 0x09;
constexpr uint8_t ALARM_OFF = 0x80;  // AE_M

enum class Marker : uint8_t {
  Asleep = ALARM_OFF | 0x11,
  Waking = ALARM_OFF | 0x22,
  Awake = ALARM_OFF | 0x33,
  PowerOff = ALARM_OFF | 0x44,
};
static_assert((static_cast<uint8_t>(Marker::Asleep) & static_cast<uint8_t>(Marker::Waking) &
               static_cast<uint8_t>(Marker::Awake) & static_cast<uint8_t>(Marker::PowerOff) & ALARM_OFF) != 0,
              "every marker keeps the alarm off");

constexpr uint16_t TIMEOUT_MS = 5;  // one transfer is under 0.1 ms

bool markerRead = false;
char detail[40] = "";
char wakeResult[24] = "";

const char* name(const uint8_t raw) {
  switch (static_cast<Marker>(raw)) {
    case Marker::Asleep:
      return "asleep";
    case Marker::Waking:
      return "waking";
    case Marker::Awake:
      return "awake";
    case Marker::PowerOff:
      return "power-off";
  }
  return "none";
}

// The shared touch/clock/gauge bus, or not ok when it is in use or a line is
// stuck low, so a transfer never waits on either.
class Bus {
 public:
  Bus() : locked_(xSemaphoreTakeRecursive(freeink::i2cBusMutex(Wire), pdMS_TO_TICKS(TIMEOUT_MS)) == pdTRUE) {
    if (!locked_) return;
    const auto& s = BoardConfig::ACTIVE.sensors;
    timeoutBefore_ = Wire.getTimeOut();
    ok_ = Wire.begin(s.i2cSda, s.i2cScl, s.i2cHz) && gpio_get_level(static_cast<gpio_num_t>(s.i2cSda)) != 0 &&
          gpio_get_level(static_cast<gpio_num_t>(s.i2cScl)) != 0;
    Wire.setTimeOut(TIMEOUT_MS);
  }
  ~Bus() {
    if (!locked_) return;
    Wire.setTimeOut(timeoutBefore_);
    xSemaphoreGiveRecursive(freeink::i2cBusMutex(Wire));
  }
  Bus(const Bus&) = delete;
  Bus& operator=(const Bus&) = delete;

  bool read(const uint8_t reg, uint8_t& value) const {
    if (!ok_) return false;
    const uint8_t addr = BoardConfig::ACTIVE.sensors.rtcAddr;
    Wire.beginTransmission(addr);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0 || Wire.requestFrom(addr, static_cast<uint8_t>(1)) != 1) return false;
    value = static_cast<uint8_t>(Wire.read());
    return true;
  }

  bool write(const Marker marker) const {
    // Another firmware's alarm: leave it alone, so this can never raise its interrupt.
    uint8_t control = 0;
    if (!read(REG_CONTROL_STATUS2, control) || (control & ALARM_INTERRUPT) != 0) return false;
    Wire.beginTransmission(BoardConfig::ACTIVE.sensors.rtcAddr);
    Wire.write(REG_MINUTE_ALARM);
    Wire.write(static_cast<uint8_t>(marker));
    return Wire.endTransmission() == 0;
  }

 private:
  const bool locked_;
  bool ok_ = false;
  uint16_t timeoutBefore_ = 0;
};
}  // namespace

namespace SleepMarker {

void wakeStarted() {
  if (esp_reset_reason() == ESP_RST_POWERON) {
    // The latch is not up yet, and may feed the bus: bootDetail() reads the
    // marker later. Same pull as InputManager::begin(), for its Power sample.
    const auto& in = BoardConfig::ACTIVE.input;
    pinMode(in.power, in.powerActiveHigh ? INPUT_PULLDOWN : INPUT_PULLUP);
    return;
  }
  const uint32_t start = micros();
  const bool ok = Bus().write(Marker::Waking);
  snprintf(wakeResult, sizeof(wakeResult), " marker_%s=%luus", ok ? "set" : "failed",
           static_cast<unsigned long>(micros() - start));
}

void bootDone() { Bus().write(Marker::Awake); }

void sleeping(const bool powerOff) { Bus().write(powerOff ? Marker::PowerOff : Marker::Asleep); }

const char* bootDetail() {
  if (markerRead || esp_reset_reason() != ESP_RST_POWERON) return detail;
  const auto& in = BoardConfig::ACTIVE.input;
  const bool held = digitalRead(in.power) == (in.powerActiveHigh ? HIGH : LOW);
  const Bus bus;
  uint8_t raw = 0;
  markerRead = bus.read(REG_MINUTE_ALARM, raw);
  if (markerRead) bus.write(Marker::Waking);
  snprintf(detail, sizeof(detail), " marker=%s power=%s", markerRead ? name(raw) : "unread", held ? "held" : "up");
  return detail;
}

const char* wakeWrite() { return wakeResult; }

}  // namespace SleepMarker

#endif
