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

The bus runs at 1 MHz. `active-device = <1>` selects the AD7124-8.

## Penguin PT1000 sensors

Each Penguin is a 4-wire PT1000 measured ratiometrically: an excitation
current flows through the RTD and on through the reference resistor R1
(5.1 kΩ) into REFIN1, so the reading is independent of the current's exact
value.

| Sensor | ADC channel | Sense (+ / −) | Excitation |
|---|---|---|---|
| `sensor-1` | 0 | AIN10 / AIN9 | IOUT0, 250 µA on AIN8 |
| `sensor-2` | 1 | AIN5 / AIN6 | IOUT1, 250 µA on AIN7 |

Both excitation currents flow through R1, so the firmware's
`reference_resistance` is 2 × R1 = 10.2 kΩ. Resistance converts to
temperature linearly with α = 0.00385/°C,
T = (R − 1000 Ω) / 3.85 Ω/°C, which drifts from the PT1000 curve away from
0 °C.

The AD7124's on-chip sensor is read on channel 2 as `adc-chip` (internal
2.5 V reference, so the overlay sets `reference-enable`) and converted with
the datasheet formula T = (code − 0x800000) / 13584 − 272.5 °C. It is in no
control loop; it reports the board temperature near the ADC.

`zephyr,current-source-pin` packs the excitation into two bytes: the first is
the IOUT index (bit 3) and current (bits 2:0, 3 = 250 µA), the second the
output pin.

## ADC configuration

The overlay sets only the channels, buffers and excitation; the rest are the
Zephyr driver defaults.

| Setting | Value |
|---|---|
| Operating mode | Continuous conversion, sequencing the enabled channels |
| Power mode | Low power (76.8 kHz master clock) |
| Filter | SINC4 |
| Output data rate | 10 SPS (`ADC_ACQ_TIME_DEFAULT`) |
| Polarity, gain | Bipolar, 1 |
| Reference | External REFIN1, buffered |
| Inputs | Buffered |

With more than one channel enabled the AD7124 cycles through them, and each
conversion after a channel switch waits for the SINC4 filter to settle:
4 / 10 SPS = 400 ms. A pass over N sensors therefore takes 0.4 s × N, about
1.2 s for the two Penguins and the chip sensor. The sensor thread
then sleeps 500 ms before the next pass.

The 10 SPS rate puts the filter notches on multiples of 10 Hz, rejecting both
50 Hz and 60 Hz mains. The rate per channel is set with
`zephyr,acquisition-time = <ADC_ACQ_TIME(ADC_ACQ_TIME_TICKS, sps)>`, up to
2400 SPS in low power; the `power-mode` property raises the ceiling to
4800 SPS (mid) or 19200 SPS (full). Per sensor the rate is
ODR / (4 × N) with SINC4.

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
