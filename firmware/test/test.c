/* Tests of the safety core on a computer. Run them with "make test" in firmware/.
 *
 * Usage: test [recording.csv]. Without a recording the replay tests fail. Compiled with -DSC_LISTEN_ONLY, other tests run. */
#include "../command_check.h"
#include "board.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *running = "";
static const char *recording = "";

void fail(const char *file, int line, const char *what)
{
    printf("FAILED  %s\n        %s:%d: %s\n", running, file, line, what);
    exit(1);
}

static uint32_t next_random(uint32_t *x)
{
    *x ^= *x << 13;
    *x ^= *x >> 17;
    *x ^= *x << 5;
    return *x;
}

/* ---- A core with perfect surroundings, for exact time limits ----
 *
 * Unlike the board model it is stepped by hand, so a limit can be tested to the microsecond. Each rig_step() reports one frame
 * per side and link that fits the requests: the same frame on both sides, or a different one on each side of a split link. */

typedef struct {
    sc_state core;
    sc_inputs in;
    sc_outputs out;
    watcher watched;
    uint64_t t, age;
    sc_event events[32];
    uint32_t n, frame;
    bool no_traffic, quiet[SC_LINKS][2];
} rig;

static void rig_init(rig *r, uint64_t t)
{
    static const sc_settings SET = {.cycle_us = 5000, .temp_limit = 600, .link_used = {true, true}, .skip_watchdog_test = true};
    memset(r, 0, sizeof *r);
    r->t = t;
    r->in = (sc_inputs){.hwok = true, .wd_set1 = true, .a_ok = true, .b_ok = true, .ignition = true, .standing_still = true,
                        .main_alive = true, .core1_alive = true, .chip_temp = 350};
    sc_init(&r->core, &SET, t, SC_START_POWER_ON, SC_KEEP_NOTHING);
    r->watched = (watcher){.now = t, .changed = t, .last_kick = t, .started = true};
}

/* Adds one event for the next step. Its time is the time of that step, minus r->age. */
static void rig_event(rig *r, unsigned link, unsigned side, sc_kind kind, uint32_t frame)
{
    CHECK(r->n < 32);
    r->events[r->n++] = (sc_event){.link = (uint8_t)link, .side = (uint8_t)side, .kind = (uint8_t)kind, .crc = frame & 0xFFFFFF,
                                   .id = (uint16_t)(1 + frame % 2047), .cycle = (uint8_t)(frame % 64)};
}

/* A step after dt with only the events that were added by hand */
static void rig_bare(rig *r, uint64_t dt)
{
    r->t += dt;
    for (uint32_t i = 0; i < r->n; i++)
        r->events[i].t = r->t - r->age;
    r->in.events = r->events;
    r->in.n_events = r->n;
    r->out = sc_step(&r->core, r->t, &r->in);
    watch(&r->watched, &r->core, r->t, &r->in, &r->out);
    r->in.coil_sense = r->out.requests & (SC_RELAY_1 | SC_RELAY_2);
    r->n = 0;
}

static void rig_step(rig *r, uint64_t dt)
{
    for (unsigned n = 0; n < SC_LINKS && !r->no_traffic; n++) {
        const bool split = (r->out.requests & SC_BGE) && (r->out.requests & (n ? SC_RELAY_2 : SC_RELAY_1));
        r->frame += 2;
        for (unsigned side = 0; side < 2; side++)
            if (!r->quiet[n][side])
                rig_event(r, n, side, SC_FRAME_VALID, r->frame + (split ? side : 0));
    }
    rig_bare(r, dt);
}

static void rig_run(rig *r, uint32_t us)
{
    for (uint32_t t = 0; t < us; t += 1000)
        rig_step(r, 1000);
}

#ifndef SC_LISTEN_ONLY

static bool latched(const sc_state *c, sc_reason why) { return c->faults >> why & 1u; }

static const sc_record *last_record(const sc_state *c)
{
    CHECK(c->log_count > 0);
    return &c->log[(c->log_count - 1) % SC_LOG];
}

/* Runs until the mode is reached. The step in which it is reached is the last one. */
static void rig_until(rig *r, sc_mode mode)
{
    for (int i = 0; r->out.mode != mode; i++) {
        CHECK(i < 3000);
        rig_step(r, 1000);
    }
}

static void rig_forwarding(rig *r)
{
    rig_init(r, 1000);
    r->in.wish[0] = true;
    rig_until(r, SC_FORWARDING);
    CHECK(r->out.requests == (SC_BGE | SC_RELAY_1) && r->out.transmit[0] && !r->out.transmit[1]);
}

/* ---- Rules ---- */

static void rule1_first_kick(void)
{
    rig r;
    rig_init(&r, 5000); /* the caller kicked at 5000 */
    rig_bare(&r, 1);
    CHECK(r.out.stbn && r.out.requests == 0 && !r.out.transmit[0] && !r.out.transmit[1]);
    CHECK(!r.out.kick);
    rig_bare(&r, 95998);
    CHECK(!r.out.kick); /* 95.999 ms */
    rig_bare(&r, 1);
    CHECK(r.out.kick); /* 96.000 ms */
    rig_bare(&r, 1);
    CHECK(!r.out.kick);
    rig_bare(&r, 95999 + 7); /* late */
    CHECK(r.out.kick);
    rig_bare(&r, 95999);
    CHECK(!r.out.kick); /* counted from the late one, so that the next one is not early */
    rig_bare(&r, 1);
    CHECK(r.out.kick);
}

static void rule1_kicks_fit_the_watchdog(void)
{
    /* 20 s on the board model, whose window is 75 to 116 ms */
    static board b;
    board_init(&b);
    board_run(&b, 1000000);
    CHECK(b.resets == 1); /* the test of the watchdog after power-on */
    board_run(&b, 20000000);
    CHECK(b.resets == 1 && b.wdo);
}

static void rule2_kick_only_when_alive(void)
{
    for (int who = 0; who < 2; who++) {
        rig r;
        rig_init(&r, 0);
        *(who ? &r.in.core1_alive : &r.in.main_alive) = false;
        for (int i = 0; i < 400; i++) {
            rig_step(&r, 1000);
            CHECK(!r.out.kick);
        }
        *(who ? &r.in.core1_alive : &r.in.main_alive) = true;
        rig_step(&r, 1000);
        CHECK(r.out.kick);
        /* one report is good for one kick */
        *(who ? &r.in.core1_alive : &r.in.main_alive) = false;
        for (int i = 0; i < 200; i++) {
            rig_step(&r, 1000);
            CHECK(!r.out.kick);
        }
    }
}

static void rule2_supply_fault_does_not_stop_the_kicks(void)
{
    static board b;
    board_init(&b);
    b.wish[0] = true;
    CHECK(board_run_until_forwarding(&b, 1));
    b.rail_low = true;
    const uint32_t resets = b.resets;
    board_run(&b, 2000000);
    CHECK(latched(&b.core, SC_HWOK_LOST) && b.resets == resets && b.wdo);
}

static void rule2_and_3_split_needs_reports_and_steps(void)
{
    rig r;
    for (int who = 0; who < 2; who++) {
        rig_forwarding(&r);
        rig_step(&r, 1000); /* the last report */
        *(who ? &r.in.core1_alive : &r.in.main_alive) = false;
        for (int i = 0; i < 20; i++)
            rig_step(&r, 1000);
        CHECK(r.out.transmit[0]); /* 20.000 ms */
        rig_step(&r, 1);
        CHECK(r.out.requests == 0 && latched(&r.core, SC_NOT_ALIVE)); /* 20.001 ms */
    }

    rig_forwarding(&r);
    rig_step(&r, 10000);
    CHECK(r.out.transmit[0]);
    rig_step(&r, 10001);
    CHECK(r.out.requests == 0 && latched(&r.core, SC_STEP_LATE));
}

static void rule4_starts_in_bypass(void)
{
    rig r;
    rig_init(&r, 0);
    r.in.wish[0] = r.in.wish[1] = true;
    for (int i = 1; i < 500; i++) {
        rig_step(&r, 1000);
        CHECK(r.out.requests == 0 && r.out.mode == SC_BYPASS);
    }
}

static void rule4_conditions_stable_for_500_ms(void)
{
    /* HWOK drops once and comes back. From then on 499.999 ms are too short, and 500 ms are enough. */
    for (int extra = 0; extra < 2; extra++) {
        rig r;
        rig_init(&r, 0);
        rig_until(&r, SC_TESTING);
        r.in.hwok = false;
        rig_step(&r, 1000);
        r.in.hwok = true;
        rig_step(&r, 1000);
        rig_run(&r, 499000);
        rig_step(&r, 999);
        CHECK(r.out.requests == 0); /* 499.999 ms */
        if (extra)
            rig_step(&r, 1);
        CHECK(r.out.mode == (extra ? SC_TESTING : SC_BYPASS));
    }
    /* nobody looked for more than 10 ms: start again */
    rig r;
    rig_init(&r, 0);
    rig_run(&r, 490000);
    rig_step(&r, 10001);
    for (int i = 0; i < 499; i++) {
        rig_step(&r, 1000);
        CHECK(r.out.requests == 0);
    }
}

static void rule4_every_condition_is_needed(void)
{
    static const uint16_t MISSING[] = {SC_NEEDS_HWOK, SC_NEEDS_WATCHDOG, SC_NEEDS_12V, SC_NEEDS_12V, SC_NEEDS_IGNITION,
                                       SC_NEEDS_STANDSTILL, SC_NEEDS_COOLING, SC_NEEDS_TRAFFIC, SC_NEEDS_SETTINGS,
                                       SC_NEEDS_SETTINGS, SC_NEEDS_SETTINGS, SC_NEEDS_SETTINGS, SC_NEEDS_REPORTS};
    for (unsigned i = 0; i < sizeof MISSING / sizeof *MISSING; i++) {
        rig r;
        rig_init(&r, 0);
        r.in.wish[0] = r.in.wish[1] = true;
        bool *const pins[] = {&r.in.hwok, &r.in.wd_set1, &r.in.a_ok, &r.in.b_ok, &r.in.ignition, &r.in.standing_still};
        if (i < 6)
            *pins[i] = false;
        if (i == 6)
            r.in.chip_temp = -501; /* a broken sensor is not a cold chip */
        r.no_traffic = i == 7;
        if (i == 8)
            r.core.set.temp_limit = 0;
        if (i == 9)
            r.core.set.cycle_us = 0;
        if (i == 10)
            r.core.set.cycle_us = 16001;
        if (i == 11)
            r.core.set.link_used[0] = r.core.set.link_used[1] = false;
        if (i == 12)
            r.in.core1_alive = false;
        for (int k = 0; k < 2000; k++) {
            rig_step(&r, 1000);
            CHECK(r.out.requests == 0 && (k < 20 || (r.out.missing & MISSING[i])));
        }
        CHECK(!r.out.faults);
    }
}

