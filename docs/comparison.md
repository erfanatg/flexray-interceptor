# v1, v1.2 and v3 compared

Read this before you order a board. It says what each one can do, what is proven, and what you still have to do yourself.

**In short**

- **v1** is simple, and the only one of the three that is known to have steered a car. It has almost no protection if something fails.
- **v1.2** (this repository) keeps the FlexRay part and the pin map of v1, and adds what v1 lacks: a watchdog, fuses, supply monitors and ESD protection. **As far as we know, nobody has built one.** Everything about it is calculated or simulated.
- **v3** is the most advanced, and still in development.

v1 and v3 are designs by **CzokNorris**. v1.2 starts from v1, with permission. The facts about v1 and v3 were read from their design files in December 2026, not measured. A finished board may differ, because its designer can have corrected it. **[This page can contain mistakes.](#this-page-can-be-wrong)**

## Why v1.2?

**The idea of v1, designed for the day something goes wrong.**

| Strength | What it is designed to do for you |
| --- | --- |
| 🛡️ **A hang does not keep the link cut** | A separate watchdog restarts the Pico and joins the car's wires again, within about 150 ms. For that, JP1 stays closed as delivered, and the firmware may kick the watchdog only while it really works ([rule 2](firmware.md#rules)) |
| 🔒 **The Pico's request alone is not enough** | The watchdog and the supply monitors have to be good as well. This stops a Pico that hangs, not faulty firmware that keeps kicking the watchdog. Each relay has two switches on opposite sides, so one shorted transistor does not hold the link cut |
| 👂 **A listening mode you can touch** | Put the cap on JP2, and the hardware blocks the relays and the transmitters. The firmware should lock them as well |
| 🔌 **Light on the car's bus** | The termination resistors are connected only while a link is split |
| ⚡ **Made for a car's 12 V** | Two inputs, and the board runs on one if the other fails. Each has its own fuse and surge clamp. The [firmware rules](firmware.md#rules) ask for both before a link is cut |
| 🔧 **Easy to work on** | The Pico sits in sockets, the connectors lock, and there are 20 test points and a step-by-step [test plan](bring-up.md) |
| 🔗 **Two ways to a comma device** | USB as on v1, and a CAN link that is ready in hardware for later software |
| 🚗 **Not tied to one car** | Two FlexRay links and general connectors. What differs between cars is the cable and the firmware |
| 📂 **Open, and checked by scripts** | Schematic, board, order files and more than 40 automatic checks are here, with the [known weaknesses](safety.md#known-weaknesses) written down. You may build and change it if you follow its [license](../LICENSE) and keep the notices |

**It suits you if** you want to be among the first to build and measure it, or to write firmware for it. Every measurement helps the next builder.

## What you get into if you order v1.2

- **It is a prototype.** It may need rework with a soldering iron, or not work at all.
- **There is no finished firmware.** Nothing exists yet that forwards frames on this board, with or without steering. The firmware for v1 does not work as it is: it never kicks the watchdog, so with 12 V connected the Pico is restarted about every 0.3 s. It cannot hold a link, but **it may cut one for a moment**. Run it only with the cap on JP2.
- **It is for a bench.** It has not been tested in any car.
- **You also need** a Raspberry Pi Pico 2 WH, a jumper cap for JP2, plugs for the 12 V inputs, a multimeter, a bench supply with a current limit and a two-channel oscilloscope for the [bring-up plan](bring-up.md). For tests of FlexRay you need something that sends it, and for a car a cable.
- **J5 looks like USB-C but carries 12 V.** Never plug a computer or a charger into it. v1 and v3 have the same kind of port.

## The basics

✅ marks where v1.2 is designed to do better than v1. It is about the design, not about test results. v3 has some of these too.

| | v1 | v1.2 | v3 |
| --- | --- | --- | --- |
| Made by | CzokNorris | This project, from v1 | CzokNorris |
| State | Built and used | Files ready to order, not built | Development board |
| Known use in a car | Steers a BMW i4, [documented by its owner](https://github.com/smnogar/openpilot), whose README reports steering drop-outs. The firmware has been changed since | None | None that we know of |
| Processor | 1 Pico 2 W, soldered on | ✅ 1 Pico 2 WH, **in sockets**, easy to replace | 4 RP2354B: one main, one per pair of transceivers, one watchdog |
| FlexRay | 4 transceivers, 2 links | 4 transceivers, 2 links | 4 transceivers. In the files, 2 of them are not connected to the bus, which its designer knows |
| Firmware that steers | Exists, and steers on one link in the BMW above. Public firmware also forwards a second link | **Missing.** v1's has to be changed | **Missing** as far as we know. Three processors need it |
| Size | About 86 x 97 mm | 100 x 100 mm | Not compared |

Two links at once on a single Pico have not been proven by us, on v1 or on v1.2.

## When something fails

| | v1 | v1.2 | v3 |
| --- | --- | --- | --- |
| Board loses power | Relays join the wires, the car's link is whole | Same | Same |
| Processor hangs | **Nothing outside the Pico helps.** A link can stay cut | ✅ **A separate watchdog restarts the Pico and lets go of the relays,** after up to about 150 ms, under the conditions above. It works with USB connected too | A separate processor can let go of the relays, but **not while a USB cable is connected** |
| What it takes to cut a link | One signal from the Pico | ✅ **Three have to agree:** the Pico, the watchdog and the supply monitors. The watchdog agrees from power-up until its first timeout, and as long as the Pico kicks it | The main processor, with relay power allowed by the watchdog processor or fed from USB |
| Transmitters | Controlled by the Pico alone | ✅ **Blocked by hardware** until watchdog and supplies are good | Controlled by the processor of each pair |
| Listen without being able to send | Only by firmware | ✅ **A cap on the board** (JP2), together with firmware that also locks the transmitters | Only by firmware |
| Extra load on the car's link in bypass | Yes, two 100 ohm resistors per link | ✅ **No resistors.** Transceivers and ESD diodes stay connected | Two 100 ohm resistors on the link FR3/FR4. None on FR1/FR2, whose transceivers are the unconnected ones |
| 12 V drops for a moment | No monitor, the link stays cut and the board goes on if 5 V holds | **Lets go of the link** below about 10 V. That is on purpose, but it also ends the function | Not looked into |

v1.2 has [known weaknesses](safety.md#known-weaknesses) too. The most important: it cannot see whether its relays have really moved. If one falls back while the board is sending, the board disturbs the whole bus until the firmware stops. The firmware has to notice that from the traffic.

## Power and protection

| | v1 | v1.2 | v3 |
| --- | --- | --- | --- |
| 12 V inputs | 1 | ✅ **2, and the board runs on one.** The firmware rules ask for both before a link is cut | 2, the board text says that both are needed |
| Fuse | **None** | ✅ **3 A per input, and 2 A to the comma port** | 2 A per input |
| Protection against voltage peaks | A 15 V zener, close to the charging voltage of a car | ✅ **Input clamps that stay silent at 35 V** and take short peaks above that. A load dump that the car does not limit (79 to 101 V) destroys them. The clamp of the comma port can already be destroyed by a long 35 V pulse | Clamps at the inputs. Two more diodes (D37, D409) can start to conduct at the charging voltage, which its designer knows |
| 5 V supply | Linear regulator, which turns the surplus into heat | ✅ **Switching converter,** should stay cooler. Switched off if it loses control of its voltage, after a short peak of up to about 6 V (calculated), which is more than the parts are rated for. Not switched off if its own switch shorts | Two switching converters |
| ESD protection on FlexRay | None on the board | ✅ **Yes, on every pair** | Yes |

## Use

| | v1 | v1.2 | v3 |
| --- | --- | --- | --- |
| Link to a comma device | FlexRay data over the Pico's USB. Car CAN and 12 V over the OBD-C port | ✅ Same, **with a fuse** for the 12 V. FlexRay data over CAN is prepared, its software is not written | CAN over the OBD-C port |
| Connectors | Small HY 2.0 mm (Grove style) | Molex Micro-Fit, larger, with lock | JST PA, with lock |
| Display | One OLED | None, only LEDs | Several OLEDs |
| Test points | Not compared | **20, with a [test plan](bring-up.md)** | Not compared |
| CAN | **More than v1.2:** one controller on the board, four buses to the OBD-C port, and a relay with which the comma can cut one of them | One bus passes through, a second one behind solder jumpers. No relay for CAN | Three controllers on the board |

Newer openpilot versions no longer support this kind of USB link, so v1 and v1.2 need an older version or a fork that still has it.

## Which one is for you?

| If you want | Then |
| --- | --- |
| What has been shown to work | v1, and accept its weak protection |
| **Much more protection than v1 on a board that is still simple,** and you can test hardware and write or wait for firmware | **v1.2** |
| The most functions later on | Follow the work on v3 |
| Something finished for your car | **None of them** |

None of these boards is a safety product, and none has been approved for use on public roads. Read [Safety](safety.md) first.

## This page can be wrong

**Do not rely on this page alone, for an order or for anything in a car.**

- It was made by reading design files, firmware and public pages. **Nothing was measured, on any of the three boards.**
- We may have misread something, and we made one of the boards, so we are not neutral.
- It shows the state of December 2026. v1 and v3 can have changed since, and a finished board can differ from its files.
- What is said about v1.2 is what it is designed to do, not what it has been shown to do.
- v1 and v3 belong to CzokNorris, who has not checked this page. Ask them about their boards.

Found a mistake? Please [open an issue](https://github.com/erfanatg/flexray-interceptor/issues), and it will be corrected.
