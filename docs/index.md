# HISPEC MTC

Zephyr firmware for the HISPEC multichannel temperature controller: PID loops
that read RTDs through an AD7124 ADC and drive heaters through TPS55287-Q1
converters, commanded over MQTT 5 or the serial console. Building and
flashing are in the
[README](https://github.com/COO-Utilities/zephyr-hispec-mtc#readme).

```{toctree}
:maxdepth: 2

architecture
icd
hardware
```
