# frostbee

Outdoor Zigbee temperature and humidity sensor based on the nRF52840 (nice!nano clone).

Built with Zephyr RTOS / nRF Connect SDK, using the SHT40 or BME280 sensor and ZBOSS Zigbee stack (Sleepy End Device). Supports Zigbee OTA firmware updates via MCUboot.

The default hardware is `FBE_TH_1`. [Weather Display 1](WEATHER.md) (`FBE_WD_1`)
uses a BME280 and adds atmospheric pressure. This revision has no display.
The SHT40 wiring and PCB below apply to TH only.

## Features

- 🌡️ **Temperature & Humidity** — Sensirion SHT40 sensor (±0.2°C, ±1.8% RH accuracy)
- 🔋 **Battery monitoring** — LiFePO4 1SxP voltage and estimated charge via ADC
- 🐝 **Zigbee 3.0** — Sleepy end device with persistent network storage
- ⏱️ **Power optimized** — 10-minute sensor reads, 18-hour battery reads
- 🔘 **Reset button** — Short press: immediate measurement and reporting, Long press (5s): factory reset
- 🏠 **Home Assistant** — Works with ZHA and Zigbee2MQTT (external converter required)
- 🔄 **Zigbee OTA** — Firmware updates over the air via MCUboot (no programmer needed after initial flash)

## Hardware

- **Board:** nRF52840 (nice!nano v2 clone from AliExpress)
- **Sensor:** Sensirion SHT40-AD1B (I2C address 0x44)
- **PCB:** Single-layer SHT40 carrier board — see [`pcb/sht40/`](pcb/sht40/) for the KiCad project

### Pin Assignment

| Function | Pin | Description |
|----------|-----|-------------|
| **I2C SDA** | P0.24 | SHT40 sensor data |
| **I2C SCL** | P1.00 | SHT40 sensor clock (100 kHz) |
| **Battery ADC** | P0.29 (AIN5) | Battery voltage measurement |
| **Application Button** | P0.31 | Factory reset / force read |
| **Status LED** | P0.15 | Blue LED (active LOW) |

### Battery Voltage Measurement

Frostbee supports only **LiFePO4 1SxP** packs. Any number of parallel cells (for example, 1S1P or 1S2P) works without configuration. Parallel cells increase capacity while pack voltage stays at approximately 3.2 V nominal and up to 3.65 V fully charged, according to the cell specification.

Use a protected pack with suitable overcharge, overdischarge and overcurrent protection. Check that the board power input accepts the entire pack voltage range, including full charge. The permanently connected 100 kΩ / 100 kΩ divider scales the ADC signal only:

```
BAT+ ─── R1 (100kΩ) ─── [P0.29/ADC] ─┬─── R2 (100kΩ) ─── GND
                                      │
                                      └─── C (0.1µF) ─── GND
```

- The divider remains connected between VBAT and GND, drawing approximately 16.5µA at 3.3V
- ADC reads P0.29 whenever a battery measurement is requested

### Estimated charge

Both Zigbee battery attributes start at 0xFF (unknown) until a successful measurement. Voltage reports use 100 mV units. The firmware interpolates directly from measured pack millivolts using integer arithmetic, rounding down to half-percent units (0–200).

| Pack voltage (mV) | Estimated charge |
| ---: | ---: |
| ≤ 2800 | 0% |
| 3000 | 10% |
| 3200 | 30% |
| 3300 | 50% |
| 3400 | 90% |
| ≥ 3450 | 100% |

The 3.45 V full-charge threshold reflects the resting voltage of a charged cell. LiFePO4 voltage changes little across much of the discharge cycle. Load, temperature and rest time can shift the estimate considerably. The 2.80 V empty indication gives an early warning near the steep discharge knee. It does not disconnect the load or replace cell protection.

### Measurement Intervals

| Measurement | Interval |
|-------------|----------|
| Temperature, humidity and WD pressure | 600s (10 min) |
| Battery Voltage | 64800s (18h) |

### Historical FBE_TH_1 current measurements

FBE_WD_1 power consumption has not been measured. On the original TH test device, the prod firmware draws approximately **48.35 µA at idle** and **66.2 µA on average**, including regular Zigbee activity.

### Application Button (P0.31)

