# Design

Version 1.2. The values here come from datasheets and calculation. None of them has been measured on a built board.

"v1" is CzokNorris's original Pico 2 board. "Link" is one FlexRay connection that the board can split into a **car side** and a **module side**. `KCAN` is the net name of the first CAN bus. The name comes from BMW's body CAN, but any CAN bus can be connected.

## Goals

1. Unpowered, hung or faulty means bypass: the car's own wiring is restored. The exceptions are listed in [safety.md](safety.md).
2. The transmitters are off unless the hardware says that all is well (`HWOK`).
3. USB alone never moves a relay and never powers the bus side of a transceiver.
4. The FlexRay, relay and status LED pins stay the same as on v1 and in `pico-flexray`.
5. One board serves cars that need one split link and cars that need two.

## Power input

Each of the two inputs (A on J2, B on J6) has the same chain:

connector → 3 A slow-blow fuse → SMBJ33CA surge clamp → 100 V Schottky diode → common 12 V rail

- The diodes let either input fail alone, and they block reverse polarity.
- The Schottky is rated for 100 V because negative transients would exceed a 40 V part.
- The clamp does not conduct at 35 V, the level of a load dump in a car with central suppression, nor with reversed polarity. It limits short pulses to about 53 V. The converter withstands 63 V, and the comparators sit behind a 27 V zener.
- Each input is measured *before* its diode. A 4.7 k bleed resistor keeps the diode's reverse leakage from making a missing input look present.
- The ceramic capacitors C2 to C5 sit two in series, so one cracked part does not short the rail.

## 5 V supply

LMR51635XF synchronous converter, 400 kHz, forced PWM, 5.03 V nominal (84.5 k / 16 k, 0.1 %). With every tolerance at its worst the output is 4.95 to 5.10 V, inside the 4.75 to 5.25 V that the transceivers need.

| Load | Estimate |
| --- | --- |
| Two relay coils | 42 mA |
| Four transceivers, sending | up to 160 mA |
| Pico | 50 mA |
| Total with logic | under 0.35 A |

A synchronous part was chosen because the hot loop is then only the input capacitors and the chip. The layout follows figure 8-9 of the datasheet:

| Pad centre to pad centre | Distance |
| --- | --- |
| 100 nF input capacitor to VIN | 1.6 mm |
| Nearest 10 uF input capacitor to VIN | 3.6 mm |
| Switch pin to inductor | 3.1 mm |
| Feedback pin to its divider | 1.6 and 2.4 mm |

![Top copper around the converter](images/buck_layout.png)

The output voltage is sensed at an output capacitor through a separate track on the bottom layer. `check.py` verifies that nothing else draws current from that track.

**Overvoltage cut-off.** U14 (LM2903) compares the 5 V rail with the 2.5 V reference. Above 5.32 V (5.21 to 5.42 V over tolerance) it pulls the converter's enable pin and `RAIL_OK` low. Its supply comes from the comparators' 12 V side through D27, because this kind of comparator pulls its output low while its supply is too low: fed from 5 V alone it would keep the converter from starting. D28 from 5 V keeps it alive when that supply is lost. The reference is gone then too, and U14 shuts the board down. Its capacitor is two in series (C41, C44): one shorted part would otherwise pull down the supply of all monitors. C45 keeps spikes off the reference. After a trip it waits until 5 V has fallen to about 2 to 3 V, then the converter tries again. The enable pin sits on a divider (100 k / 49.9 k), which keeps it below U14's 36 V during a surge. From calculation and a simplified simulation, not measured: with an open feedback resistor the rail still peaks at about 6 V for a moment.

The inductor saturates at 4.6 A, below the converter's 6 A peak limit. This only matters with a shorted output.

## 3.3 V

Taken from the Pico's own regulator. The transceivers' logic supply and the Pico are therefore always powered together, which avoids back-feeding on USB power.

## FlexRay

Four TJA1082TT transceivers, one for each side of each link. The part is pin compatible with the NCV7383 on v1, and the schematic symbol still carries that name.

- **ESD:** an ESD2CAN24-Q1 (3 pF per line) on every pair, 2.7 mm (car side) or 7.3 to 8.1 mm (module side) from the connector pin. The track runs through the diode's pads.
- **Routing:** 0.3 mm tracks with a 0.25 mm gap. P and M of a pair differ by at most 0.9 mm in length. The pair runs unbroken from the diode to the transceiver, and the relay contacts are short taps on it.
- **Not done:** the pairs are not impedance controlled, and there are no common-mode chokes.

