# Issue 72 qualification

Use a spare dongle. Branch artifacts are for nonproduction tests only.
Run `sh tests/battery.sh` and `sh tests/trial.sh` from the checkout.
The host tests use the actual ADC helper and compile the startup and
confirmation callbacks with host doubles. No radio, physical flash,
sensor timing or kernel scheduling is simulated by those doubles.

For the matching MCUboot host suite, install Rust with Cargo and use the
same environment as the build.

```bash
git -C "$SDK_DIR/bootloader/mcuboot" submodule update --init --depth 1 ext/mbedtls
bash tests/simulator.sh
```

The simulator uses TinyCrypt ECDSA, primary validation and move swaps.
Its mbedTLS submodule exposes the OIDs as mbedtls/oid.h. The host include
shim and two NCS configuration defines do not change SDK sources. The
layout test uses 256 4-KiB sectors, four-byte writes, the deployed offsets
and synthetic signed images with the simulator key. It checks corrupt
payload and signature rejection, three test/revert cycles and confirmation
across three boots. It interrupts before every counted write/erase in each
direction and compares the resulting primary with the expected bytes.
It does not model torn writes inside a flash operation or target CC310.

## Hardware checks before approval

* Verify the MBR jump, P1.06 recovery, both USB modes, correct public key,
  flash protection and actual stack, heap and radio buffer margins.
* Commission factory-new, then test saved credentials, legacy joining,
  coordinator outage, rejoin, short reporting and five-second reset.
  Check SHT40 and battery calibration, HA/ZHA and Zigbee2MQTT reports,
  600/64800 s alarms, 3000/500 ms polls and report suspension.
* Run a real Zigbee upgrade. Test local confirmation offline. Force a
  trial failure with a missing sensor, restore it for the old firmware
  and check revert. Verify power cuts during swap and revert on a spare.
* Measure watchdog timing in sleep, current consumption and reset retention.
  PRE_KERNEL_1 starts RR0 for nominal 120 s or adopts an inherited sleep-running
  RR0-only watchdog with at least 70 s timeout. Other locked configurations
  cause reset and may require a power cycle. Main feeds every 50 s only
  once confirmed. MCUboot's Nordic hook reloads inherited channels during
  hashing, flash work, move/revert and the serial loop. A hang before
  startup, blocking USB operations, a stalled Zigbee thread after confirmation,
  hardware faults or a retained incompatible watchdog can defeat recovery.
* MCUboot retains the dongle's deprecated USB and CC310 settings. Its
  board config disables logging despite upstream logging defaults.
  FPROTECT is enabled. The flash patch warning remains because disabling
  FPB writes UICR and disables hardware breakpoints. Review provisioning
  and physical attack exposure before production use.

## ZBOSS memory and diagnostics

With the storage definitions in main.c the LTO linker reported symbol
size changes between weak archive buffers and the application's strong
overrides. Following the v1.4.1 light_switch sample, only the storage
translation unit uses plain ELF. Application code and the prebuilt stack
retain LTO. The verifier checks the final pool (4264 bytes), bitmap (4),
callback queue (180), NWK queue (28) and APS retransmit table (30) against
the previous firmware. These checks do not prove the entire binary ABI.
The add-on's ZIGBEE_HAVE_SERIAL interface must remain linked for the
archive's dump calls. It does not initialize UART with both async serial
and binary logging off. Prod disables the Zephyr serial and USB stacks.

## Measurements and evidence

[Actions run 50551702028](https://github.com/kacpersledz/frostbee/actions/runs/50551702028)
built commit cf3475f from clean directories. All counts below are bytes.
The last column counts populated HEX bytes, including 2816 MBR bytes, and
excludes erased gaps. Static RAM includes BSS and reserved stacks, and
does not measure runtime high-water marks.

| Profile | Payload | Raw BIN | Signed BIN | OTA | Static RAM | Signed headroom | Programmed |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| dev 0.9.6 | 344004 | 344516 | 344668 | 344753 | 63964 | 105892 | 399085 |
| prod 0.9.6 | 293764 | 294276 | 294426 | 294511 | 49204 | 156134 | 348845 |
| prod 0.9.7 | 293764 | 294276 | 294427 | 294512 | 49204 | 156133 | 348846 |

All three loaders measured 51608 bytes and 33024 bytes of static RAM.
The 512-byte header is included in raw BIN. ECDSA DER lengths vary even
between signing the same payload for HEX and BIN. Each Zigbee wrapper
adds 85 bytes. The two prod OTAs are 287.61 KiB each. Relative to the
issue target, prod payload is 2368 bytes larger. The change to Nordic's
plain ELF buffer definitions and immediate watchdog wake-up together
added 2448 flash bytes and 128 RAM bytes over the preceding CI build.
Keeping the previous ZBOSS thread stack adds 1792 bytes over the new
default. Those two RAM deltas explain the 1920-byte difference. The
loader is 40 bytes above target with the pinned board configuration and
watchdog feeds. No buffer or fault protection cuts were used.

The deployed channel mask is 0x07fff800. The add-on uses the Nordic
802.15.4 driver directly with 20 RX buffers (previously 16). The old
Zephyr IP packet pools are no longer part of that stack. The bootloader
uses 112 sectors per slot. The linker flash budget is smaller than the
signed slot capacity because it reserves signing overhead. The vector
addresses are 0x1000 and 0x11200. IntelHex rejects overlap when reading
each input and during the final merge. Only the MBR, loader and primary
slot are populated.

For these measurements the simulator used MCUboot
`5d8736c1fd98959f9a607f59fe1a2d82c7e37bde`. The layout-specific run passed
1302 upgrade and 1307 revert interruption points. The existing battery
tests, all 16807 combinations of seven signed ADC boundary values, 100000
seeded vectors and the mocked trial tests passed. No hardware was flashed.