- **Short press (< 1s):** Measures and immediately reports temperature, humidity, battery voltage, charge and (on WD) pressure when connected and not updating.
- **Long press (≥ 5s):** Factory reset — leaves network, erases NVRAM, reboots into pairing mode

The board's hardware **RST/nRESET** button only resets the MCU. Use the P0.31
application button for short-press reporting and long-press factory reset.

## Flash Layout

```
0x000000 - 0x001000  Nordic MBR       (  4 KB)  — CPU boot entry point
0x001000 - 0x011000  MCUboot          ( 64 KB)  — OTA bootloader
0x011000 - 0x081000  Primary slot     (448 KB)  — running firmware
0x081000 - 0x0f1000  Secondary slot   (448 KB)  — OTA staging area
0x0f1000 - 0x0f9000  ZBOSS NVRAM      ( 32 KB)  — Zigbee network data
0x0f9000 - 0x100000  ZBOSS product cfg( 28 KB)  — Zigbee product config
```

## Build

Use Linux x86-64 with Python 3.12, Git, GCC, OpenSSL, curl and xz. From a
fresh directory containing the checkout as `frostbee/`, install the Arm
toolchain and the west modules needed by the dongle. The Zigbee Add-on
v1.4.1 manifest imports NCS v3.4.2 LTS (Zephyr 4.4.2, MCUboot ncs-v3.4.2)
and ships ZBOSS 4.2.7.1. The setup script checks the Zephyr SDK 1.0.1
archives and GCC 14.3.0.

```bash
python3.12 -m venv .venv
source .venv/bin/activate
frostbee/scripts/setup
export SDK_DIR="$PWD/sdk" ZEPHYR_SDK_INSTALL_DIR="$PWD/zephyr-sdk-1.0.1"
# Optional for either profile, before building
# export MCUBOOT_SIGNING_KEY=/absolute/path/to/fleet.pem
printf 'VERSION_MAJOR = 1\nVERSION_MINOR = 0\nPATCHLEVEL = 0\nVERSION_TWEAK = 0\n' > frostbee/app/VERSION
frostbee/scripts/build dev build-dev
frostbee/scripts/build prod build-prod
sed -i 's/PATCHLEVEL = 0/PATCHLEVEL = 1/' frostbee/app/VERSION
frostbee/scripts/build prod build-next
```

The wrapper uses pristine west sysbuild for `nrf52840dongle/nrf52840`.
Use dedicated output directories. Both images include the same
`app/boards/partitions.dtsi`. Swap-by-move reserves a move page and
a trailer page, leaving **450,560 bytes** for the signed image.
The dev profile enables Zephyr's USB device next stack, CDC ACM console,
DTR wait and diagnostic logs. The prod app omits USB, serial, logs,
printk, banners and floating-point formatting. Both retain the FPU.
MCUboot has no USB or serial recovery in either profile. Keep SWD available.

Use `frostbee_complete.hex` for SWD, `app/zephyr/zephyr.signed.bin` for
inspection and the top-level `*.zigbee` for OTA. See `size.txt` for sizes,
addresses, hashes and the Zigbee `dateCode`. The build sets `dateCode` to
the UTC date (`YYYYMMDD`) and honors `SOURCE_DATE_EPOCH`.
The wrapper verifies both linked images, signature,
OTA body and HEX before packaging. See [qualification](QUALIFICATION.md)
for test scope, measurements and unresolved risks.

### Signing and CI

Both profiles and release builds use the same ECDSA P-256 key for signing
the application and embedding the verification key in MCUboot. Set
`MCUBOOT_SIGNING_KEY` to a PEM file path locally or store the PEM contents
in the GitHub Actions secret of that name. Keep the private key outside
the checkout and logs. Only allow trusted users to change workflows or
push branches with access to this secret.

If unset, all builds use the SDK's `root-ec-p256.pem`. **Anyone can sign
firmware with this public example key.** Signature checks still run, but
they cannot establish who published the firmware. Use a protected fleet
key for deployed devices. Compare the public key hashes in `size.txt`
and increase the OTA version for each upgrade. Changing the trusted key
requires installing the corresponding loader over SWD.

Branch pushes test and verify DEV builds for both models. Each model gets
its own Actions archive with the complete HEX, signed BIN and size report.
Version tags build both PROD images before publishing a single release.
The release workflow verifies the manufacturer, image type and version
in each OTA header before generating the two-entry index. Each entry uses
a URL pinned to its release tag. The legacy `frostbee.zigbee` alias always
points to TH. See [hardware selection and build commands](WEATHER.md).

