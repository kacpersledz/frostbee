# Frostbee Weather Display 1

This first nRF52840 revision of `FBE_WD_1` measures temperature, relative
humidity and local atmospheric pressure. There is no display firmware.

## Wiring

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

Check breakout straps and SDA/SCL pull-ups to 3.3 V. Both variants use the
same ADC and LiFePO4 percentage curve. **Percentage is invalid for Li-ion
and Li-Po cells.** No battery profile changes are included.

## Local builds

Follow the SDK setup in README. Run from the checkout with the same signing
key for both profiles. The optional third argument selects hardware.
Omitting it keeps TH, including the original single-argument commands.

```sh
scripts/build dev  app/build/matrix/TH-dev  FBE_TH_1
scripts/build prod app/build/matrix/TH-prod FBE_TH_1
scripts/build dev  app/build/matrix/WD-dev  FBE_WD_1
scripts/build prod app/build/matrix/WD-prod FBE_WD_1
```

Each output directory contains `frostbee_complete.hex` for initial SWD
(MBR, MCUboot and signed app), `app/zephyr/zephyr.signed.bin`, `size.txt`
and a top-level `*.zigbee`. The SDK default key is public and suitable
only for bench testing. Deployed TH units need their original signing key.
Use separate local OTA feeds for DEV and PROD when their IDs and versions
coincide. A same-version image will be refused.

| Basic model | Driver | Manufacturer | OTA image type |
|---|---|---|---|
| FBE_TH_1 | SHT4X | 0x1234 | 0x0001 |
| FBE_WD_1 | BME280 | 0x1234 | 0x0002 |

The client checks both the offer and header IDs. The outer Zigbee header is
outside the MCUboot signature. These checks protect against ordinary
cross-model offers and mismatched headers. They cannot authenticate a
deliberately relabeled signed payload under a shared key. Trial confirmation
also requires the selected sensor to work, plus the original startup,
battery and timing checks. Previously installed clients retain their old
checks until upgraded.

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

Install `zigbee2mqtt/frostbee.js` once for both models. Pressure uses the
temperature/humidity reporting window (600–3600 s) with a 1 hPa threshold,
the smallest representable change. ZHA can discover the standard cluster
directly. Reporting depends on coordinator binding and configuration.

## Bench checklist

- Flash the complete HEX over SWD. For DEV open USB CDC with DTR. Pair and
  verify the Basic model, endpoint 1 clusters and OTA client on endpoint 10.
- Compare all three readings with a nearby reference at the same elevation.
  Check pressure against station pressure, excluding sea-level corrections.
- Check 600 s samples and configured reports through a full hour. Confirm a
  short press sends temperature, humidity, pressure and both battery values.
  Test the five-second reset on a disposable pairing.
- Compare ADC voltage with a meter and verify LiFePO4 percentage and the
  18-hour battery cycle. Measure PROD sleep current without USB or debugger,
  including sensor idle, poll pulses and recovery after coordinator loss.
- Offer a wrong-type image and verify rejection. With a newer same-model
  test build, check transfer, reporting suspension, reboot, confirmation
  and reporting resumption. Test interruption and failed-trial rollback
  with SWD available. Repeat TH pairing and OTA as a regression check.
