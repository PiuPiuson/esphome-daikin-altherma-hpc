// SPDX-License-Identifier: GPL-3.0-only
// Modified 2026-12-26: typed Modbus callbacks and command state.
#pragma once

#include "esphome/core/component.h"
#include "esphome/components/modbus/modbus.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/number/number.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/climate/climate.h"
#include "registers.h"

namespace esphome::daikin_altherma_hpc {

class DaikinAlthermaHPC;

class DaikinAlthermaHPCSwitch : public switch_::Switch, public Component {
 public:
  void dump_config() override;
  void set_parent(DaikinAlthermaHPC *parent) { this->parent_ = parent; }

 protected:
  void write_state(bool state) override;
  DaikinAlthermaHPC *parent_{nullptr};
};

class DaikinAlthermaHPCNumber : public number::Number, public Component {
 public:
  void dump_config() override;
  void set_parent(DaikinAlthermaHPC *parent) { this->parent_ = parent; }
  void set_offset(bool offset) { this->offset_ = offset; }

 protected:
  void control(float value) override;
  DaikinAlthermaHPC *parent_{nullptr};
  bool offset_{false};
};

class DaikinAlthermaHPC : public climate::Climate, public PollingComponent, public modbus::ModbusClientDevice {
 public:
  void update() override;
  void dump_config() override;
  void on_read_holding_registers(uint16_t address, std::span<const uint16_t> values,
                                 modbus::ResponseStatus status) override;
  void on_write_single_register(uint16_t address, uint16_t value, modbus::ResponseStatus status) override;
  bool on_no_response(std::span<const uint8_t> request) override;
  void on_not_sent(std::span<const uint8_t> request) override;
  void on_custom_response(std::span<const uint8_t> request, std::span<const uint8_t> response,
                          modbus::ResponseStatus status) override;

  void set_water_temperature_sensor(sensor::Sensor *sensor) { this->water_temperature_sensor_ = sensor; }
  void set_fan_speed_sensor(sensor::Sensor *sensor) { this->fan_speed_sensor_ = sensor; }
  void set_lock_controls_switch(DaikinAlthermaHPCSwitch *sw) { this->lock_controls_switch_ = sw; }
  void set_air_temperature_offset_number(DaikinAlthermaHPCNumber *num) { this->air_temperature_offset_number_ = num; }
  void set_min_fan_speed_low_night_number(DaikinAlthermaHPCNumber *num) { this->min_fan_speed_low_night_number_ = num; }

  void set_lock(bool state);
  void set_offset(float value);
  void set_min_rpm(float value);

 protected:
  climate::ClimateTraits traits() override;
  void control(const climate::ClimateCall &call) override;

  sensor::Sensor *water_temperature_sensor_{nullptr};
  sensor::Sensor *fan_speed_sensor_{nullptr};
  DaikinAlthermaHPCSwitch *lock_controls_switch_{nullptr};
  DaikinAlthermaHPCNumber *air_temperature_offset_number_{nullptr};
  DaikinAlthermaHPCNumber *min_fan_speed_low_night_number_{nullptr};

  enum class Operation { IDLE, POLL, READ_CONFIG, CHECK_LIMIT, WRITE };
  Operation operation_{Operation::IDLE};
  Register active_register_{Register::AirTemperature};
  uint16_t expected_echo_{0};
  size_t poll_index_{0};
  bool standby_{false};
  Changes changes_;
  Write checked_write_{};
  uint16_t night_max_{0};

  void next_();
  void read_(Register reg, Operation operation);
  void check_limit_(uint16_t limit);
  void write_(Write command);
  void fail_();
  void abort_batch_();
  void apply_read_(Register reg, uint16_t value);
};

}  // namespace esphome::daikin_altherma_hpc
