// SPDX-License-Identifier: GPL-3.0-only
// Modified 2026-12-26: use typed Modbus transactions and confirmed device state.
#include "daikin_altherma_hpc.h"
#include "esphome/core/log.h"

#include <array>

namespace esphome::daikin_altherma_hpc {

static const char *const TAG = "daikin_altherma_hpc";
static constexpr std::array POLL_ORDER{
    Register::AirTemperature,      Register::WaterTemperature,     Register::OutputStatus, Register::FanSpeed,
    Register::MinFanSpeedLowNight, Register::AirTemperatureOffset, Register::SetPoint,     Register::Config,
    Register::HeatCoolSelect,
};

// Publish the thermostat first, then refresh live diagnostics and a rotating
// subset of the slower configuration registers. Never read a block of words.
static constexpr std::array LIVE{Register::EffectiveSetPoint, Register::Status, Register::Alarms};
static constexpr std::array SLOW{
    Register::FilterInterval,   Register::FanHours,        Register::HeatingWaterMin, Register::CoolingWaterMax,
    Register::MaxFanSpeedNight, Register::MaxFanSpeedLow,  Register::MaxFanSpeedAuto, Register::MaxFanSpeedHigh,
    Register::PerformanceLow,   Register::PerformanceAuto, Register::PerformanceHigh, Register::PresenceOffset,
    Register::WaterOffsetH2,    Register::WaterOffsetH4,   Register::WebFlags,        Register::MinSetPoint,
    Register::MaxSetPoint,      Register::MinWebSetPoint,  Register::MaxWebSetPoint};
static constexpr size_t SLOW_PER_POLL = 4;
static constexpr size_t POLL_END = POLL_ORDER.size() + LIVE.size() + SLOW_PER_POLL;

void DaikinAlthermaHPCSwitch::dump_config() { LOG_SWITCH("", "Lock controls", this); }

void DaikinAlthermaHPCSwitch::write_state(bool state) { this->parent_->set_lock(state); }

void DaikinAlthermaHPCNumber::dump_config() { LOG_NUMBER("", "Setting", this); }

void DaikinAlthermaHPCNumber::control(float value) {
  if (this->offset_)
    this->parent_->set_offset(value);
  else
    this->parent_->set_min_rpm(value);
}

climate::ClimateTraits DaikinAlthermaHPC::traits() {
  climate::ClimateTraits traits;
  traits.set_supported_modes({climate::CLIMATE_MODE_OFF, climate::CLIMATE_MODE_HEAT_COOL, climate::CLIMATE_MODE_HEAT,
                              climate::CLIMATE_MODE_COOL});
  traits.add_feature_flags(climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE | climate::CLIMATE_SUPPORTS_ACTION);
  traits.set_supported_fan_modes(
      {climate::CLIMATE_FAN_AUTO, climate::CLIMATE_FAN_LOW, climate::CLIMATE_FAN_HIGH, climate::CLIMATE_FAN_QUIET});
  traits.set_visual_min_temperature(16);
  traits.set_visual_max_temperature(28);
  traits.set_visual_target_temperature_step(0.1f);
  traits.set_visual_current_temperature_step(0.5f);
  return traits;
}

void DaikinAlthermaHPC::control(const climate::ClimateCall &call) {
  // Validate before applying any other part of a combined call.
  if (auto target = call.get_target_temperature()) {
    if (!std::isfinite(*target) || *target < 5.0f || *target > 40.0f) {
      ESP_LOGW(TAG, "Setpoint outside the controller range");
      return;
    }
    this->changes_.setpoint = encode_temperature(*target);
  }
  if (auto mode = call.get_mode()) {
    switch (*mode) {
      case climate::CLIMATE_MODE_OFF:
        this->changes_.turn_off();
        break;
      case climate::CLIMATE_MODE_HEAT:
        this->changes_.set_mode(HeatCoolMode::Heat);
        break;
      case climate::CLIMATE_MODE_COOL:
        this->changes_.set_mode(HeatCoolMode::Cool);
        break;
      case climate::CLIMATE_MODE_HEAT_COOL:
        this->changes_.set_mode(HeatCoolMode::Auto);
        break;
      default:
        break;
    }
  }
  if (auto fan = call.get_fan_mode()) {
    switch (*fan) {
      case climate::CLIMATE_FAN_AUTO:
        this->changes_.config.set_fan(FanMode::Auto);
        break;
      case climate::CLIMATE_FAN_LOW:
        this->changes_.config.set_fan(FanMode::Min);
        break;
      case climate::CLIMATE_FAN_HIGH:
        this->changes_.config.set_fan(FanMode::Max);
        break;
      case climate::CLIMATE_FAN_QUIET:
        this->changes_.config.set_fan(FanMode::Night);
        break;
      default:
        break;
    }
  }
  // Publish one coherent preview for a combined thermostat call. Keep action,
  // RPM, relays and all measured values driven exclusively by actual replies.
  if (this->optimistic_ && this->confirmed_.fan) {
    bool changed = false;
    if (call.get_target_temperature()) {
      const auto requested = decode_temperature(*this->changes_.setpoint);
      changed |= this->target_temperature != requested;
      this->target_temperature = requested;
    }
    if (auto mode = call.get_mode(); mode && this->changes_.config.touches(ConfigChanges::STANDBY)) {
      changed |= this->mode != *mode;
      this->mode = *mode;
    }
    if (auto fan = call.get_fan_mode(); fan && this->changes_.config.touches(ConfigChanges::FAN)) {
      changed |= this->fan_mode != *fan;
      this->fan_mode = *fan;
    }
    if (changed) {
      this->climate_preview_ = true;
      this->publish_state();
    }
  }
  this->next_();
}

void DaikinAlthermaHPC::set_lock(bool state) {
  this->changes_.config.set_lock(state);
  if (this->optimistic_ && this->confirmed_.lock) this->lock_controls_switch_->publish_state(state);
  this->next_();
}

void DaikinAlthermaHPC::set_offset(float value) {
  if (!std::isfinite(value) || value < -12.0f || value > 12.0f) return;
  this->changes_.offset = encode_temperature(value);
  const auto requested = decode_temperature(*this->changes_.offset);
  if (this->optimistic_ && std::isfinite(this->confirmed_.offset) &&
      this->air_temperature_offset_number_->state != requested)
    this->air_temperature_offset_number_->publish_state(requested);
  this->next_();
}

void DaikinAlthermaHPC::set_min_rpm(float value) {
  if (!std::isfinite(value) || value < 400 || value > 1500) return;
  this->changes_.min_rpm = static_cast<uint16_t>(std::lround(value));
  if (this->optimistic_ && std::isfinite(this->confirmed_.min_rpm) &&
      this->min_fan_speed_low_night_number_->state != *this->changes_.min_rpm)
    this->min_fan_speed_low_night_number_->publish_state(*this->changes_.min_rpm);
  this->next_();
}

void DaikinAlthermaHPC::update() {
  if (this->operation_ == Operation::IDLE) {
    this->poll_index_ = 0;
    this->next_();
  }
}

// Keep one request outstanding. Commands can arrive during a poll or a write.
// Optimistic display values must never replace hardware reads or limit checks.
void DaikinAlthermaHPC::next_() {
  if (this->operation_ != Operation::IDLE) return;
  if (auto command = this->changes_.take_write()) {
    if (command->reg == Register::SetPoint) {
      this->checked_write_ = *command;
      this->read_(Register::WebFlags, Operation::CHECK_LIMIT);
    } else if (command->reg == Register::MinFanSpeedLowNight) {
      this->checked_write_ = *command;
      this->fan_bound_index_ = 0;
      this->check_fan_(std::nullopt);
    } else {
      this->write_(*command);
    }
  } else if (this->changes_.config.pending()) {
    this->read_(Register::Config, Operation::READ_CONFIG);
  } else if (auto setting = this->take_setting_()) {
    this->checked_write_ = *setting;
    this->fan_bound_index_ = 0;
    this->check_fan_(std::nullopt);
  } else if (this->poll_index_ < POLL_ORDER.size()) {
    this->read_(POLL_ORDER[this->poll_index_++], Operation::POLL);
  } else if (this->extended_() && this->poll_index_ < POLL_END) {
    const auto index = this->poll_index_++ - POLL_ORDER.size();
    if (index < LIVE.size()) {
      this->read_(LIVE[index], Operation::EXTRA);
    } else {
      const auto reg = SLOW[this->slow_index_];
      this->slow_index_ = (this->slow_index_ + 1) % SLOW.size();
      this->read_(reg, Operation::EXTRA);
    }
  }
}

void DaikinAlthermaHPC::read_(Register reg, Operation operation) {
  this->operation_ = operation;
  this->active_register_ = reg;
  if (!this->read_holding_registers(static_cast<uint16_t>(reg), 1)) {
    // A full queue is a transport problem. Do not recurse through the other optional reads.
    if (operation == Operation::EXTRA) this->poll_index_ = POLL_END;
    this->fail_();
  }
}

// Query the limits only on a user command. Avoid relying on stale limits after a panel change.
void DaikinAlthermaHPC::check_limit_(uint16_t limit) {
  const auto command = this->checked_write_;
  // A newer value arrived during validation. Never commit the superseded value.
  if (this->changes_.setpoint) {
    this->operation_ = Operation::IDLE;
    this->next_();
    return;
  }
  switch (this->active_register_) {
    case Register::WebFlags:
      this->read_((limit & (1U << 5)) ? Register::MinWebSetPoint : Register::MinSetPoint, Operation::CHECK_LIMIT);
      return;
    case Register::MinSetPoint:
    case Register::MinWebSetPoint:
      if (limit >= 50 && limit <= command.value) {
        this->read_(this->active_register_ == Register::MinSetPoint ? Register::MaxSetPoint : Register::MaxWebSetPoint,
                    Operation::CHECK_LIMIT);
        return;
      }
      break;
    case Register::MaxSetPoint:
    case Register::MaxWebSetPoint:
      if (limit <= (this->active_register_ == Register::MaxSetPoint ? 350 : 400) && command.value <= limit) {
        this->write_(command);
        return;
      }
      break;
    default:
      break;
  }
  ESP_LOGW(TAG, "Blocked register %u write outside configured limits", static_cast<unsigned>(command.reg));
  this->abort_batch_();
}

void DaikinAlthermaHPC::write_(Write command) {
  this->operation_ = Operation::WRITE;
  this->active_register_ = command.reg;
  this->expected_echo_ = command.value;
  this->poll_index_ = 0;
  if (!this->write_single_register(static_cast<uint16_t>(command.reg), command.value)) this->fail_();
}

void DaikinAlthermaHPC::on_read_holding_registers(uint16_t address, std::span<const uint16_t> values,
                                                  modbus::ResponseStatus status) {
  if (!modbus::succeeded(status) || values.size() != 1 || address != static_cast<uint16_t>(this->active_register_)) {
    this->fail_();
    return;
  }
  if (this->operation_ == Operation::CHECK_FAN) {
    this->check_fan_(values[0]);
    return;
  }
  if (this->operation_ == Operation::CHECK_LIMIT) {
    this->check_limit_(values[0]);
    return;
  }
  if ((this->active_register_ == Register::Config && (values[0] & ConfigChanges::FAN) > 3) ||
      (this->active_register_ == Register::HeatCoolSelect && !this->standby_ && values[0] != 0 && values[0] != 3 &&
       values[0] != 5)) {
    ESP_LOGW(TAG, "Unexpected controller mode word: 0x%04X", values[0]);
    this->abort_batch_();
    return;
  }
  if (this->operation_ == Operation::READ_CONFIG) {
    // Fold in commands received during the read, especially OFF during a wake-up.
    // If the selector changed, acknowledge that change before writing the standby bit.
    if (!this->changes_.mode) {
      const auto updated = this->changes_.config.apply(values[0]);
      this->changes_.config = {};
      if (updated != values[0]) {
        this->write_({Register::Config, updated});
        return;
      }
    }
    this->poll_index_ = 0;
  } else if (this->operation_ == Operation::EXTRA || this->operation_ == Operation::VERIFY) {
    if (this->operation_ == Operation::VERIFY && values[0] != this->expected_echo_)
      ESP_LOGW(TAG, "Controller returned a different value for register %u", static_cast<unsigned>(address));
    this->apply_extra_(this->active_register_, values[0]);
  } else if (this->operation_ == Operation::POLL) {
    this->apply_read_(this->active_register_, values[0]);
    if (this->poll_index_ == POLL_ORDER.size()) {
      this->status_clear_warning();
      this->climate_preview_ =
          this->changes_.setpoint || this->changes_.config.touches(ConfigChanges::FAN | ConfigChanges::STANDBY);
      this->publish_state();
    }
  }
  this->operation_ = Operation::IDLE;
  this->next_();
}

void DaikinAlthermaHPC::on_write_single_register(uint16_t address, uint16_t value, modbus::ResponseStatus status) {
  if (!modbus::succeeded(status) || this->operation_ != Operation::WRITE ||
      address != static_cast<uint16_t>(this->active_register_) || value != this->expected_echo_) {
    this->fail_();
    return;
  }
  if (this->setting_(this->active_register_)) {
    this->read_(this->active_register_, Operation::VERIFY);
    return;
  }
  this->operation_ = Operation::IDLE;
  this->next_();
}

void DaikinAlthermaHPC::apply_read_(Register reg, uint16_t word) {
  switch (reg) {
    case Register::AirTemperature:
      this->current_temperature = decode_temperature(word);
      break;
    case Register::WaterTemperature:
      this->water_temperature_sensor_->publish_state(decode_temperature(word));
      break;
    case Register::OutputStatus:
      if (this->extended_()) {
        this->valve_1_binary_sensor_->publish_state((word & 1U) != 0);
        this->valve_2_binary_sensor_->publish_state((word & 2U) != 0);
      }
      if (word & (1U << 2))
        this->action = climate::CLIMATE_ACTION_COOLING;
      else if (word & (1U << 3))
        this->action = climate::CLIMATE_ACTION_HEATING;
      else
        this->action = climate::CLIMATE_ACTION_IDLE;
      break;
    case Register::FanSpeed:
      this->fan_speed_sensor_->publish_state(word);
      break;
    case Register::MinFanSpeedLowNight:
      this->confirmed_.min_rpm = word;
      if (!this->changes_.min_rpm) this->min_fan_speed_low_night_number_->publish_state(word);
      break;
    case Register::AirTemperatureOffset:
      this->confirmed_.offset = decode_temperature(word);
      if (!this->changes_.offset) this->air_temperature_offset_number_->publish_state(this->confirmed_.offset);
      break;
    case Register::SetPoint:
      this->confirmed_.target = decode_temperature(word);
      if (!this->changes_.setpoint) this->target_temperature = this->confirmed_.target;
      break;
    case Register::Config:
      this->standby_ = (word & ConfigChanges::STANDBY) != 0;
      this->confirmed_.lock = (word & ConfigChanges::LOCK) != 0;
      if (!this->changes_.config.touches(ConfigChanges::LOCK))
        this->lock_controls_switch_->publish_state(*this->confirmed_.lock);
      switch (static_cast<FanMode>(word & ConfigChanges::FAN)) {
        case FanMode::Min:
          this->confirmed_.fan = climate::CLIMATE_FAN_LOW;
          break;
        case FanMode::Night:
          this->confirmed_.fan = climate::CLIMATE_FAN_QUIET;
          break;
        case FanMode::Max:
          this->confirmed_.fan = climate::CLIMATE_FAN_HIGH;
          break;
        default:
          this->confirmed_.fan = climate::CLIMATE_FAN_AUTO;
          break;
      }
      if (!this->changes_.config.touches(ConfigChanges::FAN)) this->fan_mode = *this->confirmed_.fan;
      break;
    case Register::HeatCoolSelect:
      if (this->standby_) {
        this->confirmed_.mode = climate::CLIMATE_MODE_OFF;
        this->action = climate::CLIMATE_ACTION_OFF;
      } else {
        switch (static_cast<HeatCoolMode>(word)) {
          case HeatCoolMode::Auto:
            this->confirmed_.mode = climate::CLIMATE_MODE_HEAT_COOL;
            break;
          case HeatCoolMode::Heat:
            this->confirmed_.mode = climate::CLIMATE_MODE_HEAT;
            break;
          case HeatCoolMode::Cool:
            this->confirmed_.mode = climate::CLIMATE_MODE_COOL;
            break;
        }
      }
      if (!this->changes_.config.touches(ConfigChanges::STANDBY)) this->mode = this->confirmed_.mode;
      break;
    default:
      break;
  }
}

// A failed selector write must not be followed by a wake-up. Never replay a
// half-completed command after a disconnect.
void DaikinAlthermaHPC::fail_() {
  ESP_LOGW(TAG, "Modbus request failed for register %u", static_cast<unsigned>(this->active_register_));
  if (this->operation_ == Operation::EXTRA || this->operation_ == Operation::VERIFY) {
    this->apply_extra_(this->active_register_, std::nullopt);
    // Missing optional registers must not discard a pending thermostat command.
    if (this->operation_ == Operation::EXTRA) {
      this->operation_ = Operation::IDLE;
      this->next_();
      return;
    }
  }
  this->abort_batch_();
}

void DaikinAlthermaHPC::abort_batch_() {
  this->changes_ = {};
  const bool command_failed = this->operation_ != Operation::POLL;
  this->poll_index_ = POLL_END;
  this->status_set_warning();
  for (auto *setting : this->settings_) setting->cancel();
  if (this->optimistic_) {
    if (this->confirmed_.lock) this->lock_controls_switch_->publish_state(*this->confirmed_.lock);
    if (std::isfinite(this->confirmed_.offset) &&
        this->air_temperature_offset_number_->state != this->confirmed_.offset)
      this->air_temperature_offset_number_->publish_state(this->confirmed_.offset);
    if (std::isfinite(this->confirmed_.min_rpm) &&
        this->min_fan_speed_low_night_number_->state != this->confirmed_.min_rpm)
      this->min_fan_speed_low_night_number_->publish_state(this->confirmed_.min_rpm);
    if (this->climate_preview_) {
      this->climate_preview_ = false;
      this->target_temperature = this->confirmed_.target;
      this->mode = this->confirmed_.mode;
      this->fan_mode = this->confirmed_.fan;
      this->publish_state();
    }
  }
  this->operation_ = Operation::IDLE;
  // A lost acknowledgement can mean the board accepted a write. Reconcile
  // promptly with a single read-only poll, never retry a failed write.
  if (command_failed)
    this->set_timeout("resync", 250, [this]() {
      if (this->status_has_warning()) this->update();
    });
  this->next_();
}

bool DaikinAlthermaHPC::on_no_response(std::span<const uint8_t>) {
  this->fail_();
  return false;
}

void DaikinAlthermaHPC::on_not_sent(std::span<const uint8_t>) { this->fail_(); }

void DaikinAlthermaHPC::on_custom_response(std::span<const uint8_t>, std::span<const uint8_t>, modbus::ResponseStatus) {
  this->fail_();
}

void DaikinAlthermaHPC::dump_config() {
  LOG_CLIMATE("", "Daikin Altherma HPC", this);
  ESP_LOGCONFIG(TAG, "  Modbus address: 0x%02X", this->address_);
}

}  // namespace esphome::daikin_altherma_hpc
