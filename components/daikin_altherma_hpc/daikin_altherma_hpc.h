// SPDX-License-Identifier: GPL-3.0-only
// Modified 2026-12-26: typed Modbus callbacks and command state.
#pragma once

#include "esphome/core/component.h"
#include "esphome/components/modbus/modbus.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/number/number.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/climate/climate.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "registers.h"

#include <vector>

namespace esphome::daikin_altherma_hpc {

class DaikinAlthermaHPC;

// One settings entity per register, including limits shared between programs.
class Setting : public number::Number {
  friend class DaikinAlthermaHPC;

 protected:
  void control(float value) override;
  void receive(std::optional<uint16_t> word);
  void cancel();
  bool valid_(float value) const;

  DaikinAlthermaHPC *parent_{nullptr};
  Register reg_{};
  uint8_t scale_{1};
  std::optional<uint16_t> pending_;
  std::optional<float> confirmed_;
};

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

  SUB_SENSOR(effective_setpoint)
  SUB_SENSOR(controller_status)
  SUB_SENSOR(alarm_code)
  SUB_SENSOR(filter_interval)
  SUB_SENSOR(fan_hours)
  SUB_SENSOR(filter_remaining)
  SUB_SENSOR(setpoint_min)
  SUB_SENSOR(setpoint_max)
  SUB_SENSOR(web_min)
  SUB_SENSOR(web_max)
  SUB_SENSOR(web_flags)
  SUB_BINARY_SENSOR(valve_1)
  SUB_BINARY_SENSOR(valve_2)
  SUB_BINARY_SENSOR(heating_active)
  SUB_BINARY_SENSOR(cooling_active)
  SUB_BINARY_SENSOR(fan_blocked)
  SUB_BINARY_SENSOR(antifreeze)
  SUB_BINARY_SENSOR(alarm)
  SUB_BINARY_SENSOR(motor_fault)
  SUB_BINARY_SENSOR(probe_fault)
  SUB_BINARY_SENSOR(filter_alert)
  SUB_BINARY_SENSOR(supervised)
  SUB_TEXT_SENSOR(operating_status)
  SUB_TEXT_SENSOR(alarm_details)
  SUB_TEXT_SENSOR(filter_status)

  void add_setting(Setting *setting, Register reg, uint8_t scale);
  void set_optimistic(bool enabled) { this->optimistic_ = enabled; }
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

  friend class Setting;
  enum class Operation { IDLE, POLL, EXTRA, READ_CONFIG, CHECK_LIMIT, CHECK_FAN, WRITE, VERIFY };
  Operation operation_{Operation::IDLE};
  Register active_register_{Register::AirTemperature};
  uint16_t expected_echo_{0};
  size_t poll_index_{0};
  bool standby_{false};
  bool optimistic_{true};
  bool climate_preview_{false};
  // Keep the last actual readings separate from the requested state. An FC06
  // echo alone is insufficient because the panel can clamp a written value.
  struct {
    float target{NAN};
    climate::ClimateMode mode{climate::CLIMATE_MODE_OFF};
    std::optional<climate::ClimateFanMode> fan;
    std::optional<bool> lock;
    float offset{NAN};
    float min_rpm{NAN};
  } confirmed_;
  Changes changes_;
  Write checked_write_{};
  size_t fan_bound_index_{0};
  size_t slow_index_{0};
  std::vector<Setting *> settings_;
  std::optional<uint16_t> filter_interval_;
  std::optional<uint16_t> fan_hours_;
  std::optional<bool> filter_alert_;

  bool extended_() const { return this->effective_setpoint_sensor_ != nullptr; }
  Setting *setting_(Register reg);
  std::optional<Write> take_setting_();
  void check_fan_(std::optional<uint16_t> limit);
  void apply_extra_(Register reg, std::optional<uint16_t> word);
  void publish_filter_();

  void next_();
  void read_(Register reg, Operation operation);
  void check_limit_(uint16_t limit);
  void write_(Write command);
  void fail_();
  void abort_batch_();
  void apply_read_(Register reg, uint16_t value);
};

}  // namespace esphome::daikin_altherma_hpc