static void rule4_keeps_checking(void)
{
    static const sc_reason WHY[] = {SC_HWOK_LOST, SC_WATCHDOG_OFF, SC_IGNITION_OFF};
    for (int i = 0; i < 3; i++) {
        rig r;
        rig_forwarding(&r);
        bool *const pins[] = {&r.in.hwok, &r.in.wd_set1, &r.in.ignition};
        *pins[i] = false;
        rig_step(&r, 1);
        CHECK(r.out.requests == 0 && !r.out.transmit[0] && last_record(&r.core)->reason == WHY[i]);
        CHECK(latched(&r.core, WHY[i]) == (i < 2)); /* switching the ignition off is a normal end */
        *pins[i] = true;
        rig_run(&r, 3000000);
        CHECK((r.out.mode == SC_FORWARDING) == (i == 2));
    }
}

static void rule4_driving_does_not_end_a_split(void)
{
    rig r;
    rig_forwarding(&r);
    r.in.standing_still = r.in.a_ok = false;
    rig_run(&r, 1000000);
    CHECK(r.out.transmit[0]);
    /* but the other link has to wait */
    r.in.wish[1] = true;
    rig_run(&r, 1000000);
    CHECK(r.out.requests == (SC_BGE | SC_RELAY_1));
    r.in.standing_still = r.in.a_ok = true;
    rig_run(&r, 600000);
    CHECK(r.out.transmit[0] && r.out.transmit[1]);
}

static void rule5_no_transmit_before_10_ms(void)
{
    static board b;
    board_init(&b);
    b.wish[0] = b.wish[1] = true;
    CHECK(board_run_until_forwarding(&b, 3)); /* watch() checks the 10 ms in every step */
    CHECK(b.fight_us[0] == 0 && b.fight_us[1] == 0);
    printf("        link cut without forwarding: %.1f ms for link 1, %.1f ms for link 2\n", (double)b.cut_us[0] / 1e3,
           (double)b.cut_us[1] / 1e3);
    CHECK(b.cut_us[0] <= 15000 && b.cut_us[1] <= 15000);
}

static void rule5_and_7_time_of_the_proof(void)
{
    rig r;
    rig_init(&r, 0);
    r.in.wish[0] = true;
    rig_until(&r, SC_SPLITTING);
    const uint64_t asked = r.t;
    while (r.t < asked + 16000)
        rig_step(&r, 1000);
    rig_step(&r, 999);
    CHECK(r.out.mode == SC_SPLITTING && !r.out.transmit[0]); /* 16.999 ms: 10 + 5 for one cycle + 2 for late reports */
    rig_step(&r, 1);
    CHECK(r.out.mode == SC_FORWARDING && r.out.transmit[0]);
}

static void rule6_lets_go_of_both_links(void)
{
    static board b;
    board_init(&b);
    b.wish[0] = b.wish[1] = true;
    CHECK(board_run_until_forwarding(&b, 3));
    b.wish[0] = false; /* only link 1 should go back */
    b.standing_still = false;
    board_run(&b, 100);
    CHECK(b.out.requests == 0 && last_record(&b.core)->reason == SC_WISH_ENDED && !b.out.faults);
    board_run(&b, 1000000);
    CHECK(b.out.requests == 0); /* the car drives */
    b.standing_still = true;
    board_run(&b, 1000000);
    CHECK(b.out.requests == (SC_BGE | SC_RELAY_2) && b.out.transmit[1]);
}

static void rule6_silence_15_ms(void)
{
    for (unsigned side = 0; side < 2; side++) {
        rig r;
        rig_forwarding(&r);
        rig_step(&r, 1000); /* the last frame of this side */
        r.quiet[0][side] = true;
        for (int i = 0; i < 15; i++)
            rig_step(&r, 1000);
        CHECK(r.out.transmit[0]); /* 15.000 ms */
        rig_step(&r, 1);
        CHECK(r.out.requests == 0 && !r.out.transmit[0] && latched(&r.core, SC_SILENT)); /* 15.001 ms */
        r.quiet[0][side] = false;
        rig_run(&r, 3000000);
        CHECK(r.out.requests == 0 && r.out.mode == SC_FAULT);
    }
}

static void rule6_own_frames_are_not_a_sign_of_life(void)
{
    rig r;
    rig_forwarding(&r);
    r.quiet[0][SC_MODULE] = true;
    for (int i = 0; i < 16; i++) {
        /* RXD of the module side repeats every frame that the board sends there */
        rig_event(&r, 0, SC_MODULE, SC_FRAME_VALID, 5000u + (uint32_t)i);
        r.events[r.n - 1].own = true;
        rig_step(&r, 1000);
    }
    CHECK(latched(&r.core, SC_SILENT));
}

static void rule6_late_reports_do_not_hide_silence(void)
{
    rig r;
    rig_forwarding(&r);
    /* frames keep coming out of a queue, but they are all old */
    for (int i = 0; i < 20 && !r.out.faults; i++) {
        r.age += 1000;
        rig_step(&r, 1000);
    }
    CHECK(latched(&r.core, SC_SILENT));
}

static void damaged(rig *r, unsigned side, bool own)
{
    rig_event(r, 0, side, SC_FRAME_DAMAGED, 0);
    r->events[r->n - 1].own = own;
    rig_bare(r, 100);
}

static void good(rig *r, unsigned side)
{
    rig_event(r, 0, side, SC_FRAME_VALID, ++r->frame + 100000);
    rig_bare(r, 100);
}

static void rule6_three_damaged_frames(void)
{
    rig r;
    for (int k = 0; k < 4; k++) {
        const unsigned side = k & 1;
        const bool own = k & 2; /* RXD shows that the board's own frame did not get through */
        rig_forwarding(&r);
        damaged(&r, side, own);
        damaged(&r, side, own);
        CHECK(r.out.transmit[0]);
        rig_event(&r, 0, side, SC_FRAME_VALID, ++r.frame + 100000);
        r.events[r.n - 1].own = own;
        rig_bare(&r, 100); /* a valid one in between: start again */
        damaged(&r, side, own);
        damaged(&r, side, own);
        CHECK(r.out.transmit[0]);
        good(&r, 1 - side); /* the other side says nothing about this one */
        CHECK(r.out.transmit[0]);
        damaged(&r, side, own);
        CHECK(r.out.requests == 0 && latched(&r.core, SC_DAMAGED));
    }
    /* three in a row on the link, spread over both sides */
    rig_forwarding(&r);
    damaged(&r, SC_CAR, false);
    damaged(&r, SC_MODULE, false);
    CHECK(r.out.transmit[0]);
    damaged(&r, SC_CAR, false);
    CHECK(r.out.requests == 0 && latched(&r.core, SC_DAMAGED));
}

static void rule6_impossible_frames_are_damaged(void)
{
    for (int k = 0; k < 3; k++) {
        rig r;
        rig_forwarding(&r);
        for (int i = 0; i < 3; i++) {
            rig_event(&r, 0, SC_CAR, SC_FRAME_VALID, 0);
            r.events[r.n - 1].id = k == 0 ? 0 : k == 1 ? 2048 : 5;
            r.events[r.n - 1].cycle = k == 2 ? 64 : 0;
            rig_bare(&r, 100);
        }
        CHECK(latched(&r.core, SC_DAMAGED));
    }
}

static void rule6_bus_hangs_low(void)
{
    rig r;
    rig_forwarding(&r);
    rig_event(&r, 0, SC_MODULE, SC_FRAME_STUCK, 0);
    rig_step(&r, 100);
    CHECK(r.out.requests == 0 && latched(&r.core, SC_LINE_LOW));
    /* on a joined link it is not our doing */
    rig_forwarding(&r);
    rig_event(&r, 1, SC_MODULE, SC_FRAME_STUCK, 0);
    rig_step(&r, 100);
    CHECK(r.out.transmit[0]);
}

static void rule6_bypass_is_proven_after_letting_go(void)
{
    static board b;
    board_init(&b);
    b.wish[0] = true;
    CHECK(board_run_until_forwarding(&b, 1));
    b.welded_open[0] = true; /* the contacts stay where they are */
    b.wish[0] = false;
    board_run(&b, 100);
    CHECK(b.out.requests == 0 && !b.out.faults);
    board_run(&b, 50000);
    CHECK(latched(&b.core, SC_STILL_SPLIT));
}

static void rule7_not_moved(void)
{
    /* After the request both sides go on carrying the same frames. A frame that ended before the relay had its time does not
     * count, one that ended at 10.000 ms does. */
    for (int late = 0; late < 2; late++) {
        rig r;
        rig_init(&r, 0);
        r.in.wish[0] = true;
        rig_until(&r, SC_SPLITTING);
        rig_event(&r, 0, SC_CAR, SC_FRAME_VALID, 77777);
        rig_event(&r, 0, SC_MODULE, SC_FRAME_VALID, 77777);
        rig_event(&r, 1, SC_CAR, SC_FRAME_VALID, 77778);
        rig_event(&r, 1, SC_MODULE, SC_FRAME_VALID, 77778);
        rig_bare(&r, late ? 10000 : 9999);
        CHECK(latched(&r.core, SC_STILL_JOINED) == late && (r.out.requests == 0) == late);
    }
    /* not even a damaged frame right after it can hide a frame on both sides */
    rig r;
    rig_init(&r, 0);
    r.in.wish[0] = true;
    rig_until(&r, SC_SPLITTING);
    rig_event(&r, 0, SC_CAR, SC_FRAME_VALID, 77777);
    rig_event(&r, 0, SC_MODULE, SC_FRAME_VALID, 77777);
    rig_event(&r, 0, SC_MODULE, SC_FRAME_DAMAGED, 0);
    rig_bare(&r, 10000);
    CHECK(latched(&r.core, SC_STILL_JOINED));
    static board b;
    board_init(&b);
    b.wish[0] = true;
    b.welded_closed[0] = true;
    CHECK(!board_run_until_forwarding(&b, 1));
    CHECK(latched(&b.core, SC_STILL_JOINED) && b.fight_us[0] == 0);
}

