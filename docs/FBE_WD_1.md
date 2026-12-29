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

WD uses the [same ADC divider](../README.md#battery-voltage-measurement)
and a build-time [Espressbee Li-ion curve](https://github.com/qxtno/espressbee-display/blob/main/main/battery.h).
Interpolation uses the original millivolts and rounds to the nearest Zigbee
half percent, rounding ties up. Voltage reporting separately rounds to 100 mV.

| mV | ≤3250 | 3500 | 3650 | 3700 | 3750 | 3800 | 3900 | 4000 | ≥4100 |
|---|---|---|---|---|---|---|---|---|---|
| Charge | 0% | 5% | 10% | 20% | 35% | 50% | 70% | 85% | 100% |

[Full](dashboard/battery-full.png) · [Half](dashboard/battery-half.png) ·
[Empty](dashboard/battery-empty.png) · [Unknown](dashboard/battery-unknown.png)

Startup samples once for the screen, trial health check and first Zigbee
update. The 10-minute local wake checks a monotonic 18-hour deadline during
pairing, outages, recovery, quiet hours and OTA. Button reads leave that
deadline unchanged. The latest valid pair stays pending until the Zigbee
attributes can be committed together. Quiet hours suppress periodic draws.
The OTA header keeps the visible gauge until the next normal draw.
Power consumption still requires hardware validation.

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
requests 600 s reporting for all three environmental channels with a
1 hPa threshold, the smallest representable change. ZHA can discover the
standard pressure cluster directly. Actual reporting depends on coordinator
binding and configuration.

## Dashboard

![Normal dashboard with sample readings](dashboard/normal.png)
![Inverted dashboard with sample readings](dashboard/dark.png)

The **WEW.** section shows indoor temperature to 0.1 °C and relative humidity
to 1%. The gauge shows local pressure in whole hPa. The battery outline fills
from the right using the existing half-percent Zigbee charge estimate,
rounded to 24 pixels. Any positive charge fills at least one pixel. An empty
outline means 0% and a question mark means no valid estimate yet. A failed
battery read retains the last valid estimate independently of the BME280.

The default header shows the full Polish date on the left and battery on
the right. Enable `clock_enabled` to show **HH:MM** on the left and center
the date between the clock and battery. Long dates use the smaller bitmap
font. Zigbee Time supplies the local time, timezone and daylight-saving
transitions at startup, at the first active cycle of each day and on a
short press. A failed read keeps the previous reference and retries on
the next cycle. Battery measurements run every 18 hours, at startup and
on a short press.

[Clock enabled](dashboard/clock.png) · [Clock in dark mode](dashboard/clock-dark.png) ·
[Long Polish date](dashboard/long-date.png) · [OTA](dashboard/ota.png) ·
[Dark OTA](dashboard/ota-dark.png) · [Missing forecast](dashboard/no-forecast.png) ·
[Stale outdoor sensor](dashboard/stale-outside.png)

The five plots use 48 half-hour slots. Gaps mark missing samples. The pressure
plot shows the shared timeline from −24h to “teraz” and a 24-hour change
when both endpoints are available. Local history continues during coordinator
outages and OTA if the clock is synchronized. A source change clears only
the two outdoor series. A missing or invalid field keeps its own last value with an
hourglass for up to 24 hours from its last valid reception. A timeout affects
both fields. Only fresh values enter each history series. Changing or clearing
the address removes both cached values and the outdoor series.

[Stale temperature](dashboard/stale-temp.png) · [Stale humidity](dashboard/stale-rh.png)

[Missing local sample](dashboard/missing.png) ·
[Low battery and negative temperature](dashboard/low.png) ·
[Unknown battery](dashboard/unknown.png) ·
[Minimum readings](dashboard/minimum.png) ·
[Maximum readings](dashboard/maximum.png)

### Reading status

![Stale readings](dashboard/stale.png)
![Inverted stale readings](dashboard/stale-dark.png)

The three BME280 channels share a state in the queued
[snapshot](../app/src/weather_display.h) because they are sampled together.

| State | What appears on the dashboard |
|---|---|
| Unavailable | Before any successful read, dashes replace all three numbers. The dashboard and battery indicator still appear at startup. |
| Valid | A successful read displays the current values without hourglasses. |
| Stale | A failed read after a success keeps all three previous values. Hourglasses beside WEW. and pressure flag the retained readings. |

A good sample clears both local hourglasses. The outdoor hourglass beside
ZEW. follows the external source independently. Zigbee2MQTT supplies its
last known measurements without a sample timestamp, so WD tracks the
age of the last usable reply.

## Zigbee2MQTT and forecast

1. Enable `advanced.enable_external_js: true` in Zigbee2MQTT 2.13.0.
   Install [frostbee.js](../zigbee2mqtt/frostbee.js) in `external_converters/`
   and [frostbee-display-extension.mjs](../zigbee2mqtt/frostbee-display-extension.mjs)
   in `external_extensions/` under the same data directory. Replace both
   files from this branch even if you installed the earlier snapshot.
   Restart Zigbee2MQTT. Use only one Frostbee converter.
2. Set the Zigbee2MQTT host or container timezone, for example
   `TZ=Europe/Warsaw`. In the device's **Settings (specific)**, choose
   the options below. A short press fetches the latest settings and sources.
3. Reuse the [Espressbee Home Assistant automation](home-assistant-forecast.yaml).
   Include the configured weather entity in its list. Use hourly forecasts
   in °C and mm. Run it manually once. It publishes on Home Assistant
   startup and each hour to the shared broker. Each entity has its own
   retained message on `espressbee/forecast/<weather_entity>`.

| Option | Default | Behavior |
|---|---|---|
| `weather_entity` | Empty | Set to the exact entity, for example `weather.forecast_dom`. Clear to disable. |
| `external_sensor` | Empty | IEEE address such as `0x00124b0012345678`. Clear to disable. |
| `active_hours_start` | 06:00 | Inclusive local start. |
| `active_hours_end` | 22:00 | Exclusive local end. Earlier end times span midnight. Equal times enable all-day operation. |
| `clock_enabled` | `false` | Set true for a clock and minute draws during active hours. Set false to restore the date-only header and cancel the clock timer. |
| `dark_mode` | Light | Set true for white on black or false for light. An omitted or invalid value preserves the last valid theme. |
| `partial_refreshes_before_full` | 10 | Full refresh after this many successful partial draws. Zero disables the periodic full refresh. |

The clock setting arrives with the existing dashboard exchange, normally
within ten minutes during active hours. A short press can apply it sooner.
With the clock off, the normal ten-minute schedule runs without clock
wakeups. With it on, the display uses synchronized local time to draw
at minute boundaries. A coincident regular cycle handles both updates.
Minute-only draws update the header without sampling, changing history,
reporting or requesting data. All partial draws count toward the full
refresh limit. With the default limit, ten successful partial draws are
followed by a full refresh on the next change.

Quiet hours suppress regular draws. The device still takes local readings
and requests outdoor values for new history slots. Theme changes apply on
the next eligible draw. Startup, a manual refresh and OTA indicator changes
can draw during quiet hours. An enabled clock resumes at the next active
start. A manual draw during quiet hours leaves minute refreshes paused.
The timer requires a valid Time reference.

OTA suspends clock scheduling and shows a circular arrow and OTA label
in the current theme with either header layout. The panel holds the rest
of the frame during transfer. Cancellation or failure restores the selected
layout and resumes scheduling when eligible. Reboot starts with a full
refresh and waits for Time synchronization before scheduling minutes.

### Forecast troubleshooting

Check the retained topic, for example `espressbee/forecast/weather.forecast_dom`,
on the same broker used by Zigbee2MQTT. The extension subscribes to
`espressbee/forecast/+`. Verify that `published_at` is recent and the
`forecast` array contains future hourly `datetime` values with explicit
offsets. The extension rejects publications two hours old or more than one
minute in the future. The five columns start at the next whole local hour
and advance by two elapsed hours. Missing points retain their position.

After a Zigbee2MQTT restart, check debug logs for `Frostbee cached` and
the original publication time. The extension listens before subscribing.
The extension answers immediately from the cache, even while subscribing.
Until retained data arrives, a configured entity without a cached forecast
returns `ttl: 0`. This lets the display retry on the next active ten-minute
cycle if a regular hourly request arrives before replay. External sensor readings come from Zigbee2MQTT device
state, independently of forecast replay.

MQTT.js restores accepted subscriptions on reconnect. If the broker
denies the subscription, look for `Forecast subscription failed`, correct
the broker permissions and restart the extension or Zigbee2MQTT. A denied
filter is removed from automatic resubscription. The optional broker test
in [tests/mqtt.mjs](../tests/mqtt.mjs) includes standalone run commands.

With Zigbee2MQTT debug logging enabled, press the application button.
Look for `commandRequestForecast` and the matching `forecast` response.
An empty row with `ttl: 0` means the entity is disabled, missing, expired
or has no matching points. If the request is absent, check the device's
connection and custom cluster registration. If the request arrives without
a reply, check the extension log and broker subscription. If a populated
reply arrives but the display stays blank, capture the transaction number,
manufacturer code, payload length and Time response for comparison.

Endpoint 1 uses cluster `0xfc71`, manufacturer `0xfff1`, commands 4/5
for dashboard and 2/3 for forecast. Responses echo the request sequence.
The dashboard request carries three capability bytes for theme, source
tracking and clock support, each set to 1. The reply adds a four-byte
entity ID after the theme byte (2 preserves the current theme) and a
clock byte at offset 24 (0 off, 1 on). The firmware preserves the last
clock setting for legacy replies and unknown values. Forecast requests
retain their source tracking byte. Forecast replies add the entity ID and an
absolute Zigbee UTC expiry to the legacy 37-byte payload. All integers
are little-endian. The firmware also accepts the legacy 19, 20, 23 and
24-byte dashboard and 37-byte forecast formats. Time, manual and regular requests
retry once after two seconds, with a six-second exchange deadline.
At startup, each source gets up to four transmissions in total. The initial
send is at 0 seconds and the retry counter tracks three retransmissions
at 2, 6 and 10 seconds. The exchange ends at 14 seconds or when both
sources finish. Each source stops independently.
An empty reply stays pending only while a retry or a newer reply is possible.
Either valid measurement completes the request. Temperature and humidity
keep independent timestamps and only fresh values enter history.

The row expires at the earlier of the first target hour and two hours
after publication. A timeout preserves an unexpired row. A valid empty
reply or a changed source clears it. Regular requests follow the local
hour on existing sampling cycles. A button refresh leaves that phase intact.
The first screen can precede Time synchronization and the first forecast
reply. A missed startup exchange with no usable row retries on the next
regular cycle. At startup, a configured entity returning `ttl: 0` stays
pending for the remaining attempts because retained delivery may follow
the subscription acknowledgement. After the deadline, or on an empty
reply outside startup, the next active ten-minute sample requests it
again until a valid row arrives or the source is disabled. This uses the same
request as an hourly or morning refresh and adds no timer. Legacy replies
without a known entity keep the hourly schedule.

### Retained RAM

Both WD images reserve `0x2003f800–0x2003ffff` for the dashboard. The
build checks both linker maps and ELF RAM bounds. The history, settings,
outdoor data and forecast have independent checksums at fixed offsets.
The new source metadata follows the original records and is bound to the
forecast checksum. The clock setting has its own checksum tied to the
settings record. Compatible software resets and OTA preserve it. Cold boot
starts empty. The forecast requires a fresh Time response before display
so a restart cannot extend its deadline.

The V2 outdoor record keeps the temperature timestamp at the old shared
offset and appends the humidity timestamp at byte 1128. Its checksum covers
both timestamps, the field mask and the settings checksum. A valid V1 cache
migrates with the shared timestamp and stale flag applied to each available
field. Older firmware rejects V2 and drops the outdoor cache on rollback.
Other records keep their offsets and checksums.

### Rendering and previews

The [renderer](../app/src/weather_render.h) formats integers once, scales
the bold numerals to their allotted boxes and draws packed monochrome
[assets](../app/src/dashboard_assets.h) directly into requested columns.
Normal polarity is the default. Setting the snapshot's `inverted` flag
complements every output byte, including white space. A theme change forces a full redraw.

Run from the repository root with a C11 compiler. The optional directory
argument writes binary PBMs from the actual panel source. ImageMagick
converts these to the PNGs above. The host compares 16-column strips with
13-column strips rendered in reverse order. This checks that the renderer
can produce arbitrary columns. The controller uses partial updates between full refreshes. The driver
restores both planes after sleep and sends the changed rectangle in
eight-pixel source banks, with at least two banks and two gate lines. These previews cannot verify physical refresh, contrast or sleep.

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
The unknown symbol marks an absent or unrecognized condition.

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
| DIN / SDA | 006 | 1 | P0.06 | SPIM2 MOSI |
| CLK / SCL | 008 | 2 | P0.08 | SPIM2 SCK |
| CS | 011 | 10 | P0.11 | Active low |
| D/C | 104 | 11 | P1.04 | High for data |
| RES | 106 | 12 | P1.06 | Active low |
| BUSY | 002 | 19 | P0.02 | Active low input with pull-up |
| VCC | VCC | | | Regulated 3.3 V, verify during refresh |
| GND | GND | | | Common ground |

Both WD models use this pinout. Route DIN and CLK together on U1 pins 1–2
and CS, D/C and RES in order on pins 10–12 of the same header. Ground,
the inherited UART pins and sensor I²C separate the groups. Route BUSY
to pin 19 on the opposite header. This keeps the 4 MHz lines together
and leaves the longer trace for a slow input. Rewire older harnesses
before applying power with this firmware.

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
temperature waveform. Verify partial refresh contrast on the installed panel.

A 416 × 240 one-bit plane is 12,480 bytes. Each plane is rendered from the
same snapshot in 13 strips of 960 bytes on the existing main stack. A
single-entry queue keeps the latest sample while the panel is occupied.
The producer merges sensor and battery readings before queueing each copy.
Startup queues a screen before enabling Zigbee, even if both reads fail.
The main thread compares the formatted snapshot, including the stale flag,
against the last successful screen. New history slots, the first active cycle and short presses force a draw.
A partial failure retries with a full refresh. A failed full update forces
another full refresh on the next eligible draw.

### Refresh cost

The [WeAct sleep loop](https://github.com/WeActStudio/WeActStudio.EpaperModule/blob/496102666f7298b6910fa0ba3e33dcd5d3f01ebb/Example/EpaperModuleTest_RaspberryPi/main.c#L307)
and [driver](https://github.com/WeActStudio/WeActStudio.EpaperModule/blob/496102666f7298b6910fa0ba3e33dcd5d3f01ebb/Example/EpaperModuleTest_RaspberryPi/epaper/epaper.c#L682)
write both complete planes. UC8253C A0.6 R07h requires hardware reset on
wake and R90h with PT_SCAN=1 scans gates outside the window too. As in the
[Espressbee driver](https://github.com/qxtno/espressbee-display/tree/main/components/uc8253c),
keep both planes initialized. No verified sequence guarantees safe use of
uninitialized RAM outside the window.

The second restoration pass now doubles as the old side of the comparison.
Minute ticks compare only the clock area against newly rendered header pixels.
Date, clock visibility and OTA transitions can scan the whole text header.
Both restoration passes still render the entire old dashboard.

| Host case | Strip render calls before → after | Image bytes either way | SPI writes before → after |
|---|---|---:|---:|
| Full | 52 → 26 | 24,960 | 65 → 39 |
| Pressure 1000 → 1001 hPa | 105 → 40 | 24,993 | 77 → 51 |
| Clock 08:36 → 08:37 | 105 → 26 full + 4 header | 24,996 | 77 → 51 |

Counts include commands and register data in SPI writes. The partial windows
are 11 and 12 columns by three banks respectively. For wider changes add one
write per 32 columns of window width instead of per 16. The figures come from
the algorithm and host SPI double. Panel latency, energy and physical bus
transactions have not been measured. Two 480-byte stack strips became one
960-byte stack strip and one 960-byte static comparison strip. No full frame
is allocated. GCC stack reports put the panel update frame at 1048 bytes
(previously 1040). Summing the main thread, display update, panel refresh,
controller update and strip renderer frames gives 2816 bytes PROD and 2864
DEV on the 4096-byte stack. These subtotals exclude deeper calls. Verify
the high-water mark on hardware.

Clean builds against the previous PR revision (`f4a9b113`) showed a net
application payload change of +440 bytes PROD and +208 DEV. Static RAM
changed by +896 bytes PROD and +1024 DEV. These totals include battery
and outdoor cache changes.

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
   build the WD PROD image with the [local SDK](../README.md#hardware-selection)
   environment active. Use the intended signing key for OTA compatibility.
   The SDK default is a public test key. The complete image includes the
   MBR and MCUboot. **Mass erase clears network credentials and firmware.**

   ```sh
   scripts/build prod build-FBE_WD_1-prod FBE_WD_1
   openocd -f interface/stlink.cfg -f target/nrf52.cfg \
     -c "init; reset halt; nrf5 mass_erase; program build-FBE_WD_1-prod/frostbee_complete.hex verify reset exit"
   ```

2. Boot without a coordinator. Check the first full refresh, landscape
   orientation, black text on white, negative temperatures and units.
   Compare against the reported values. Pair and repeat after a short press and
   the 600-second cycle. Verify new history slots, then enable the clock
   and check minute boundaries, quiet hours and clock removal.
   Change a reading past the displayed precision and verify one refresh.
   Check Zigbee reports during refresh. With an ADC read failure injected,
   verify the placeholder at boot and retention after a successful read.
   Use a DEV fixture to fail the first BME280 read, recover, then fail twice.
   Check the transition from dashes to numbers to two hourglasses. Check
   that the second failure skips refresh and an identical good sample
   clears both hourglasses.
3. On a logic analyzer check reset low for at least 2 ms, PSR 1F 0D,
   TRES F0 01 A0, CDI 97, identical 12,480-byte planes at 10 and 13,
   then 04, 12 and 02 each followed by BUSY low then high, and 07 A5.
   Check that the image persists after deep sleep.
4. Power down between wiring changes. Boot with the panel removed and
   separately with the MCU BUSY input grounded while disconnected from the
   panel output. Expect a DEV warning, continued reports and normal button
   operation. Restore wiring and verify recovery. Check pairing, battery and button
   behavior on TH separately.

The operator confirmed boot, pairing, local measurements, date synchronization,
outdoor readings and dashboard rendering on snapshot `00d58530`. The
forecast appeared at the next regular ten-minute refresh. Check startup
timing with a retained forecast and verify the optional clock on hardware.
Verify active and quiet hours, theme deferral, source
changes, stale readings, gaps during a coordinator outage, and retained data
after software reset. Check partial refresh contrast, display sleep current,
average device power, OTA start and cancellation, and rollback on hardware.
