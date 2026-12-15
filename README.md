# Zephyr HISPEC MTC (Multichannel Temperature Controller)

Zephyr firmware for a multichannel temperature controller: PID loops that read
RTDs through an AD7124 ADC and drive heaters through TPS55287-Q1 converters,
commanded and monitored over MQTT 5 or the serial console. It runs on a
NUCLEO-H563ZI.

Full documentation is the Sphinx site in [docs/](docs/index.md): the
architecture, the MQTT interface (ICD), and the hardware. Build it with
`pip install -r docs/requirements.txt` and
`sphinx-build docs docs/_build/html`.

## Current defaults

`app/` builds this configuration from `lib/config/config.c`, with the sensors
taken from the `hispec,pt-rtd` nodes in `app/boards/nucleo_h563zi.overlay`
(see [Hardware](docs/hardware.md)):

| Sensor | Input |
|---|---|
| `sensor-1` | Penguin PT1000, AD7124 AIN10/AIN9 |
| `sensor-2` | Penguin PT1000, AD7124 AIN5/AIN6 |
| `adc-chip` | AD7124 on-chip temperature sensor, in no loop |

| Heater | Type | Limit |
|---|---|---|
| `heater-1` | High power (TPS55287-Q1) | 40 W |
| `heater-2` | Low power | 50 W |

| Loop | Sensor → heater | Target | Enabled |
|---|---|---|---|
| `loop-1` | `sensor-2` → `heater-2` | 35 °C | no |
| `loop-2` | `sensor-1` → `heater-1` | 40 °C | yes |

The `app/` overlay does not yet bind a TPS55287-Q1, so neither heater drives
hardware; see [Hardware](docs/hardware.md#heaters).

## Getting started

Zephyr v4.4.0 (pinned in `west.yml`) needs Zephyr SDK 1.0.

```bash
python3 -m venv ~/zephyr-venv
source ~/zephyr-venv/bin/activate
pip install west

west init -m https://github.com/COO-Utilities/zephyr-hispec-mtc --mr main mtc-workspace
cd mtc-workspace
west update
west zephyr-export
pip install -r zephyr/scripts/requirements-base.txt
west sdk install -t arm-zephyr-eabi
```

Build and flash the controller from `mtc-workspace/zephyr-hispec-mtc`:

```bash
west build -b nucleo_h563zi app --pristine
west flash                    # with STM32CubeProgrammer installed
west flash --runner pyocd     # or with pyOCD
```

A demo builds the same way, e.g. `west build -b nucleo_h563zi demo/penguin_rtd`.
`app/Kconfig` finds the libraries in a folder named `zephyr-hispec-mtc`, so
give `west init` the URL without `.git`.

## Talking to it

**Serial:** the ST-LINK's USB port at 115200 baud carries the log, with every
sensor's temperature after each pass (about 1.2 s), and accepts commands, one
per line: `help`, `loops`, `loop/loop-2/target` to read, `loop/loop-2/target 35`
to set. It reads serial commands once the network is
up and prints their responses while it is connected to the broker.

**MQTT:** the broker is set at build time (`CONFIG_COO_MQTT_BROKER_HOSTNAME`
and `CONFIG_COO_MQTT_BROKER_PORT` in `app/prj.conf`, now `hispec.caltech.edu:1883`);
the board takes its address by DHCP. Requests go to
`cmd/hstempctrl/req/<key>`, responses come back on
`cmd/hstempctrl/resp/<key>`, and each loop publishes
`dt/hstempctrl/loop/<id>/telemetry` every 2 s. The commands are in the
[ICD](docs/icd.md).

## Layout

| Path | Contents |
|---|---|
| `app/` | The controller firmware |
| `lib/` | `config`, `sensors`, `heaters`, `control` (PID), `commands` (command table), `coo_commons` (MQTT, dispatcher, JSON, network) |
| `drivers/regulator/` | TPS55287-Q1 regulator driver |
| `demo/` | Stand-alone apps, one subsystem each |
| `docs/` | Sphinx documentation |

| Demo | Exercises |
|---|---|
| `penguin_rtd` | Both Penguins through `sensor_manager` |
| `multi_rtd_dev` | RTDs on several AD7124 channels |
| `sensor_dev` | One RTD while stepping a heater's power |
| `adc_noise_measurement` | AD7124 noise at different gains |
| `internal_temp` | The AD7124's on-chip temperature sensor |
| `tps55287q1_dev`, `high_current_heater_dev` | The TPS55287-Q1 heater supply |
| `pid_loop` | One closed PID loop, RTD to heater |
| `mqtt_demo` | The `coo_mqtt` client |
| `mqtt_pid` | A PID loop with MQTT telemetry and commands |
| `mqtt_command`, `command_test` | The thermal command table, over MQTT or locally |

## Links

- [Zephyr documentation](https://docs.zephyrproject.org/)
- [West](https://docs.zephyrproject.org/latest/develop/west/index.html)
- [Devicetree guide](https://docs.zephyrproject.org/latest/build/dts/index.html)
