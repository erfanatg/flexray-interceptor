# Connectors and cable

All car connectors are Molex Micro-Fit 3.0. Pin numbers are Molex circuit numbers, moulded into the housings.

> [!CAUTION]
> The mapping between the moulded numbers and the pads on the board has not been checked with real parts. A mirrored J2 would put one wire of the car's CAN bus on ground and the other on 12 V, and 12 V on the comma device's CAN input. Check this first, before any cable is made.

## Board connectors

| Pin | J1 link 1 (2x2) | J2 power A + CAN (1x4) | J3 link 2 + AUX CAN (2x3) | J6 power B + ignition (1x3) |
| --- | --- | --- | --- | --- |
| 1 | MOD1_M | GND A | AUX_L | GND B |
| 2 | MOD1_P | +12 V A | MOD2_M | +12 V B |
| 3 | CAR1_M | KCAN_L | MOD2_P | Ignition |
| 4 | CAR1_P | KCAN_H | AUX_H | |
| 5 | | | CAR2_M | |
| 6 | | | CAR2_P | |

`MOD` is the module side, `CAR` the car side, `P` FlexRay plus and `M` FlexRay minus. `KCAN` (printed as `CAN` on the board) is a CAN bus that goes straight to the comma connector. `AUX` is a second one, and is not connected until JP3 and JP4 are changed ([design](design.md#comma-connector)). Leave them open if the car does not need them.

| Board | Header | Plug | Terminals |
| --- | --- | --- | --- |
| J1 | 43045-0400 | 43025-0400 | 43030-0007 (20 to 24 AWG) |
| J2 | 43650-0400 | 43645-0400 | 43030-0007 |
| J6 | 43650-0300 | 43645-0300 | 43030-0007 |
| J3 | 43045-0600 | 43025-0600 | 43030-0007 |

Plugs that can end up in the wrong place:

- **J2 has four ways and J6 has three,** so the J2 plug does not fit into J6. Whether the smaller J6 plug can be forced into J2 has not been tried. It would put 12 V on the comma device's CAN input. Mark both plugs clearly.
- **A 2x2 plug may fit into J3 with an offset.** The link in the car is then open, and its wires land on the wrong pins. If J3 is not used, cover it.

## Example: BMW G05 with SAS module

An intercept cable goes between the SAS module and the car's own plug. Plug **A** goes into the module, plug **B** receives the car's plug. FlexRay is cut, and everything else passes straight through.

The definition in [`hardware/cable.json`](../hardware/cable.json) is compared with the circuit by `check.py`. **It describes one specific car and has not been built. Other cars have other plugs and pins, so start from the wiring diagram of your own car.**

| Car pin | Signal | Goes to |
| --- | --- | --- |
| 8 on plug A | FlexRay minus, module side | J1.1 |
| 9 on plug A | FlexRay plus, module side | J1.2 |
| 8 on plug B | FlexRay minus, car side | J1.3 |
| 9 on plug B | FlexRay plus, car side | J1.4 |
| 7 (tap) | K-CAN low | J2.3 |
| 20 (tap) | K-CAN high | J2.4 |
| 3 (tap, 1 A fuse) | +12 V, ignition switched | J6.3 |

- Twist each FlexRay pair and the K-CAN pair, and keep the K-CAN tap short.
- Do not power the board from the SAS plug. Its supply is shared with other units and has little margin.
- Fuse each 12 V wire at the tap, 3 A. The fuses on the board do not protect the wire.
- Take the two 12 V inputs from two separately fused circuits, with two separate ground points.
- Choose circuits that switch off with the ignition. The board has no sleep mode and draws about 60 mA (estimate), which is 1.4 Ah per day without the comma device.

## Bypass plug

With J1 unplugged, the link in the car is **open**. Make a plug that joins pins 1 to 3 and 2 to 4 for the cable, so that the car can run without the board.

## Continuity test

First without the board, because its relay joins both sides and hides swapped wires: plug A pins 8 and 9 to cavities 1 and 2 of the J1 plug, plug B pins 8 and 9 to cavities 3 and 4, and plug A open to plug B.

Then with the cable plugged into the board, everything unpowered. Measure at the far end of the cable.

| From | To | Expected |
| --- | --- | --- |
| Plug A pin 8 | TP33 | connected |
| Plug A pin 9 | TP32 | connected |
| Plug B pin 8 | TP31 | connected |
| Plug B pin 9 | TP30 | connected |
| Plug A pin 8, pin 9 | Plug B pin 8, pin 9 | connected, through the relay |
| Any pin 8 | Any pin 9 | above 1 kohm |
| Car pin 7 (tap), car pin 20 (tap) | J5 pad A3, pad A2 | connected. Use a USB-C breakout: a probe can bridge the pads |
| Car pin 7 | Car pin 20 | not shorted |
| Car pin 3 (tap) | Pin 3 of the J6 plug | connected, with the 1 A fuse in place |
| +12 V wire of J2 or J6 | its ground wire | 3.6 to 4.35 kohm with the red probe on ground (4.7 k in parallel with a 40 k divider; the other way round the input diode conducts and it reads about 3.7 k) |
| Ground wire of J2 or J6 | TP19 | connected |