static void rule7_silent_side_is_no_proof(void)
{
    for (unsigned side = 0; side < 2; side++) {
        rig r;
        rig_init(&r, 0);
        r.in.wish[0] = true;
        rig_until(&r, SC_SPLITTING);
        r.quiet[0][side] = true;
        for (int i = 0; i < 25; i++)
            rig_step(&r, 1000);
        CHECK(r.out.mode == SC_SPLITTING && !r.out.transmit[0]); /* 25.000 ms: 10 + 15 */
        rig_step(&r, 1);
        CHECK(r.out.requests == 0 && latched(&r.core, SC_NOT_PROVEN));
    }
}

static void rule7_the_other_link_has_to_be_proven_too(void)
{
    /* Link 1 splits as it should, but link 2 fell silent: nobody can tell whether it is still joined */
    rig r;
    rig_init(&r, 0);
    r.in.wish[0] = true;
    rig_until(&r, SC_SPLITTING);
    r.quiet[1][0] = r.quiet[1][1] = true;
    for (int i = 0; i < 27; i++) {
        rig_step(&r, 1000);
        CHECK(!r.out.transmit[0]);
    }
    rig_step(&r, 1);
    CHECK(r.out.requests == 0 && latched(&r.core, SC_NOT_PROVEN));
}

static void rule7_damaged_frame_during_the_proof(void)
{
    rig r;
    rig_init(&r, 0);
    r.in.wish[0] = true;
    rig_until(&r, SC_SPLITTING);
    for (int i = 0; i < 14; i++)
        rig_step(&r, 1000);
    rig_event(&r, 0, SC_CAR, SC_FRAME_DAMAGED, 0);
    rig_step(&r, 1000); /* 15 ms after the request */
    for (int i = 0; i < 6; i++)
        rig_step(&r, 1000);
    CHECK(r.out.mode == SC_SPLITTING); /* the proof starts again: 5 + 2 ms from here */
    rig_step(&r, 1000);
    CHECK(r.out.mode == SC_FORWARDING);
}

static void rule7_unclear_traffic_ends_the_split(void)
{
    rig r;
    rig_init(&r, 0);
    r.in.wish[0] = true;
    rig_until(&r, SC_SPLITTING);
    r.in.events_lost = true; /* frames from both sides, but the reports have holes, so none of them counts */
    for (int i = 0; i < 25; i++)
        rig_step(&r, 1000);
    CHECK(r.out.mode == SC_SPLITTING); /* 25.000 ms: 10 + 15 */
    rig_step(&r, 1);
    CHECK(r.out.requests == 0 && latched(&r.core, SC_NOT_PROVEN));

    rig_init(&r, 0);
    r.in.wish[0] = true;
    rig_until(&r, SC_SPLITTING);
    for (int i = 0; i < 27; i++) {
        if (i % 3 == 0) /* both sides are alive, but the window of the proof starts again and again */
            rig_event(&r, 0, SC_CAR, SC_FRAME_DAMAGED, 0);
        rig_step(&r, 1000);
    }
    CHECK(r.out.mode == SC_SPLITTING); /* 27.000 ms: 10 + 15 + 2 */
    rig_step(&r, 1);
    CHECK(r.out.requests == 0 && latched(&r.core, SC_NOT_PROVEN));
}

static void rule7_old_proof_is_not_kept(void)
{
    /* Everything is ready for a split, but from now on the reports of the joined links are late, incomplete or damaged */
    for (int what = 0; what < 4; what++) {
        rig r;
        rig_init(&r, 0);
        rig_run(&r, 1500000);
        CHECK(r.out.mode == SC_BYPASS && r.out.missing == 0);
        r.in.events_lost = what == 0;
        r.age = what == 1 ? SC_LATE_US + 1 : 0;
        r.no_traffic = what == 2;
        for (int i = 0; i < 1000; i++) {
            r.in.wish[0] = i > 0;
            if (what == 2)
                rig_event(&r, 0, SC_CAR, SC_FRAME_DAMAGED, 0);
            if (what == 3) /* frames in every second step, and in between nothing but the word that some were lost */
                r.no_traffic = r.in.events_lost = i % 2 == 0;
            rig_step(&r, 1000);
            CHECK(r.out.requests == 0 && (r.out.missing & SC_NEEDS_TRAFFIC));
        }
    }
}

static void rule6_reports_that_prove_nothing(void)
{
    /* The relay falls back while the board forwards, and both sides hear the same frames again. The reports are late or incomplete,
     * so no twin can be found. They must not count as a sign of life either. */
    for (int what = 0; what < 2; what++) {
        rig r;
        rig_forwarding(&r);
        r.no_traffic = true;
        r.age = what ? 0 : SC_LATE_US + 1;
        r.in.events_lost = what;
        int ms = 0;
        for (; r.out.requests; ms++) {
            CHECK(ms < 17);
            for (unsigned side = 0; side < 2; side++)
                rig_event(&r, 0, side, SC_FRAME_VALID, (uint32_t)(5000 + ms));
            rig_bare(&r, 1000);
        }
        CHECK(latched(&r.core, SC_SILENT));
    }

    /* So many frames that the list of those that wait for their twin is full, when the same frame comes on both sides */
    rig r;
    rig_forwarding(&r);
    r.no_traffic = true;
    uint32_t frame = 1000;
    for (int i = 0; r.out.requests; i++) {
        CHECK(i < 170); /* 17 ms */
        for (int k = 0; k < 30; k++)
            rig_event(&r, 0, SC_CAR, SC_FRAME_VALID, frame++);
        if (r.core.link[0].n_waiting >= SC_WAITING - 30)
            for (unsigned side = 0; side < 2; side++)
                rig_event(&r, 0, side, SC_FRAME_VALID, frame);
        frame++;
        rig_bare(&r, 100);
    }
    CHECK(latched(&r.core, SC_SILENT));

    static board b;
    board_init(&b);
    b.wish[0] = true;
    CHECK(board_run_until_forwarding(&b, 1));
    b.report_age = 2500;
    b.coil_open[0] = true;
    board_run(&b, 25000);
    CHECK(b.out.requests == 0 && b.core.faults && !board_link_open(&b, 0));
}

static void rule6_one_step_hides_nothing(void)
{
    /* Three damaged frames and a good one in the same step */
    for (unsigned side = 0; side < 2; side++) {
        rig r;
        rig_forwarding(&r);
        for (int i = 0; i < 3; i++)
            rig_event(&r, 0, side, SC_FRAME_DAMAGED, 0);
        rig_step(&r, 1000);
        CHECK(r.out.requests == 0 && latched(&r.core, SC_DAMAGED));
    }
    /* A side that was silent for too long and comes back in the very step that would have noticed it */
    for (int late = 0; late < 2; late++) {
        rig r;
        rig_forwarding(&r);
        r.quiet[0][SC_MODULE] = true;
        for (int i = 0; i < 14; i++)
            rig_step(&r, 1000);
        r.quiet[0][SC_MODULE] = false;
        rig_step(&r, 1000 + late); /* 15.000 ms is allowed */
        CHECK(late ? r.out.requests == 0 && latched(&r.core, SC_SILENT) : r.out.transmit[0]);
    }
    /* A fault in the step in which the ignition goes off is still a fault */
    rig r;
    rig_forwarding(&r);
    r.in.ignition = false;
    rig_event(&r, 0, SC_CAR, SC_FRAME_STUCK, 0);
    rig_step(&r, 1000);
    CHECK(r.out.requests == 0 && latched(&r.core, SC_LINE_LOW));
}

static void rule7_multiplexed_frames_are_too_rare(void)
{
    /* A module that sends only in every fourth cycle is silent for 20 ms. Such a side cannot be watched with a limit of 15 ms.
     * If its frame happens to come during the proof, the board forwards for a moment. Either way it ends in bypass. */
    static board b;
    unsigned proven = 0;
    for (unsigned phase = 0; phase < 20; phase++) {
        board_init(&b);
        b.bus_ahead = phase * 1000;
        board_power_on(&b);
        b.silent_id = 17;
        b.wish[0] = true;
        proven += board_run_until_forwarding(&b, 1);
        board_run(&b, 40000);
        CHECK(b.out.requests == 0 && !board_link_open(&b, 0) && b.fight_us[0] == 0 && b.watched.splits == 1);
        CHECK(latched(&b.core, SC_NOT_PROVEN) || latched(&b.core, SC_SILENT));
    }
    CHECK(proven > 0 && proven < 20);
}

static void rule7_reports_later_than_2_ms_prove_nothing(void)
{
    for (int late = 0; late < 2; late++) {
        rig r;
        rig_init(&r, 10000);
        r.in.wish[0] = true;
        r.age = 2000 + (uint64_t)late;
        for (int i = 0; i < 1500; i++)
            rig_step(&r, 1000);
        CHECK((r.out.mode == SC_FORWARDING) == !late);
        CHECK(!r.out.faults && (r.out.missing & SC_NEEDS_TRAFFIC) == (late ? SC_NEEDS_TRAFFIC : 0));
    }
    /* times in the future prove nothing either */
    rig r;
    rig_init(&r, 10000);
    r.age = (uint64_t)-1;
    rig_run(&r, 1500000);
    CHECK(r.out.mode == SC_BYPASS && (r.out.missing & SC_NEEDS_TRAFFIC));
}

static void rule7_what_counts_as_the_same_frame(void)
{
    /* Nothing is requested. Frames that differ only in the ID, the cycle or the CRC are different frames: the link is open. */
    for (int k = 0; k < 3; k++) {
        rig r;
        rig_init(&r, 0);
        r.core.set.link_used[1] = false;
        for (uint32_t i = 0; i < 20; i++) {
            for (unsigned side = 0; side < 2; side++) {
                rig_event(&r, 0, side, SC_FRAME_VALID, 0);
                sc_event *e = &r.events[r.n - 1];
                e->crc = 1000 + i + (k == 0 ? side * 100 : 0);
                e->id = (uint16_t)(10 + i + (k == 1 ? side * 100 : 0));
                e->cycle = (uint8_t)(i + (k == 2 ? side * 32 : 0));
            }
            rig_bare(&r, 1000);
        }
        CHECK(latched(&r.core, SC_STILL_SPLIT));
    }
    /* The same frame twice on one side is not a frame on both sides */
    rig r;
    rig_init(&r, 0);
    r.no_traffic = true;
    for (uint32_t i = 0; i < 1000; i++) {
        for (unsigned k = 0; k < 4; k++)
            rig_event(&r, k / 2, SC_CAR, SC_FRAME_VALID, i);
        rig_bare(&r, 1000);
    }
    CHECK(!r.out.faults && r.out.requests == 0 && (r.out.missing & SC_NEEDS_TRAFFIC));
}

