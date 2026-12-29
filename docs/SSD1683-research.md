# WD_2 differential refresh investigation

**Decision after [physical readback](#physical-readback-and-disposition).**
End partial-refresh work for this revision. Keep [fast full](FBE_WD_2.md#full-refresh)
for every WD_2 draw and retain standard full recovery.
There is evidence for differential B/W on some SSD1683 tricolor panels.
No source reviewed establishes a working differential waveform for
**WeAct 400×300 BWR, HINK-E042A07-A3 DEN 2549**. The failures below do
not establish that the glass is physically incapable of it. A small RAM
window, a short BUSY pulse or a successful monochrome image alone cannot
demonstrate differential drive. Both transition directions must work
while unchanged black and white areas remain visibly stable.

## Identification and strength of evidence

* **Observed on this unit.** The operator verified all nine checks in the
  [isolated diagnostic](../app/src/ssd1683_fast_full.h), including repeated
  refreshes, erasure, white and black quality, sleep cycles and standard
  recovery. Timings below are approximate bench results, not guarantees
  for other batches or temperatures.
* **Documented family.** [GLYN](https://www.glyn.com/products/displays/epaper-displays/faq-and-support/)
  identifies HINK as Holitech Ink and Seekink as its newer e-paper brand.
  [Chaitronix](https://www.chaitronix.com/product-2484-7283.html) lists a
  three-color HINK-E042A07, 400×300, active area 84.8×63.6 mm. This supports
  a Holitech family attribution. It does not identify who assembled or
  programmed this module. No A3 DEN 2549 specification, OTP version mapping,
  approved equivalent revision or reliable decoding of DEN 2549 was found.
* [WeAct documents](https://github.com/WeActStudio/WeActStudio.EpaperModule/tree/master/Doc)
  separate E042A87 BW and [E042A88 BWR, product A1](https://github.com/WeActStudio/WeActStudio.EpaperModule/tree/master/Doc/4.2%20Inch%20Black%26Write%26Red).
  The latter bears 深圳市英瑞达光电有限公司 and describes mode 2. That
  register table cannot establish which slots are programmed on A07.
  [cale-idf #106](https://github.com/martinberlin/cale-idf/issues/106)
  matches the A3 flex text but discusses monochrome T81 and GYE042A87
  (also associated with A07-FPC-A1). It does not validate A3 BWR.
* In [WeAct #7](https://github.com/WeActStudio/WeActStudio.EpaperModule/issues/7)
  a user reports B/W on unspecified BWR hardware and the maintainer denies
  general BWR partial support. [ESPHome](https://github.com/esphome/esphome/blob/dev/esphome/components/epaper_spi/models/weact_bwr.py#L501-L516)
  identifies the 4.2-inch BWR SSD1683 without establishing A3 differential
  support. The [Rust driver matrix](https://github.com/avsaase/weact-studio-epd)
  offers no such qualification. A sample of recent default-branch histories
  from [WeAct forks](https://github.com/WeActStudio/WeActStudio.EpaperModule/forks),
  including [jabib](https://github.com/jabib/WeActStudio.EpaperModule/commits/),
  [devstuff](https://github.com/devstuff/WeActStudio.EpaperModule/commits/)
  and [neittien0110](https://github.com/neittien0110/WeActStudio.EpaperModule/commits/),
  yielded upstream examples and other board ports. This was not an exhaustive
  review of every fork or branch.

## What the controller documents

References below use Solomon Systech [SSD1683 Rev 1.0, January 2021](https://makerselectronics.com/wp-content/uploads/2025/07/SSD1683_Datasheet.pdf).
Command and parameter values are hexadecimal.

* [Tables 6-4 and 6-5](https://makerselectronics.com/wp-content/uploads/2025/07/SSD1683_Datasheet.pdf#page=13)
  index pixels by (26,24). In tricolor mode 00 is black, 01 white,
  10 red. Use 26 all zero for a monochrome full frame. In B/W operation
  a differential driver can supply previous bits in 26 and current bits
  in 24, with 01 erasing and 10 darkening. Table 6-5 even equates some
  outputs for the same target color. It does not promise no drive for
  unchanged pixels. That property depends on the loaded transitions.
  Using old bits as red on a tricolor waveform can produce unwanted color.
* [Pages 28–30](https://makerselectronics.com/wp-content/uploads/2025/07/SSD1683_Datasheet.pdf#page=28)
  define 21=00 00 as normal planes, single chip. Each plane can be
  inverted or forced to zero. Neither creates differential transitions.
  44/45 and 4E/4F select RAM ranges and counters. They do not prove
  selective physical drive. Option 37 byte F bit 6 controls B/W ping-pong,
  a RAM handling feature with no demonstrated A3 benefit. Leave it alone.
* 22 selects stages run by 20. The example pairs 91/99 (load), B1/B9
  (sense and load), C7/CF (display loaded waveform), F7/FF (sense, load
  and display) distinguish tricolor/BW respectively. 03 disables analog
  and clock. **Inference from these pairs and GxEPD2** — DC selects B/W,
  loads and displays without fresh sensing or final shutdown. It is not
  a named partial command in the example table.
* [Sections 6.9–6.11](https://makerselectronics.com/wp-content/uploads/2025/07/SSD1683_Datasheet.pdf#page=19)
  describe 24 slots. The last matching color mode and temperature interval
  wins (lower bound excluded, upper included). 18=80 selects internal
  sensing. 1A=5A 00 supplies a synthetic 90 °C code for a load without
  sensing. Successful 91/C7 says nothing about a corresponding B/W entry.
  No verified A3 B/W temperature key or no-match behavior was found.
  A stale register, unsuitable slot or absent B/W table could explain the
  timing differences. None is established by BUSY.

## Techniques and test decisions

Each activation below includes 20 and a completion wait. Durations refer
only to the named hardware. Unknown means no reliable applicable timing.

| Source and panel | Configuration and waveform | Evidence, duration, risk and decision for A3 |
|---|---|---|
| [Frostbee bench](../app/src/ssd1683_fast_full.h), this A3 | Full area, 24 image, 26 zero, internal sensor F7 or 1A=5A00, 91, 2 ms, C7, factory tricolor OTP | F7 ~19.2 s, fast ~10 s, both correct. Use fast and retain F7 recovery. Full-screen flashing and energy cost remain. Fixed selection needs environmental qualification. |
| [WeAct EPD420](https://github.com/WeActStudio/WeActStudio.EpaperModule/blob/master/Example/EpaperModuleTest_RaspberryPi/epaper/epaper.c#L368-L390), BW example | 3C=80, 21=0000, 24 new, FF B/W OTP, then copy current into 26 for next draw. Its 32 LUT branch is for EPD213_219. | A3 FF failed, duration unknown. Retained reference is lost across deep sleep. No repeat based on border or window changes alone. |
| [GxEPD2 driver](https://github.com/ZinggJM/GxEPD2/blob/master/src/gdey3c/GxEPD2_420c_GDEY042Z98.cpp) and [example](https://github.com/ZinggJM/GxEPD2/blob/master/examples/GxEPD2x_FastBlackWhiteOnColor/GxEPD2x_FastBlackWhiteOnColor.ino), Good Display GDEY042Z98 BWR | 300 gates, 3C=05, 18=80, full baseline, awake controller, aligned area, 26 old, 24 new, equal outside changes, refresh_bw DC. Needs suitable factory B/W slot and valid temperature state. | [Vendor](https://www.good-display.com/product/387.html) lists 1.3 s partial and 10 s fast full. [Maintainer retested successfully](https://github.com/ZinggJM/GxEPD2/discussions/140), another unit flashed red. A3 retained DC ~16.74 s, full flashing and wrong colors. After sleep ~229 ms without confirmed change. Do not retry unchanged. |
| [Waveshare 4.2b V2.2 report](https://github.com/ZinggJM/GxEPD2/discussions/140) | Monochrome [T81 driver](https://github.com/ZinggJM/GxEPD2/blob/master/src/gdey/GxEPD2_420_GDEY042T81.cpp) on BWR, relies on compatible monochrome OTP and image history | Anecdotal partial success, white first full frame, timing unknown. Neither revision nor initial state matches reliably. Reject as an A3 recipe. |
| [Controller stage combinations](https://makerselectronics.com/wp-content/uploads/2025/07/SSD1683_Datasheet.pdf#page=29), SSD1683 only | Restored old/new planes, normal 21, B9 then DC then 03. B9 then CF could reuse the sensed B/W load. 99 then CF would require a known temperature code. | First sequence failed on A3, duration unknown. Others unverified, duration unknown. Removing a redundant load cannot supply a missing waveform. No blind temperature sweep or new activation justified. |
| [Custom LUT example](https://github.com/miklav/SSD1683-fast-partial-lut), monochrome GDEY042T81 | 227-byte host B/W LUT via 32, display without OTP reload, matched electrical settings and old/new data | Author reports ~510 ms vs ~1050 ms stock on BW. No equivalent A3 BWR glass or approved table found. Red pigment response, ghosting, residual charge and incorrect drive levels make transfer unjustified. |

[Section 6.7](https://makerselectronics.com/wp-content/uploads/2025/07/SSD1683_Datasheet.pdf#page=16)
and command 32 describe a volatile **227-byte** LUT within a 233-byte
waveform setting. Remaining parameters are display-off (3F), gate (03),
source (04) and VCOM (2C). Mode layouts differ. A later OTP load replaces
host settings. In contrast WeAct's E042A88 A1 table lists **70 bytes** for
32 and eight bytes for 2D, versus eleven for 2D in Solomon Rev 1.0.
These conflicts require controller revision confirmation. No arbitrary
upload, voltage changes, OTP programming or permanent writes are justified.

## Readback feasibility and proposed isolated diagnostic

[Four-wire read timing, figure 6-2](https://makerselectronics.com/wp-content/uploads/2025/07/SSD1683_Datasheet.pdf#page=11)
uses **shared SDA**. [Frostbee pin control](../app/boards/weather.dtsi)
assigns P0.06 MOSI and P0.08 SCK only. [The bus](../app/src/panel_bus.h)
uses write-only SPI transactions. The [WeAct 4.2/3.7 schematic](https://github.com/WeActStudio/WeActStudio.EpaperModule/blob/master/Hardware/WeAct-EpaperModule-4.2_3.7%20SchDoc.pdf)
shows SDA through R8 to E_SDA on FPC pin 11. **Inference** — if this PCB
matches, GPIO half-duplex reads on DIN should be possible without a new
wire. Verify the actual unpowered path and absence of one-way buffering
before attempting turnaround. Never let both ends drive SDA.

[Commands 27–41](https://makerselectronics.com/wp-content/uploads/2025/07/SSD1683_Datasheet.pdf#page=30)
distinguish RAM read (27, plane selected by 41), temperature (1B),
display options (2D), user ID (2E), status (2F) and CRC result (35).
31 loads waveform settings internally. Neither that load nor CRC exposes
the raw table. No documented SPI dump of LUT coefficients, OTP temperature
bounds or the complete OTP array was found.

**Original proposal (implementation and limits below).** A separate WD_2 USB CDC ACM DEV
metadata test is justified after checking the board. No new differential
drive test meets the evidence threshold.

1. Use a separate output directory and diagnostic-only build gate. Wait
   for DTR. Leave Zigbee and production rendering out. Reset with verified
   timing, wait idle and take exclusive GPIO ownership with SPIM disabled.
2. Keep CS low across each command and response. Send MSB first, D/C low,
   release SDA to input before clocking response data with D/C high.
   Respect figure 6-2 falling-edge output timing. Raise CS before restoring
   output. Capture CS, SCK, SDA and D/C. Abort on contention or stuck BUSY.
3. Check repeated 2F status first. Capture 2D raw bytes, initially the
   common eight-byte prefix. Only interpret an eleven-byte read after
   confirming Rev 1.0. Under that layout C/D/E map slots 0–23 (one means
   B/W), G bit 6 indicates ping-pong and H–K carry waveform identification.
   Compare repeated reads across resets, optionally 2E for user ID.
   Reject floating or inconsistent traces. A valid status alone cannot
   establish the option layout.
4. Log raw bytes and timing, sleep 10=03, wait 100 ms. No display activation,
   LUT upload or programming. No visible refresh expected. The transfers
   should take milliseconds at modest GPIO rates, excluding USB and reset.
   Ask WeAct or the panel supplier to match the ID and flex to the factory
   mode/range map, drive limits and qualified B/W sequence. Even a marked
   B/W slot cannot establish differential behavior without that evidence
   and optical checks on unchanged areas, write, erase and sleep recovery.

## WD_2 read diagnostic bench notes

**Physical gate before flashing.** The flex marking HINK-E042A07-A3 DEN
2549 does not identify the carrier circuit. The local PCB files cover
SHT40. With all supplies and probes disconnected, check the [WD_2 pin
table](FBE_WD_2.md) and the WeAct schematic linked above. Verify P0.06
through DIN (J2-6), R8 (100 ohms) to E_SDA (FPC 11), with no directional
buffer, translator or competing output. Verify E_BS (FPC 17) strapped
low via R9 (5.1 kohm) and SB1 for four-wire operation, separate D/C,
common ground and matching 3.3 V logic. Stop if uncertain.

Use a high impedance capture on CS, D/C, SCK and both sides of R8.
Rev 1.0 §6.1 and p45 specify 40 ns write hold, 180 ns minimum read
half-cycles, 250 ns CS high and 2.5 MHz maximum read clock. GPIO intervals
are at least 5 us. SDA input has no pull. Check release before the eighth
falling edge and valid D7 at the next rising edge. Stop on contention.
Output pin comparison can catch some shorts. It cannot detect all
contention or prove the controller drives the line. If floating is suspected,
compare captures across boots with a weak external bias (e.g. 100 kohm
to ground then to VDDIO, change only unpowered). Reject bias-dependent
results. All-zero/all-one payloads can also be unprogrammed fields.

Build and test from the root with the SDK environment active.

```sh
cc -std=c11 -Wall -Wextra -Werror tests/ssd1683_read.c -o /tmp/fbrtest && /tmp/fbrtest
SSD1683_DIAGNOSTIC=read scripts/build dev build-FBE_WD_2-read-dev FBE_WD_2
```

Open USB CDC with DTR asserted. After five seconds one run compares two
reads per command over two hardware resets. No software reset or sensor
conversion. A conservative POR status check gates subsequent reads.
Only the final sleep request carries a data byte. Failure holds reset low.
Discard the whole run on ABORT. DONE includes log pacing and reset delays.

Treat the logged Rev 1.0 mask as a conditional decoding exercise pending
supplier confirmation. Bit n corresponds to WS n. Neither the chip ID nor
the OTP user ID identifies the register layout by itself. H alone cannot
supply the four-byte version. I–K require confirmed eleven-byte support.
1B is a register snapshot, with no TR boundaries. No evidence of usable
differential drive can be inferred from these fields alone.

## Physical readback and disposition

The operator completed the isolated USB diagnostic on **HINK-E042A07-A3
DEN 2549** in **1776 ms**. Each response matched across four reads
(two consecutive reads after each of two hardware resets). Elapsed time
includes diagnostic delays and does not measure a refresh.

| Command | Raw bytes in wire order | Interpretation |
|---|---|---|
| 2F | `01` | Expected reset status, ID bits 01, BUSY clear. HV and VCI flags unqualified after reset. |
| 2D | `00 00 00 00 00 00 00 C7` | Eight bytes captured. Under Rev 1.0 only, C–E give B/W mask `000000` and G6 indicates ping-pong disabled. |
| 2E | `00 14 01 A4 00 31 57 36 55 09` | Ten-byte OTP user ID. No verified field decoding. |
| 1B | `7F` | Expected reset register value. No temperature conversion or range lookup performed. |

The distinct, stable payloads and expected reset values are strong evidence
of working shared-SDA reads. They do not establish the silicon revision.
Under [Rev 1.0 pp31–33](https://makerselectronics.com/wp-content/uploads/2025/07/SSD1683_Datasheet.pdf#page=31),
none of WS0–23 is marked B/W. This says nothing about which tricolor
slots are populated. Disabled ping-pong alone cannot exclude differential
drive. H would be the first waveform version byte, with I–K missing.
The value `C7` here has no documented connection to the update-control
parameter `C7`. The alternative eight-byte documentation makes both
the version and mask interpretations conditional.

### Identification and compatible waveforms

The controller defines 2E/38 as user-assigned storage. Searches for the
spaced and contiguous ID, flex revision and family names yielded no public
factory cross-reference. Use the complete ID, option prefix, flex marking
and carrier photos together for a supplier lookup. A matching prefix
alone cannot identify the ink, temperature map or qualified drive limits.

* [Seekink FAQ, question 10](https://www.seekink.com/questions-and-answers/)
  limits partial refresh to monochrome products. Its [4.2-inch specifications](https://www.seekink.com/product/4.2-inch-epaper-display/)
  pair full/partial operation with black and white, even at matching
  resolution and active area. This is general product guidance, with no
  A3-specific waveform qualification.
* The [Holitech family listing](https://www.chaitronix.com/product-2484-7283.html)
  establishes a tricolor model. Neither that listing nor the
  [WeAct BWR documents](https://github.com/WeActStudio/WeActStudio.EpaperModule/tree/master/Doc/4.2%20Inch%20Black%26Write%26Red)
  supplies a qualified A3 differential LUT. No public Holitech or Seekink
  BWR table with a documented equivalence to this batch was found.
* The [T81 custom LUT](https://github.com/miklav/SSD1683-fast-partial-lut)
  targets monochrome glass. The [GDEY042Z98 BWR implementation](https://github.com/ZinggJM/GxEPD2/blob/master/src/gdey3c/GxEPD2_420c_GDEY042Z98.cpp)
  depends on factory waveform selection. Neither supplies a transferable
  A3 table. The readback weakens the case for another factory B/W load.

### Can factory tricolor drive be confined to a rectangle?

No documented method was found. [Sections 6.5–6.6](https://makerselectronics.com/wp-content/uploads/2025/07/SSD1683_Datasheet.pdf#page=13)
map tricolor pixels to target black, white or red. The omitted 11 pair
has no documented preserve meaning. Reusing the same target outside a
rectangle can still drive those pixels. LUTC controls the common electrode.
It supplies no fourth per-pixel hold state.

[Commands 44/45 and 4E/4F](https://makerselectronics.com/wp-content/uploads/2025/07/SSD1683_Datasheet.pdf#page=39)
bound RAM access. The window reference in 41 concerns CRC. Command 01
sets gate count and scan order without an arbitrary X/Y drive mask.
Changing the multiplex count could alter frame timing. XON selects
normal or all-gate scanning by waveform phase, and EOPT concerns shutdown.
None establishes electrical isolation outside the RAM window. A shorter
transfer or unchanged final image cannot establish absence of flashing.

**No further physical diagnostic is justified.** Do not retry the failed
activation sequences, sweep temperature codes or substitute monochrome
tables. Reopen only for a supplier-qualified sequence or waveform with
matching panel configuration and drive limits, or reproducible evidence
on equivalent A3 hardware showing both write and erase with stable
unchanged regions. A register-layout confirmation alone would improve
identification without qualifying a new drive experiment.

## Deferred WD_2 RAM task

Recover the roughly 14 KiB static RAM increase from the full framebuffer
using strip rendering or another bounded transfer. Compare PROD map sizes,
both plane byte streams, fast-full timing, fallback, sleep and on-panel
results against the integrated baseline before accepting the change.
