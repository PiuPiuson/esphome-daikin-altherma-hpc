# Daikin Altherma HPC for ESPHome

[![ESPHome builds and Modbus tests](https://github.com/PiuPiuson/esphome-daikin-altherma-hpc/actions/workflows/test.yml/badge.svg)](https://github.com/PiuPiuson/esphome-daikin-altherma-hpc/actions/workflows/test.yml)

Control a Daikin Altherma HPC fan coil from Home Assistant through its local Modbus RTU interface. The ESPHome climate entity lets you change the room setpoint, choose a season and select a fan program. The fan coil's own controller continues regulating the room.

This is an independent community project. It targets the **INN-FR-B32 register layout** described in Daikin's [Modbus RTU manual, pages 4–6](https://www.daikin.eu/content/dam/document-library/installation-manuals/heat/accessories/EKWHCTRL1%2CEKRTCTRL1%2CEKWHCTRL0_Installation%20manual_N420384A%20ModBus%20RTU_English.pdf#page=4). Check the controller and firmware before use. Some registers are specific to the on-board controller. A wall controller or another HPC variant may expose a different map.

**Validation status** — The ESP8266 NodeMCU build and simulated Modbus tests cover this port. Testing with a physical fan coil is still pending.

## Install

If you already use the original `daikin_altherma_hpc` platform, replace its entry under `external_components`. Keep your node name, UART pins, Modbus address, entity names and credentials. This example pins the component to a tested commit.

```yaml
external_components:
  - source: github://PiuPiuson/esphome-daikin-altherma-hpc@6ae170ab162bf65fbda180e36a3661185960091e
    components: [daikin_altherma_hpc]
    refresh: never
```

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

The component checks these limits on demand before sending a write.

* **Setpoint** — Bit 5 of register 247 selects the regular limits (202 and 203) or the supervisory limits (245 and 246).
* **Minimum RPM** — Register 210 must be at least 400 RPM and cannot exceed either the night ceiling (211) or the low ceiling (212). The slider shows the absolute range. A board can reject a value within that range.

An unavailable limit register blocks the affected write. Verify those registers on your controller. The additional reads and subsequent full poll mean a change can take several seconds to appear in Home Assistant.

To override the child names, add any of `water_temperature`, `motor_speed`, `lock_controls`, `air_temperature_offset` or `min_fan_speed_low_night` under the climate entry with a nested `name`.

### How changes reach the fan coil

The component uses single-register reads (FC03) and writes (FC06). A setpoint change writes only register 231. Before changing the program, lock or standby, it reads register 201 and replaces only the requested bits. The remaining fields, including reserved bits, are preserved from the read. A concurrent front-panel change between read and write can still race with the command.

Each command is followed by a fresh poll. Home Assistant sees confirmed state after that poll. A failed request cancels the outstanding batch and sets a warning until a full poll succeeds. Commands are never replayed after a disconnect.

### Coverage and limits

The component routinely polls **9 registers** and consults **7 more** for write limits, out of 32 addresses in the [N420384A register table](https://www.daikin.eu/content/dam/document-library/installation-manuals/heat/accessories/EKWHCTRL1%2CEKRTCTRL1%2CEKWHCTRL0_Installation%20manual_N420384A%20ModBus%20RTU_English.pdf#page=4). The table spans several controller variants. Availability depends on the board.

The climate action comes from boiler and chiller demand bits in register 9, so a heating request can coexist with a stopped fan. The valve outputs indicate a command. They cannot confirm valve position or water flow.

### What to add next

These are proposed additions, in priority order. Start with read-only diagnostics.

| Priority | Additional capability | Registers | Home Assistant use |
| --- | --- | --- | --- |
| 1 | Operating status and alarms | 104, 105 | Explain fan stops, inadequate water temperature, frost protection, probe errors and motor faults. Show filter alerts. |
| 2 | Effective target and valve commands | 8, 9 (remaining bits) | Compare the requested setpoint with the active target and show which valve outputs are energized. |
| 3 | Maintenance | 221, 222 | Show filter service interval, accumulated run time and remaining hours when maintenance is enabled. |
| 4 | Setpoint and speed limits | 202–203, 210–215, 230, 234, 245–247 | Show actual limits and supervisory restrictions. Several of these registers are already read for validation. |
| 5 | Water cutoffs, probe calibration and presence input | 218, 219, 243, 244, 209 | Explain heating and cooling eligibility and any energy-saving offset. |

Keep bus address changes (200), forced shutdowns and local access restrictions (247) out of routine climate controls. Changing those settings can interrupt access to the controller.

For hardware identification, consult Daikin's [controller quick reference](https://www.cyprus.daikineurope.com/content/dam/document-library/Installer-reference-guide/heat/Daikin%20B32%20and%20M6-Modbus_quick%20reference%20guide_20210527r03%201_English.pdf#page=4). Supported boards identify their firmware release and family through registers 198 and 199. These are not polled by this component.

## Development and testing

Use Python 3.13 in a virtual environment. From the repository root, run

```sh
python -m pip install esphome==2026.12.2
esphome compile tests/nodemcuv2.yaml
python tests/test_modbus.py
```

The [NodeMCU fixture](tests/nodemcuv2.yaml) contains dummy credentials and a documentation-only network. **Do not flash the fixture.** The [host test](tests/test_modbus.py) requires Linux or macOS and a C++20 compiler. It connects ESPHome to a simulated RTU device through a temporary pseudo-terminal and checks every frame, including invalid limits, rejected writes, lost replies, overlapping commands, reserved bits and recovery after invalid mode reports.

[GitHub Actions](.github/workflows/test.yml) compiles for ESPHome 2026.9.0, 2026.12.2 and the latest stable package on pushes, pull requests and a monthly schedule. The simulator runs on 2026.12.2.

## Origin and license

Extracted from [PiuPiuson/esphome at 444f93e](https://github.com/PiuPiuson/esphome/tree/444f93ef5ad4a5361d06e284c8c63789a098bbda/esphome/components/daikin_altherma_hpc). The original [licensing split](LICENSE) is preserved. C++ source and headers use [GPL-3.0-only](LICENSE-GPL-3.0). Python, YAML, tests and documentation use [MIT](LICENSE-MIT).
