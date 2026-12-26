# SPDX-License-Identifier: MIT
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import climate, modbus, number, sensor, switch
from esphome.const import (
    CONF_ADDRESS,
    CONF_NAME,
    CONF_OPTIMISTIC,
    DEVICE_CLASS_TEMPERATURE,
    ENTITY_CATEGORY_CONFIG,
    ENTITY_CATEGORY_DIAGNOSTIC,
    ICON_FAN,
    ICON_THERMOMETER,
    STATE_CLASS_MEASUREMENT,
    UNIT_CELSIUS,
    UNIT_REVOLUTIONS_PER_MINUTE,
)

from .extended import CONF_EXTENDED, setup_extended, validate_extended

DEPENDENCIES = ["modbus"]
AUTO_LOAD = [
    "sensor",
    "binary_sensor",
    "text_sensor",
    "switch",
    "number",
    "climate",
]

CONF_AIR_TEMPERATURE_OFFSET = "air_temperature_offset"
CONF_WATER_TEMPERATURE = "water_temperature"
CONF_LOCK_CONTROLS = "lock_controls"
CONF_FAN_SPEED = "motor_speed"
CONF_MIN_FAN_SPEED_LOW_QUIET = "min_fan_speed_low_night"

ICON_FAN_CHEVRON_DOWN = "mdi:fan-chevron-down"

daikin_altherma_hpc_ns = cg.esphome_ns.namespace("daikin_altherma_hpc")
DaikinAlthermaHPC = daikin_altherma_hpc_ns.class_(
    "DaikinAlthermaHPC", climate.Climate, cg.PollingComponent, modbus.ModbusClientDevice
)
DaikinAlthermaHPCSwitch = daikin_altherma_hpc_ns.class_(
    "DaikinAlthermaHPCSwitch", switch.Switch, cg.Component
)
DaikinAlthermaHPCNumber = daikin_altherma_hpc_ns.class_(
    "DaikinAlthermaHPCNumber", number.Number, cg.Component
)


CONFIG_SCHEMA = (
    climate.climate_schema(DaikinAlthermaHPC)
    .extend(
        {
            cv.Optional(CONF_OPTIMISTIC, default=True): cv.boolean,
            cv.Optional(CONF_EXTENDED, default=True): validate_extended,
            # ------------ SENSORS --------------
            cv.Optional(
                CONF_WATER_TEMPERATURE,
                default={CONF_NAME: "Water Temperature"},
            ): sensor.sensor_schema(
                accuracy_decimals=1,
                unit_of_measurement=UNIT_CELSIUS,
                device_class=DEVICE_CLASS_TEMPERATURE,
                state_class=STATE_CLASS_MEASUREMENT,
                icon="mdi:thermometer-water",
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(
                CONF_FAN_SPEED,
                default={CONF_NAME: "Fan Speed"},
            ): sensor.sensor_schema(
                accuracy_decimals=0,
                state_class=STATE_CLASS_MEASUREMENT,
                icon=ICON_FAN,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
                unit_of_measurement=UNIT_REVOLUTIONS_PER_MINUTE,
            ),
            # ----------- SWITCHES -------------
            cv.Optional(
                CONF_LOCK_CONTROLS, default={CONF_NAME: "Lock Controls"}
            ): switch.switch_schema(
                DaikinAlthermaHPCSwitch,
                entity_category=ENTITY_CATEGORY_CONFIG,
                icon="mdi:lock",
            ).extend(cv.COMPONENT_SCHEMA),
            # ------------ NUMBERS --------------
            cv.Optional(
                CONF_AIR_TEMPERATURE_OFFSET,
                default={CONF_NAME: "Air Temperature Offset"},
            ): number.number_schema(
                DaikinAlthermaHPCNumber,
                entity_category=ENTITY_CATEGORY_CONFIG,
                icon=ICON_THERMOMETER,
            ).extend(cv.COMPONENT_SCHEMA),
            cv.Optional(
                CONF_MIN_FAN_SPEED_LOW_QUIET,
                default={CONF_NAME: "Minimum Fan Speed in Low and Quiet"},
            ): number.number_schema(
                DaikinAlthermaHPCNumber,
                entity_category=ENTITY_CATEGORY_CONFIG,
                icon=ICON_FAN_CHEVRON_DOWN,
            ).extend(cv.COMPONENT_SCHEMA),
        }
    )
    .extend(cv.polling_component_schema("15s"))
    .extend(modbus.modbus_device_schema(0x01))
)


def _final_validate(config):
    modbus.final_validate_modbus_device("daikin_altherma_hpc", role="client")(config)
    if config[CONF_ADDRESS] == 0:
        raise cv.Invalid("A fan coil must have a non-broadcast Modbus address")


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    var = await climate.new_climate(config)
    await cg.register_component(var, config)
    await modbus.register_modbus_client_device(var, config)

    # ------------ SENSORS --------------
    conf = config[CONF_WATER_TEMPERATURE]
    sens = await sensor.new_sensor(conf)
    cg.add(var.set_water_temperature_sensor(sens))

    conf = config[CONF_FAN_SPEED]
    sens = await sensor.new_sensor(conf)
    cg.add(var.set_fan_speed_sensor(sens))

    # ----------- SWITCHES -------------
    conf = config[CONF_LOCK_CONTROLS]
    sw = await switch.new_switch(conf)
    await cg.register_component(sw, conf)
    cg.add(sw.set_parent(var))
    cg.add(var.set_lock_controls_switch(sw))

    # ------------ NUMBERS --------------
    conf = config[CONF_AIR_TEMPERATURE_OFFSET]
    num = await number.new_number(conf, min_value=-12, max_value=12, step=0.1)
    await cg.register_component(num, conf)
    cg.add(num.set_parent(var))
    cg.add(num.set_offset(True))
    cg.add(var.set_air_temperature_offset_number(num))

    conf = config[CONF_MIN_FAN_SPEED_LOW_QUIET]
    num = await number.new_number(conf, min_value=400, max_value=1500, step=1)
    await cg.register_component(num, conf)
    cg.add(num.set_parent(var))
    cg.add(num.set_offset(False))
    cg.add(var.set_min_fan_speed_low_night_number(num))

    cg.add(var.set_optimistic(config[CONF_OPTIMISTIC]))
    await setup_extended(var, config[CONF_EXTENDED])
