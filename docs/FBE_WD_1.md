# FBE_WD_1 · Weather Display 1

This first nRF52840 revision of `FBE_WD_1` measures temperature, relative
humidity and local atmospheric pressure. It also shows these readings and
battery charge on e-paper. The maintainer verified the GPIO wiring, UC8253C
display operation and full refresh on the WeAct 3.7-inch monochrome module.

Select `FBE_WD_1` explicitly when [building](../README.md#hardware-selection).
The [hardware overlay](../app/boards/FBE_WD_1.overlay) selects the BME280.

## Sensor wiring and PCB

Use a BME280 (a BMP280 lacks humidity). Keep the original ADC divider,
button and LED connections. Replace the SHT40 on the 100 kHz I²C bus.

| BME280 | Connection |
|---|---|
| VDD and VDDIO | 3.3 V |
| GND | Common ground |
| SDA / SDI | P0.24 |
| SCL / SCK | P1.00 |
| CSB | 3.3 V for I²C |
| SDO | GND for address 0x76 |

Check the breakout straps and SDA/SCL pull-ups to 3.3 V. No dedicated
WD PCB is included. The KiCad carrier in this repository is for the SHT40.
Use the [shared pin assignments](../README.md#shared-hardware) for the
ADC, application button and LED.

## Battery and power

WD temporarily uses the [LiFePO4 divider and charge curve](../README.md#battery-voltage-measurement).
**The percentage is invalid for Li-ion and Li-Po cells**, including recovered
phone batteries. Power consumption has not been measured on WD.

## Sampling and reporting

Zephyr triggers one forced conversion per fetch, sleeps during conversion
and checks readiness before reading all channels together. The BME280
returns to sleep automatically. Use 1× oversampling on all channels and
no IIR filtering to minimize active time for readings ten minutes apart.
The application adds no polling timer. Battery sampling stays at 64,800 s.

Endpoint 1 exposes pressure cluster 0x0403, attribute 0x0000, signed 16-bit
in 0.1 kPa (1 hPa). Round to nearest hPa without altitude correction.
The initial unknown value is 0x8000. Reject failed reads and values outside
−40 to 85 °C, 0 to 100 % RH or 300 to 1100 hPa before publishing any
part of the sample. Retain the last good attributes on failure.

The [shared Zigbee2MQTT converter](../README.md#home-assistant-integration)
uses the temperature and humidity reporting window (600–3600 s) with a
1 hPa threshold, the smallest representable change. ZHA can discover the
standard pressure cluster directly. Actual reporting depends on coordinator
binding and configuration.

## Dashboard

![Normal dashboard with sample readings](dashboard/normal.png)
![Inverted dashboard with sample readings](dashboard/dark.png)

The **WEW.** section shows indoor temperature to 0.1 °C and relative humidity
to 1%. The gauge shows local pressure in whole hPa. The battery outline fills
from the right using the existing half-percent Zigbee charge estimate,
rounded to 24 pixels. An empty outline means zero visible fill. A question
mark means the ADC has yet to supply a valid estimate.

The header reserves space for the Polish weekday, day and month (for example
“środa, 8 października”). Dashes stand in for the date, **ZEW.** outdoor
readings and pressure change. Each of five forecast cells reserves the time,
condition, temperature and rainfall. All five 24-hour plots retain their axes
and show dashes without a series. Only the pressure plot carries the shared
time scale from −24h to “teraz”. No clock, forecast, remote readings or history
feed the dashboard yet.

[Missing local sample](dashboard/missing.png) ·
[Low battery and negative temperature](dashboard/low.png) ·
[Unknown battery](dashboard/unknown.png)

### Rendering and previews

The display queue carries a [snapshot](../app/src/weather_display.h).
The three BME280 channels share a validity flag because a read succeeds or
fails as a group. Startup still waits for the first successful local sample
before submitting a screen. Later failed reads retain the last good values.
The missing-sample fixture exercises the renderer independently of this policy.

The [renderer](../app/src/weather_render.h) formats integers once, scales
the bold numerals to their allotted boxes and draws packed monochrome
[assets](../app/src/dashboard_assets.h) directly into requested columns.
Normal polarity is the default. Setting the snapshot's `inverted` flag
complements every output byte, including white space. There is no runtime
setting. Only displayed changes, including polarity and quantized charge,
invalidate a successful screen.

Run from the repository root with a C11 compiler. The optional directory
argument writes binary PBMs from the actual panel source. ImageMagick
converts these to the PNGs above.

```sh
out=$(mktemp -d)
sh tests/display.sh "$out"
for file in "$out"/*.pbm; do
    convert "$file" -strip "docs/dashboard/$(basename "$file" .pbm).png"
done
```

![Weather symbols in condition order](dashboard/icons.png)

The first row shows unknown, sun, clear night, partly cloudy, cloudy,
rain, pouring rain and snow. The second shows sleet, fog, hail, lightning,
thunderstorms, wind, cloudy wind and exceptional conditions. Clear night
is the only distinct night bitmap. The old moon's lower rows changed sides,
breaking the crescent. The corrected 12-bit rows form a continuous lower
arc opening toward the upper right. Bit 11 stays on the left for every icon.
Only the unknown symbol appears in production.

## Hardware validation

Basic PROD testing confirmed ST-Link flashing, pairing, recognition as
`FBE_WD_1`, reporting of temperature, humidity and pressure, and short-button
measurements and reports. Battery voltage and percentage appeared after
updating the Zigbee2MQTT converter. These checks did not establish sensor
accuracy, real-device OTA operation or physical rollback.

1. Follow the [shared bench checks](../README.md#hardware-validation).
   Verify the pressure server on endpoint 1 and compare all three readings
   with a nearby reference at the same elevation. Use local station pressure
   without sea-level correction.
2. Confirm a short press delivers all three measurements and both battery
   values. Check the pressure units and change threshold.
3. Test rejection of a TH offer (`0x0001`) and acceptance of a newer WD
   image (`0x0002`). Trial confirmation requires valid pressure as well as
   temperature, humidity and battery readings. Repeat pairing and OTA on
   [TH hardware](FBE_TH_1.md#hardware-validation) as a regression check.

## WeAct 3.7-inch BW bench wiring

Wire directly to the **SuperMini module**. The U1 numbers below are from the
[KiCad symbol](../pcb/sht40/frostbee_v1.kicad_sch), with labels cross-checked
against the [clone header pinout](https://www.beachyuk.com/blog/connecting-and-testing-promicro-nrf52840-clones).
These are outer header positions. The TH carrier footprint omits several of
these holes. Do not rely on underside access through that PCB. Check markings,
top-side solder clearance and continuity on your particular clone before power-up.

| WeAct | Board label | U1 pin | nRF52840 | Function |
|---|---|---:|---|---|
| DIN / SDA | 011 | 10 | P0.11 | SPIM2 MOSI |
| CLK / SCL | 006 | 1 | P0.06 | SPIM2 SCK |
| CS | 104 | 11 | P1.04 | Active low |
| D/C | 106 | 12 | P1.06 | High for data |
| RES | 113 | 21 | P1.13 | Active low |
| BUSY | 115 | 20 | P1.15 | Active low input with pull-up |
| VCC | VCC | | | Regulated 3.3 V, verify during refresh |
| GND | GND | | | Common ground |

Use four-wire SPI, mode 0, MSB first, 4 MHz. No MISO. The clock and data
use pins without the symbol's low-frequency restriction. The common overlay
already replaces the dongle LED and button on 006 and 106 with 015 and 031.
WD disables the unused inherited SPI1 pin group (includes 031) when enabling
SPI. Leave 029, 031, 015, 024 and 100 connected as before. This avoids
101/102/107, NFC 009/010, SWD, hardware reset and the inherited UART pins.

### Controller and memory

The pinned Zephyr 4.4.2 uc81xx driver supports UC8151D, UC8175, UC8176 and
UC8179. No matching profile was found in the Nordic drivers. The
[Python driver](https://github.com/andriydread/UC8253C_epaper.driver) targets
this panel but requires another runtime. The dedicated Zephyr SPI/GPIO
implementation uses the monochrome OTP protocol for the
[UC8253C](https://github.com/WeActStudio/WeActStudio.EpaperModule/blob/496102666f7298b6910fa0ba3e33dcd5d3f01ebb/Doc/UC8253_Datasheet.pdf).
Do not assume compatibility with red or different OTP panels. Partial updates
require restoring the previous image after sleep and validating a forced
temperature waveform. This build uses full refreshes only.

A 416 × 240 one-bit plane is 12,480 bytes. Each plane is rendered from the
same snapshot in 26 strips of 480 bytes on the existing main stack. A
single-entry queue keeps the latest sample while the panel is occupied.
The producer merges sensor and battery readings before queueing each copy.
On a successful read, startup queues a screen before enabling Zigbee, so no coordinator is needed.
The main thread compares the formatted snapshot
against the last successful screen. Joining or pressing the button with the
same displayed values leaves the panel asleep. A reboot or any refresh
failure invalidates the comparison and forces a full update on the next sample.

ADC setup failures are retried on the next
scheduled or requested battery read. Display updates do not alter Zigbee
attribute commits, the button report's all-or-nothing checks or OTA trial
confirmation requirements.

### BUSY and shutdown

The UC8253C A0.6 datasheet (RST_N, Power ON/OFF Sequence and BUSY_N Signal)
specifies at least 50 µs reset low and more than 1 ms after release. We use
2 ms for each. PON, DRF and POF assert BUSY low and return high
on completion. The table gives no minimum pulse width. The 200 µs delay after
DRF assertion applies to status reads, which this write-only connection omits.

The driver arms a temporary GPIOTE interrupt on both edges before reset.
Starting from idle, it clears the event semaphore before each of the three
commands. Even a pulse completed during the SPI write leaves a pending event.
The thread sleeps until an event and checks for a high level before proceeding.
A missing edge or stuck low times out in five seconds per wait. Recovery may
add further bounded waits for reset and power-off. After a successful refresh
the driver sends power-off and the deep sleep key. On exit it disables the
interrupt, unregisters the callback and disconnects BUSY. This last step
frees the Nordic channel and removes the pull-up. CS and RESET idle high,
D/C low. No display interrupt is needed between updates.

### Bench procedure

1. Check VCC and the wiring above with power removed before connecting the
   module. Attach ST-Link SWDIO, SWDCLK and ground. From the repository root,
   flash the local WD DEV image below. **Mass erase clears network credentials
   and existing firmware.** The complete image includes the MBR and MCUboot.

   ```sh
   openocd -f interface/stlink.cfg -f target/nrf52.cfg \
     -c "init; reset halt; nrf5 mass_erase; program build-review82-FBE_WD_1-dev/frostbee_complete.hex verify reset exit"
   ```

2. Boot without a coordinator. Check the first full refresh, landscape
   orientation, black text on white, negative temperatures and units.
   Compare against DEV readings. Pair and repeat after a short press and
   the 600-second cycle. Expect no flash for identical displayed values.
   Change a reading past the displayed precision and verify one refresh.
   Check Zigbee reports during refresh. With an ADC read failure injected,
   verify the placeholder at boot and retention after a successful read.
3. On a logic analyzer check reset low for at least 2 ms, PSR 1F 0D,
   TRES F0 01 A0, CDI 97, identical 12,480-byte planes at 10 and 13,
   then 04, 12 and 02 each followed by BUSY low then high, and 07 A5.
   Check the image persists and measure current before and after sleep.
4. Power down between wiring changes. Boot with the panel removed and
   separately with the MCU BUSY input grounded while disconnected from the
   panel output. Expect a DEV warning, continued reports and normal button
   operation. Restore wiring and verify recovery. Repeat with the WD PROD
   image and check pairing, battery and button behavior on TH separately.

The maintainer's confirmation covers the original wiring and full-refresh
implementation. Recheck the revised BUSY handling and duplicate suppression
on hardware. Partial refresh, display sleep current, average device power,
disconnected-panel behavior, real-device OTA and rollback remain unverified.
