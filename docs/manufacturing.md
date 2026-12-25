# Manufacturing

**Want to order? Follow the short [ordering guide](ordering.md).** This page has the details behind it.

The files in [`hardware/fab/`](../hardware/fab) are made for JLCPCB, but the Gerber files work anywhere. **No board has been ordered from them yet.** If you are the first, order the smallest quantity.

| File | Contents |
| --- | --- |
| `v1.2_gerbers.zip` | Gerber and drill files |
| `v1.2_bom_jlcpcb.csv` | 68 lines with LCSC part numbers |
| `v1.2_cpl_jlcpcb.csv` | Position and rotation of 183 parts. D13 and D14 stay empty on purpose |
| `v1.2.step` | The bare board, for an enclosure |

`python3 scripts/gen_fab.py` makes all of them again from the KiCad files. `python3 scripts/check.py --fab` compares them with the board. Run it before you order.

## Board settings

| Setting | Value |
| --- | --- |
| Size, layers, thickness | 100 x 100 mm, 4 layers, 1.6 mm |
| Stackup | JLC04161H-7628, **selected by hand**: the files do not contain it |
| Copper | 1 oz outer, 0.5 oz inner |
| Smallest track, clearance, drill | 0.15 mm, 0.15 mm, 0.3 mm |
| Vias | tented or plugged |

## Assembly settings

- Top side only, with "confirm parts placement" switched on.
- Through-hole parts to include: J1, J2, J3, J6, JP2 and the two Pico sockets. Buy a 2.54 mm jumper cap for JP2.
- The Pico 2 W is not part of the order. Buy it with pin headers (Pico 2 WH), or solder them on.
- Write in the order notes: "J5: please solder all four shell tabs." They get no solder paste, and the plug pulls on them.
- JLCPCB's "Economic" assembly drills two or three 1.152 mm tooling holes into the board. Write in the order notes: "Tooling holes only at (10, 4), (94, 90) or (92, 97) mm from the top left corner. Not in the top right corner." Those points have only ground around them on all four layers. Choose "Confirm production file" and look for the holes. "Standard" uses edge rails instead.
- Do not accept substitutes for U1 (LMR51635**X**F, 400 kHz) or the fuses (slow blow).
- **Reserve U1 and U3 to U6 first.** On 2026-12-25 JLCPCB had 36 of U1 left, of which only 6 looked free, and DigiKey listed the TJA1082TT with a last time buy on 2026-12-26. No replacement has been tested for either.
- Test points, JP1 and mounting holes are not assembled.

## Check the placement preview

JLCPCB's part library is not always oriented like KiCad's. `gen_fab.py` holds rotation corrections. On 2026-12-25 every row below agreed with JLCPCB's preview of the current files. Their library can change, so **go through every row again before you pay.** [This picture](images/placement_marks.png) shows the same. For D7 to D10 and D21 it marks pin 1, as JLCPCB does, and the table names pin 3. The view is from the top, with the Pico's USB port at the top edge.