static void rule7_unclear_traffic_is_no_proof_of_bypass(void)
{
    rig r;
    /* most frames are on both sides, but now and then one is missing on the other side */
    rig_init(&r, 0);
    for (uint32_t i = 0; i < 1500; i++) {
        if (i % 4 == 0)
            rig_event(&r, 0, SC_CAR, SC_FRAME_VALID, 500000 + i);
        rig_step(&r, 1000);
    }
    CHECK(!r.out.faults && r.out.requests == 0 && (r.out.missing & SC_NEEDS_TRAFFIC));

    /* one receiver is off: no proof, but no fault either. As soon as it works, the board goes on */
    static board b;
    board_init(&b);
    b.receiver_dead[0][SC_MODULE] = true;
    b.wish[0] = true;
    CHECK(!board_run_until_forwarding(&b, 1));
    CHECK(!b.out.faults && b.watched.splits == 0 && (b.out.missing & SC_NEEDS_TRAFFIC));
    b.receiver_dead[0][SC_MODULE] = false;
    CHECK(board_run_until_forwarding(&b, 1));

    /* the reports of one side are always one step of 2.5 ms late */
    rig_init(&r, 10000);
    r.core.set.link_used[1] = false;
    for (uint32_t i = 1; i < 1000; i++) {
        r.t += 2500;
        const sc_event events[2] = {
            {.t = r.t, .crc = i, .id = (uint16_t)i, .cycle = (uint8_t)(i % 64), .side = SC_CAR},
            {.t = r.t - 2500, .crc = i - 1, .id = (uint16_t)(i - 1), .cycle = (uint8_t)((i - 1) % 64), .side = SC_MODULE}};
        r.in.events = events + (i == 1);
        r.in.n_events = i == 1 ? 1 : 2;
        r.out = sc_step(&r.core, r.t, &r.in);
        watch(&r.watched, &r.core, r.t, &r.in, &r.out);
        CHECK(r.out.missing & SC_NEEDS_TRAFFIC);
    }
}

static void rule7_more_frames_than_there_is_room_for(void)
{
    static sc_event many[2 * SC_WAITING];
    rig r;
    rig_init(&r, 1000);
    for (uint32_t k = 0; k < 20; k++) {
        r.t += 1000;
        for (uint32_t i = 0; i < 2 * SC_WAITING; i++)
            many[i] = (sc_event){.t = r.t, .crc = i, .id = (uint16_t)(1 + i), .cycle = (uint8_t)k, .side = SC_CAR};
        r.in.events = many;
        r.in.n_events = 2 * SC_WAITING;
        r.out = sc_step(&r.core, r.t, &r.in);
        CHECK(r.out.requests == 0 && !r.out.faults && (r.out.missing & SC_NEEDS_TRAFFIC));
    }
}

static void rule7_one_queue_lags_behind(void)
{
    /* The relay does not move, and the frames of one receiver are reported 5 ms late. Each side seems to have its own frames. */
    rig r;
    rig_init(&r, 0);
    r.in.wish[0] = true;
    rig_until(&r, SC_SPLITTING);
    const uint32_t first = 200000;
    for (uint32_t i = 0; i < 40 && !r.out.faults; i++) {
        rig_event(&r, 0, SC_CAR, SC_FRAME_VALID, first + i);
        rig_event(&r, 1, SC_CAR, SC_FRAME_VALID, first + i);
        rig_event(&r, 1, SC_MODULE, SC_FRAME_VALID, first + i);
        sc_event old = {.t = r.t + 1000 - 5000, .link = 0, .side = SC_MODULE, .kind = SC_FRAME_VALID};
        old.crc = first + i - 5;
        old.id = (uint16_t)(1 + old.crc % 2047);
        old.cycle = (uint8_t)(old.crc % 64);
        r.events[r.n++] = old;
        r.t += 1000;
        for (uint32_t k = 0; k + 1 < r.n; k++)
            r.events[k].t = r.t;
        r.in.events = r.events;
        r.in.n_events = r.n;
        r.out = sc_step(&r.core, r.t, &r.in);
        watch(&r.watched, &r.core, r.t, &r.in, &r.out);
        r.in.coil_sense = r.out.requests & SC_RELAY_1;
        r.n = 0;
        CHECK(!r.out.transmit[0]);
    }
    CHECK(latched(&r.core, SC_NOT_PROVEN));
}

static void rule7_receivers_with_a_shared_lock(void)
{
    /* pico-flexray records each frame of a joined link on one side only. That looks like a split. */
    static board b;
    board_init(&b);
    b.locked_receivers = true;
    b.wish[0] = b.wish[1] = true;
    CHECK(!board_run_until_forwarding(&b, 1));
    CHECK(b.watched.splits == 0 && b.out.requests == 0);
}

static void rule7_unmarked_echo_is_noticed(void)
{
    static board b;
    board_init(&b);
    b.echo_not_marked = true;
    b.wish[0] = true;
    CHECK(board_run_until_forwarding(&b, 1));
    board_run(&b, 6000);
    CHECK(latched(&b.core, SC_STILL_JOINED));
}

static void rule8_order_of_the_start_test(void)
{
    static const uint8_t WANT[] = {SC_RELAY_1, 0, SC_RELAY_2, 0, SC_BGE, 0, SC_BGE | SC_RELAY_1};
    static const uint8_t WANT_ONE[] = {SC_RELAY_1, 0, SC_BGE, 0, SC_BGE | SC_RELAY_1};
    for (int one = 0; one < 2; one++) {
        rig r;
        rig_init(&r, 0);
        r.core.set.link_used[1] = !one;
        r.in.wish[0] = r.in.wish[1] = true;
        uint8_t last = 0;
        for (unsigned i = 0; i < (one ? sizeof WANT_ONE : sizeof WANT);) {
            rig_step(&r, 1000);
            CHECK(r.t < 2000000);
            if (r.out.requests != last)
                CHECK(r.out.requests == (one ? WANT_ONE : WANT)[i++]);
            last = r.out.requests;
        }
        CHECK(r.watched.splits == 1);
        printf("        start test with %d link%s and the first request: %.0f ms after the start\n", 2 - one, one ? "" : "s",
               (double)r.t / 1e3);
    }
}

static void rule8_alone_frames(void)
{
    /* During the test the link has to stay joined. Two frames on one side only can be noise, three are a fault. */
    for (int n = 2; n <= 3; n++) {
        rig r;
        rig_init(&r, 0);
        rig_until(&r, SC_TESTING);
        for (int i = 0; i < n; i++) {
            rig_event(&r, 0, SC_CAR, SC_FRAME_VALID, 300000u + (uint32_t)i);
            rig_bare(&r, 100);
        }
        rig_bare(&r, 2000); /* the twin of the last one could still come */
        CHECK(!r.out.faults);
        rig_bare(&r, 1);
        CHECK(latched(&r.core, SC_STILL_SPLIT) == (n == 3));
    }
}

static void rule8_stops_when_the_car_moves(void)
{
    rig r;
    rig_init(&r, 0);
    r.in.wish[0] = true;
    rig_until(&r, SC_TESTING);
    r.in.standing_still = false;
    rig_step(&r, 1000);
    CHECK(r.out.requests == 0 && !r.out.faults && last_record(&r.core)->reason == SC_TEST_STOPPED);
    rig_run(&r, 1000000);
    CHECK(r.out.requests == 0 && (r.out.missing & SC_NEEDS_TEST));
    r.in.standing_still = true;
    rig_until(&r, SC_TESTING);
    CHECK(r.out.requests == SC_RELAY_1); /* from the beginning */
    /* HWOK lost during the test, for example because the engine is started: not latched, no link was split */
    r.in.hwok = false;
    rig_step(&r, 1000);
    CHECK(r.out.requests == 0 && !r.out.faults && last_record(&r.core)->reason == SC_HWOK_LOST);
    r.in.hwok = true;
    rig_until(&r, SC_FORWARDING);
}

static void rule10_temperature(void)
{
    rig r;
    rig_forwarding(&r);
    r.in.chip_temp = 600;
    rig_run(&r, 100000);
    CHECK(r.out.transmit[0]); /* 60.0 degrees C, the limit of this test */
    r.in.chip_temp = 601;
    rig_step(&r, 1000);
    CHECK(r.out.requests == 0 && last_record(&r.core)->reason == SC_TOO_HOT && !r.out.faults);
    r.in.chip_temp = 551;
    rig_run(&r, 1000000);
    CHECK(r.out.requests == 0 && (r.out.missing & SC_NEEDS_COOLING));
    r.in.chip_temp = 550;
    rig_run(&r, 1000000);
    CHECK(r.out.transmit[0]);
    r.in.chip_temp = -501; /* no such temperature: the sensor is broken */
    rig_step(&r, 1000);
    CHECK(r.out.requests == 0);
}

