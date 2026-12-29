# Frostbee

Frostbee is a shared firmware platform for battery-powered Zigbee 3.0 devices
based on the nRF52840. It runs on Zephyr and the nRF Connect SDK. Each device
uses the ZBOSS stack as a sleepy end device, stores network credentials in
flash and accepts signed Zigbee OTA updates through MCUboot.

## Supported hardware

Choose the model that matches the installed sensor and display. The model identifier
appears in the Zigbee Basic cluster, the build command and release filenames.

| Model | Sensor | Battery | E-paper | OTA type |
|---|---|---|---|---|
| [FBE_TH_1](docs/FBE_TH_1.md) | SHT40 | LiFePO4 | None | `0x0001` |
| [FBE_WD_1](docs/FBE_WD_1.md) | BME280 | Li-ion | 3.7″ UC8253C, 416×240 | `0x0002` |
| [FBE_WD_2](docs/FBE_WD_2.md) | BME280 | Li-ion | 4.2″ SSD1683, 400×300 | `0x0003` |

All three report temperature, humidity, voltage and estimated charge.
Both weather displays also report pressure in hPa. WD_2 gives outdoor
readings the same space as indoor readings and places pressure below them.
WD_1 supports partial updates. WD_2 uses fast full (about 10 seconds)
for every changed frame and retries once with standard full on error.
The optional minute clock defaults off. Enabling it increases WD_2 energy
use because each changed minute drives the entire panel.
Each model has DEV and PROD builds.

