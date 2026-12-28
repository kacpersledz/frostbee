# FBE_TH_1 · Temperature and humidity sensor

`FBE_TH_1` is the original outdoor Frostbee sensor and the default
[build selection](../README.md#hardware-selection). Its Sensirion
SHT40-AD1B measures temperature (±0.2 °C) and relative humidity
(±1.8 % RH). It has no pressure channel or display.

## Sensor wiring and PCB

The Zephyr SHT4X driver uses address `0x44` on the 100 kHz I²C bus.
The [board overlay](../app/boards/nrf52840dongle_nrf52840.overlay)
sets repeatability to 2.

| SHT40 | nRF52840 board |
|---|---|
| VDD | 3.3 V |
| GND | Common ground |
| SDA | P0.24 |
| SCL | P1.00 |

The [single-layer carrier PCB](../pcb/sht40/README.md) uses the SuperMini
nRF52840 footprint. Open the [KiCad 10 project](../pcb/sht40/frostbee_v1.kicad_pro)
to inspect the [schematic](../pcb/sht40/frostbee_v1.kicad_sch) and
[front copper layout](../pcb/sht40/frostbee_v1.kicad_pcb). The PCB guide
includes the footprint library and license information.

Follow the [shared pin assignments](../README.md#shared-hardware) for the
ADC, application button and status LED. Use a protected LiFePO4 1SxP pack
and the [specified divider](../README.md#battery-voltage-measurement).
The charge estimate assumes the LiFePO4 discharge curve.

## Historical measurements

The original TH test device running PROD drew approximately **48.35 µA
at idle** and **66.2 µA on average**, including regular Zigbee activity.
These readings apply to that test setup only.

With the APS duplicate table increased from 8 to 32 entries and
Zigbee2MQTT’s **Image block response delay** manually set to **100 ms**,
the measured OTA update took approximately **23 minutes**, compared with
approximately **60 minutes** previously. See the [transfer notes](../README.md#ota-throughput-notes-for-sleepy-end-devices)
for factors affecting other networks.

## Hardware validation

1. Follow the [shared bench checks](../README.md#hardware-validation).
   Confirm the Basic model is `FBE_TH_1` and endpoint 1 exposes temperature
   and humidity without a pressure server.
2. Compare both sensor readings against a nearby reference. A short press
   should deliver both readings plus battery voltage and percentage.
3. For an existing installation, verify that a newer TH image of type
   `0x0001` uses the original signing key. Test rejection of a WD offer
   (`0x0002`) on a spare device running the updated client.