| Ref | Part (LCSC) | Look for | Pad is on the | Net on that pad | x, y mm |
| --- | --- | --- | --- | --- | --- |
| C1 | 220uF 50V (C242073) | electrolytic: minus (marked side) | bottom | GND | 30.4, 91.0 |
| D2 | SS510 (100V 5A) (C123944) | Schottky: cathode (band) | right | 12V_SYS | 28.4, 57.0 |
| D4 | SS510 (100V 5A) (C123944) | Schottky: cathode (band) | right | 12V_SYS | 19.5, 88.4 |
| D6 | B5819W (C8598) | Schottky: cathode (band) | left | VSYS | 86.6, 62.2 |
| D7 | ESD2CAN24DBZRQ1 (C5736151) | ESD2CAN24: ground pin 3 | right | GND | 15.9, 14.5 |
| D8 | ESD2CAN24DBZRQ1 (C5736151) | ESD2CAN24: ground pin 3 | right | GND | 15.9, 10.9 |
| D9 | ESD2CAN24DBZRQ1 (C5736151) | ESD2CAN24: ground pin 3 | right | GND | 15.9, 32.5 |
| D10 | ESD2CAN24DBZRQ1 (C5736151) | ESD2CAN24: ground pin 3 | right | GND | 15.9, 28.9 |
| D11 | BAT54 (C7502694) | BAT54W: cathode | left | SNS_A | 59.2, 80.7 |
| D12 | BAT54 (C7502694) | BAT54W: cathode | left | SNS_B | 63.0, 80.7 |
| D15 | 1N4148W (C81598) | diode: cathode (band) | right | K1_CLAMP | 36.1, 12.1 |
| D16 | BZT52C12 (C173429) | zener: cathode (band) | right | K1_CLAMP | 36.1, 14.7 |
| D17 | 1N4148W (C81598) | diode: cathode (band) | right | K2_CLAMP | 36.1, 33.1 |
| D18 | BZT52C12 (C173429) | zener: cathode (band) | right | K2_CLAMP | 36.1, 35.6 |
| D20 | BAV21W (C113947) | diode: cathode (band) | left | IGN | 78.4, 74.3 |
| D21 | BAT54S (C47546) | BAT54S: pin 3 (centre tap) | right | IGN_SENSE | 83.3, 74.8 |
| D22 | BZT52C27 (C173421) | zener: cathode (band) | right | CMP_VCC | 48.0, 67.0 |
| D23 | SMBJ24A (C123819) | TVS: cathode (band) | right | COMMA_12V | 47.5, 92.6 |
| D24 | 1N4148W (C81598) | diode: cathode (band) | right | COIL_OR | 37.0, 2.2 |
| D25 | 1N4148W (C81598) | diode: cathode (band) | right | COIL_OR | 37.0, 23.2 |
| D26 | 1N4148W (C81598) | diode: cathode (band) | left | BUCK_EN | 39.0, 90.6 |
| D27 | 1N4148W (C81598) | diode: cathode (band) | left | OV_VCC | 54.3, 85.0 |
| D28 | 1N4148W (C81598) | diode: cathode (band) | left | OV_VCC | 53.9, 89.6 |
| K1 | G6K-2F-Y DC5 (C47190) | relay: pin 1 (coil +) | top-right | K1_HI | 28.0, 8.6 |
| K2 | G6K-2F-Y DC5 (C47190) | relay: pin 1 (coil +) | top-right | K2_HI | 28.0, 29.6 |
| LED2 | LED2 GP20 (C2286) | LED: cathode | left | LED2_K | 91.1, 61.8 |
| LED3 | green 5V (C2986059) | LED: cathode | left | LED3_K | 48.7, 60.0 |
| LED4 | HWOK (C2286) | LED: cathode | left | LED4_K | 64.0, 62.6 |
| LED5 | RELAY_1 (C2286) | LED: cathode | left | LED5_K | 71.1, 62.6 |
| LED6 | RELAY_2 (C2286) | LED: cathode | left | LED6_K | 67.6, 64.6 |
| Q1 | AO3400A (C20917) | transistor: pin 1 | bottom-left | Q1_G | 31.8, 15.3 |
| Q2 | AO3400A (C20917) | transistor: pin 1 | bottom-left | Q2_G | 31.8, 36.3 |
| Q3 | MMBT3904 (C20526) | transistor: pin 1 | top-left | Q3_B | 78.0, 68.8 |
| Q4 | AO3401A (C15127) | transistor: pin 1 | bottom-right | Q4_G | 36.9, 5.1 |
| Q5 | AO3401A (C15127) | transistor: pin 1 | bottom-right | Q5_G | 36.9, 26.1 |
| U1 | LMR51635XFDDCR (C45262769) | IC: pin 1 (dot) | bottom-left | BUCK_FB | 33.0, 77.6 |
| U3 | TJA1082TT (C2674434) | IC: pin 1 (dot) | top-left | 3V3 | 51.9, 13.3 |
| U4 | TJA1082TT (C2674434) | IC: pin 1 (dot) | top-left | 3V3 | 66.7, 13.3 |
| U5 | TJA1082TT (C2674434) | IC: pin 1 (dot) | top-left | 3V3 | 51.9, 34.3 |
| U6 | TJA1082TT (C2674434) | IC: pin 1 (dot) | top-left | 3V3 | 66.7, 34.3 |
| U7 | TPS3430WDRCR (C2870545) | IC: pin 1 (dot) | top-left | 3V3 | 52.7, 52.2 |
| U8 | LM2901B (C22427890) | IC: pin 1 (dot) | top-left | B_OK | 54.2, 70.5 |
| U9 | LM4040-2.5 (C111866) | LM4040: pin 1 (cathode) | top-left | VREF | 60.5, 67.6 |
| U10 | 74LVC1G11 (C22046) | IC: pin 1 (dot) | top-left | WDO | 78.1, 62.7 |
| U11 | 74LVC08 (C468253) | IC: pin 1 (dot) | top-left | HWOK | 66.2, 54.6 |
| U12 | 74LVC1G38 (C2867613) | IC: pin 1 (dot) | bottom-right | RELAY_RQ_1 | 41.5, 18.0 |
| U13 | 74LVC1G38 (C2867613) | IC: pin 1 (dot) | bottom-right | RELAY_RQ_2 | 41.5, 39.0 |
| U14 | LM2903 (C7549) | IC: pin 1 (dot) | top-left | RAIL_OK | 44.5, 86.7 |
| U15 | TCAN1042VDRQ1 (C485806) | IC: pin 1 (dot) | top-right | CAN_TXD | 91.5, 75.2 |

D1 and D3 (SMBJ33CA) have no polarity.

Also check these by eye:

- J1, J2, J3 and J6 open toward the **left** edge.
- J5 opens toward the **bottom** edge and is flush with it.
- JP2 has pin 1 at the square pad.
- The two Pico sockets are 17.78 mm apart.

`python3 scripts/placement_table.py` prints the table again after a layout change, and `python3 scripts/placement_picture.py` draws the picture.
