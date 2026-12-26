// SPDX-License-Identifier: GPL-3.0-only
#include "daikin_altherma_hpc.h"
#include "esphome/core/log.h"
#include "esphome/core/controller_registry.h"

#include <algorithm>
#include <array>
#include <string>

namespace esphome::daikin_altherma_hpc {

static const char *const TAG = "daikin_altherma_hpc";

bool Setting::valid_(float value) const {
  return std::isfinite(value) && value >= this->traits.get_min_value() && value <= this->traits.get_max_value();
}

void Setting::control(float value) {
  // A board must first have returned a valid value for this specific setting.
  if (!this->confirmed_ || !this->valid_(value)) {
    ESP_LOGW(TAG, "Blocked register %u write, unsupported or out of range", static_cast<unsigned>(this->reg_));
    return;
  }
  this->pending_ = static_cast<uint16_t>(std::lround(value * this->scale_));
  const float requested = static_cast<int16_t>(*this->pending_) / static_cast<float>(this->scale_);
  if (this->parent_->optimistic_ && this->state != requested) this->publish_state(requested);
  this->parent_->next_();
}

void Setting::cancel() {
  this->pending_.reset();
  if (this->confirmed_ && this->state != *this->confirmed_) this->publish_state(*this->confirmed_);
}

void Setting::receive(std::optional<uint16_t> word) {
  const float value = word ? static_cast<int16_t>(*word) / static_cast<float>(this->scale_) : NAN;
  if (this->valid_(value)) {
    this->confirmed_ = value;
    // A reply to an earlier read must never undo a newer tap.
    if (!this->pending_ && (!this->has_state() || this->state != value)) this->publish_state(value);
  } else {
    this->cancel();
    this->confirmed_.reset();
    if (!this->has_state()) return;
    // Number::publish_state would mark an unconfirmed value as known.
    this->set_has_state(false);
#if defined(USE_NUMBER) && defined(USE_CONTROLLER_REGISTRY)
    ControllerRegistry::notify_number_update(this);
#endif
  }
}

void DaikinAlthermaHPC::add_setting(Setting *setting, Register reg, uint8_t scale) {
  setting->parent_ = this;
  setting->reg_ = reg;
  setting->scale_ = scale;
  this->settings_.push_back(setting);
}

Setting *DaikinAlthermaHPC::setting_(Register reg) {
  for (auto *setting : this->settings_)
    if (setting->reg_ == reg) return setting;
  return nullptr;
}

std::optional<Write> DaikinAlthermaHPC::take_setting_() {
  for (auto *setting : this->settings_) {
    if (setting->pending_) {
      Write command{setting->reg_, *setting->pending_};
      setting->pending_.reset();
      return command;
    }
  }
  return std::nullopt;
}

// The same register can be the ceiling of one program and the floor of another.
// Read every affected neighbor from the panel immediately before FC06.
struct FanBound {
  Register lower;
  Register upper;
};
static constexpr FanBound FAN_BOUNDS[] = {
    {Register::MinFanSpeedLowNight, Register::MaxFanSpeedNight},
    {Register::MinFanSpeedLowNight, Register::MaxFanSpeedLow},
    {Register::MinFanSpeedLowNight, Register::PerformanceLow},
    {Register::MaxFanSpeedNight, Register::MaxFanSpeedAuto},
    {Register::MaxFanSpeedNight, Register::PerformanceAuto},
    {Register::MaxFanSpeedLow, Register::MaxFanSpeedHigh},
    {Register::MaxFanSpeedHigh, Register::PerformanceHigh},
    {Register::PerformanceLow, Register::PerformanceHigh},
};

void DaikinAlthermaHPC::check_fan_(std::optional<uint16_t> limit) {
  const auto command = this->checked_write_;
  if (limit) {
    auto *setting = this->setting_(command.reg);
    if ((setting && setting->pending_) || (command.reg == Register::MinFanSpeedLowNight && this->changes_.min_rpm)) {
      this->operation_ = Operation::IDLE;
      this->next_();
      return;
    }
    const auto &bound = FAN_BOUNDS[this->fan_bound_index_ - 1];
    const auto neighbor = this->active_register_;
    const uint16_t cap = neighbor == Register::PerformanceHigh || neighbor == Register::PerformanceLow ? 1700 : 1500;
    if (*limit < 400 || *limit > cap ||
        (bound.lower == command.reg ? command.value > *limit : command.value < *limit)) {
      ESP_LOGW(TAG, "Blocked register %u write against register %u", static_cast<unsigned>(command.reg),
               static_cast<unsigned>(neighbor));
      this->abort_batch_();
      return;
    }
  }
  while (this->fan_bound_index_ < std::size(FAN_BOUNDS)) {
    const auto &bound = FAN_BOUNDS[this->fan_bound_index_++];
    if (command.reg != bound.lower && command.reg != bound.upper) continue;
    const auto neighbor = command.reg == bound.lower ? bound.upper : bound.lower;
    if (!this->extended_() && neighbor == Register::PerformanceLow) continue;
    this->read_(neighbor, Operation::CHECK_FAN);
    return;
  }
  this->write_(command);
}

// Bit positions follow the B32 quick reference. Keep simultaneous causes and
// report reserved bits without assigning them a meaning on a different board.
static constexpr std::array<const char *, 16> STATUS_LABELS{
    "Cooling",          "Heating", nullptr, nullptr,   "H2 fan stop",    "H4 fan stop", "Water trend stop", nullptr,
    "Frost protection", "Alarm",   nullptr, "Standby", "Master timeout", "H2 missing",  "H4 missing",       nullptr};
static constexpr std::array<const char *, 16> ALARM_LABELS{
    "Communication", "Air probe",       "H4 probe",        "Water unsuitable",
    "H2 probe",      "H4 out of range", "Heater overheat", "Fan motor",
    "Grid open",     "H2 out of range", "Clean filter",    "H2 lockout",
    "H4 lockout",    nullptr,           nullptr,           nullptr};

static std::string describe(uint16_t word, const std::array<const char *, 16> &labels, const char *clear) {
  if (word == 0) return clear;
  std::string result;
  bool unknown = false;
  for (size_t i = 0; i < labels.size(); ++i) {
    if (!(word & (1U << i))) continue;
    if (labels[i] == nullptr) {
      unknown = true;
      continue;
    }
    if (!result.empty()) result += ", ";
    result += labels[i];
  }
  if (unknown) result += result.empty() ? "Unknown flag" : ", unknown flag";
  return result;
}

void DaikinAlthermaHPC::publish_filter_() {
  float remaining = NAN;
  const char *status = "Unavailable";
  if (this->filter_interval_ && *this->filter_interval_ > 0 && this->fan_hours_) {
    remaining = std::max(0, static_cast<int>(*this->filter_interval_) - static_cast<int>(*this->fan_hours_));
  }
  if (this->filter_alert_.value_or(false))
    status = "Clean filter";
  else if (remaining == 0)
    status = "Service due";
  else if (this->filter_interval_ == 0)
    status = "Timer disabled";
  else if (std::isfinite(remaining) && this->filter_alert_.has_value())
    status = "OK";
  this->filter_remaining_sensor_->publish_state(remaining);
  this->filter_status_text_sensor_->publish_state(status);
}

void DaikinAlthermaHPC::apply_extra_(Register reg, std::optional<uint16_t> word) {
  const auto value = word.value_or(0);
  auto flag = [word](binary_sensor::BinarySensor *sensor, uint16_t mask) {
    if (word)
      sensor->publish_state((*word & mask) != 0);
    else
      sensor->invalidate_state();
  };
  auto temperature = [word](sensor::Sensor *sensor, uint16_t min, uint16_t max) {
    sensor->publish_state(word && *word >= min && *word <= max ? decode_temperature(*word) : NAN);
  };
  switch (reg) {
    case Register::EffectiveSetPoint:
      temperature(this->effective_setpoint_sensor_, 0, 1000);
      break;
    case Register::Status:
      this->controller_status_sensor_->publish_state(word ? value : NAN);
      flag(this->cooling_active_binary_sensor_, 1U << 0);
      flag(this->heating_active_binary_sensor_, 1U << 1);
      flag(this->fan_blocked_binary_sensor_, (1U << 4) | (1U << 5) | (1U << 6));
      flag(this->antifreeze_binary_sensor_, 1U << 8);
      this->operating_status_text_sensor_->publish_state(word ? describe(value, STATUS_LABELS, "Idle") : "Unavailable");
      break;
    case Register::Alarms:
      this->alarm_code_sensor_->publish_state(word ? value : NAN);
      flag(this->alarm_binary_sensor_, 0xFFFF);
      flag(this->motor_fault_binary_sensor_, 1U << 7);
      flag(this->probe_fault_binary_sensor_, (1U << 1) | (1U << 2) | (1U << 4));
      flag(this->filter_alert_binary_sensor_, 1U << 10);
      this->alarm_details_text_sensor_->publish_state(word ? describe(value, ALARM_LABELS, "None") : "Unavailable");
      this->filter_alert_ = word ? std::optional<bool>((value & (1U << 10)) != 0) : std::nullopt;
      this->publish_filter_();
      break;
    case Register::FilterInterval:
      this->filter_interval_ = value <= 32000 ? word : std::nullopt;
      this->filter_interval_sensor_->publish_state(this->filter_interval_ ? value : NAN);
      this->publish_filter_();
      break;
    case Register::FanHours:
      this->fan_hours_ = value <= 32000 ? word : std::nullopt;
      this->fan_hours_sensor_->publish_state(this->fan_hours_ ? value : NAN);
      this->publish_filter_();
      break;
    case Register::MinSetPoint:
      temperature(this->setpoint_min_sensor_, 50, 350);
      break;
    case Register::MaxSetPoint:
      temperature(this->setpoint_max_sensor_, 50, 350);
      break;
    case Register::MinWebSetPoint:
      temperature(this->web_min_sensor_, 50, 400);
      break;
    case Register::MaxWebSetPoint:
      temperature(this->web_max_sensor_, 50, 400);
      break;
    case Register::WebFlags:
      this->web_flags_sensor_->publish_state(word ? value : NAN);
      flag(this->supervised_binary_sensor_, 1U << 5);
      break;
    default:
      if (auto *setting = this->setting_(reg)) setting->receive(word);
      break;
  }
}
}  // namespace esphome::daikin_altherma_hpc
