# Daikin Altherma HPC for ESPHome

[![ESPHome builds and Modbus tests](https://github.com/PiuPiuson/esphome-daikin-altherma-hpc/actions/workflows/test.yml/badge.svg)](https://github.com/PiuPiuson/esphome-daikin-altherma-hpc/actions/workflows/test.yml)

Control a Daikin Altherma HPC fan coil from Home Assistant through its local Modbus RTU interface. The ESPHome climate entity lets you change the room setpoint, choose a season and select a fan program. The fan coil's own controller continues regulating the room.

This is an independent community project. It targets the **INN-FR-B32 register layout** described in Daikin's [Modbus RTU manual, pages 4–6](https://www.daikin.eu/content/dam/document-library/installation-manuals/heat/accessories/EKWHCTRL1%2CEKRTCTRL1%2CEKWHCTRL0_Installation%20manual_N420384A%20ModBus%20RTU_English.pdf#page=4). Check the controller and firmware before use. Some registers are specific to the on-board controller. A wall controller or another HPC variant may expose a different map.

The core thermostat has run on a physical fan coil. The extended controls have been compiled on ESP8266 and tested against a simulated controller. Verify register availability on your own board before changing installer settings.

## Install

If you already use the `daikin_altherma_hpc` platform, replace its entry under `external_components`. Keep your node name, UART pins, Modbus address, entity names and credentials.

```yaml
external_components:
  - source:
      type: git
      url: https://github.com/PiuPiuson/esphome-daikin-altherma-hpc
      ref: main
    components: [daikin_altherma_hpc]
    refresh: 0s
```

ESPHome checks `main` when you validate or build. This [source refresh](https://esphome.io/components/external_components/#refresh) needs GitHub access. A running fan coil only changes when you install a new firmware build. No credentials or node-specific firmware are distributed here.

For a new node, the following example assumes a NodeMCU ESP8266 with the hardware UART dedicated to a compatible Modbus interface. Adjust the UART and transceiver configuration for your hardware. Only one Modbus client should control the bus.

```yaml
logger:
  baud_rate: 0

uart:
  id: hpc_uart
  tx_pin: TX
  rx_pin: RX
  baud_rate: 9600
  data_bits: 8
  parity: NONE
  stop_bits: 1

modbus:
  id: hpc_bus
  uart_id: hpc_uart
  turnaround_time: 200ms

climate:
  - platform: daikin_altherma_hpc
    name: "Thermostat"
    modbus_id: hpc_bus
    address: 1
    update_interval: 15s
```

The example leaves time between requests for the controller. Use the timing and addressing specified for your board. Address 0 is a broadcast and cannot return a reply.

## Home Assistant entities

| Entity | What it does | Holding registers |
| --- | --- | --- |
| Thermostat | Room temperature, requested setpoint, off, heat, cool, automatic season, fan program and heat/cool demand | 0, 9, 201, 231, 233 |
| Water Temperature | H2 coil water temperature in °C | 1 |
| Fan Speed | Commanded motor speed in RPM. This does not confirm rotation. | 15 |
| Lock Controls | Locks or unlocks the local keys | 201 |
| Air Temperature Offset | Adjusts the room probe correction in 0.1 °C steps | 242 |
| Minimum Fan Speed in Low and Quiet | Sets the lower limit shared by the low and night programs | 210 |

Fan programs map to **Auto**, **Low** (minimum), **Quiet** (night) and **High** (maximum). The temperature display defaults to 16–28 °C. The controller may impose a narrower range.

### Extended controls and diagnostics

The default configuration adds 25 diagnostic entities and 12 settings. In Home Assistant, open the device's **Diagnostics** and **Configuration** sections. A blank reading at startup can mean its first poll is still pending.

| What to check | What appears in Home Assistant | Registers |
| --- | --- | --- |
| Why has the fan stopped? | Operating Status lists simultaneous causes such as an H2/H4 water stop, water trend stop, standby or master timeout. Alarm Details decodes probe, motor, overtemperature and other faults. Raw codes and individual fault flags are available for automations. | 104, 105 |
| Which temperature is being used? | Effective Setpoint can differ from the requested value. Valve 1 and Valve 2 show relay commands. Heating and Cooling Active report controller status. | 8, 9, 104 |
| Is the filter due? | Filter Cleaning Alert, Filter Service, interval, fan run hours and remaining hours. The counter belongs to the controller and can reset. | 105, 221, 222 |
| What limits apply? | Local and supervisory setpoint bounds, supervisory flags and the active restriction. Adjustable RPM limits for Quiet, Low, Auto, High and the Performance profile. | 202–203, 210–215, 230, 234, 245–247 |
| When can heating or cooling run? | Minimum heating water temperature, maximum cooling water temperature, H2 and H4 probe corrections and the presence contact energy-saving offset. | 218, 219, 243, 244, 209 |

Climate action follows boiler and chiller demand in register 9. Heating demand can coexist with a stopped fan. The relay commands cannot confirm valve position or water flow. Compare Operating Status and Alarm Details with the [B32 status and alarm tables](https://www.cyprus.daikineurope.com/content/dam/document-library/Installer-reference-guide/heat/Daikin%20B32%20and%20M6-Modbus_quick%20reference%20guide_20210527r03%201_English.pdf#page=3). Unrecognized bits are reported as unknown, with the original code retained.

**Filter Service** shows `Clean filter` on a controller alert or `Service due` when the hour counter reaches the interval. An interval of zero disables the countdown. The integration leaves the service interval and counter untouched. To receive a notification, use the Filter Cleaning Alert problem sensor or the Filter Service text in a Home Assistant automation.

The thermostat and its five original child entities are published first. A normal cycle reads nine core registers, three live diagnostic registers and four of the remaining 19. At the default 15-second interval, allow about 75 seconds for a complete rotation. The component reads 31 of the 32 addresses in the [N420384A parameter table](https://www.daikin.eu/content/dam/document-library/installation-manuals/heat/accessories/EKWHCTRL1%2CEKRTCTRL1%2CEKWHCTRL0_Installation%20manual_N420384A%20ModBus%20RTU_English.pdf#page=4), leaving bus address 200 alone. Several registers depend on the controller variant.

### Configuration options

To keep only the original six entities and nine-register polling cycle, add `extended: false` under the climate entry. To customize an extended entity instead, use its key from [extended.py](components/daikin_altherma_hpc/extended.py). Other entities keep their defaults.

```yaml
climate:
  - platform: daikin_altherma_hpc
    name: Thermostat
    extended:
      alarm_details:
        name: Fan Coil Faults
      heating_water_min:
        name: Minimum Heating Water Temperature
        mode: box
```

Existing keys `water_temperature`, `motor_speed`, `lock_controls`, `air_temperature_offset` and `min_fan_speed_low_night` remain directly under the climate entry.

### Before changing settings

Polling and startup never write controller settings. Record the current values before adjusting them. A register may be present even when its corresponding probe or contact is absent. Leave installer values unchanged unless you know the connected equipment and its required operating limits.

* **Room setpoint** uses local limits 202 and 203, or supervisory limits 245 and 246 when bit 5 of register 247 is set. The integration leaves supervisory flags untouched.
* **Fan speeds** share boundaries. The Quiet maximum is also the Auto minimum. The Low maximum is also the High minimum. The Performance profile has its own Low/High boundary. Adjusting these limits does not activate that profile.
* **Water thresholds** are in °C, adjustable in 0.1 °C increments. Probe corrections are signed offsets from −12 to +12 K. The presence contact setting accepts 0 to 8.5 K, with zero selecting standby behavior.

Before changing an RPM limit, the component reads all related limits from the controller. It blocks changes that cross a boundary or depend on an unavailable register. In the six-entity configuration, only the original night and low ceilings are checked for register 210.

### How changes reach the fan coil

**Optimistic updates are enabled by default.** Once the controller has supplied an initial reading, setting a temperature, fan program, season, standby, panel lock or numeric value immediately publishes the request to Home Assistant. The physical change still takes time. Climate action, measured temperatures, motor speed commands, valve outputs and diagnostics follow controller replies.

The next read corrects a value rounded by the controller. A rejected command rolls the affected controls back to the last known readings and schedules a fresh poll. If verification of an extended setting times out, the setting becomes unavailable until its next valid reading. Automations listening for changes can observe both a request and its correction. Set `optimistic: false` under the climate entry for confirmed readings only.

The component uses single-register reads (FC03) and writes (FC06). A setpoint change writes only register 231. Before changing the program, lock or standby, it reads register 201 and replaces only the requested bits. A concurrent front-panel change between read and write can still race with the command.

Each extended setting must return a valid value before it accepts commands. After a write the integration reads back the setting, so the displayed value reflects any rounding by the board. A failed command or verification cancels queued writes. A missing optional diagnostic is retried on its next turn without interrupting the thermostat.

## Development and testing

Use Python 3.13 in a virtual environment. From the repository root, run

```sh
python -m pip install esphome==2026.12.2
esphome compile tests/nodemcuv2.yaml
python tests/test_modbus.py
python tests/test_extended.py
python tests/test_optimistic.py
```

The [NodeMCU fixture](tests/nodemcuv2.yaml) contains dummy credentials and a documentation-only network. **Do not flash the fixture.** The [core](tests/test_modbus.py), [extended](tests/test_extended.py) and [optimistic](tests/test_optimistic.py) host tests require Linux or macOS and a C++20 compiler. They connect the real ESPHome component to a simulated RTU device through a temporary pseudo-terminal. The tests check frame order, fault decoding, simultaneous alarms, filter timing, signed probe calibration, invalid limits, rejected writes, lost replies, overlapping commands, reserved bits, immediate state publication, rollback after a rejection and readback after a controller rounds a setting.

[GitHub Actions](.github/workflows/test.yml) compiles for ESPHome 2026.9.0, 2026.12.2 and the latest stable package on pushes, pull requests and a monthly schedule. The simulator runs on 2026.12.2.

## Origin and license

Extracted from [PiuPiuson/esphome at 444f93e](https://github.com/PiuPiuson/esphome/tree/444f93ef5ad4a5361d06e284c8c63789a098bbda/esphome/components/daikin_altherma_hpc). The original [licensing split](LICENSE) is preserved. C++ source and headers use [GPL-3.0-only](LICENSE-GPL-3.0). Python, YAML, tests and documentation use [MIT](LICENSE-MIT).