## Bypass relay and termination

One Omron G6K-2F-Y (5 V coil) per link:

| Relay | Wire P | Wire M | Termination |
| --- | --- | --- | --- |
| Off (bypass) | car joined to module | car joined to module | none added |
| On (split) | separated | separated | 100 ohm on each side, through the normally open contacts |

v1 loads the bus with two 100 ohm resistors all the time. Here they hang on open contacts until the link is split. A split termination with a capacitor to ground was left out, because the capacitor would load one wire in bypass.

A diode plus a 12 V zener across each coil lets the current fall quickly. The release is the fail-safe path, so a faster release was worth the extra part.

Each coil has two switches, on opposite sides:

| Switch | Part | On only while | Made by |
| --- | --- | --- | --- |
| Above the coil, from 5 V | Q4, Q5 (AO3401A) | `RELAY_REQ_n AND HWOK` | U12, U13 (74LVC1G38, open drain) |
| Below the coil, to ground | Q1, Q2 (AO3400A) | `RELAY_n = RELAY_REQ_n AND BGE` | U11 (74LVC08) |

With both switches on the same side, a coil wire that touches ground would hold the link split past all of them. The open-drain gates can only pull a switch on through their own ground pin, so a gate chip that loses its supply or ground leaves the relay off. The Pico reads on GPIO 19 whether an upper switch is on.

`scripts/fault_sim.py` solves the coil circuit for 230 single faults: every open pin, shorts between the pins of small parts and between neighbouring pins of the gate chips, every net shorted to ground, 5 V or 3.3 V, and every stuck gate. Each fault is tried from a dead board, from two split links, and as a fault that appears while both links are split. In 26 of them a relay stays on in some situation where it should be off, always for one of four reasons:

- `HWOK` itself is stuck high
- one of the three inputs of `HWOK` is blind, so that one kind of fault goes unnoticed
- a relay request is itself stuck high while `BGE_REQ` is still on
- a solder bridge between U11 pins 8 and 9, which comes while link 2 is split, keeps its request high until `BGE_REQ` is dropped too

