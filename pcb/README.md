# Frostbee PCBs

Both boards use a SuperMini nRF52840 and front copper (F.Cu) for routing.
Open either project in KiCad 10 with the standard symbol and footprint libraries.
Keep the `pcb/` directory together. Each project loads the shared
[Frostbee symbols](Frostbee.kicad_sym) and its own `Frostbee.pretty` footprints
through project library tables. No third-party installation is required.

| Board | Project | Schematic | PCB layout |
|---|---|---|---|
| [FBE_TH_1](#fbe_th_1) | [frostbee_v1.kicad_pro](fbe_th_1/frostbee_v1.kicad_pro) | [frostbee_v1.kicad_sch](fbe_th_1/frostbee_v1.kicad_sch) | [frostbee_v1.kicad_pcb](fbe_th_1/frostbee_v1.kicad_pcb) |
| [FBE_WD](#fbe_wd) | [frostbee_v1.kicad_pro](fbe_wd/frostbee_v1.kicad_pro) | [frostbee_v1.kicad_sch](fbe_wd/frostbee_v1.kicad_sch) | [frostbee_v1.kicad_pcb](fbe_wd/frostbee_v1.kicad_pcb) |

## FBE_TH_1

The [FBE_TH_1](../docs/FBE_TH_1.md) single-layer board connects the SuperMini
to an SHT40 temperature and humidity sensor.

## FBE_WD

[FBE_WD_1](../docs/FBE_WD_1.md) and [FBE_WD_2](../docs/FBE_WD_2.md) share
a 46 × 25 mm carrier and the same pin assignments for the BME280 breakout,
external button and e-paper display. The ground pour is on F.Cu.

### Assembly

Solder the wires to the front SMD pads before fitting the SuperMini over them.
J1, U2 and SW1 use distributed pads under the module. Follow the silkscreen
labels rather than assuming a single row in pin order.

| Connection | Pads in schematic pin order |
|---|---|
| J1 display | 3V3, GND, DIN, CLK, CS, DC, RST, BUSY |
| U2 BME280 | SDA, SCL, 3V3, GND |
| SW1 button | SW, GND |

The U1 footprint intentionally omits unused header positions. Check the
[display wiring](../docs/FBE_WD_1.md#weact-37-inch-bw-bench-wiring)
and the battery connector polarity before assembly.

## Third-party libraries

The `nice_nano` symbol comes from [marbastlib](https://github.com/ebastler/marbastlib)
([CERN-OHL-P-2.0](LICENSE-marbastlib.txt)). On 2026-12-29, Frostbee adapted the embedded symbol
by clearing its upstream default footprint. Each board assigns its own footprint.

### SuperMini footprints (MIT)

Both SuperMini footprints are based on
[BlueDrink9/supermini-nrf52840-kicad](https://github.com/BlueDrink9/supermini-nrf52840-kicad).
The following license applies only to those footprints, including the local WD adaptation.

```text
MIT License

Copyright (c) 2024 Silico_Biomancer

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```
