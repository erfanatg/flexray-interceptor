# How to order

A short guide for [JLCPCB](https://jlcpcb.com), who can make the board and solder the parts. You need no KiCad for this.

> [!WARNING]
> **As far as we know, nobody has built this board yet.** It may have faults that only show on a real one. There is no finished firmware for it either. Order it for tests on a bench, not for a car. [What you get into, and how it compares with v1 and v3](comparison.md).

**Price:** 215.69 USD in the quote of 2026-12-25 for 5 boards, 2 of them with parts, before freight, tax and duty. Fees for rarer parts are almost half of it.

## 1. Before you start

- [ ] Look up **U1** (`C45262769`) in [JLCPCB's parts search](https://jlcpcb.com/parts). It is nearly sold out: on 2026-12-25 there were 36 in stock, and only 6 looked free. If it is gone, stop here. No replacement has been tested.
- [ ] Download the three files from [`hardware/fab/`](../hardware/fab): `v1.2_gerbers.zip`, `v1.2_bom_jlcpcb.csv` and `v1.2_cpl_jlcpcb.csv`. Do not unpack the zip.

## 2. The board

Upload `v1.2_gerbers.zip`, then set:

| Setting | Choose |
| --- | --- |
| Layers, size | 4, 100 x 100 mm (filled in for you) |
| PCB quantity | 5 |
| Thickness | 1.6 mm |
| Surface finish | HASL is cheapest. ENIG is flatter, which helps the small parts, but costs more |
| Outer / inner copper | 1 oz / 0.5 oz |
| Specify stackup | Yes, **JLC04161H-7628** |
| Via covering | Tented or plugged |
| Confirm production file | **Yes** |

Leave the rest as it is.

## 3. The parts

Switch on **PCB Assembly** and set:

| Setting | Choose |
| --- | --- |
| Type | Economic |
| Side | Top |
| Quantity | 2 |
| Tooling holes | Added by JLCPCB |
| Confirm parts placement | **Yes** |

Paste this into the assembly remark:

```text
Please confirm part orientation before soldering. Do not substitute any part. J5: please solder all four shell tabs. Tooling holes only at (10, 4), (94, 90) or (92, 97) mm from the top left corner. Not in the top right corner.
```

Then upload the BOM and the CPL file. **All 68 lines have to be found and in stock.** Do not accept another part for any of them.

JLCPCB may say that the package of U1 does not match (TSOT-23-6 and SOT-23-6). It is the same package with two names, so you can confirm it.

## 4. Compare the picture

JLCPCB now shows the board with its parts. Hold it beside this one:

![Board from above. A dot marks pin 1, the cathode or the minus side of each part](images/placement_marks.png)

- [ ] **Dots:** JLCPCB's dot, or its minus sign on diodes, LEDs and C1, is where the pink dot is
- [ ] **Connectors:** J1, J2, J3 and J6 open to the left, J5 opens to the bottom edge
- [ ] **Empty:** D13 and D14 have no part
- [ ] **Text:** the board says "FlexRay v1.2-d6"

A part without a picture is drawn as a small chequered block (R80 on 2026-12-25). That is fine.

**If one part is turned the wrong way, do not pay.** Please [open an issue](https://github.com/erfanatg/flexray-interceptor/issues). The [table in manufacturing.md](manufacturing.md#check-the-placement-preview) has the exact side for every part.

## 5. Pay

- Look at the settings once more in the cart, under "Product Details". A new upload can change them.
- Compare the **total cost at your door**, not only the freight. With some shipping methods, tax, duty and a fee come on delivery. With "DDP", JLCPCB pays the customs costs.
- JLCPCB may ask for a little more after reading the remark.

## 6. After you have paid

JLCPCB sends a production file and waits for your answer. **Look before you approve:**

- [ ] The extra tooling holes (1.152 mm) are at the places in the remark, and **not in the top right corner**, where they could cut signals. If you cannot see them, ask where they will be
- [ ] Layer 2 is an almost solid copper area. Layer 3 is the one with long tracks

## 7. Buy as well

| What | Why |
| --- | --- |
| Raspberry Pi Pico 2 WH (pins already fitted) | Goes into the sockets. Not part of the order |
| Jumper cap, 2.54 mm | For JP2. With the cap on, the board can only listen |
| Plugs for J2 and J6: Molex 43645-0400 and 43645-0300 | 12 V in |
| Pre-crimped leads, such as Molex 79758-0012 | Cut in the middle, they fit the plugs without a crimp tool |
| Multimeter, and a supply with an adjustable current limit | The first power-up |

**When the boards arrive, do not connect them to anything yet.** Follow the [bring-up plan](bring-up.md) from its first step. J5 looks like USB-C but carries 12 V: **never plug a computer or a charger into it.**