## Initial Flash (ST-Link)

The first flash requires an ST-Link (or other SWD debugger) connected to SWDIO, SWDCLK, GND.

> **Note:** This board uses a nice!nano clone with the Adafruit bootloader. The Nordic MBR
> (`nice_nano_mbr.hex`) must be included in the flash image for the CPU to boot. The
> `frostbee_complete.hex` artifact from CI already includes it.

### Using a pre-built production release

Download `frostbee-FBE_TH_1-vX.Y.Z-complete.hex` or
`frostbee-FBE_WD_1-vX.Y.Z-complete.hex` from [Releases](../../releases).
Rename the matching image to `frostbee_complete.hex` for the command below,
or use the HEX from a local `prod` build. Branch artifacts from Actions are development builds for testing only. This command mass-erases credentials:

```bash
# Give yourself 15 seconds to connect ST-Link pins (SWDIO, SWDCLK, GND)
for i in $(seq 1 15); do sleep 1; echo "$i"; done && \
openocd -f interface/stlink.cfg -f target/nrf52.cfg \
  -c "init; reset halt; nrf5 mass_erase; \
      program frostbee_complete.hex verify reset exit"
```

## OTA Updates

Both models use manufacturer 0x1234, endpoint 10 and 64-byte blocks.
FBE_TH_1 keeps image type 0x0001. FBE_WD_1 uses 0x0002.
Release files follow `frostbee-<model>-vX.Y.Z.zigbee`. The add-on now packs four
version bytes. To preserve the deployed `major << 24 | minor << 16 | patch`
encoding, the wrapper maps release X.Y.Z to MCUboot X.Y.0+Z, keeping
X.Y.Z in the Basic cluster. Use byte-sized components and tweak zero.
An absent VERSION yields 0.0.0. The Zigbee subelement contains the Nordic
multi-image package with one signed application.

The pinned DFU target requests BOOT_UPGRADE_TEST. MCUboot validates the
primary and swaps a valid candidate into it. A trial rejects OTA with BUSY,
disables download resume and waits for ADC, the selected sensor, button and FOTA setup,
SKIP_STARTUP handling and a scheduled Zigbee callback. Fresh valid local
temperature, humidity, battery and (for WD) pressure readings permit confirmation before 60 s,
even without a coordinator. Only a trial arms the one-shot 65 s reset
timer. Initialization or confirmation failure triggers a reset. Successful
image_ok readback stops the timer. Confirmed startup tolerates button
failure and returns initialization errors without forcing a restart.
Main sleeps indefinitely after setup. A software timer requires a working
clock and interrupt handling. A CPU lockup may require an external reset
or power cycle. On reset MCUboot reverts an
unconfirmed trial. A write that actually persisted despite a readback
error can leave the trial confirmed. Initial SWD installs lack a fallback.
OTA retains the loader and credentials, so upgrading an older device via
OTA alone cannot install new MCUboot protections.

### Z2M automatic OTA configuration

Add to `configuration.yaml`:

```yaml
ota:
  zigbee_ota_override_index_location: https://raw.githubusercontent.com/kacpersledz/frostbee/master/ota_index.json
  update_check_interval: 1440
```

### OTA throughput notes for sleepy end devices

Frostbee is a **Sleepy End Device (SED)** in normal runtime, so parent polling is intentionally sparse to save battery.
During OTA this can make transfer look stalled (very small progress and huge ETA), even when packaging and headers are correct.

Current app runtime switches to a temporary OTA transfer mode when download progress starts:

- remain a sleepy end device and reduce the parent poll interval from 3000 ms to
  500 ms with runtime-safe ZBOSS poll controls
- pause periodic sensor/battery attribute reports while OTA is in progress (to avoid extra unicast traffic competing with OTA blocks)
- ignore short-button forced reports while OTA is in progress (same reason)

Increasing the APS duplicate table from 8 to 32 entries reduces the calculated minimum ZBOSS OTA request interval from 399 ms to 92 ms.
With this change and Zigbee2MQTT’s **Image block response delay** manually set to **100 ms**, the measured update took approximately **23 minutes**, compared with approximately 60 minutes previously.

How to verify that fast OTA mode is actually active:

- **From dev sensor logs (USB):** after first OTA progress event, look for
  `OTA poll mode: enabled=1 interval=500ms`.