For wiring, PCB details and bench checks, see the [TH guide](docs/FBE_TH_1.md),
[WD_1 guide](docs/FBE_WD_1.md) or [WD_2 guide](docs/FBE_WD_2.md). For firmware, choose a [local build](#build)
or [release artifact](#ci-and-release-artifacts), then follow the
[initial flash instructions](#initial-flash-st-link) and
[Home Assistant setup](#home-assistant-integration).

## Shared hardware

The reference board is an nRF52840 nice!nano v2 clone from AliExpress.
The [board overlay](app/boards/nrf52840dongle_nrf52840.overlay) defines
the common 100 kHz I²C bus and the following connections.

| Function | Pin | Connection |
|---|---|---|
| I²C SDA | P0.24 | Sensor data |
| I²C SCL | P1.00 | Sensor clock |
| Battery ADC | P0.29 (AIN5) | Voltage divider midpoint |
| Application button | P0.31 | Force a reading or reset network state |
| Status LED | P0.15 | Blue, active LOW |

### Battery Voltage Measurement

FBE_TH_1 uses **LiFePO4 1SxP** packs. Any number of parallel cells (for example, 1S1P or 1S2P) works without configuration. Parallel cells increase capacity while pack voltage stays at approximately 3.2 V nominal and up to 3.65 V fully charged, according to the cell specification.

Use a protected pack with suitable overcharge, overdischarge and overcurrent protection. Check that the board power input accepts the entire pack voltage range, including full charge. The permanently connected 100 kΩ / 100 kΩ divider scales the ADC signal only:

```
BAT+ ─── R1 (100kΩ) ─── [P0.29/ADC] ─┬─── R2 (100kΩ) ─── GND
                                      │
                                      └─── C (0.1µF) ─── GND
```

- The divider remains connected between VBAT and GND, drawing approximately 16.5µA at 3.3V
- ADC reads P0.29 whenever a battery measurement is requested

### Estimated charge

Both Zigbee battery attributes start at 0xFF (unknown) until a successful measurement. Voltage reports use 100 mV units. The firmware interpolates directly from measured pack millivolts using integer arithmetic. Each WD rounds to the nearest half percent using the [Li-ion curve](docs/FBE_WD_1.md#battery-and-power). FBE_TH_1 rounds down to half-percent units (0–200) using the following LiFePO4 curve.

| Pack voltage (mV) | Estimated charge |
| ---: | ---: |
| ≤ 2800 | 0% |
| 3000 | 10% |
| 3200 | 30% |
| 3300 | 50% |
| 3400 | 90% |
| ≥ 3450 | 100% |

The 3.45 V full-charge threshold reflects the resting voltage of a charged cell. LiFePO4 voltage changes little across much of the discharge cycle. Load, temperature and rest time can shift the estimate considerably. The 2.80 V empty indication gives an early warning near the steep discharge knee. It does not disconnect the load or replace cell protection.

## Measurements and power management

| Measurement | Sampling interval |
|---|---|
| All environmental channels on the selected model | 600 s (10 min) |
| Battery voltage and estimated charge | 64,800 s (18 h) |

Sampling and Zigbee reporting are separate. The coordinator configures
bindings, change thresholds and reporting intervals. The Zigbee2MQTT
converter requests a 600–3600 s reporting window for TH and 600 s for WD.
WD draws a Polish date, optional local clock, indoor and outdoor measurements,
five history plots and an hourly forecast. See the [WD dashboard and setup](docs/FBE_WD_1.md#dashboard).

The main thread sleeps after initialization. The device normally polls its
parent every 3,000 ms and keeps network state in ZBOSS NVRAM. PROD powers
down unused RAM and disables USB diagnostics. See the model guides for
available current measurements and the [OTA transfer behavior](#ota-throughput-notes-for-sleepy-end-devices)
for temporary polling and reporting changes.

### Application Button (P0.31)

- **Short press (< 1s):** Measures and immediately reports all environmental channels, battery voltage and estimated charge when connected and not updating.
- **Long press (≥ 5s):** Factory reset — leaves network, erases NVRAM, reboots into pairing mode

The board's hardware **RST/nRESET** button only resets the MCU. Use the P0.31
application button for short-press reporting and long-press factory reset.

### Coordinator outage recovery

For a previously commissioned device, loss of the coordinator/parent starts bounded
Zigbee recovery bursts without erasing ZBOSS NVRAM. Burst starts are retried after
5, 10, and then 15 minutes; subsequent retries remain capped at 15 minutes. A short
button press during an outage requests an immediate burst without increasing that
backoff. Factory-new devices and factory-reset commissioning use the normal Zigbee
flow and never enter outage recovery.

WD keeps sampling locally and retains pending battery updates. TH periodic sensor and battery alarms pause while the network is unavailable and resume
after a confirmed rejoin. If an OTA transfer is active when the parent disappears,
the transfer is aborted and sleepy behavior is restored; a later OTA can be started
normally. Dev USB logs distinguish callback queueing, trigger dispatch, and the later
Zigbee lifecycle result, and include the recovery epoch, attempt number, monotonic
timestamp, and next backoff.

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

### Hardware selection

The setup example above runs from the parent directory and builds the
default `FBE_TH_1`. From the repository root, use
`scripts/build <dev|prod> [output-directory] [model]`. Omitting the model
preserves the original commands, including `scripts/build dev` and
`scripts/build prod`. The third argument selects hardware independently
of the profile.

```sh
scripts/build dev  app/build/matrix/TH-dev  FBE_TH_1
scripts/build prod app/build/matrix/TH-prod FBE_TH_1
scripts/build dev  app/build/matrix/WD-dev  FBE_WD_1
scripts/build prod app/build/matrix/WD-prod FBE_WD_1
scripts/build dev  build-panel-FBE_WD_2-dev  FBE_WD_2
scripts/build prod build-panel-FBE_WD_2-prod FBE_WD_2
```

The wrapper uses pristine west sysbuild for `nrf52840dongle/nrf52840`.
Use dedicated output directories. All images include the same
`app/boards/partitions.dtsi`. Swap-by-move reserves a move page and
a trailer page, leaving **450,560 bytes** for the signed image.
The production Zigbee OTA file must be smaller than **300 KiB** for TH or
**350 KiB** for WD. Both profiles check the signed slot capacity, image
integrity, signature and complete SWD image. WD reserves the top 2 KiB
of RAM in both the application and MCUboot.

### DEV and PROD profiles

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

### Signing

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

## CI and release artifacts

Branch pushes test and verify DEV builds for all three models. Each model gets
its own Actions archive with the complete HEX, signed BIN and size report.
Version tags build all three PROD images before publishing a single release.
The release workflow verifies the manufacturer, image type and version
in each OTA header before generating the three-entry index. Each entry uses
a URL pinned to its release tag. The legacy `frostbee.zigbee` alias always
points to `FBE_TH_1`. Use the model-specific filenames for new installations.

| Purpose | Release file |
|---|---|
| Initial SWD flash | `frostbee-<model>-vX.Y.Z-complete.hex` |
| Zigbee update | `frostbee-<model>-vX.Y.Z.zigbee` |

The PROD Actions archive also includes each model’s `-signed.bin` and
`-size.txt` files. Choose the exact model before flashing. SWD mass erase
bypasses the running firmware’s OTA model checks.

## Initial Flash (ST-Link)

The first flash requires an ST-Link (or other SWD debugger) connected to SWDIO, SWDCLK, GND.

> **Note:** This board uses a nice!nano clone with the Adafruit bootloader. The Nordic MBR
> (`nice_nano_mbr.hex`) must be included in the flash image for the CPU to boot. The
> `frostbee_complete.hex` artifact from CI already includes it.

### Using a pre-built production release

Download `frostbee-FBE_TH_1-vX.Y.Z-complete.hex`,
`frostbee-FBE_WD_1-vX.Y.Z-complete.hex` or
`frostbee-FBE_WD_2-vX.Y.Z-complete.hex` from [Releases](https://github.com/kacpersledz/frostbee/releases).
Rename the matching image to `frostbee_complete.hex` for the command below,
or use the HEX from a local `prod` build. Branch artifacts from Actions are development builds for testing only. This command mass-erases credentials:

```bash
# Give yourself 15 seconds to connect ST-Link pins (SWDIO, SWDCLK, GND)
for i in $(seq 1 15); do sleep 1; echo "$i"; done && \
openocd -f interface/stlink.cfg -f target/nrf52.cfg \
  -c "init; reset halt; nrf5 mass_erase; \
      program frostbee_complete.hex verify reset exit"
```

## Home Assistant Integration

| Integration | Setup |
|---|---|
| **Zigbee2MQTT** | External converter required — see [`zigbee2mqtt/`](zigbee2mqtt/README.md) |
| **ZHA** | Use [standard cluster discovery](zha/README.md). The optional quirk is TH-only. |

For Zigbee2MQTT 2.13.0, enable `advanced.enable_external_js: true` in `configuration.yaml`, install the shared converter once for all three models by copying [`frostbee.js`](zigbee2mqtt/frostbee.js) into the Zigbee2MQTT data directory's `external_converters/` subdirectory, and restart Zigbee2MQTT. See the integration guide for Docker and Home Assistant add-on instructions.

For WD, also install [frostbee-display-extension.mjs](zigbee2mqtt/frostbee-display-extension.mjs)
in `external_extensions/`. Update both files together and restart Zigbee2MQTT.
Enable `clock_enabled` on WD for minute refreshes during active hours. The default is off.
The [forecast automation](docs/home-assistant-forecast.yaml) uses the existing
Espressbee MQTT topic. Set the WD device's `weather_entity` to the same entity
and run the automation once. [WD setup and troubleshooting](docs/FBE_WD_1.md#zigbee2mqtt-and-forecast)

## OTA Updates

All models use manufacturer `0x1234`, endpoint 10 and 64-byte blocks.
Select the image type from the [model table](#supported-hardware).
Release files follow `frostbee-<model>-vX.Y.Z.zigbee`. The add-on now packs four
version bytes. To preserve the deployed `major << 24 | minor << 16 | patch`
encoding, the wrapper maps release X.Y.Z to MCUboot X.Y.0+Z, keeping
X.Y.Z in the Basic cluster. Use byte-sized components and tweak zero.
An absent VERSION yields 0.0.0. The Zigbee subelement contains the Nordic
multi-image package with one signed application.

Use separate local OTA feeds for DEV and PROD when model IDs and versions
coincide. A device refuses a same-version image. Deployed devices require
their original signing key.

The client checks both the offer and header IDs. The outer Zigbee header is
outside the MCUboot signature. These checks protect against ordinary
cross-model offers and mismatched headers. They cannot authenticate a
deliberately relabeled signed payload under a shared key. Trial confirmation
also requires the selected sensor to work, plus the original startup,
battery and timing checks. Previously installed clients retain their old
checks until upgraded.

### Trial confirmation and rollback

The pinned DFU target requests BOOT_UPGRADE_TEST. MCUboot validates the
primary and swaps a valid candidate into it. A trial rejects OTA with BUSY,
disables download resume and waits for ADC, the selected sensor, button and FOTA setup,
SKIP_STARTUP handling and a scheduled Zigbee callback. Fresh valid local
readings from every required sensor channel and the battery ADC permit confirmation before 60 s,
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

TH switches to temporary OTA transfer mode at the first progress event. WD switches when the SDK accepts the transfer and shows the OTA indicator. All models then

- remain a sleepy end device and reduce the parent poll interval from 3000 ms to
  500 ms with runtime-safe ZBOSS poll controls
- pause periodic sensor/battery attribute reports while OTA is in progress (to avoid extra unicast traffic competing with OTA blocks)
- ignore short-button forced reports while OTA is in progress (same reason)

Increasing the APS duplicate table from 8 to 32 entries reduces the calculated minimum ZBOSS OTA request interval from 399 ms to 92 ms.
See the [TH measurements](docs/FBE_TH_1.md#historical-measurements) for the observed transfer time and coordinator settings.

How to verify that fast OTA mode is actually active:

- **From dev sensor logs (USB):** after first OTA progress event, look for
  `OTA poll mode: enabled=1 interval=500ms`.
- **From Zigbee2MQTT logs only (no USB):** during OTA, you should no longer see Frostbee periodic measurement publishes, because app reports are paused until OTA ends.
- **From OTA metrics:** compare `update.progress` and `update.remaining` slope before/after this firmware; progress should move more steadily and ETA should drop faster if RF path is healthy.

After an OTA error (or after reboot on success), the device returns to standard sleepy settings.

If OTA is still too slow in your network, the next things to check are usually coordinator/router side limits instead of image format:

- Zigbee2MQTT OTA block request pacing / in-flight block settings
- parent router quality (LQI/RSSI, retries, route changes during transfer)
- 2.4 GHz interference and channel overlap (Wi-Fi vs Zigbee channel)
- OTA file size and logging overhead on both ends

In short: this change is expected to be enough for many SED deployments, but practical speed is still bounded by network quality and coordinator policy.

## Hardware validation

Use a spare device and keep SWD available. Follow the sensor-specific checks
in the [TH guide](docs/FBE_TH_1.md#hardware-validation) or
[WD_1 guide](docs/FBE_WD_1.md#hardware-validation) or [WD_2 guide](docs/FBE_WD_2.md#hardware-validation) alongside these steps.

1. Flash the matching complete HEX over SWD. For DEV, open USB CDC with DTR.
   Pair and verify the Basic model, measurement servers on endpoint 1 and
   the OTA client on endpoint 10.
2. Observe 600 s samples and configured reports for a full hour. Check
   short-button reporting. Test the five-second reset on a disposable pairing.
3. Compare ADC voltage with a meter, check the model-specific percentage and observe
   the 18-hour battery cycle. For current measurements use PROD with USB
   and the debugger disconnected. Include idle time, parent poll pulses
   and recovery after coordinator loss.
4. Offer a wrong-type image and verify rejection. With a newer same-model
   image, check transfer, reporting suspension, reboot, confirmation and
   reporting resumption. Test interruption and failed-trial rollback.
   See [qualification](QUALIFICATION.md) for the simulator and hardware checks.

## Project Structure

```
frostbee/
├── docs/                           # Model wiring and hardware validation
├── app/
│   ├── src/
│   │   ├── main.c                  # Main application
│   │   ├── battery.h               # ADC filtering and charge estimation
│   │   ├── zb_frostbee.h           # Zigbee cluster definitions
│   │   ├── zb_mem_config_custom.h  # ZBOSS memory config
│   │   └── zboss_mem_globals.c     # ZBOSS memory globals
│   ├── boards/
│   │   ├── nrf52840dongle_nrf52840.overlay  # Board pin assignments
│   │   ├── weather.dtsi            # Shared BME280 and display wiring
│   │   ├── FBE_WD_*.overlay        # Display controller and BUSY polarity
│   │   ├── no-usb.overlay          # Production USB disablement
│   │   └── partitions.dtsi         # Shared flash layout
│   ├── sysbuild/
│   │   ├── mcuboot.conf            # MCUboot sysbuild overrides
│   │   └── mcuboot.overlay         # MCUboot board overrides
│   ├── nice_nano_mbr.hex           # Nordic MBR (4KB, required for ST-Link flash)
│   ├── weather.conf                # Shared WD sensor settings
│   ├── FBE_WD_*.conf               # WD OTA image types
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
├── scripts/                       # SDK setup, build, verification and release packaging
├── tests/                         # Battery, trial, simulator, variant, converter and release tests
├── zigbee2mqtt/                    # Z2M external converter
├── zha/                            # ZHA optional quirk
└── QUALIFICATION.md                # Qualification scope and results
```

## License

MIT
