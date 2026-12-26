// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cmath>
#include <cstdint>
#include <optional>

namespace esphome::daikin_altherma_hpc {

// Holding register addresses are zero-based. The controller reads one word per request.
enum class Register : uint16_t {
  AirTemperature = 0,
  WaterTemperature = 1,
  EffectiveSetPoint = 8,
  OutputStatus = 9,
  FanSpeed = 15,
  Status = 104,
  Alarms = 105,
  Config = 201,
  MinSetPoint = 202,
  MaxSetPoint = 203,
  PresenceOffset = 209,
  MinFanSpeedLowNight = 210,
  MaxFanSpeedNight = 211,
  MaxFanSpeedLow = 212,
  MaxFanSpeedAuto = 213,
  MaxFanSpeedHigh = 214,
  PerformanceHigh = 215,
  HeatingWaterMin = 218,
  CoolingWaterMax = 219,
  FilterInterval = 221,
  FanHours = 222,
  PerformanceLow = 230,
  SetPoint = 231,
  HeatCoolSelect = 233,
  PerformanceAuto = 234,
  AirTemperatureOffset = 242,
  WaterOffsetH2 = 243,
  WaterOffsetH4 = 244,
  MinWebSetPoint = 245,
  MaxWebSetPoint = 246,
  WebFlags = 247,
};

enum class FanMode : uint16_t { Auto = 0, Min = 1, Night = 2, Max = 3 };
enum class HeatCoolMode : uint16_t { Auto = 0, Heat = 3, Cool = 5 };

inline float decode_temperature(uint16_t word) { return static_cast<int16_t>(word) / 10.0f; }
inline uint16_t encode_temperature(float value) { return static_cast<uint16_t>(std::lround(value * 10.0f)); }

// The front panel also changes register 201. Only replace fields requested by the caller.
struct ConfigChanges {
  static constexpr uint16_t FAN = 0x07;
  static constexpr uint16_t LOCK = 0x10;
  static constexpr uint16_t STANDBY = 0x80;

  void set_fan(FanMode value) { set_(FAN, static_cast<uint16_t>(value)); }
  void set_lock(bool value) { set_(LOCK, value ? LOCK : 0); }
  void set_standby(bool value) { set_(STANDBY, value ? STANDBY : 0); }
  bool touches(uint16_t fields) const { return (mask_ & fields) != 0; }
  bool pending() const { return mask_ != 0; }
  uint16_t apply(uint16_t current) const { return (current & ~mask_) | bits_; }

 private:
  void set_(uint16_t mask, uint16_t value) {
    mask_ |= mask;
    bits_ = (bits_ & ~mask) | (value & mask);
  }
  uint16_t mask_{0};
  uint16_t bits_{0};
};

struct Write {
  Register reg;
  uint16_t value;
};

// Coalesce changes while a request is in flight. A setpoint alone never writes the mode or config.
struct Changes {
  std::optional<uint16_t> setpoint;
  std::optional<HeatCoolMode> mode;
  ConfigChanges config;
  std::optional<uint16_t> offset;
  std::optional<uint16_t> min_rpm;

  void set_mode(HeatCoolMode value) {
    mode = value;
    config.set_standby(false);
  }
  void turn_off() {
    mode.reset();
    config.set_standby(true);
  }

  // Set the selector before leaving standby. Config is handled separately by read/modify/write.
  std::optional<Write> take_write() {
    if (setpoint) return take_(Register::SetPoint, setpoint);
    if (mode) return take_(Register::HeatCoolSelect, mode);
    if (offset) return take_(Register::AirTemperatureOffset, offset);
    if (min_rpm) return take_(Register::MinFanSpeedLowNight, min_rpm);
    return std::nullopt;
  }

 private:
  template <typename T>
  static Write take_(Register reg, std::optional<T> &item) {
    Write result{reg, static_cast<uint16_t>(*item)};
    item.reset();
    return result;
  }
};

}  // namespace esphome::daikin_altherma_hpc
