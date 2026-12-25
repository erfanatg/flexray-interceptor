# Firmware

No complete firmware is included, only a tested [safety core](#safety-core) to build one on. The board follows the pin map of [`pico-flexray`](https://github.com/dynm/pico-flexray) and its fork [`smnogar/pico-flexray`](https://github.com/smnogar/pico-flexray) (branch `fix-dropouts`), so either is a natural starting point. Neither had a license file when this was written (December 2026), so ask the authors before you redistribute modified versions.

**Unmodified firmware does not work as is.** It never kicks the watchdog, so with 12 V connected the Pico is reset about every 0.3 s. It also drives GPIO 7 as a debug output, which is an input here, and prints text on GPIO 0, which jams the CAN link. Turn that off with `pico_enable_stdio_uart(<target> 0)`.

> [!WARNING]
> **Do not just add a watchdog kick.** `pico-flexray` requests both relays at every start, about 0.6 s before it forwards anything. With a working kick and without the cap on JP2, it cuts a live link each time. Remove those requests first.

## Pin map

| GPIO | Signal | Direction | Same as `pico-flexray` |
| --- | --- | --- | --- |
| 0, 1 | CAN TXD, RXD of U15, the link to a comma device | out, in | no |
| 2 | `BGE_REQ`: request to enable the transmitters | out | yes |
| 3 | `STBN`: transceiver standby, high = awake | out | yes |
| 4, 5, 6 | FR2 TXD, TXEN, RXD (link 1, module side) | out, out, in | yes |
| 7 | `WD_SET1` read-back: high = watchdog active | in | no |
| 8, 9, 10 | FR3 RXD, TXEN, TXD (link 2, car side) | in, out, out | yes |
| 11, 12 | `A_OK`, `B_OK`: 12 V inputs. Only valid while `HWOK` is high: on USB power they falsely read OK | in | no |
| 13 | `HWOK` read-back | in | no |
| 14 | `IGN_SENSE`: ignition | in | no |
| 15 | `WDI`: watchdog kick, falling edge | out | no |
| 16, 22, 21 | FR4 TXD, TXEN, RXD (link 2, module side) | out, out, in | yes |
| 17, 18 | `RELAY_REQ_1`, `RELAY_REQ_2` | out | yes |
| 19 | `COIL_SENSE`: high while an upper coil switch is on | in | no |
| 20 | LED2 | out | yes |
| 26, 27, 28 | FR1 RXD, TXEN, TXD (link 1, car side) | in, out, out | yes |

`check.py` compares this map with the firmware source if you point it to a clone:

```bash
PICO_FLEXRAY_DIR=/path/to/smnogar/pico-flexray python3 scripts/check.py
```

## Rules

1. **Start kicking first.** Make one falling edge on GPIO 15 as the very first action in `main()`, without conditions, then one every 96 ms counted from it. After a watchdog reset the first kick must come within about 116 ms, boot time included. It has no earliest time, so do not wait. Next, set all TXEN high, all requests low and `STBN` high: with `STBN` low the receivers are off, and RXD shows a wake flag instead of the bus. After a reset by the *internal* watchdog the external one keeps counting from the last kick, so a second reset usually follows. It is harmless as long as the board stays in bypass.
2. **Kick only when alive.** Send a kick only if the main loop and core 1 have both reported since the last one. A supply fault should drop the requests, not stop the kicks.
3. **Use the internal watchdog too,** with a timeout of about 10 to 20 ms. Remove the periodic UART statistics of `pico-flexray` and the long waits at its start first: they block for longer than that.
4. **Start in bypass.** Split a link only with `HWOK` stable, both 12 V inputs OK, `WD_SET1` high, the ignition on and the car standing still. **Keep checking them:** let go (rule 6) as soon as `WD_SET1` goes low, because the watchdog is then switched off, or when `HWOK` is lost or the ignition goes off.
5. **Give the relay time.** Keep the transmitters idle for at least 10 ms after *both* the relay request and `BGE_REQ` are high. The relay does not move before that, so the wait in `pico-flexray` between the two does nothing here.
6. **Let go with everything at once.** To end a split, drop `BGE_REQ` and both relay requests with one register write, also when only one link should go back to bypass.
   - **Why:** a solder bridge between U11 pins 8 and 9 that comes while link 2 is split keeps link 2 split as long as `BGE_REQ` is on, and `COIL_SENSE` cannot show it while link 1 is split.
   - **To split the other link again,** rule 4 applies, so the car has to stand still. Letting go of one link while driving therefore ends the function on both.
   - **Prove the bypass twice** (rule 7): when everything is off, and once more after the other link has been split. A request that is stuck high, for example by a bridge at U11 pins 4-5 or 9-10, looks healthy while `BGE_REQ` is off, and splits its link again together with the other one. If that happens: everything off, and no split until the power has been off.
   - **On any doubt let go as well,** and stay in bypass until the power has been off. Let go when `HWOK` is lost, or when one side of a split link receives no *valid* frame for more than two FlexRay cycles (start with 15 ms for a 5 ms cycle). Valid means that the header CRC and the frame CRC are both right.
   - **Let go sooner when frames arrive damaged** (start with three in a row on one link). A relay that falls back during a split, for example through a broken coil wire, joins both sides while the board is still sending. The board then destroys the traffic of the whole bus. `HWOK` does not react, and `COIL_SENSE` stays high if the other link is split. Only the firmware can stop this. Noise is not silence, so a check for silence alone misses it.
7. **Prove the relay state from the traffic.** Both sides carry the same frames before a request and different ones after it. If not, do not forward, and report a fault.
8. **Test at every start,** with the transmitters idle and the car standing still:
   - With no request, `COIL_SENSE` must be low. High means a shorted Q4 or Q5.
   - Each relay request alone must raise `COIL_SENSE` and leave the link joined. If the link splits, Q1 or Q2 is shorted, a coil wire touches ground, or `BGE` is stuck high.
   - `BGE_REQ` alone must change nothing.

   `HWOK` is normally already high when the firmware starts, because the watchdog waits for its first timeout. That the upper switches obey `HWOK` is tested on the bench ([step 6](bring-up.md#6-relays-and-gates)).
9. **Limit what is injected.** Check range, rate and freshness of every command on the board itself, steering as well as acceleration and braking.
10. **Watch the heat.** Read the temperature sensor of the RP2350. Above a limit, do not split, and go back to bypass. The limit is not known yet: the chip is warmer than the air around it.

## Safety core

[`firmware/`](../firmware) holds the part of a firmware that decides when a link may be split and when to let go of it: portable C without the Pico SDK, with tests that run on a computer. **It is not a firmware.** It does not receive, forward or inject anything, and it has never run on a board.

```bash
make -C firmware test
```

Call `sc_step()` at least every 1 ms with the time, the pins and the received frames. It returns the watchdog kick, one mask with all three requests, and for each link whether it may transmit. [`example_pico.c`](../firmware/example_pico.c) shows the calls. It compiles with Pico SDK 2.2.0, and stays in bypass, because it has no receiver.

| Rule | The core | Left to you |
| --- | --- | --- |
| 1, 2 | Kicks every 96 ms, only after both reports. Without a report for 20 ms it ends a split | The very first kick. Reports of the main loop and of core 1, also while the bus sleeps |
| 3 | Ends a split when it is called more than 10 ms late | The internal watchdog. Feed it right after the outputs are written, and nowhere else |
| 4 | All conditions good for 500 ms before a split, then keeps checking | Whether the car stands still. The board cannot measure it: use a checked wheel speed frame, and take a missing one as "moving" |
| 5, 7 | Allows transmitting after the proof, 17 ms after the request | Hold `TXEN` high while it is not allowed, also after letting go: with `RELAY_1` or `RELAY_2` stuck high the transmitters stay enabled on a joined link. One receiver per side that works on its own |
| 6 | Everything off at once: 15 ms silence, three damaged frames, or a bus that hangs low | Count each side separately, and mark what the board itself sends. Report fragments as damaged. Report each frame within 2 ms: later ones, and those that come with `events_lost`, are no sign of life, because their twin on the other side cannot be found any more |
| 8 | At every start, before the first split | |
| 9 | [`command_check.h`](../firmware/command_check.h): range, change per second, age, each command used once. After a refused command the next one has to start at the car's own value again | The limits. One call for each frame that could be changed |
| 10 | Bypass above the limit, a new split 5 °C below it | The limit. As long as it is 0, the core never splits. There is no lower limit in it, but the Pico 2 W and the fuses are specified from -20 °C |

**The proof (rule 7).** Two frames are the same if ID, cycle and CRC are the same. Joined means that every frame of one cycle was heard on both sides. Split means that each side heard frames, and none of them on both. One frame on both sides ends the split. A silent side proves nothing, so the board goes back to bypass.

- `pico-flexray` cannot give this proof as it is: its receivers share a lock, so a frame on a joined link is recorded on one side only. The core then never splits.
- A side that sends less often than in every third cycle cannot be watched with a limit of 15 ms.

**Choices where the rules leave room:**

- **"Until the power has been off"** has to survive a reset. A reset through `RUN` erases all scratch registers of the RP2350 (datasheet, table 560), so the core gives you one byte to keep in flash. Without it, every restart ends in bypass. Erasing flash takes longer than a 15 ms watchdog waits: erase at the start, before that watchdog runs, and only write a byte later.
- **The external watchdog is tested after power-on:** the core does not kick, and the Pico has to be reset within 500 ms. This also finds an open JP1 and a bad `RUN` contact. `skip_watchdog_test` turns it off.
- **`HWOK` lost during a split stays latched, also when the engine is started.** Wish for a split only while the engine runs. During the start test it is not latched.

**Listening only:** compiled with `SC_LISTEN_ONLY` defined (`-DSC_LISTEN_ONLY=ON` for the example), the core kicks but can never request or transmit. The cap on JP2 is still needed.

Results from the tests, with a simple model of the board (3 ms relay, no bit timing). **Calculated, not measured:**

| Case | Result |
| --- | --- |
| Split of a healthy link | 14 ms without forwarding, plus the time that the nodes need |
| Split that cannot be proven | Given up 27 ms after the request, in the first call after that |
| Relay falls back during a split | The board disturbs the bus for up to about 4 ms |
| Q1 or Q2 shorted | The start test opens the link for about 7 ms, then stays in bypass |
| Hung Pico | Joined after 23 ms with the internal watchdog, 152 ms with the external one alone |
| 10 s of traffic recorded in a 2019 Audi Q8 | No false alarm |

The tests do not show what real receivers report when two transmitters fight, how real nodes react to a split, or whether the example works on a Pico. `HWOK` stuck high, and one silent sender among many on the same side, are not noticed. Any reset through `RUN` during the watchdog test counts as a pass, for example a press on a reset button.

## Flashing

Flash with the board on USB power only. In a car, unplug J2 and J6 first. With 12 V present, the watchdog resets the Pico out of its bootloader within about 0.3 s. To flash with 12 V connected, JP1 has to be open.

## Jumper JP1

JP1 connects the watchdog to the Pico's reset pin. It is closed by default and **must be closed whenever a link can be split.**

With JP1 open, a hung Pico is not reset and keeps its requests high. `WDO` goes high again after about 0.2 s, so the link is split and the transmitters are enabled again, in bursts, with nobody in control.

- Open JP1 only with the cap on JP2, or with no bus connected.
- Close it with solder afterwards, and repeat the [watchdog test](bring-up.md#5-watchdog).

## Listening only

Put the cap on JP2 (`LISTEN`). `HWOK` then stays low, whatever the firmware does. Before you connect a bus, pass the cap test in [step 4](bring-up.md#4-supply-monitors).

`pico-flexray` needs these changes in `src/main.c`, and one more below. Changes 1 to 4 follow a proposal by GitHub user 2extrapickles, and so does the idea of change 5. **Compiled** against `smnogar/pico-flexray`, branch `fix-dropouts`, commit `4f3256b`, with Pico SDK 2.2.0. **Never run on a board.**

```c
/* 1. Above main(). Kicks even if the main loop hangs: only for a board that never splits a link. */
static repeating_timer_t wd_timer;
static void wd_pulse(void) { gpio_put(15, 1); busy_wait_us_32(2); gpio_put(15, 0); }
static bool wd_timer_cb(repeating_timer_t *t) { (void)t; wd_pulse(); return true; }

/* 2. First lines of main(), before setup_pins() */
gpio_init(15);
gpio_set_dir(15, GPIO_OUT);
wd_pulse();
if (!add_repeating_timer_ms(-96, wd_timer_cb, NULL, &wd_timer)) panic("no watchdog timer");

/* 3. In setup_pins(): three values from 1 to 0. STBN stays 1. */
gpio_put(RELAY_FR_1_2, 0);
gpio_put(RELAY_FR_3_4, 0);
gpio_put(BGE_PIN, 0);
/*    Keep gpio_init(7). Delete gpio_set_dir(7, GPIO_OUT) and gpio_put(7, 0): the pin is an input here. */

/* 4. Directly after setup_forwarder_with_injector(...): in bypass FR1 and FR2 hear the same wire */
gpio_set_inover(RXD_FR_2_PIN, GPIO_OVERRIDE_HIGH);
```

And one line in `src/flexray_bss_streamer.pio`, in `flexray_bss_streamer_program_init()`:

```c
/* 5. Directly after pio_gpio_init(pio, tx_en_pin), which clears it: TXEN of all four transceivers stays high */
gpio_set_outover(tx_en_pin, GPIO_OVERRIDE_HIGH);
```

- **Also turn the text output off** with `pico_enable_stdio_uart(<target> 0)` in `CMakeLists.txt`. Otherwise it is printed on GPIO 0, the CAN transmitter.
- Without change 5 the firmware still tries to forward what it hears. The cap stops that, but one fault, such as `RELAY_1` stuck high, would let the board send onto the car's bus. Do not put the line in `main()` after `setup_forwarder_with_injector(...)`: core 1 controls `TXEN` from about 0.5 s before that, while `TXD` is not set up yet.

- Only link 1 (J1) is reported over USB. Put the bus that you want to record there.
- Only FlexRay channel A is accepted. For channel B, change the start value of the frame CRC in `flexray_frame.c` from `0xFEDCBA` to `0xABCDEF`.

How to connect it to a car: [safety.md](safety.md#listening-in-a-car).

## CAN link to a comma device

U15 is only a transceiver. The CAN controller has to be software, for example [`can2040`](https://github.com/KevinOConnor/can2040) (GPL-3.0, one PIO block, up to 1 Mbit/s). It is not written yet, and it has not been shown that it runs beside FlexRay forwarding without lost frames. As `pico-flexray` uses the PIO blocks today, CAN and a second FlexRay link do not fit at once.

- Classic CAN, 500 kbit/s, 8 bytes per frame: send selected FlexRay frames only.
- The link is on CAN1 of the OBD-C pinout (A11/A10), bus 1 of the comma's panda. Leave `obd_can_routing` off, which is the default. Software that turns it on listens on CAN3 (B11/B10), which is not connected here.
- Set TXD high before the pin becomes an output. Stop sending after 32 failed frames in a row, or a shorted cable overloads R102.