static void rule9_commands(void)
{
    /* unit: 0.1 of something. 100 per second, not older than 300 ms, at most every 20 ms */
    const cc_limits limits = {.lowest = -50, .highest = 50, .change_per_s = 100, .oldest_us = 300000, .pause_us = 20000};
    cc_state c;
    cc_init(&c, &limits);
    CHECK(cc_check(&c, 1000000, false, 1000000, 0, 0) == CC_OFF);
    CHECK(cc_check(&c, 1000000, true, 1000001, 0, 0) == CC_OLD); /* from the future */
    CHECK(cc_check(&c, 1000000, true, 699999, 0, 0) == CC_OLD);
    CHECK(cc_check(&c, 1000000, true, 700000, 10, 7) == CC_CHANGE); /* 2 in 20 ms, and it starts at the car's own value */
    CHECK(cc_check(&c, 1000000, true, 700000, 9, 7) == CC_OK);
    CHECK(cc_check(&c, 1020000, true, 1000000, 12, 7) == CC_CHANGE);
    c.active = true; /* as if that call had not been made */
    CHECK(cc_check(&c, 1020000, true, 1000000, 11, 7) == CC_OK); /* counted from the last one, 9 */
    CHECK(cc_check(&c, 1320000, true, 1320000, 41, 0) == CC_OK); /* 300 ms later: still the same series */
    CHECK(cc_check(&c, 1620001, true, 1620001, 41, 0) == CC_CHANGE); /* a pause: start again */
    CHECK(cc_check(&c, 1620001, true, 1620001, 2, 0) == CC_OK);

    /* Whatever the reason: after a refused command the car's own value went out, so the next command starts there */
    for (int why = 0; why < 5; why++) {
        cc_init(&c, &limits);
        CHECK(cc_check(&c, 1000000, true, 1000000, 2, 0) == CC_OK && cc_check(&c, 1020000, true, 1020000, 4, 0) == CC_OK);
        const cc_result r = why == 0   ? cc_check(&c, 1040000, false, 1040000, 5, 0)
                            : why == 1 ? cc_check(&c, 1040000, true, 700000, 5, 0)
                            : why == 2 ? cc_check(&c, 1040000, true, 1020000, 5, 0)
                            : why == 3 ? cc_check(&c, 1039999, true, 1039999, 5, 0)
                                       : cc_check(&c, 1040000, true, 1040000, 51, 0);
        static const cc_result EXPECTED[] = {CC_OFF, CC_OLD, CC_USED, CC_EARLY, CC_RANGE};
        CHECK(r == EXPECTED[why]);
        CHECK(cc_check(&c, 1060000, true, 1060000, 5, 0) == CC_CHANGE); /* 1 from the last command, but 5 from the car's value */
        CHECK(cc_check(&c, 1060000, true, 1060000, 2, 0) == CC_OK);
    }
    /* Switching off and on again does not shorten the time between two commands */
    CHECK(cc_check(&c, 1060001, false, 1060001, 2, 0) == CC_OFF);
    CHECK(cc_check(&c, 1079999, true, 1060002, 2, 0) == CC_EARLY && cc_check(&c, 1080000, true, 1060002, 2, 0) == CC_OK);
    CHECK(cc_check(&c, 1070000, true, 1065000, 2, 0) == CC_EARLY); /* the time went backwards */
    cc_init(&c, &limits);
    CHECK(cc_check(&c, 1, true, 1, 51, 50) == CC_RANGE && cc_check(&c, 1, true, 1, -51, -50) == CC_RANGE);
    CHECK(cc_check(&c, 1, true, 1, 50, 50) == CC_OK && cc_check(&c, 20001, true, 2, -50, 0) == CC_CHANGE);
    const cc_limits wide = {.lowest = INT32_MIN, .highest = INT32_MAX, .change_per_s = 1, .oldest_us = 2, .pause_us = 1};
    cc_init(&c, &wide);
    CHECK(cc_check(&c, 1, true, 1, INT32_MIN, INT32_MAX) == CC_CHANGE);
    const cc_limits none = {0};
    cc_init(&c, &none);
    CHECK(cc_check(&c, 1, true, 1, 0, 0) == CC_LIMITS);
}

/* ---- The start: reset cause, watchdog test, latch across a reset ---- */

static void watchdog_test_500_ms(void)
{
    for (int fell = 0; fell < 2; fell++) {
        rig r;
        rig_init(&r, 0);
        r.core.set.skip_watchdog_test = false;
        sc_init(&r.core, &(sc_settings){.cycle_us = 5000, .temp_limit = 600, .link_used = {true, true}}, 0, SC_START_POWER_ON, 0);
        r.in.wish[0] = true;
        r.in.wd_set1 = false; /* USB only: the watchdog is off, nothing to test yet */
        rig_run(&r, 1000000);
        CHECK(!r.out.faults && !r.out.kick && r.out.keep == SC_KEEP_TESTING);
        r.in.wd_set1 = true;
        rig_step(&r, 0); /* so that everything has been good for exactly 500 ms when the test runs out */
        for (int i = 0; i < 500; i++) {
            r.in.hwok = !(fell && i > 300 && i < 450);
            rig_step(&r, 1000);
            CHECK(!r.out.kick && r.out.requests == 0 && !r.out.faults);
        }
        rig_step(&r, 1);
        CHECK(latched(&r.core, fell ? SC_NO_RESET : SC_WATCHDOG_DEAD) && r.out.keep == SC_KEEP_FAULT);
        rig_run(&r, 1000000);
        CHECK(r.out.requests == 0 && r.watched.last_kick > 1500000); /* bypass, but the kicks go on */
    }
}

static void start_only_after_power_off(void)
{
    static const struct {
        sc_start start;
        uint8_t kept;
        bool may_split;
    } CASES[] = {
        {SC_START_POWER_ON, SC_KEEP_FAULT, true}, /* the power has been off: the past does not count */
        {SC_START_RUN_PIN, SC_KEEP_TESTING, true}, /* the reset that the test was waiting for */
        {SC_START_RUN_PIN, SC_KEEP_RUNNING, false}, /* the external watchdog tripped in use */
        {SC_START_RUN_PIN, SC_KEEP_FAULT, false},
        {SC_START_RUN_PIN, SC_KEEP_NOTHING, false}, /* the caller did not keep anything */
        {SC_START_RUN_PIN, 0xFF, false},
        {SC_START_OTHER, SC_KEEP_TESTING, false}, /* the internal watchdog says nothing about the external one */
        {SC_START_OTHER, SC_KEEP_RUNNING, false},
        {SC_START_OTHER, SC_KEEP_NOTHING, false},
    };
    for (unsigned i = 0; i < sizeof CASES / sizeof *CASES; i++) {
        rig r;
        rig_init(&r, 0);
        const sc_settings set = r.core.set;
        sc_init(&r.core, &set, 0, CASES[i].start, CASES[i].kept);
        r.in.wish[0] = true;
        rig_run(&r, 1500000);
        CHECK((r.out.mode == SC_FORWARDING) == CASES[i].may_split);
        CHECK(latched(&r.core, SC_RESTARTED) == !CASES[i].may_split);
        CHECK(r.out.keep == (CASES[i].may_split ? SC_KEEP_RUNNING : SC_KEEP_FAULT));
    }
}

static void time_survives_32_bits(void)
{
    static board b;
    board_init(&b);
    b.wish[0] = true;
    b.now = 0xFFFFFFFFu - 1500000u;
    board_power_on(&b);
    CHECK(board_run_until_forwarding(&b, 1));
    CHECK(b.now < 0xFFFFFFFFu);
    board_run(&b, 3000000);
    CHECK(b.now > 0xFFFFFFFFu && b.out.transmit[0] && b.resets == 1);
}

static void time_never_goes_backwards(void)
{
    rig r;
    rig_forwarding(&r);
    r.no_traffic = true;
    const uint64_t last = r.t;
    r.t -= 2;
    rig_step(&r, 1);
    CHECK(r.out.requests == 0 && latched(&r.core, SC_CLOCK) && r.core.now == last);
}

static void log_keeps_every_reason(void)
{
    rig r;
    rig_forwarding(&r);
    for (int i = 0; i < 10; i++) { /* more than fit into the log */
        r.in.ignition = false;
        rig_step(&r, 1000);
        r.in.ignition = true;
        rig_until(&r, SC_FORWARDING);
    }
    CHECK(r.core.log_count == 10);
    r.in.hwok = false;
    rig_step(&r, 1000);
    const sc_record *e = last_record(&r.core);
    CHECK(e->reason == SC_HWOK_LOST && e->latched && e->t == r.t && e->requests == (SC_BGE | SC_RELAY_1));
    CHECK(r.core.first_fault.reason == SC_HWOK_LOST);
    for (int i = 0; i < 20; i++) { /* a second fault is added, and the first one stays the first */
        r.in.coil_sense = true;
        rig_step(&r, 1000);
    }
    CHECK(latched(&r.core, SC_COIL) && last_record(&r.core)->reason == SC_COIL && r.core.first_fault.reason == SC_HWOK_LOST);
    for (int why = 0; why < SC_REASONS; why++)
        CHECK(strlen(sc_reason_text((sc_reason)why)) > 3);
    CHECK(sc_reason_text(SC_REASONS)[0] == '?');
}

/* ---- The table and the known weaknesses in docs/safety.md, with the faults on the board side ---- */

static board b1; /* large, so not on the stack */

static board *forwarding_board(unsigned links)
{
    board_init(&b1);
    b1.wish[0] = links & 1;
    b1.wish[1] = links & 2;
    CHECK(board_run_until_forwarding(&b1, links));
    b1.cut_us[0] = b1.cut_us[1] = 0;
    return &b1;
}

static void table_power_lost(void)
{
    board *b = forwarding_board(3);
    board_power_on(b); /* what a board without power does is up to the hardware. After it the core starts in bypass */
    for (int i = 0; i < 9000; i++) {
        board_run(b, 100);
        CHECK(b->out.requests == 0);
    }
}

static void table_one_input_fails(void)
{
    board *b = forwarding_board(1);
    b->b_bad = true;
    board_run(b, 1000000);
    CHECK(b->out.transmit[0] && (b->out.missing & SC_NEEDS_12V));
    b->wish[0] = false;
    board_run(b, 1000);
    b->wish[0] = true;
    board_run(b, 1000000);
    CHECK(b->out.requests == 0);
}

static void table_supply_low(void)
{
    for (int i = 0; i < 2; i++) { /* 12 V rail, then 5 V: also what is left when the converter loses its feedback */
        board *b = forwarding_board(3);
        *(i ? &b->v5_low : &b->rail_low) = true;
        board_run(b, 100);
        CHECK(b->out.requests == 0 && latched(&b->core, SC_HWOK_LOST));
        board_run(b, 3000);
        CHECK(!board_link_open(b, 0) && !board_link_open(b, 1));
        b->v5_low = b->rail_low = false;
        board_run(b, 3000000);
        CHECK(b->out.requests == 0);
    }
}

static void table_firmware_hangs(void)
{
    /* without the internal watchdog: weakness 1 */
    board *b = forwarding_board(1);
    while (!b->out.kick) /* the worst moment is right after a kick */
        board_run(b, 100);
    b->main_hangs = true;
    uint32_t t = 0;
    for (; b->running || board_link_open(b, 0); t += 100) {
        board_run(b, 100);
        CHECK(t < 160000);
    }
    printf("        hung Pico: link joined after %.1f ms (external watchdog only)\n", t / 1e3);
    b->main_hangs = false;
    board_run(b, 3000000);
    CHECK(b->running && b->out.requests == 0 && latched(&b->core, SC_RESTARTED)); /* no new split after a hang */

    /* with the internal watchdog, and with the external one following it */
    b = forwarding_board(1);
    b->main_hangs = b->internal_watchdog = true;
    for (t = 0; b->running || board_link_open(b, 0); t += 100)
        board_run(b, 100);
    printf("        hung Pico: link joined after %.1f ms (internal watchdog)\n", t / 1e3);
    CHECK(t <= 25000);
    b->main_hangs = false;
    board_run(b, 3000000);
    CHECK(b->out.requests == 0 && latched(&b->core, SC_RESTARTED));
}

