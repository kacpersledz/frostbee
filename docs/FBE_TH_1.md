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

The [single-layer carrier PCB](../pcb/README.md#fbe_th_1) uses the SuperMini
nRF52840 footprint. Open the [KiCad 10 project](../pcb/fbe_th_1/frostbee_v1.kicad_pro)
to inspect the [schematic](../pcb/fbe_th_1/frostbee_v1.kicad_sch) and
[front copper layout](../pcb/fbe_th_1/frostbee_v1.kicad_pcb). The PCB guide
includes the footprint library and license information.

Follow the [shared pin assignments](../README.md#shared-hardware) for the
ADC, application button and status LED. Use a protected LiFePO4 1SxP pack
and the [specified divider](../README.md#battery-voltage-measurement).

## Battery and power

FBE_TH_1 uses **LiFePO4 1SxP** packs. Any number of parallel cells (for example, 1S1P or 1S2P) works without configuration. Parallel cells increase capacity while pack voltage stays at approximately 3.2 V nominal and up to 3.65 V fully charged, according to the cell specification.

FBE_TH_1 rounds down to half-percent units (0–200) using the following LiFePO4 curve.

| Pack voltage (mV) | Estimated charge |
| ---: | ---: |
| ≤ 2800 | 0% |
| 3000 | 10% |
| 3200 | 30% |
| 3300 | 50% |
| 3400 | 90% |
| ≥ 3450 | 100% |

The 3.45 V full-charge threshold reflects the resting voltage of a charged cell. LiFePO4 voltage changes little across much of the discharge cycle. Load, temperature and rest time can shift the estimate considerably. The 2.80 V empty indication gives an early warning near the steep discharge knee. It does not disconnect the load or replace cell protection.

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
   `0x0001` uses the original signing key. Test rejection of both WD types
   (`0x0002` and `0x0003`) on a spare device running the updated client.
