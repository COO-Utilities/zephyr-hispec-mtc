# Hardware

The firmware in `app/` targets a NUCLEO-H563ZI with an AD7124-8 ADC for the
temperature sensors and TPS55287-Q1 buck-boost converters for the heaters.

## AD7124 on SPI1

| Signal | Pin |
|---|---|
| SCK | PA5 |
| MISO | PG9 |
| MOSI | PB5 |
| CS (active low) | PD14 |

The bus runs at 1 MHz. The overlay uses the in-repo `hispec,ad7124` driver
(`drivers/adc/hispec_ad7124/`), written for the AD7124-8.

## Penguin PT1000 sensors

Each Penguin is a 4-wire PT1000 measured ratiometrically: an excitation
current flows through the RTD and on through the reference resistor R1
(5.1 kΩ) into REFIN1, so the reading is independent of the current's exact
value.

| Sensor | ADC channel | Sense (+ / −) | Excitation |
|---|---|---|---|
| `sensor-1` | 0 | AIN10 / AIN9 | IOUT0, 250 µA on AIN8 |
| `sensor-2` | 1 | AIN5 / AIN6 | IOUT1, 250 µA on AIN7 |

Only the RTD being converted is excited, so R1 carries one current and
`reference-milliohms` is R1. Resistance converts to temperature with the
IEC 60751 Callendar-Van Dusen curve, then the sensor's two-point calibration:
T = T_CVD × (1 + `gain-error-ppm` / 10⁶) + `offset-millikelvin` / 1000.

Each RTD is a `hispec,pt-rtd` node in the overlay (`sensor-id`, `io-channels`,
`r0-ohms`, `reference-milliohms`, calibration); `app/` builds its sensor list
from them. Adding an RTD takes an ADC channel and a node, no code. An
AD7124-8 takes up to five 4-wire RTDs (three pins each, REFIN1 dedicated).

The AD7124's on-chip sensor is read on channel 2 as `adc-chip` (internal
2.5 V reference, kept on by the driver) and converted with the datasheet
formula T = (code − 0x800000) / 13584 − 272.5 °C. It is in no control loop;
it reports the board temperature near the ADC.

`zephyr,current-source-pin` packs the excitation into two bytes: the first is
the IOUT index (bit 3) and current (bits 2:0, 3 = 250 µA), the second the
output pin.

## ADC configuration

| Setting | Value |
|---|---|
| Operating mode | Single conversion per read, one channel at a time |
| Excitation | Only the converted channel's, on 1 ms before the conversion and off after |
| Power mode | Low power (76.8 kHz master clock), `power-mode` property |
| Filter | SINC4 |
| Output data rate | 30 SPS (`ADC_ACQ_TIME_DEFAULT`) |
| Polarity, gain | Bipolar, 1 |
| Reference, inputs | Buffered on REFIN1 and REFIN2 channels, unbuffered otherwise |

Each read is one settled conversion, 4 / 30 SPS ≈ 133 ms, so a pass over the
two Penguins and the chip sensor takes about 0.4 s and five RTDs about
0.67 s. Each ADC has its own sensor thread on a 1 s period, so ADCs convert
in parallel.

The 30 SPS rate puts the filter notches on multiples of 30 Hz, rejecting
60 Hz mains. The rate per channel is set with
`zephyr,acquisition-time = <ADC_ACQ_TIME(ADC_ACQ_TIME_TICKS, sps)>`, up to
2400 SPS in low power, 4800 SPS mid and 19200 SPS full.

## Heaters

| Heater | Type | Default limit | Driver |
|---|---|---|---|
| `heater-1` | High power | 40 W into 30 Ω | TPS55287-Q1 output voltage |
| `heater-2` | Low power | 50 W into 10 Ω | None yet |

A high-power heater is driven by setting its TPS55287-Q1's output voltage for
the requested power. The `app/` overlay does not yet describe a TPS55287-Q1,
so `heater-1` reports an error status at boot and neither heater drives
hardware: the control loops compute and log their output only.
`demo/tps55287q1_dev` and `demo/high_current_heater_dev` exercise the
converter on its own.

## Serial console

The Nucleo's ST-LINK provides a USB virtual COM port at 115200 baud, 8N1,
carrying the log and the serial command interface (see the
[ICD](icd.md)). On Linux it appears as `/dev/ttyACM0`; on FreeBSD (including
TwinCAT/BSD) as `/dev/cuaU0`, readable by root or the `dialer` group:

```bash
stty -f /dev/cuaU0.init 115200 raw   # FreeBSD resets settings on close
cat /dev/cuaU0
```