In 42 faults the opposite happens: a relay falls back during a split while its transmitters stay on. Only the [firmware](firmware.md#rules) can stop that (rule 6).

It is a simple DC model and says nothing about timing. A welded relay contact is outside it. With `--pairs` it shorts every net to every other, also those that never come near each other. Then 110 of 606 faults remain without such a reason, 28 of them because the calculation did not settle. On the board, the closest solder pads of any such pair lie 0.95 mm apart: U10 pins 3 and 4, opposite each other. If they were bridged while `HWOK` is high, it would hide a low 12 V rail, also for a later split, and delay the bypass after an overvoltage trip. The watchdog, the 5 V monitor and the cap on JP2 would still work.

## Supervision

**Watchdog.** A TPS3430 window watchdog expects a falling edge from the Pico about every 96 ms. The safe window is roughly 75 to 116 ms with a 5 % capacitor. Too early, too late or nothing at all pulls `WDO` low for about 200 ms, which drops `HWOK` and, through jumper JP1, resets the Pico.

**Voltage monitors.** An LM2901B compares four voltages with a 2.5 V reference:

| Signal | Measures | On (rising) | Off (falling) | Used by |
| --- | --- | --- | --- | --- |
| `A_OK`, `B_OK` | each 12 V input | 10.4 V | 9.9 V | firmware |
| `RAIL_OK` | 12 V rail | 10.4 V | 9.9 V | `HWOK` |
| `V5_OK` | 5 V rail | 4.86 V | 4.84 V | `HWOK` |

`RAIL_OK` and `V5_OK` are pulled up from 5 V, so they read low whenever 5 V is missing. The thresholds of `RAIL_OK` apply to the 12 V rail (TP10), after the input diode. At the connector they are about 0.3 to 0.5 V higher. With every tolerance at its worst, the 12 V channels switch on at 10.15 to 10.55 V and off at 9.69 to 10.10 V.

The 5 V channel is tight on purpose. Worst case over -40 to 85 °C it switches on at 4.92 V at the latest, 31 mV below the lowest output voltage, and off at 4.78 V at the earliest, 49 mV above the point where a TJA1082 may drop out (4.729 V). About 20 mV of that is lost in the 5 V tracks to the farthest transceiver. R4, R5, R55 to R57, R90, R91 and U8 are one set: do not change one of them alone. `check.py` calculates the margins. If the monitor ever refused to switch on, the board would stay in bypass. D13 and D14 stay empty, because their leakage when hot would shift the two thresholds that decide `HWOK`.

The hardware needs one working input. The firmware should require both before it splits a link.

**Gating.** A 74LVC1G11 makes `HWOK`, and a 74LVC08 makes `BGE` and the two relay signals. At the 74LVC08 no pin beside an output carries `HWOK`, and its LED gate hangs behind 10 kohm (R100), so no solder bridge there can hold `HWOK` high. `HWOK` has a pull-down at every gate that listens to it (R94, R98, R99), so one broken track or via, or an open joint at its source, reads as "not OK". The requests reach the gates through 1 k (R95 to R97), so that `HWOK` wins if a solder bridge joins it to a request. The `BGE` pins of the transceivers are on `RELAY_1` and `RELAY_2`, so a transmitter is enabled only together with the relay of its own link.

**USB only.** The watchdog's `SET1` pin comes from the 5 V rail. Without 12 V the watchdog is off, so flashing and bench work do not end in a reset loop. `SET1` is read back on GPIO 7, because an open resistor there would otherwise disable the watchdog silently.

**Listen-only.** A cap on the header JP2 forces `HWOK` low. The board can then receive but not transmit or split a link. One stuck gate can defeat the first part, so the [listening firmware](firmware.md#listening-only) also locks the transmitters.

**Pull-downs.** The request lines use 4.7 k, not 100 k, because of RP2350 erratum E9: a released pin can stay near 2.2 V against a weak pull-down.

### Termination check

Before a link is split, and never needed for listening. Battery disconnected, board without power. Measure plus to minus on each half alone, with the other half unplugged. Swap the probes: the value must stay the same.

| Reading | Meaning | Resistor for that half (car side R70, R74, module side R71, R75) |
| --- | --- | --- |
| 70 to 120 ohm | one terminator, at the far end | keep |
| 40 to 60 ohm | probably two terminators | remove it, after checking the wiring diagram |
| anything else | unclear | stop |

Some units have parts in series that a meter cannot see. If the reading and the wiring diagram disagree, do not split the link. Mark a board whose resistors were removed. The limits are our judgement, not from a standard.

## Comma connector

J5 has the shape of USB-C but is **not a USB port**. It follows comma's OBD-C pinout:

- 12 V through its own fuse F3 and an SMBJ24A clamp, on A4 and A9. F3 is 2 A, F1 and F2 are 3 A, so a short in the comma cable should blow F3 first and leave the board running. The two contacts of J5 carry 2.5 A together. The tracks at the connector narrow to 0.25 to 0.3 mm, so they are not meant for a lasting overload.
- `KCAN`, a CAN bus of the car, on A2/A3, without termination on the board
- The board's own CAN link on A11/A10 (CAN1): U15, a TCAN1042 on GPIO 0 and 1, with 120 ohm at R102. CAN2 (B2/B3) stays open on purpose: comma's software may forward it to CAN0, which is the car's bus
- The `AUX` pair of J3 leads nowhere as delivered. To pass a second car CAN bus to the comma instead of the link, cut 1-2 and solder 2-3 on **both** JP3 and JP4. The comma must then use USB
- Ignition on SBU2, pulled low when the ignition is on
- SBU1 to ground through 330 ohm (R80), which tells the comma which way round the plug sits. comma asks for about 100 ohm, but also drives this pin to 5 V, which would put 0.25 W into a 0.1 W resistor. Not yet tested with a comma device

FlexRay data reaches the comma device over the Pico's own USB port, or over the CAN link once there is software for it.

## Stackup

| Layer | Use |
| --- | --- |
| F.Cu | parts, power, car side pairs |
| In1.Cu | solid ground plane |
| In2.Cu | ground, both CAN pairs, coil and termination links |
| B.Cu | ground, module side pairs, signals |

Designed for JLCPCB's JLC04161H-7628 stackup, with 0.2 mm between F.Cu and In1.Cu.

## What changed from v1

A longer comparison, with v3 as well: [comparison.md](comparison.md).

| v1 | v1.2 |
| --- | --- |
| One 12 V input without a fuse | Two inputs, each with fuse, clamp and diode |
| Linear 5 V regulator that runs hot | Synchronous converter |
| Termination always on the bus | Termination only while split |
| Relays and transmitters driven by the Pico directly | Driven through hardware gates |
| No external watchdog | Window watchdog, voltage monitors and 5 V cut-off |
| No ESD protection on the bus | ESD diodes on every pair |
| OLED display and CAN controller | Removed |
