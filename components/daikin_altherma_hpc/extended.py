# SPDX-License-Identifier: MIT
"""Optional B32 entities. Registration alone never sends a controller command."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import binary_sensor, number, sensor, text_sensor
from esphome.const import (
    CONF_MODE,
    CONF_NAME,
    DEVICE_CLASS_DURATION,
    DEVICE_CLASS_PROBLEM,
    DEVICE_CLASS_TEMPERATURE,
    ENTITY_CATEGORY_CONFIG,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    UNIT_CELSIUS,
    UNIT_HOUR,
    UNIT_KELVIN,
    UNIT_REVOLUTIONS_PER_MINUTE,
)

ns = cg.esphome_ns.namespace("daikin_altherma_hpc")
Setting = ns.class_("Setting", number.Number)
Register = ns.enum("Register", is_class=True)
CONF_EXTENDED = "extended"

# Entity key, label and physical units. Limits are read back from the board.
TEMPERATURE = {
    "unit_of_measurement": UNIT_CELSIUS,
    "device_class": DEVICE_CLASS_TEMPERATURE,
    "accuracy_decimals": 1,
    "state_class": STATE_CLASS_MEASUREMENT,
}
HOURS = {
    "unit_of_measurement": UNIT_HOUR,
    "device_class": DEVICE_CLASS_DURATION,
    "accuracy_decimals": 0,
}
RAW = {"accuracy_decimals": 0, "icon": "mdi:code-tags"}
SENSORS = {
    "effective_setpoint": ("Effective Setpoint", TEMPERATURE),
    "controller_status": ("Controller Status Code", RAW),
    "alarm_code": ("Alarm Code", RAW),
    "filter_interval": ("Filter Service Interval", HOURS),
    "fan_hours": ("Fan Run Hours", HOURS),
    "filter_remaining": ("Hours Until Filter Service", HOURS),
    "setpoint_min": ("Local Minimum Setpoint", TEMPERATURE),
    "setpoint_max": ("Local Maximum Setpoint", TEMPERATURE),
    "web_min": ("Supervisory Minimum Setpoint", TEMPERATURE),
    "web_max": ("Supervisory Maximum Setpoint", TEMPERATURE),
    "web_flags": ("Supervisory Flags", RAW),
}
FLAGS = {
    "valve_1": ("Valve 1 Command", "mdi:valve"),
    "valve_2": ("Valve 2 Command", "mdi:valve"),
    "heating_active": ("Heating Active", "mdi:radiator"),
    "cooling_active": ("Cooling Active", "mdi:snowflake"),
    "fan_blocked": ("Fan Blocked by Water Temperature", "mdi:fan-off"),
    "antifreeze": ("Frost Protection Active", "mdi:snowflake-alert"),
    "alarm": ("Controller Alarm", None),
    "motor_fault": ("Fan Motor Fault", None),
    "probe_fault": ("Temperature Probe Fault", None),
    "filter_alert": ("Filter Cleaning Alert", None),
    "supervised": ("Supervisory Setpoint Limits Active", "mdi:thermometer-lock"),
}
TEXT = {
    "operating_status": "Operating Status",
    "alarm_details": "Alarm Details",
    "filter_status": "Filter Service",
}

# The combined names describe a single shared register on the controller.
RPM = UNIT_REVOLUTIONS_PER_MINUTE
SETTINGS = {
    "max_fan_speed_night": (
        "MaxFanSpeedNight",
        "Quiet Maximum and Auto Minimum",
        RPM,
        400,
        1500,
    ),
    "max_fan_speed_low": (
        "MaxFanSpeedLow",
        "Low Maximum and High Minimum",
        RPM,
        400,
        1500,
    ),
    "max_fan_speed_auto": ("MaxFanSpeedAuto", "Auto Maximum", RPM, 400, 1500),
    "max_fan_speed_high": ("MaxFanSpeedHigh", "High Maximum", RPM, 400, 1500),
    "performance_low": (
        "PerformanceLow",
        "Performance Low Maximum and High Minimum",
        RPM,
        400,
        1700,
    ),
    "performance_auto": ("PerformanceAuto", "Performance Auto Maximum", RPM, 400, 1500),
    "performance_high": ("PerformanceHigh", "Performance High Maximum", RPM, 400, 1700),
    "heating_water_min": (
        "HeatingWaterMin",
        "Heating Minimum Water Temperature",
        UNIT_CELSIUS,
        0,
        100,
    ),
    "cooling_water_max": (
        "CoolingWaterMax",
        "Cooling Maximum Water Temperature",
        UNIT_CELSIUS,
        0,
        100,
    ),
    "water_offset_h2": ("WaterOffsetH2", "H2 Water Probe Offset", UNIT_KELVIN, -12, 12),
    "water_offset_h4": ("WaterOffsetH4", "H4 Water Probe Offset", UNIT_KELVIN, -12, 12),
    "presence_offset": (
        "PresenceOffset",
        "Presence Contact Energy Saving Offset",
        UNIT_KELVIN,
        0,
        8.5,
    ),
}


def entity(key, label):
    defaults = {CONF_NAME: label}
    if key in SETTINGS:
        # Avoid changing installer settings by brushing a slider on a phone.
        defaults[CONF_MODE] = "BOX"
    return cv.Optional(key, default=defaults)


EXTENDED_SCHEMA = cv.Schema(
    {
        **{
            entity(key, label): sensor.sensor_schema(
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC, **opts
            )
            for key, (label, opts) in SENSORS.items()
        },
        **{
            entity(key, label): binary_sensor.binary_sensor_schema(
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
                **({"icon": icon} if icon else {"device_class": DEVICE_CLASS_PROBLEM}),
            )
            for key, (label, icon) in FLAGS.items()
        },
        **{
            entity(key, label): text_sensor.text_sensor_schema(
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            )
            for key, label in TEXT.items()
        },
        **{
            entity(key, label): number.number_schema(
                Setting,
                entity_category=ENTITY_CATEGORY_CONFIG,
                unit_of_measurement=unit,
                icon="mdi:fan" if unit == RPM else "mdi:thermometer",
            )
            for key, (_, label, unit, _, _) in SETTINGS.items()
        },
    }
)


def validate_extended(value):
    if not isinstance(value, dict):
        if not cv.boolean(value):
            return False
        value = {}
    return EXTENDED_SCHEMA(value)


async def setup_extended(parent, config):
    if config is False:
        return
    for group, factory, suffix in (
        (SENSORS, sensor.new_sensor, "sensor"),
        (FLAGS, binary_sensor.new_binary_sensor, "binary_sensor"),
        (TEXT, text_sensor.new_text_sensor, "text_sensor"),
    ):
        for key in group:
            obj = await factory(config[key])
            cg.add(getattr(parent, f"set_{key}_{suffix}")(obj))
    for key, (reg, _, unit, minimum, maximum) in SETTINGS.items():
        scale = 1 if unit == RPM else 10
        obj = await number.new_number(
            config[key], min_value=minimum, max_value=maximum, step=1 / scale
        )
        cg.add(parent.add_setting(obj, getattr(Register, reg), scale))
