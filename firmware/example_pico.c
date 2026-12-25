/* How to call the safety core on the Pico 2. An example, not a firmware.
 *
 * The parts that are missing (see below) give the safe answer, so the board only kicks the watchdog and stays in bypass.
 * Compiled with Pico SDK 2.2.0 for the Pico 2 W. It has never run on a board. */
#include "safety_core.h"

#include "hardware/adc.h"
#include "hardware/gpio.h"
#include "hardware/structs/powman.h"
#include "hardware/watchdog.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"

/* Pin map from docs/firmware.md */
enum {
    BGE_REQ = 2, STBN = 3, WD_SET1 = 7, A_OK = 11, B_OK = 12, HWOK = 13, IGN_SENSE = 14, WDI = 15,
    RELAY_REQ_1 = 17, RELAY_REQ_2 = 18, COIL_SENSE = 19
};
static const uint8_t TXEN[SC_LINKS][2] = {{27, 5}, {9, 22}}; /* FR1 and FR2, FR3 and FR4 */
#define REQUESTS (1u << BGE_REQ | 1u << RELAY_REQ_1 | 1u << RELAY_REQ_2)

/* ---- The missing parts ---- */

/* The receiver: everything since the last call, both sides of both links, checked with fc_valid(). */
static uint32_t receive(sc_event *events, uint32_t space, bool *lost)
{
    (void)events;
    (void)space;
    *lost = false;
    return 0;
}

/* Speed 0 from a wheel speed frame of this car, with a right CRC and not older than a few cycles. Everything else: false. */
static bool standing_still(void) { return false; }

/* sc_outputs.keep in flash. The scratch registers are no good: a reset through RUN erases them (RP2350 datasheet, table 560).
 * Erasing a sector takes longer than the internal watchdog waits, and nothing runs from flash meanwhile. So erase before
 * watchdog_enable() and before core 1 starts, and only append a byte in keep(). Measure how long that takes. */
static uint8_t kept(void) { return SC_KEEP_NOTHING; }
static void keep(uint8_t value) { (void)value; }

/* ---- */

static volatile uint32_t core1_reports; /* counts up. A flag that core 0 clears could lose a report */

static void core1(void)
{
    /* The forwarder would run here. It has to report by a timer of its own: a sleeping bus gives no interrupts. */
    for (;;) {
        core1_reports++; /* only core 1 writes it */
        sleep_ms(1);
    }
}

static void kick(void)
{
    gpio_put(WDI, 1);
    busy_wait_us_32(2);
    gpio_put(WDI, 0);
}

/* The override wins against the PIO. Set it again after every pio_gpio_init() for this pin, which clears it. */
static void hold_txen(unsigned link, bool hold)
{
    for (unsigned side = 0; side < 2; side++)
        gpio_set_outover(TXEN[link][side], hold ? GPIO_OVERRIDE_HIGH : GPIO_OVERRIDE_NORMAL);
}

static sc_start start_cause(void)
{
    /* Not tried yet: does a plain power-on leave HAD_RUN_LOW and HAD_BOR clear, and does the watchdog leave HAD_POR clear? */
    const uint32_t cause = powman_hw->chip_reset;
    if (cause & POWMAN_CHIP_RESET_HAD_BOR_BITS)
        return SC_START_OTHER; /* a dip of the supply is no power-off: it must not clear a fault */
    if (cause & POWMAN_CHIP_RESET_HAD_POR_BITS)
        return watchdog_caused_reboot() ? SC_START_OTHER : SC_START_POWER_ON;
    return cause & POWMAN_CHIP_RESET_HAD_RUN_LOW_BITS && !watchdog_caused_reboot() ? SC_START_RUN_PIN : SC_START_OTHER;
}

/* 0.1 degrees C. RP2350 datasheet: 0.706 V at 27 degrees C, -1.721 mV per degree. */
static int16_t chip_temperature(void)
{
    adc_select_input(ADC_TEMPERATURE_CHANNEL_NUM);
    const int32_t microvolts = (int32_t)(adc_read() * 3300000ull / 4096);
    return (int16_t)(270 - (microvolts - 706000) * 10 / 1721);
}

int main(void)
{
    /* Rule 1: the first kick, before anything else */
    gpio_init(WDI);
    gpio_set_dir(WDI, GPIO_OUT);
    kick();
    const uint64_t first_kick = time_us_64();

    for (unsigned link = 0; link < SC_LINKS; link++) {
        for (unsigned side = 0; side < 2; side++) {
            gpio_init(TXEN[link][side]);
            gpio_put(TXEN[link][side], 1);
            gpio_set_dir(TXEN[link][side], GPIO_OUT);
        }
        hold_txen(link, true);
    }
    gpio_init_mask(REQUESTS | 1u << STBN);
    gpio_clr_mask(REQUESTS);
    gpio_set_mask(1u << STBN);
    gpio_set_dir_out_masked(REQUESTS | 1u << STBN);
    static const uint8_t INPUTS[] = {WD_SET1, A_OK, B_OK, HWOK, IGN_SENSE, COIL_SENSE};
    for (unsigned i = 0; i < sizeof INPUTS; i++) {
        gpio_init(INPUTS[i]);
        gpio_disable_pulls(INPUTS[i]);
    }
    adc_init();
    adc_set_temp_sensor_enabled(true);

    static const sc_settings SETTINGS = {
        .cycle_us = 5000,
        .temp_limit = 0, /* not known yet. With 0 the core never splits */
        .link_used = {true, false},
    };
    static sc_state core;
    sc_init(&core, &SETTINGS, first_kick, start_cause(), kept());
    uint8_t stored = kept();
    uint32_t seen = 0;

    multicore_launch_core1(core1);
    watchdog_enable(15, true); /* rule 3 */

    for (;;) {
        static sc_event events[64];
        sc_inputs in = {.events = events, .main_alive = true};
        in.n_events = receive(events, 64, &in.events_lost);
        const uint32_t pins = gpio_get_all();
        in.hwok = pins >> HWOK & 1u;
        in.wd_set1 = pins >> WD_SET1 & 1u;
        in.a_ok = pins >> A_OK & 1u;
        in.b_ok = pins >> B_OK & 1u;
        in.ignition = pins >> IGN_SENSE & 1u;
        in.coil_sense = pins >> COIL_SENSE & 1u;
        in.standing_still = standing_still();
        in.chip_temp = chip_temperature();
        const uint32_t reports = core1_reports;
        in.core1_alive = reports != seen;
        seen = reports;
        in.wish[0] = true;

        const sc_outputs out = sc_step(&core, time_us_64(), &in);

        /* First stop the transmitters, then all three requests with one write to one register */
        for (unsigned link = 0; link < SC_LINKS; link++)
            if (!out.transmit[link])
                hold_txen(link, true);
        gpio_put_masked(REQUESTS, (out.requests & SC_BGE ? 1u << BGE_REQ : 0) |
                                      (out.requests & SC_RELAY_1 ? 1u << RELAY_REQ_1 : 0) |
                                      (out.requests & SC_RELAY_2 ? 1u << RELAY_REQ_2 : 0));
        for (unsigned link = 0; link < SC_LINKS; link++)
            if (out.transmit[link])
                hold_txen(link, false); /* the forwarder has to start with a whole frame */
        gpio_put(STBN, out.stbn);
        if (out.kick)
            kick();
        watchdog_update(); /* only here */
        if (out.keep != stored)
            keep(stored = out.keep);
        busy_wait_us_32(200);
    }
}