static void table_watchdog_switched_off(void)
{
    board *b = forwarding_board(1);
    b->set1_low = true; /* for example R30 open: HWOK does not show it */
    board_run(b, 100);
    CHECK(b->out.requests == 0 && latched(&b->core, SC_WATCHDOG_OFF));
}

static void table_core1_hangs(void)
{
    board *b = forwarding_board(1);
    b->core1_hangs = true;
    board_run(b, 21000);
    CHECK(b->out.requests == 0 && latched(&b->core, SC_NOT_ALIVE));
}

static void table_coil_switch_shorted(void)
{
    static const sc_reason WHY[] = {SC_STILL_SPLIT, SC_COIL};
    for (int link = 0; link < 2; link++)
        for (int upper = 0; upper < 2; upper++) {
            /* there from the start: weakness 10, found by the start test */
            board_init(&b1);
            (upper ? b1.upper_shorted : b1.lower_shorted)[link] = true;
            b1.wish[0] = b1.wish[1] = true;
            CHECK(!board_run_until_forwarding(&b1, 1));
            CHECK(latched(&b1.core, WHY[upper]) && b1.watched.splits == 0);
            CHECK(!board_link_open(&b1, 0) && !board_link_open(&b1, 1));
            if (!upper)
                printf("        Q%d shorted: the start test opened the link for %.1f ms\n", link + 1,
                       (double)b1.cut_us[link] / 1e3);
            /* it comes during a split: letting go still works, and an upper one is seen afterwards */
            board *b = forwarding_board(3);
            (upper ? b->upper_shorted : b->lower_shorted)[link] = true;
            board_run(b, 100000);
            CHECK(b->out.transmit[0] && b->out.transmit[1]);
            b->wish[0] = false;
            board_run(b, 50000);
            CHECK(!board_link_open(b, 0) && !board_link_open(b, 1));
            CHECK(latched(&b->core, SC_COIL) == upper);
        }
}

static void table_usb_only(void)
{
    board_init(&b1);
    b1.v5_low = b1.rail_low = true; /* A_OK and B_OK falsely read OK */
    b1.wish[0] = true;
    board_run(&b1, 3000000);
    CHECK(b1.out.requests == 0 && !b1.out.faults && b1.resets == 0);
    CHECK(b1.out.missing & SC_NEEDS_HWOK && b1.out.missing & SC_NEEDS_WATCHDOG);
}

static void weakness2_relay_does_not_switch(void)
{
    for (unsigned link = 0; link < 2; link++) {
        board_init(&b1);
        b1.coil_open[link] = true;
        b1.wish[link] = true;
        CHECK(!board_run_until_forwarding(&b1, 1u << link));
        CHECK(latched(&b1.core, SC_STILL_JOINED) && b1.fight_us[link] == 0 && b1.watched.forwards == 0);
    }
}

static void weakness2_relay_falls_back(void)
{
    double worst[2] = {0, 0};
    for (int low = 0; low < 2; low++)
        for (uint32_t when = 0; when < 100; when++) {
            board *b = forwarding_board(3);
            b->fight_hangs_low = low;
            board_run(b, when * 200);
            b->coil_open[0] = true; /* COIL_SENSE stays high, because link 2 is split as well */
            uint32_t t = 0;
            for (; !b->out.faults; t += 100) {
                board_run(b, 100);
                CHECK(t < 20000);
            }
            CHECK(b->coil_sense == false || b->out.requests == 0);
            CHECK(latched(&b->core, low ? SC_LINE_LOW : SC_DAMAGED));
            worst[low] = b->fight_us[0] / 1e3 > worst[low] ? b->fight_us[0] / 1e3 : worst[low];
            board_run(b, 1000);
            const uint64_t fight = b->fight_us[0];
            board_run(b, 1000000);
            CHECK(b->fight_us[0] == fight); /* and never again */
        }
    printf("        relay falls back: the board disturbs the bus for %.1f ms at most (damaged frames), %.1f ms (bus hangs low)\n",
           worst[0], worst[1]);
}

static void weakness5_transceiver_drops_out(void)
{
    for (unsigned side = 0; side < 2; side++) {
        board *b = forwarding_board(1);
        b->receiver_dead[0][side] = true;
        board_run(b, 21000);
        CHECK(b->out.requests == 0 && latched(&b->core, SC_SILENT));
    }
}

static void weakness6_stuck_request(void)
{
    /* there from the start: looks healthy while BGE_REQ is off, apart from COIL_SENSE */
    for (unsigned link = 0; link < 2; link++) {
        board_init(&b1);
        b1.request_high[link] = true;
        b1.wish[0] = b1.wish[1] = true;
        CHECK(!board_run_until_forwarding(&b1, 1));
        CHECK(latched(&b1.core, SC_COIL) && b1.watched.splits == 0);
    }
    /* it comes while the other link is split */
    board *b = forwarding_board(1);
    b->request_high[1] = true;
    board_run(b, 20000);
    CHECK(b->out.requests == 0 && latched(&b->core, SC_STILL_SPLIT) && !board_link_open(b, 1));
}

static void weakness6_bridge_to_bge(void)
{
    /* U11 pins 4-5 or 9-10. Looks healthy while BGE_REQ is off. The start test finds it with BGE_REQ alone. */
    for (unsigned link = 0; link < 2; link++) {
        board_init(&b1);
        b1.bridge_bge[link] = true;
        b1.wish[0] = b1.wish[1] = true;
        CHECK(!board_run_until_forwarding(&b1, 1));
        CHECK((latched(&b1.core, SC_STILL_SPLIT) || latched(&b1.core, SC_COIL)) && b1.watched.splits == 0);
        CHECK(b1.core.first_fault.requests == SC_BGE);
    }
    /* It comes later. The bypass of link 2 looks proven while everything is off, and is not when link 1 is split (rule 6) */
    board *b = forwarding_board(1);
    b->ignition = false;
    board_run(b, 30000);
    b->bridge_bge[1] = true;
    b->ignition = true;
    board_run(b, 1000000);
    CHECK(b->out.requests == 0 && latched(&b->core, SC_STILL_SPLIT) && b->core.first_fault.requests == (SC_BGE | SC_RELAY_1));
    CHECK(b->watched.forwards == 1 && !board_link_open(b, 1));
}

static void weakness6_hwok_stuck_is_not_seen(void)
{
    /* A limit: with HWOK stuck high the core gets no sign of a low supply. Only bench step 6 finds this. */
    board *b = forwarding_board(1);
    b->hwok_high = b->rail_low = true;
    board_run(b, 1000000);
    CHECK(b->out.transmit[0]);
}

static void weakness6_bridge_at_u11(void)
{
    /* U11 pins 8-9 bridged while link 2 is split: only dropping BGE_REQ as well releases it */
    board *b = forwarding_board(3);
    b->bridge_8_9 = true;
    board_run(b, 100000);
    CHECK(b->out.transmit[1]);
    b->wish[1] = false;
    b->standing_still = false;
    board_run(b, 5000);
    CHECK(!board_link_open(b, 1) && !board_link_open(b, 0));
}

static void weakness6_bge_stuck(void)
{
    board_init(&b1);
    b1.bge_high = true;
    b1.wish[0] = true;
    CHECK(!board_run_until_forwarding(&b1, 1));
    CHECK(latched(&b1.core, SC_STILL_SPLIT) && b1.watched.splits == 0); /* the request alone splits the link */
}

static void weakness6_transmitter_stays_enabled(void)
{
    /* RELAY_1 stuck high keeps the transmitters of link 1 enabled after everything is off. Only TXEN stops them. */
    board *b = forwarding_board(1);
    b->relay_net_high[0] = true;
    board_run(b, 10000);
    CHECK(b->out.transmit[0]);
    b->rail_low = true;
    board_run(b, 1000);
    CHECK(b->relay_net[0] && !b->out.transmit[0]);
    board_run(b, 1000000);
    CHECK(!board_link_open(b, 0) && b->fight_us[0] == 0);
}

static void weakness7_welded_contacts(void)
{
    board_init(&b1);
    b1.welded_open[0] = true;
    b1.wish[1] = true;
    CHECK(!board_run_until_forwarding(&b1, 2));
    CHECK(latched(&b1.core, SC_STILL_SPLIT) && b1.watched.splits == 0);
}

static void weakness12_no_reset(void)
{
    board_init(&b1);
    b1.jp1_open = true;
    b1.wish[0] = true;
    CHECK(!board_run_until_forwarding(&b1, 1));
    CHECK(latched(&b1.core, SC_NO_RESET) && b1.watched.splits == 0);
    board_init(&b1);
    b1.watchdog_dead = true;
    b1.wish[0] = true;
    CHECK(!board_run_until_forwarding(&b1, 1));
    CHECK(latched(&b1.core, SC_WATCHDOG_DEAD) && b1.watched.splits == 0);
}

static void coil_sense_during_a_split(void)
{
    rig r;
    rig_forwarding(&r);
    r.in.coil_sense = false;
    rig_step(&r, 100);
    CHECK(r.out.requests == 0 && latched(&r.core, SC_COIL));
    /* after letting go it has 10 ms to fall */
    for (int late = 0; late < 2; late++) {
        rig_forwarding(&r);
        r.in.wish[0] = false;
        rig_step(&r, 1000);
        const uint64_t off = r.t;
        CHECK(r.out.requests == 0);
        while (r.t < off + 9000) {
            r.in.coil_sense = true;
            rig_step(&r, 1000);
        }
        r.in.coil_sense = true;
        rig_step(&r, late ? 1000 : 999);
        CHECK(latched(&r.core, SC_COIL) == late);
    }
}

/* ---- Random tests with a fixed seed. watch() checks every step. ---- */

