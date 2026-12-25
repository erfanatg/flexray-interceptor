# Changes and review

From draft 4 on, the version is printed on the board ("v1.2-d4"). Older ones all say "FlexRay v1.2": tell them apart by the git tag. Draft 3 was a step between them and was never published.

| Tag | State |
| --- | --- |
| [`v1.2-draft6`](https://github.com/erfanatg/flexray-interceptor/tree/v1.2-draft6) | The current design, December 2026. Two bench boards come next. If they measure as calculated, this becomes the final v1.2. |
| [`v1.2-draft5`](https://github.com/erfanatg/flexray-interceptor/tree/v1.2-draft5) | The same board without the CAN link: it reaches a comma device over USB only. |
| [`v1.2-draft4`](https://github.com/erfanatg/flexray-interceptor/tree/v1.2-draft4) | Same copper. R33 and D22 are overloaded in a load dump. |
| [`v1.2-draft2`](https://github.com/erfanatg/flexray-interceptor/tree/v1.2-draft2) | **Do not order it:** U12 and U13 are turned the wrong way in its placement file, and two vias collide with the shield slots of J5. |
| [`v1.2-draft1`](https://github.com/erfanatg/flexray-interceptor/tree/v1.2-draft1) | The first published version. **Do not build it:** one shorted coil wire can hold a link split. |

None has been built. Everything below is calculation, simulation or a check of the files. Nothing has been measured.

## What a reviewer could look at

Open the [schematic](../hardware/v1.2_schematic.pdf) and `hardware/v1.2.kicad_pcb`. The most useful questions, in this order:

1. **Relay drive** (schematic pages 4, 6 and 7). Can any single fault still hold a link split? The accepted ones are in [safety.md](safety.md#known-weaknesses).
2. **5 V cut-off** (page 3: U14, D26 to D28, R90 to R93; page 2: R88, R89). Does the rail start cleanly from every kind of supply, and is the retry after a trip harmless?
3. **Converter layout** (U1, L1, C6 to C16). Is the enable line, 22 mm from U14 to U1 (37 mm of track on the whole net) with about 33 kohm behind it, quiet enough where it runs?
4. **FlexRay pairs.** Four layers, JLC04161H-7628, not impedance controlled. The pairs on the bottom layer cross 6 to 7 mm of gaps in the ground above them, out of 42 mm.
5. **Handover.** Each split stops forwarding for at least 10 ms. How do real nodes react to that?
6. **Comma port.** Which input voltage does a comma device tolerate? D23 and F3 depend on the answer.
7. **Test plan.** Would the steps in [bring-up.md](bring-up.md) find a bad board, and is any of them harmful?

Please [open an issue](https://github.com/erfanatg/flexray-interceptor/issues/new?template=design_review.md) for each finding. A reference (part, net, page or coordinates) and the evidence help most: a datasheet page, a calculation or a measurement.

Known and accepted for this version, so no need to report: no extra ESD parts on the CAN lines (they only pass through, or end at a transceiver with its own protection), no common-mode chokes, the inductor saturating below the converter's current limit.

## After draft 6: scripts, texts and a safety core

The board, the parts and the order files are those of `v1.2-draft6`.

| Problem | Now | Checked by |
| --- | --- | --- |
| `fault_sim.py` put every fault in before the relays pulled in. It missed a solder bridge between U11 pins 8 and 9 that comes while link 2 is split | It also adds each fault to two split links. The bridge is listed as a [known weakness](safety.md#known-weaknesses), and [firmware rule 6](firmware.md#rules) releases it | The script failed on it before it was listed |
| The listening firmware left the transmit engine running behind the cap | One more line locks `TXEN` high | Compiled, not run |
| The text on D23 did not say that a suppressed load dump can be enough to destroy it, also with nothing in J5 | It does now | Calculation |
| Firmware rule 6 proved the bypass only while everything was off. A stuck request then looks healthy | Prove it again after the other link has been split | Simulation |
| Nothing said what happens when a relay falls back during a split: the board goes on sending onto a joined bus | Known weakness 2, firmware rule 6: let go when frames arrive damaged. `fault_sim.py` counts these faults | Simulation. The effect on a bus is not tested |
| The firmware rules existed only as text | [`firmware/`](../firmware): a [safety core](firmware.md#safety-core) that follows them. No firmware: it forwards nothing | Tests on a computer with a model of the board and a recording from a car. Never run on a board |

The first point and the need for the second were found by GitHub user 2extrapickles, among others. The third was found by a reviewer of draft 6 too.

## Draft 6, compared with draft 5

| Problem in draft 5 | Now | Checked by |
| --- | --- | --- |
| A comma device could only be reached over USB, and openpilot has dropped USB pandas | Added a classic CAN link: U15 (TCAN1042) on GPIO 0 and 1 to CAN1 of J5, R102 as termination, R101 so that it stays silent without firmware. USB is unchanged | New rule in `check.py`. **Not tested with a comma device, and the CAN software is not written** |
| | The UART header J7 is gone, its two pins drive U15 | |
| J3's AUX pair went straight to CAN1 of J5 | It ends at JP3 and JP4, so that the link cannot reach a bus of the car. To get the old function back, cut 1-2 first and then solder 2-3, on **both**. With 1-2 left closed our link would sit on a bus of the car | Same rule |

FlexRay, relays, supply and supervision are the same as in draft 5.

## Draft 5, compared with draft 4

| Problem in draft 4 | Now | Checked by |
| --- | --- | --- |
| In a load dump (35 V for 0.4 s) R33 took more than its rating, and D22 could reach about 168 °C (limit 150) | R33 is 680 ohm, 0.5 W, on the same pads. D22 stays below about 140 °C | New limits in `check.py`, and a simulation of the pulse |
| The comma fuse was as large as the input fuses (3 A) and larger than the two contacts of J5 carry (2.5 A) | F3 is 2 A. A short in the comma cable should blow it first and leave the board running | New rule in `check.py`. The current of a comma device has not been measured |

## Draft 4, compared with draft 3

| Problem in draft 3 | Now | Checked by |
| --- | --- | --- |
| U12 and U13 were turned by 180 degrees in the placement file: the assembler's footprint of this part has pin 1 at another corner than its other SOT-23 parts | Corrected | Each leg of the assembler's own footprint, turned by the angle in the file, lands on the right pad |
| One shorted capacitor (C41) switched off all supply monitoring and the cut-off | Two in series (C41, C44) | Simulation: with either one shorted, `HWOK` still drops |
| A solder bridge at U11 could hold `HWOK` high once a link was split | Pins changed, R100 in front of the LED gate | `fault_sim.py`, now also started from two split links |
| A 5 V track ran under the screw head at H2 | Moved | New check: only ground within 3.5 mm of a screw |
| D13's leakage when hot raised the 12 V limit | D13 stays empty | |
| R80 ran at 84 % of its rating, D20 was rated for 75 V | 0.25 W part, 200 V diode | |
| The reference of the cut-off had no filter | C45 | Simulation: the peak does not grow |
| The back label named the rows for the columns, and all drafts looked alike | Every pin has its label, checked against the net list. Version and a place for a serial number | `check.py` |
| Printed texts were smaller than JLCPCB's minimum | 1.0 mm high, 0.15 mm lines | Rule in the KiCad project |
| The only scope ground was more than 50 mm from the bus | TP20 and TP21 | |
| Small parts had one pad in solid copper, which can lift them | Thermal spokes, except at the converter. Three fiducials | |
| Texts about listening, tapping and termination were missing | [safety.md](safety.md#listening-in-a-car), [firmware.md](firmware.md#listening-only), [design.md](design.md#termination-check) | The firmware change has been compiled, not run |

The FlexRay pairs and the converter are unchanged.

New in `check.py`: it compares the copper pours with a fresh fill, looks for copper under screws, and refuses single parts that could silence the monitors.

## Draft 3, compared with draft 2

After a review of draft 2 by GitHub user 2extrapickles. The copper differs only at J5. No part was moved.

| Problem in draft 2 | Now | Checked by |
| --- | --- | --- |
| Two ground vias beside J5: one overlapped a shield slot by 0.025 mm, the other left 0.17 mm. KiCad's rule check skips slots | Vias removed, the pins use the shell tabs | New check in `pcb_checks.py`: every hole and slot against every other |
| The 5 V monitor could trip below the point where a transceiver drops out, and the cut-off could trip on a healthy rail | New values with 0.1 % resistors, D14 left empty, and U8 is an LM2901B with a smaller offset | New worst-case calculation in `check.py` |
| R80 took 0.25 W when the comma drives SBU1 to 5 V, and is rated 0.1 W | 330 ohm | `check.py`. Not tested with a comma device |
| D27 and D28 were missing in the placement table | Added | `placement_table.py` |

## Draft 2, compared with draft 1

| Problem in draft 1 | Now | Checked by |
| --- | --- | --- |
| All coil switches sat on the ground side. A coil wire touching ground, or a transistor shorted from drain to gate, held a link split | Two switches per coil on opposite sides, each with its own gate chip (Q4, Q5, U12, U13) | `fault_sim.py`: 224 single faults, none holds a relay without a documented reason |
| One enable line for all four transmitters | Enabled per link, together with that link's relay | Exact pin lists in `check.py` |
| Nothing stopped the 5 V rail if the converter lost its feedback | Cut-off above 5.3 V (U14), which also forces bypass | Calculation, and a simplified simulation of start-up, supply dips and a lost feedback. The simulation is not part of this repository |
| `HWOK` floated if one joint opened, and could read as "good" | A pull-down at each gate that uses it, and 1 kohm in the request lines | Every track and via of `HWOK` broken in turn |
| Input clamps conducted during a 35 V load dump and with reversed polarity | SMBJ33CA. The comma port has its own clamp behind F3 | Datasheet values |
| J2 and J6 were the same connector | J6 has three ways. **The cable needs another plug** | `check.py` |
| 11 pF per line from the ESD parts | 3 pF (ESD2CAN24-Q1) | Datasheet values |
| Listen-only needed solder | A pin header with a cap | |
| Rules for firmware that could not be followed: the first watchdog kick, when to raise `STBN`, how long a silent link may last | Corrected in [firmware.md](firmware.md#rules) | Datasheets of the TPS3430, TJA1082 and RP2350 |

The board was placed and routed again. GPIO 19 now reads whether a coil is fed; LED1 is gone. The other pins are unchanged.

A first attempt at the 5 V cut-off was supplied from the rail that it switches off. A comparator of this type pulls its output low while its supply is too low, so the converter would never have started. D27 and D28 are there for this reason. If you change this part, check it from 0 V upwards.
