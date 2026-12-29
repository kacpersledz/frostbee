# Frostbee qualification

The maintainer successfully tested PROD on both [WD_1](docs/FBE_WD_1.md)
and [WD_2](docs/FBE_WD_2.md) with the shared GPIO mapping. Physical WD OTA,
rollback and power measurements remain outstanding. Repeat the checks below
for each model using its own OTA image type and battery curve.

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
and synthetic images signed with the simulator key. The harness completes
the final flash word with erased bytes after the variable-length signature.
It checks corrupt
payload and signature rejection, three test/revert cycles and confirmation
across three boots. It interrupts before every counted write/erase in each
direction and compares the resulting primary with the expected bytes.
It does not model torn writes inside a flash operation or target CC310.

## Hardware checks before approval

1. Use the README build commands and a spare device. Check that the two
   prod `size.txt` files have matching key hashes and increasing versions.
   From `build-<model>-prod`, run the README ST-Link command on the complete HEX.
   Mass erase destroys credentials. Verify MBR handoff and baseline startup.
   Check dev USB logging separately, then reinstall prod for the OTA tests.
   No USB console should appear in prod or during bootloader execution.
2. Commission factory-new, then test saved credentials, legacy joining,
   coordinator outage, rejoin, short reporting and five-second reset.
   Check SHT40 (TH) or BME280 (WD) and battery calibration, HA/ZHA and Zigbee2MQTT reports,
   600/64800 s alarms, 3000/500 ms polls and report suspension.
3. Offer the `build-<model>-prod-next/*.zigbee` file through an isolated coordinator's
   local OTA index. After download, take the coordinator offline for trial
   startup. Verify local confirmation before 60 s and persistence across
   a reset after 65 s. Restore the coordinator and check the new version,
   credentials and reporting. Check that a second transfer receives BUSY
   before confirmation.
4. Reinstall the baseline and repeat the upgrade. Disconnect the sensor before
   trial measurements. Check reset and revert to the baseline, then restore the
   sensor and reboot. Test power cuts during swap and revert. An unconfirmed
   image reverts on reset. A stalled CPU or masked interrupts can prevent
   the software timeout, so be prepared to power-cycle or recover over SWD.
   An initial install has no fallback.
5. Measure sleep current, stack, heap and radio buffer margins. Verify the
   trusted key and flash protection. MCUboot uses deprecated CC310 settings.
   Disabling logging leaves upstream log choices unused. Sysbuild also
   warns about an ignored empty SNIPPET. FPROTECT is enabled.
   The flash patch warning remains because disabling FPB writes UICR and
   disables hardware breakpoints. Review physical attack exposure before
   production use.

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

## Historical TH measurements and evidence (issue 72)

All counts are bytes. Programmed flash counts populated HEX addresses
including the 2816-byte MBR, excluding gaps. Static app RAM includes
reserved stacks and BSS. Measure high-water marks on hardware.

| Build | Payload | Signed BIN | OTA | MCUboot | Programmed | App RAM | Free signed capacity |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| [Master v0.9.5](https://github.com/kacpersledz/frostbee/releases/tag/v0.9.5) | 374612 | 375274 | 375359 | 57080 | 435163 | unknown | 75286 |
| [PR 5c0e4a4 dev](https://github.com/kacpersledz/frostbee/actions/runs/50552421639) 0.9.6 | 344004 | 344666 | 344751 | 51608 | 399086 | 63964 | 105894 |
| PR 5c0e4a4 prod 0.9.6 | 293764 | 294428 | 294513 | 51608 | 348846 | 49204 | 156132 |
| Local dev 0.9.6 | 343900 | 344564 | 344649 | 23084 | 370462 | 63964 | 105996 |
| Local prod 0.9.6 | 293644 | 294306 | 294391 | 23084 | 320207 | 49204 | 156254 |
| Local prod 0.9.7 | 293644 | 294307 | 294392 | 23084 | 320207 | 49204 | 156253 |

Master figures come from the published OTA and complete HEX. MCUboot
size is its address span. Headroom uses today's 450560-byte limit for
comparison. The release files do not provide static RAM. Local builds
used the SDK default for dev and one separate P-256 test key for both
prod versions. The signed BIN includes a 512-byte header and variable
length ECDSA metadata. HEX and BIN signatures can differ. The Zigbee
wrapper adds 85 bytes.

Prod 0.9.6 is 287.49 KiB over the air, 80968 bytes below master. The new
stack and size optimizations benefit both profiles. Omitting application
diagnostics saves another 50256 payload bytes relative to dev. Removing
periodic feeding and the confirmation semaphore saves only 120 prod
payload bytes relative to the prior PR. The remaining 2551 bytes above
285 KiB were retained to preserve functionality and buffer allocations.
Removing the loader's USB recovery stack and associated dependencies
accounts for most of the 28524-byte MCUboot reduction. Its static RAM
fell from 33024 to 16256 bytes. These savings do not change OTA size
or slot capacity.

The deployed channel mask is 0x07fff800. The add-on uses the Nordic
802.15.4 driver directly with 20 RX buffers (previously 16). The old
Zephyr IP packet pools are no longer part of that stack. The bootloader
uses 112 sectors per slot. The linker flash budget is smaller than the
signed slot capacity because it reserves signing overhead. The vector
addresses are 0x1000 and 0x11200. IntelHex rejects overlap when reading
each input and during the final merge. Only the MBR, loader and primary
slot are populated.

For these measurements the simulator used MCUboot
`5d8736c1fd98959f9a607f59fe1a2d82c7e37bde`. All 25 upstream tests passed, including
the slow interruption sweeps. The layout-specific run passed
1302 upgrade and 1307 revert interruption points. The existing battery
tests, all 16807 combinations of seven signed ADC boundary values, 100000
seeded vectors and the mocked trial tests passed. No hardware was flashed.