static void random_faults(void)
{
    static board b;
    uint32_t x = 20261224, seen = 0, splits = 0, forwards = 0, starts = 0;
    bool *const flags[] = {
        &b.a_bad, &b.b_bad, &b.rail_low, &b.v5_low, &b.silent[0][0], &b.silent[0][1], &b.silent[1][0], &b.silent[1][1],
        &b.watchdog_dead, &b.set1_low, &b.jp1_open, &b.bge_high, &b.bridge_8_9, &b.request_high[0], &b.request_high[1],
        &b.bridge_bge[0], &b.bridge_bge[1], &b.relay_net_high[0], &b.relay_net_high[1], &b.lower_shorted[0],
        &b.lower_shorted[1], &b.upper_shorted[0], &b.upper_shorted[1], &b.coil_open[0], &b.coil_open[1], &b.welded_open[0],
        &b.welded_open[1], &b.welded_closed[0], &b.welded_closed[1], &b.receiver_dead[0][0], &b.receiver_dead[0][1],
        &b.receiver_dead[1][0], &b.receiver_dead[1][1], &b.main_hangs, &b.core1_hangs, &b.internal_watchdog,
        &b.locked_receivers, &b.echo_not_marked};
    const uint32_t n_flags = sizeof flags / sizeof *flags;
    for (int start = 0; start < 1500; start++) {
        const uint32_t splits_before = b.watched.splits, forwards_before = b.watched.forwards;
        board_init(&b);
        b.watched.splits = splits_before;
        b.watched.forwards = forwards_before;
        b.settings.link_used[0] = next_random(&x) % 8;
        b.settings.link_used[1] = next_random(&x) % 4;
        b.settings.skip_watchdog_test = next_random(&x) % 4;
        b.fight_hangs_low = next_random(&x) % 2;
        board_power_on(&b);
        starts++;
        /* some faults are there from the start, others come later. Some go away again */
        if (next_random(&x) % 3 == 0)
            *flags[next_random(&x) % n_flags] = true;
        const uint32_t busy = 200 + next_random(&x) % 4000;
        for (int i = 0; i < 2000; i++) {
            board_run(&b, 1000);
            const uint32_t dice = next_random(&x) % busy;
            if (dice < 1 || (dice % 64 == 10 && (b.out.transmit[0] || b.out.transmit[1])))
                *flags[next_random(&x) % n_flags] ^= true;
            if (dice >= 1 && dice < 3)
                b.wish[dice - 1] ^= true;
            if (dice == 3)
                b.ignition ^= true;
            if (dice >= 4 && dice < 7)
                b.standing_still ^= true;
            if (dice == 7)
                b.chip_temp = b.chip_temp > 600 ? 350 : 610;
            if (dice == 8)
                b.damage[next_random(&x) % 2][next_random(&x) % 2] = next_random(&x) % 6;
            if (dice == 9)
                b.report_age = b.report_age ? 0 : next_random(&x) % 4000;
            if (i == 5)
                b.wish[0] = b.wish[1] = true;
            for (uint32_t k = 0; k < SC_LOG; k++)
                if (k < b.core.log_count)
                    seen |= 1u << b.core.log[k].reason;
        }
        splits += b.watched.splits - splits_before;
        forwards += b.watched.forwards - forwards_before;
    }
    printf("        %u starts, %u splits, %u times forwarding, reasons seen: %08x\n", (unsigned)starts, (unsigned)splits,
           (unsigned)forwards, (unsigned)seen);
    CHECK(splits > 250 && forwards > 200); /* enough to mean something */
    /* every reason but the two that need a bad clock or a late call, which the next test covers */
    CHECK((seen | 1u << SC_NONE | 1u << SC_CLOCK | 1u << SC_STEP_LATE) == (1u << SC_REASONS) - 1);
}

static void random_inputs(void)
{
    /* No model at all: anything can happen in each step. A healthy core is taken as the start, or nothing would ever split. */
    uint32_t x = 4711, faults = 0;
    static rig r;
    for (int start = 0; start < 3000; start++) {
        rig_init(&r, next_random(&x));
        r.in.wish[0] = true;
        r.in.wish[1] = next_random(&x) % 2;
        const uint32_t healthy = next_random(&x) % 800;
        for (uint32_t i = 0; i < healthy; i++)
            rig_step(&r, 1000);
        for (int i = 0; i < 60; i++) {
            bool *const pins[] = {&r.in.hwok, &r.in.wd_set1, &r.in.a_ok, &r.in.b_ok, &r.in.ignition, &r.in.coil_sense,
                                  &r.in.standing_still, &r.in.main_alive, &r.in.core1_alive, &r.in.wish[0], &r.in.wish[1],
                                  &r.in.events_lost};
            const uint32_t dice = next_random(&x);
            if (dice % 4 == 0)
                *pins[dice / 4 % 12] ^= true;
            if (dice % 32 == 1)
                r.in.chip_temp = (int16_t)next_random(&x);
            for (uint32_t k = dice / 64 % 5; k; k--) {
                const uint32_t e = next_random(&x);
                r.events[r.n++] = (sc_event){.t = r.t + 1000 - e % 3000, .crc = e % 7,
                                             .id = (uint16_t)(e >> 8 & (e & 1 ? 3 : 4095)), .cycle = (uint8_t)(e >> 20 & 65),
                                             .link = (uint8_t)(e >> 24 & 3),
                                             .side = (uint8_t)(e >> 26 & 3), .kind = (uint8_t)(e >> 28 & 3), .own = e >> 30 & 1};
            }
            r.t += dice % 1024 == 5 ? 20000 : 1000;
            if (dice % 4096 == 6)
                r.t -= 5000;
            r.in.events = r.events;
            r.in.n_events = r.n;
            r.out = sc_step(&r.core, r.t, &r.in);
            watch(&r.watched, &r.core, r.t, &r.in, &r.out);
            if (next_random(&x) % 8)
                r.in.coil_sense = r.out.requests & (SC_RELAY_1 | SC_RELAY_2);
            r.n = 0;
        }
        faults |= r.core.faults;
    }
    printf("        faults seen: %08x\n", (unsigned)faults);
    CHECK(faults >> SC_CLOCK & 1u && faults >> SC_STEP_LATE & 1u);
}

/* ---- Frame check, and replay of a recording from a 2019 Audi Q8 ---- */

static void frame_check_known_frame(void)
{
    /* ID 60, cycle 0, no payload. The frame CRC was calculated with another program. It covers the header, so it is not 0. */
    uint8_t raw[8] = {0x20, 0x3C, 0x00, 0x3C, 0x80, 0xBD, 0x09, 0x45};
    fc_frame f;
    CHECK(fc_valid(raw, 8, FC_CHANNEL_A, &f) && f.id == 60 && f.cycle == 0 && f.words == 0);
    CHECK(!fc_valid(raw, 7, FC_CHANNEL_A, &f) && !fc_valid(raw, 0, FC_CHANNEL_A, &f));
    raw[5] = raw[6] = raw[7] = 0;
    CHECK(!fc_valid(raw, 8, FC_CHANNEL_A, &f));
    raw[4] ^= 0x40; /* wrong header CRC under a right frame CRC */
    uint32_t right = fc_frame_crc(raw, 5, FC_CHANNEL_A);
    raw[5] = (uint8_t)(right >> 16);
    raw[6] = (uint8_t)(right >> 8);
    raw[7] = (uint8_t)right;
    CHECK(!fc_valid(raw, 8, FC_CHANNEL_A, &f));
    /* right CRCs, but ID 0 */
    uint8_t zero[8] = {0x20, 0, 0, 0, 0, 0, 0, 0};
    const unsigned header = fc_header_crc(zero);
    zero[2] = (uint8_t)(header >> 10);
    zero[3] = (uint8_t)(header >> 2);
    zero[4] = (uint8_t)(header << 6);
    right = fc_frame_crc(zero, 5, FC_CHANNEL_A);
    zero[5] = (uint8_t)(right >> 16);
    zero[6] = (uint8_t)(right >> 8);
    zero[7] = (uint8_t)right;
    CHECK(!fc_valid(zero, 8, FC_CHANNEL_A, &f));
}

static bus_frame replay_frames[2600];
static uint8_t replay_raw[2600][FC_LONGEST];
static bus_traffic replay = {replay_frames, 0, 320007};

/* The lines are kept as they were published: time, flags, ID, length, header CRC, cycle, data, frame CRC */
static void load_recording(void)
{
    FILE *file = fopen(recording, "r");
    CHECK(file != NULL);
    char line[1400];
    double first = 0;
    while (fgets(line, sizeof line, file)) {
        if (line[0] < '0' || line[0] > '9')
            continue;
        CHECK(replay.n < 2600);
        bus_frame *f = &replay_frames[replay.n];
        uint8_t *raw = replay_raw[replay.n];
        char *p = line;
        const double t = strtod(p, &p);
        unsigned long v[5];
        for (int i = 0; i < 5; i++)
            v[i] = strtoul(p + 1, &p, 10);
        const unsigned long words = v[2];
        raw[0] = (uint8_t)(v[0] << 3 | v[1] >> 8);
        raw[1] = (uint8_t)v[1];
        raw[2] = (uint8_t)(words << 1 | v[3] >> 10);
        raw[3] = (uint8_t)(v[3] >> 2);
        raw[4] = (uint8_t)(v[3] << 6 | v[4]);
        for (unsigned long i = 0; i < 2 * words; i++)
            raw[5 + i] = (uint8_t)strtoul(p + 1, &p, 10);
        const unsigned long crc = strtoul(p + 1, &p, 10);
        raw[5 + 2 * words] = (uint8_t)(crc >> 16);
        raw[6 + 2 * words] = (uint8_t)(crc >> 8);
        raw[7 + 2 * words] = (uint8_t)crc;
        first = replay.n ? first : t;
        f->raw = raw;
        f->length = (uint16_t)(8 + 2 * words);
        f->end = (uint32_t)((t - first) * 1e6 + 1.5) + f->length; /* 10 bits of 0.1 us per byte */
        f->side = SC_CAR;
        CHECK(fc_valid(raw, f->length, FC_CHANNEL_A, &f->frame));
        CHECK(f->frame.id == v[1] && f->frame.cycle == v[4]);
        CHECK(!replay.n || f->end > f[-1].end);
        replay.n++;
    }
    fclose(file);
}

static void recording_frame_check(void)
{
    load_recording();
    CHECK(replay.n == 2489);
    uint32_t null_frames = 0, longest = 0, rejected = 0;
    for (uint32_t i = 0; i < replay.n; i++) {
        const bus_frame *f = &replay_frames[i];
        uint8_t raw[FC_LONGEST];
        fc_frame ignored;
        null_frames += f->frame.null_frame;
        longest = f->frame.words > longest ? f->frame.words : longest;
        CHECK(!fc_valid(f->raw, f->length, FC_CHANNEL_B, &ignored));
        CHECK(!fc_valid(f->raw, f->length - 1u, FC_CHANNEL_A, &ignored));
        /* one wrong bit at each place in turn. Bit 7 of the first byte is reserved and only the frame CRC covers it */
        memcpy(raw, f->raw, f->length);
        raw[i % f->length] ^= (uint8_t)(1u << (i / 7 % 8));
        rejected += !fc_valid(raw, f->length, FC_CHANNEL_A, &ignored);
    }
    CHECK(null_frames == 715 && longest == 109 && rejected == replay.n);
    printf("        %u recorded frames: both CRCs right in all, and one wrong bit is found in all\n", (unsigned)replay.n);
}

