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
