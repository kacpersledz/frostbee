# FBE_WD_2 · Weather Display 2

FBE_WD_2 uses a **4.2-inch SSD1683 400×300 BWR panel**. Frostbee currently
renders only black and white. SSD1683 BW panels are neither officially
supported nor validated.

The two columns show indoor and outdoor temperature and humidity with independent
outdoor freshness markers. The bottom section shows current pressure,
its 24-hour change and the full-width history. The five plots use the same
48 half-hour slots and gaps as [WD_1](FBE_WD_1.md#dashboard).

![WD_2 dashboard](dashboard/FBE_WD_2/normal.png)
![WD_2 dark mode](dashboard/FBE_WD_2/dark.png)

[No outdoor readings](dashboard/FBE_WD_2/no-outside.png) ·
[Stale readings](dashboard/FBE_WD_2/stale-outside.png) ·
[Missing forecast](dashboard/FBE_WD_2/no-forecast.png) ·
[Clock](dashboard/FBE_WD_2/clock.png) ·
[OTA](dashboard/FBE_WD_2/ota.png) ·
[Unknown battery](dashboard/FBE_WD_2/battery-unknown.png)

WD_2 uses the [same carrier PCB as WD_1](../pcb/README.md#fbe_wd).

Use the shared [Zigbee2MQTT and forecast instructions](FBE_WD_1.md#zigbee2mqtt-and-forecast)
and [Li-ion power setup](FBE_WD_1.md#battery-and-power). Install the updated
converter and display extension together. The display is fixed at build time.

## Wiring

Use a regulated 3.3 V SPI display module with the appropriate panel drive
circuit. Confirm the module revision, voltage and BUSY polarity before power-up.
Both WD variants use the same [SuperMini header positions and routing](FBE_WD_1.md#weact-37-inch-bw-bench-wiring). WD_2 reverses the BUSY sense.

| Module signal | Board label | nRF52840 | Function |
|---|---|---|---|
| DIN | 006 | P0.06 | MOSI |
| CLK | 008 | P0.08 | SCK |
| CS | 011 | P0.11 | Active low |
| D/C | 104 | P1.04 | High for data |
| RES | 106 | P1.06 | Active low |
| BUSY | 002 | P0.02 | Active high, pull-down during use |
| VCC | VCC | | Regulated 3.3 V |
| GND | GND | | Common ground |

SPIM2 uses mode 0, MSB first, 4 MHz and no MISO. Connect BME280 SDA to
P0.24, SCL to P1.00, VDD/VDDIO and CSB to 3.3 V and SDO to ground
(address 0x76). Use I²C pull-ups to 3.3 V. Keep the battery divider on
P0.29, button on P0.31 and active-low LED on P0.15.

## Build and installation

With the [SDK environment](../README.md#build) active, run from the repository root.

```sh
scripts/build dev build-FBE_WD_2-dev FBE_WD_2
scripts/build prod build-FBE_WD_2-prod FBE_WD_2
```

Use the selected directory's `frostbee_complete.hex` for [initial SWD
installation](../README.md#initial-flash-st-link). Mass erase removes network
credentials. For releases select `frostbee-FBE_WD_2-vX.Y.Z-complete.hex`
or the matching `.zigbee` file with manufacturer 0x1234 and type 0x0003.
Keep the signing key consistent with the installed bootloader. The default
SDK key is public and suitable only for testing.

## Full refresh

**WD_2 does not support partial refresh.** RAM strip writes only reduce
memory usage. They do not update any part of the screen independently.
Every draw uses fast full refresh (about 10 s) with one standard full
fallback on error.

All nine standalone diagnostic checks passed on the WeAct Studio BWR
SSD1683 marked `HINK-E042A07-A3 DEN 2549` (listing 1005008461198386).
The operator confirmed successive images, erasure, white background,
black density and wake from deep sleep. No visible abnormalities were
reported. The maintainer also successfully tested the PROD dashboard on hardware
with the shared GPIO mapping above.

The [driver](../app/src/ssd1683.c) resets high/low/high for 10 ms each,
waits for idle, sends 12, waits 10 ms and checks idle again. It sets
01=2B0100, 3C=05 and 18=80. Setup selects 11=03, X bytes 0–49,
Y rows 0–299 and origin (0,0). For 24 the driver renders each 16-column
strip once into 608 bytes and transposes it into a reusable 600-byte
static buffer. Each of the 25 windows starts at its left byte and row 0,
with X advancing first across two bytes per row (white = 1). The driver
then restores the full window and origin, issues 26 once and streams
25 zeroed buffers in both themes. These windows control RAM writes only.
The entire panel refreshes on every draw.

Each activation writes 22 then issues 20. The fast path writes 1A=5A00,
activates 91, waits for completion, sleeps **2 ms**, then activates C7.
The temperature code selects a waveform independently of ambient temperature.
Check idle before each activation. Sample BUSY every 50 µs for up to 2 ms
for 91 (a missed short pulse is allowed) or 1 s for C7/F7 (high required).
Wait up to 30 s for idle per wait. Sleep with 10=03 and wait 100 ms.

On error retry once from reset with both planes and internal-temperature F7
(about 19.2 s). A second failure triggers best-effort reset and sleep and
invalidates the snapshot. BUSY cannot detect an incorrect visible result.
The minute clock defaults off. During active hours, each changed minute
flashes the whole panel even though only the header content changes.
This increases energy consumption. Leave the clock off to minimize draws.
Only WD_1 exposes `partial_refreshes_before_full`. See the
[differential refresh research](SSD1683-research.md).

The standalone DEV test uses `SSD1683_DIAGNOSTIC=fast` and a dedicated
build directory. Keep the verified HEX separate from ordinary builds.
Run `python3 tests/ssd1683_fast.py` and `sh tests/display.sh` for host checks.

## Hardware validation

Real-device OTA, rollback and power measurements remain outstanding.
Check acceptance of type 0x0003 and rejection of types 0x0001 and 0x0002.

Open DEV USB CDC with DTR asserted. With valid local time, clock enabled
and active hours in effect, capture two minute boundaries. A regular sample
can own the same draw. Look for `WD2 minute` or `WD2 unchanged`. If neither
appears, check time sync, active hours, OTA state and submission first.
For each changed minute expect `fast full`, controls 91 and C7, deep sleep
and `refresh rc=0`. Capture CS, SCK, MOSI, D/C, RES and BUSY. Check the
settling interval, orientation, both themes, digit erasure, chart stability,
manual refresh, quiet hours and OTA. Measure energy per draw and sleep current.
Record temperature, supply voltage and photos. Stop on tint, persistent
digits or contrast loss. Test missing BUSY and SPI errors on the host.

Regenerate both preview sets with the host compiler and ImageMagick.

```sh
out=$(mktemp -d)
sh tests/display.sh "$out"
for file in "$out"/FBE_WD_2/*.pbm; do
    convert "$file" -strip "docs/dashboard/FBE_WD_2/$(basename "$file" .pbm).png"
done
```