/* The recording says nothing about where a sender sits. For the test, one sender is the module and all others are the car. */
static board *replay_board(uint16_t module_a, uint16_t module_b)
{
    CHECK(replay.n);
    for (uint32_t i = 0; i < replay.n; i++) {
        const uint16_t id = replay_frames[i].frame.id;
        replay_frames[i].side = id == module_a || id == module_b ? SC_MODULE : SC_CAR;
    }
    board_init(&b1);
    b1.settings.link_used[1] = false;
    b1.traffic[0] = replay;
    b1.wish[0] = true;
    CHECK(board_run_until_forwarding(&b1, 1));
    return &b1;
}

static void replay_healthy(void)
{
    /* slot 17 seems to be the only one of its sender, slots 5 and 23 belong together */
    static const uint16_t MODULE[][2] = {{17, 17}, {5, 23}, {8, 8}};
    for (int i = 0; i < 3; i++) {
        board *b = replay_board(MODULE[i][0], MODULE[i][1]);
        uint64_t longest = 0;
        for (int k = 0; k < 100000; k++) {
            board_run(b, 100);
            const uint64_t quiet = b->now - b->watched.last_valid[0][SC_MODULE];
            longest = quiet > longest ? quiet : longest;
            CHECK(b->out.transmit[0] && b->core.log_count == 0);
        }
        printf("        slot %u%s as the module: 10 s forwarded, longest silence of its side %.1f ms\n", MODULE[i][0],
               MODULE[i][0] == MODULE[i][1] ? "" : " and one more", (double)longest / 1e3);
    }
}

static void replay_faults(void)
{
    board *b = replay_board(17, 17);
    b->silent[0][SC_MODULE] = true;
    board_run(b, 21000);
    CHECK(latched(&b->core, SC_SILENT) && last_record(&b->core)->reason == SC_SILENT);

    b = replay_board(17, 17);
    b->silent[0][SC_CAR] = b->silent[0][SC_MODULE] = true; /* the whole bus is silent */
    board_run(b, 21000);
    CHECK(latched(&b->core, SC_SILENT));

    b = replay_board(17, 17);
    b->damage[0][SC_CAR] = b->damage[0][SC_MODULE] = 2;
    board_run(b, 1000000);
    CHECK(b->out.transmit[0]);
    b->damage[0][SC_CAR] = 3;
    board_run(b, 5000);
    CHECK(latched(&b->core, SC_DAMAGED));

    b = replay_board(17, 17);
    b->damage[0][SC_MODULE] = FOREVER; /* only the module's frames, with dozens of good ones between them */
    board_run(b, 20000);
    CHECK(b->out.requests == 0);

    double worst = 0;
    for (uint32_t when = 0; when < 60; when++) {
        b = replay_board(17, 17);
        board_run(b, when * 5300);
        b->coil_open[0] = true; /* the relay falls back */
        board_run(b, 20000);
        CHECK(latched(&b->core, SC_DAMAGED));
        worst = b->fight_us[0] / 1e3 > worst ? b->fight_us[0] / 1e3 : worst;
    }
    printf("        relay falls back: the board disturbs the bus for %.1f ms at most\n", worst);
}

static void replay_one_sender_missing_is_not_seen(void)
{
    /* A limit of the method: on a side with many senders, the loss of one of them does not end the split */
    board *b = replay_board(17, 17);
    b->silent_id = 6;
    board_run(b, 1000000);
    CHECK(b->out.transmit[0]);
}

#else /* SC_LISTEN_ONLY */

static void listen_never_requests(void)
{
    /* The same board and car on which the normal build forwards on both links after about 1.2 s */
    static board b;
    board_init(&b);
    b.wish[0] = b.wish[1] = true;
    for (int i = 0; i < 100000; i++) {
        board_run(&b, 100);
        CHECK(b.out.requests == 0 && !b.out.transmit[0] && !b.out.transmit[1]);
        CHECK(b.out.stbn || !b.running);
    }
    CHECK(b.resets == 0 && b.out.mode == SC_BYPASS && !b.out.faults); /* the kicks go on */
    CHECK(!(b.out.missing & ~SC_NEEDS_TEST));
}

static void listen_every_start(void)
{
    for (int start = 0; start < 3; start++)
        for (int kept = 0; kept < 256; kept++) {
            rig r;
            rig_init(&r, 0);
            sc_init(&r.core, &(sc_settings){.cycle_us = 5000, .temp_limit = 600, .link_used = {true, true}}, 0, (sc_start)start,
                    (uint8_t)kept);
            r.in.wish[0] = r.in.wish[1] = true;
            rig_run(&r, 700000);
            CHECK(r.watched.splits == 0 && r.watched.last_kick > 600000);
        }
}

static void listen_even_with_a_wrong_state(void)
{
    rig r;
    rig_init(&r, 0);
    for (unsigned requests = 0; requests < 8; requests++) {
        r.core.requests = (uint8_t)requests;
        r.core.link[0].split = r.core.link[1].split = true;
        r.core.link[0].proven = r.core.link[1].proven = true;
        r.core.link[0].transmit = r.core.link[1].transmit = true;
        r.in.wish[0] = r.in.wish[1] = true;
        r.in.coil_sense = requests & 6;
        rig_step(&r, 100); /* watch() checks the outputs */
    }
}

static void listen_random(void)
{
    uint32_t x = 815;
    static rig r;
    for (int start = 0; start < 2000; start++) {
        rig_init(&r, next_random(&x));
        r.in.wish[0] = r.in.wish[1] = true;
        for (int i = 0; i < 700; i++) {
            const uint32_t dice = next_random(&x);
            bool *const pins[] = {&r.in.hwok, &r.in.wd_set1, &r.in.ignition, &r.in.coil_sense, &r.in.standing_still,
                                  &r.quiet[0][0], &r.quiet[1][1], &r.in.events_lost};
            if (start % 2 && dice % 64 == 0)
                *pins[dice / 64 % 8] ^= true;
            rig_step(&r, 1000);
        }
        CHECK(r.watched.splits == 0);
    }
}

#endif

int main(int argc, char **argv)
{
    static const struct {
        const char *name;
        void (*run)(void);
    } TESTS[] = {
#define T(f) {#f, f}
#ifndef SC_LISTEN_ONLY
        T(rule1_first_kick), T(rule1_kicks_fit_the_watchdog), T(rule2_kick_only_when_alive),
        T(rule2_supply_fault_does_not_stop_the_kicks), T(rule2_and_3_split_needs_reports_and_steps),
        T(rule4_starts_in_bypass), T(rule4_conditions_stable_for_500_ms), T(rule4_every_condition_is_needed),
        T(rule4_keeps_checking), T(rule4_driving_does_not_end_a_split), T(rule5_no_transmit_before_10_ms),
        T(rule5_and_7_time_of_the_proof), T(rule6_lets_go_of_both_links), T(rule6_silence_15_ms),
        T(rule6_own_frames_are_not_a_sign_of_life), T(rule6_late_reports_do_not_hide_silence), T(rule6_three_damaged_frames),
        T(rule6_impossible_frames_are_damaged), T(rule6_bus_hangs_low), T(rule6_bypass_is_proven_after_letting_go),
        T(rule7_not_moved), T(rule7_silent_side_is_no_proof), T(rule7_the_other_link_has_to_be_proven_too), T(rule7_damaged_frame_during_the_proof),
        T(rule7_unclear_traffic_ends_the_split), T(rule7_old_proof_is_not_kept), T(rule6_reports_that_prove_nothing),
        T(rule6_one_step_hides_nothing),
        T(rule7_multiplexed_frames_are_too_rare), T(rule7_reports_later_than_2_ms_prove_nothing),
        T(rule7_what_counts_as_the_same_frame), T(rule7_unclear_traffic_is_no_proof_of_bypass),
        T(rule7_more_frames_than_there_is_room_for), T(rule7_one_queue_lags_behind), T(rule7_receivers_with_a_shared_lock),
        T(rule7_unmarked_echo_is_noticed), T(rule8_order_of_the_start_test), T(rule8_alone_frames),
        T(rule8_stops_when_the_car_moves), T(rule9_commands), T(rule10_temperature), T(watchdog_test_500_ms),
        T(start_only_after_power_off), T(time_survives_32_bits), T(time_never_goes_backwards), T(log_keeps_every_reason),
        T(table_power_lost), T(table_one_input_fails), T(table_supply_low), T(table_firmware_hangs),
        T(table_watchdog_switched_off), T(table_core1_hangs), T(table_coil_switch_shorted), T(table_usb_only),
        T(weakness2_relay_does_not_switch), T(weakness2_relay_falls_back), T(weakness5_transceiver_drops_out),
        T(weakness6_stuck_request), T(weakness6_bridge_to_bge), T(weakness6_hwok_stuck_is_not_seen),
        T(weakness6_bridge_at_u11), T(weakness6_bge_stuck), T(weakness6_transmitter_stays_enabled),
        T(weakness7_welded_contacts), T(weakness12_no_reset), T(coil_sense_during_a_split), T(random_faults),
        T(random_inputs), T(frame_check_known_frame), T(recording_frame_check), T(replay_healthy), T(replay_faults),
        T(replay_one_sender_missing_is_not_seen),
#else
        T(listen_never_requests), T(listen_every_start), T(listen_even_with_a_wrong_state), T(listen_random),
#endif
    };
    const unsigned n = sizeof TESTS / sizeof *TESTS;
    setvbuf(stdout, NULL, _IOLBF, 0);
    recording = argc > 1 ? argv[1] : "";
    for (unsigned i = 0; i < n; i++) {
        running = TESTS[i].name;
        TESTS[i].run();
        printf("ok      %s\n", running);
    }
    printf("%u tests passed%s. Computer only: nothing here has run on a board.\n", n,
#ifdef SC_LISTEN_ONLY
           " with SC_LISTEN_ONLY"
#else
           ""
#endif
    );
    return 0;
}