- **From Zigbee2MQTT logs only (no USB):** during OTA, you should no longer see Frostbee periodic measurement publishes, because app reports are paused until OTA ends.
- **From OTA metrics:** compare `update.progress` and `update.remaining` slope before/after this firmware; progress should move more steadily and ETA should drop faster if RF path is healthy.

After an OTA error (or after reboot on success), the device returns to standard sleepy settings.

### Coordinator outage recovery

For a previously commissioned device, loss of the coordinator/parent starts bounded
Zigbee recovery bursts without erasing ZBOSS NVRAM. Burst starts are retried after
5, 10, and then 15 minutes; subsequent retries remain capped at 15 minutes. A short
button press during an outage requests an immediate burst without increasing that
backoff. Factory-new devices and factory-reset commissioning use the normal Zigbee
flow and never enter outage recovery.

Periodic sensor and battery alarms pause while the network is unavailable and resume
after a confirmed rejoin. If an OTA transfer is active when the parent disappears,
the transfer is aborted and sleepy behavior is restored; a later OTA can be started
normally. Dev USB logs distinguish callback queueing, trigger dispatch, and the later
Zigbee lifecycle result, and include the recovery epoch, attempt number, monotonic
timestamp, and next backoff.

If OTA is still too slow in your network, the next things to check are usually coordinator/router side limits instead of image format:

- Zigbee2MQTT OTA block request pacing / in-flight block settings
- parent router quality (LQI/RSSI, retries, route changes during transfer)
- 2.4 GHz interference and channel overlap (Wi-Fi vs Zigbee channel)
- OTA file size and logging overhead on both ends

In short: this change is expected to be enough for many SED deployments, but practical speed is still bounded by network quality and coordinator policy.

## Home Assistant Integration

| Integration | Setup |
|---|---|
| **Zigbee2MQTT** | External converter required — see [`zigbee2mqtt/`](zigbee2mqtt/) |
| **ZHA** | Works out of the box; optional quirk in [`zha/`](zha/) |

For Zigbee2MQTT 2.13.0, enable `advanced.enable_external_js: true` in `configuration.yaml`, copy [`frostbee.js`](zigbee2mqtt/frostbee.js) into the Zigbee2MQTT data directory's `external_converters/` subdirectory, and restart Zigbee2MQTT. See the integration guide for Docker and Home Assistant add-on instructions.

## Project Structure

```
frostbee/
├── app/
│   ├── src/
│   │   ├── main.c                  # Main application
│   │   ├── battery.h               # ADC filtering and charge estimation
│   │   ├── zb_frostbee.h           # Zigbee cluster definitions
│   │   ├── zb_mem_config_custom.h  # ZBOSS memory config
│   │   └── zboss_mem_globals.c     # ZBOSS memory globals
│   ├── boards/
│   │   ├── nrf52840dongle_nrf52840.overlay  # Board pin assignments
│   │   ├── no-usb.overlay          # Production USB disablement
│   │   └── partitions.dtsi         # Shared flash layout
│   ├── sysbuild/
│   │   ├── mcuboot.conf            # MCUboot sysbuild overrides
│   │   └── mcuboot.overlay         # MCUboot board overrides
│   ├── nice_nano_mbr.hex           # Nordic MBR (4KB, required for ST-Link flash)
│   ├── dev.conf                    # Development profile
│   ├── prod.conf                   # Production profile
│   ├── prj.conf                    # Shared Zephyr configuration
│   └── sysbuild.conf               # Sysbuild configuration (MCUboot enabled)
├── .github/workflows/
│   ├── build.yml                   # Development build on branch pushes
│   └── release.yml                 # Release on version tags
├── pcb/
│   └── sht40/                      # Single-layer SHT40 PCB (KiCad)
│       ├── README.md               # PCB documentation and third-party license
│       ├── frostbee_v1.kicad_pro   # KiCad project
│       ├── frostbee_v1.kicad_sch   # Schematic
│       └── frostbee_v1.kicad_pcb   # PCB layout
├── scripts/                       # SDK setup, build and verification
├── tests/                         # Battery, trial and simulator tests
├── zigbee2mqtt/                    # Z2M external converter
├── zha/                            # ZHA optional quirk
└── QUALIFICATION.md                # Qualification scope and results
```

## License

MIT
