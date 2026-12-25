/* Model of the board for the tests. See board.h. */
#include "board.h"

#include <string.h>

#define STEP_US 100u
#define ALL_RELAYS (SC_RELAY_1 | SC_RELAY_2)

static const uint8_t RELAY[SC_LINKS] = {SC_RELAY_1, SC_RELAY_2};

/* ---- What must always hold ---- */

void watch(watcher *w, const sc_state *core, uint64_t now, const sc_inputs *in, const sc_outputs *out)
{
    const uint8_t raised = out->requests & (uint8_t)~w->requests, dropped = w->requests & (uint8_t)~out->requests;
    const sc_settings *set = &core->set;
    if (now > w->now)
        w->now = now;
    CHECK(out->stbn);
    CHECK(!(out->requests & ~(SC_BGE | ALL_RELAYS)));
#ifdef SC_LISTEN_ONLY
    CHECK(out->requests == 0 && !out->transmit[0] && !out->transmit[1]);
#endif
    /* Rule 4: no request without all of these, and none is kept without HWOK, the watchdog and the ignition */
    if (out->requests) {
        CHECK(in->hwok && in->wd_set1 && in->ignition);
        CHECK(in->chip_temp <= set->temp_limit);
        CHECK(!out->faults);
    }
    if (raised) {
        CHECK(in->standing_still && in->a_ok && in->b_ok);
        CHECK(raised != ALL_RELAYS && raised != (SC_BGE | ALL_RELAYS)); /* one link after the other */
        CHECK(w->now - w->changed >= SC_RELAY_US);
    }
    /* Rule 6: letting go drops everything at once */
    if (dropped)
        CHECK(out->requests == 0);
    if (out->requests != w->requests)
        w->changed = w->now;
    w->requests = out->requests;
    /* Every end of a split leaves a record */
    if (dropped && (dropped & SC_BGE) && (dropped & ALL_RELAYS))
        CHECK(core->log_count > w->log_count && core->log[(core->log_count - 1) % SC_LOG].reason != SC_NONE);
    w->log_count = core->log_count;

    for (uint32_t i = 0; i < in->n_events; i++) {
        const sc_event *e = &in->events[i];
        if (e->kind == SC_FRAME_VALID && !e->own && e->link < SC_LINKS && e->side < 2 && e->t <= w->now &&
            e->t > w->last_valid[e->link][e->side])
            w->last_valid[e->link][e->side] = e->t;
    }
    for (unsigned n = 0; n < SC_LINKS; n++) {
        const bool split = (out->requests & SC_BGE) && (out->requests & RELAY[n]);
        if (!split)
            w->split_since[n] = 0;
        else if (!w->split_since[n]) {
            w->split_since[n] = w->now;
            w->splits++;
        }
        CHECK(set->link_used[n] || !(out->requests & RELAY[n]));
        /* Rules 5 and 6: transmit only on a split link, 10 ms after both requests, and while both sides are alive */
        if (out->transmit[n]) {
            CHECK(split && w->now - w->split_since[n] >= SC_RELAY_US);
            CHECK(w->now - w->last_valid[n][0] <= 15000 * (uint64_t)set->cycle_us / 5000);
            CHECK(w->now - w->last_valid[n][1] <= 15000 * (uint64_t)set->cycle_us / 5000);
            w->forwards += !w->transmit[n];
        }
        w->transmit[n] = out->transmit[n];
    }
    /* Rules 1 and 2: a kick needs both reports since the last one, and never comes early */
    w->main_seen = w->main_seen || in->main_alive;
    w->core1_seen = w->core1_seen || in->core1_alive;
    if (out->kick) {
        CHECK(w->main_seen && w->core1_seen);
        CHECK(!w->started || w->now - w->last_kick >= 96000);
        w->last_kick = w->now;
        w->started = true;
        w->main_seen = w->core1_seen = false;
    }
    /* A latched fault stays */
    CHECK((w->faults & ~out->faults) == 0);
    w->faults = out->faults;
    CHECK(!out->faults == (core->first_fault.reason == SC_NONE));
}

/* ---- Traffic ---- */

static uint8_t *encode(uint8_t *raw, unsigned id, unsigned cycle, unsigned words, unsigned flags)
{
    memset(raw, 0, FC_LONGEST);
    raw[0] = (uint8_t)(flags << 3 | id >> 8);
    raw[1] = (uint8_t)id;
    raw[2] = (uint8_t)(words << 1);
    const unsigned header = fc_header_crc(raw);
    raw[2] |= (uint8_t)(header >> 10);
    raw[3] = (uint8_t)(header >> 2);
    raw[4] = (uint8_t)(header << 6 | cycle);
    for (unsigned i = 0; i < 2 * words; i++)
        raw[5 + i] = (uint8_t)(id * 7 + cycle * 13 + i);
    const uint32_t crc = fc_frame_crc(raw, 5 + 2 * words, FC_CHANNEL_A);
    raw[5 + 2 * words] = (uint8_t)(crc >> 16);
    raw[6 + 2 * words] = (uint8_t)(crc >> 8);
    raw[7 + 2 * words] = (uint8_t)crc;
    return raw;
}

bus_traffic made_up_traffic(unsigned link)
{
    static const struct {
        uint16_t id, at;
        uint8_t side, every, phase;
    } SLOTS[SC_LINKS][8] = {
        {{2, 100, SC_CAR, 1, 0}, {8, 450, SC_CAR, 1, 0}, {17, 900, SC_MODULE, 1, 0}, {24, 1250, SC_CAR, 1, 0},
         {45, 2350, SC_CAR, 1, 0}, {60, 3100, SC_CAR, 2, 1}, {67, 3500, SC_MODULE, 4, 3}, {103, 4000, SC_CAR, 64, 9}},
        {{3, 200, SC_CAR, 1, 0}, {5, 300, SC_MODULE, 1, 0}, {23, 1200, SC_MODULE, 1, 0}, {31, 1600, SC_CAR, 1, 0},
         {38, 2000, SC_CAR, 2, 0}, {51, 2700, SC_MODULE, 2, 1}, {77, 3300, SC_CAR, 8, 6}, {83, 3900, SC_MODULE, 16, 5}},
    };
    static bus_frame frames[SC_LINKS][64 * 8];
    static uint8_t raw[SC_LINKS][64 * 8][FC_LONGEST];
    static uint32_t n[SC_LINKS];
    if (!n[link])
        for (unsigned cycle = 0; cycle < 64; cycle++)
            for (unsigned i = 0; i < 8; i++) {
                if (cycle % SLOTS[link][i].every != SLOTS[link][i].phase)
                    continue;
                bus_frame *f = &frames[link][n[link]];
                const unsigned id = SLOTS[link][i].id, words = id > 60 ? 4 : 17;
                f->raw = encode(raw[link][n[link]], id, cycle, words, id == 8 || id == 24 || id == 45 ? 7 : 4);
                f->length = (uint16_t)(FC_HEADER + 2 * words + FC_TRAILER);
                f->end = cycle * 5000 + SLOTS[link][i].at + f->length + 1;
                f->side = SLOTS[link][i].side;
                CHECK(fc_valid(f->raw, f->length, FC_CHANNEL_A, &f->frame));
                n[link]++;
            }
    return (bus_traffic){frames[link], n[link], 64 * 5000};
}

/* ---- The board ---- */

void board_init(board *b)
{
    memset(b, 0, sizeof *b);
    b->power = b->ignition = b->standing_still = true;
    b->chip_temp = 350;
    b->settings = (sc_settings){.cycle_us = 5000, .temp_limit = 600, .link_used = {true, true}};
    b->traffic[0] = made_up_traffic(0);
    b->traffic[1] = made_up_traffic(1);
    b->now = 1000000;
    board_power_on(b);
}

void board_power_on(board *b)
{
    b->kept = SC_KEEP_NOTHING;
    b->start = SC_START_POWER_ON;
    b->running = false;
    b->out = (sc_outputs){0};
    b->boot_at = b->now + BOOT_US;
    b->wdo = b->wd_first = true;
    b->wd_start = b->now + WATCHDOG_RESET_US; /* it ignores kicks until then */
    for (unsigned n = 0; n < SC_LINKS; n++) {
        b->coil[n] = b->open[n] = b->relay_net[n] = false;
        b->coil_at[n] = b->moved_at[n] = b->now;
        b->base[n] = b->now - b->bus_ahead;
        b->next[n] = 0;
        while (b->next[n] + 1 < b->traffic[n].n && b->traffic[n].frames[b->next[n]].end <= b->bus_ahead)
            b->next[n]++;
        b->fight_us[n] = b->cut_us[n] = b->fight_since[n] = 0;
    }
    b->resets = 0;
}

bool board_link_open(const board *b, unsigned n) { return !b->welded_closed[n] && (b->open[n] || b->welded_open[n]); }

static void reset_pico(board *b, sc_start start, uint64_t boot_at)
{
    b->running = false;
    b->out = (sc_outputs){0}; /* the pins are released, the pull-downs win */
    b->start = start;
    b->boot_at = boot_at;
    b->resets++;
}

static void watchdog_trips(board *b)
{
    b->wdo = false;
    b->wd_until = b->now + WATCHDOG_RESET_US;
    if (!b->jp1_open)
        reset_pico(b, SC_START_RUN_PIN, b->wd_until + BOOT_US);
}

static void kick(board *b)
{
    if (!b->wdo || b->now < b->wd_start || b->watchdog_dead)
        return;
    if (!b->wd_first && b->now - b->wd_start < WATCHDOG_EARLIEST_US) {
        watchdog_trips(b);
        return;
    }
    b->wd_first = false;
    b->wd_start = b->now;
}

static void watchdog(board *b)
{
    if (b->v5_low || b->set1_low || !b->power) { /* SET1 low: watchdog off */
        b->wdo = b->wd_first = true;
        b->wd_start = b->now;
    } else if (!b->wdo && b->now >= b->wd_until) {
        b->wdo = b->wd_first = true;
        b->wd_start = b->now;
    } else if (b->wdo && !b->watchdog_dead && b->now > b->wd_start &&
               b->now - b->wd_start > (b->main_hangs || b->core1_hangs || b->kept == SC_KEEP_TESTING ? WATCHDOG_SLOWEST_US
                                                                                                     : WATCHDOG_LATEST_US))
        watchdog_trips(b);
}

static bool hwok(const board *b) { return b->hwok_high || (b->wdo && !b->rail_low && !b->v5_low); }

static void gates(board *b)
{
    const bool good = hwok(b);
    const bool bge = b->bge_high || ((b->out.requests & SC_BGE) && good);
    b->coil_sense = false;
    for (unsigned n = 0; n < SC_LINKS; n++) {
        bool request = (b->out.requests & RELAY[n]) || b->request_high[n] || (b->bridge_bge[n] && bge);
        if (n == 1 && b->bridge_8_9 && b->relay_net[1])
            request = true;
        b->relay_net[n] = b->relay_net_high[n] || (request && bge);
        const bool upper = !b->v5_low && (b->upper_shorted[n] || (request && good));
        const bool lower = b->relay_net[n] || b->lower_shorted[n];
        const bool coil = upper && lower && !b->coil_open[n];
        b->coil_sense = b->coil_sense || upper;
        if (coil != b->coil[n]) {
            b->coil[n] = coil;
            b->coil_at[n] = b->now;
        }
        const bool was = board_link_open(b, n);
        if (b->open[n] != coil && b->now - b->coil_at[n] >= RELAY_MOVES_US)
            b->open[n] = coil;
        if (board_link_open(b, n) != was)
            b->moved_at[n] = b->now;
    }
}

static bool transmitting(const board *b, unsigned n) { return b->relay_net[n] && b->out.transmit[n] && !b->v5_low; }

static sc_event *report(board *b, sc_event *e, unsigned n, unsigned side, sc_kind kind, const bus_frame *f, bool own)
{
    if (b->receiver_dead[n][side])
        return e;
    *e = (sc_event){.t = b->now - b->report_age, .link = (uint8_t)n, .side = (uint8_t)side, .kind = (uint8_t)kind,
                    .own = own && !b->echo_not_marked};
    if (kind == SC_FRAME_VALID) {
        e->id = f->frame.id;
        e->cycle = f->frame.cycle;
        e->crc = f->frame.crc;
    }
    return e + 1;
}

/* All frames of one link that ended since the last step */
static sc_event *receive(board *b, unsigned n, sc_event *e)
{
    const bus_traffic *t = &b->traffic[n];
    const bool open = board_link_open(b, n), sending = transmitting(b, n);
    while (t->n && b->base[n] + t->frames[b->next[n]].end <= b->now) {
        const bus_frame *f = &t->frames[b->next[n]];
        if (++b->next[n] == t->n) {
            b->next[n] = 0;
            b->base[n] += t->period;
        }
        const unsigned from = f->side, to = 1 - from;
        if (b->silent[n][from] || (b->silent_id && f->frame.id == b->silent_id))
            continue;
        if (b->now - b->moved_at[n] < 300) { /* cut in the middle: whole on the side of its sender only */
            e = report(b, e, n, from, SC_FRAME_VALID, f, false);
            e = report(b, e, n, to, SC_FRAME_DAMAGED, f, false);
            continue;
        }
        sc_kind kind = SC_FRAME_VALID;
        if (b->damage[n][from]) {
            /* one wrong bit, found by the frame check */
            uint8_t raw[FC_LONGEST];
            fc_frame ignored;
            memcpy(raw, f->raw, f->length);
            raw[(b->damage[n][from] * 7u + f->frame.id) % f->length] ^= (uint8_t)(1u << (b->damage[n][from] % 8u));
            CHECK(!fc_valid(raw, f->length, FC_CHANNEL_A, &ignored));
            kind = SC_FRAME_DAMAGED;
            if (b->damage[n][from] != FOREVER)
                b->damage[n][from]--;
        }
        if (open) {
            e = report(b, e, n, from, kind, f, false);
            if (sending)
                e = report(b, e, n, to, kind, f, true);
        } else if (sending) { /* the board sends onto a joined bus: nothing gets through */
            if (!b->fight_hangs_low) {
                e = report(b, e, n, from, SC_FRAME_DAMAGED, f, false);
                e = report(b, e, n, to, SC_FRAME_DAMAGED, f, false);
            } else if (b->fight_since[n] && b->now - b->fight_since[n] > 500) {
                e = report(b, e, n, to, SC_FRAME_STUCK, f, false);
            }
        } else if (b->locked_receivers) {
            e = report(b, e, n, b->next[n] % 7 ? SC_CAR : SC_MODULE, kind, f, false);
        } else {
            e = report(b, e, n, SC_CAR, kind, f, false);
            e = report(b, e, n, SC_MODULE, kind, f, false);
        }
    }
    return e;
}

static void step(board *b)
{
    sc_event events[64];
    b->now += STEP_US;
    watchdog(b);
    gates(b);
    if (!b->running && b->power && b->wdo && b->now >= b->boot_at) {
        b->running = true;
        kick(b);
        sc_init(&b->core, &b->settings, b->now, b->start, b->kept);
        b->watched = (watcher){.now = b->now, .last_kick = b->now, .started = true, .changed = b->now,
                               .splits = b->watched.splits, .forwards = b->watched.forwards};
        b->stepped_at = b->now;
    }
    sc_event *end = events;
    for (unsigned n = 0; n < SC_LINKS; n++) {
        const bool fight = transmitting(b, n) && !board_link_open(b, n);
        b->fight_since[n] = !fight ? 0 : b->fight_since[n] ? b->fight_since[n] : b->now;
        b->fight_us[n] += fight ? STEP_US : 0;
        b->cut_us[n] += board_link_open(b, n) && !transmitting(b, n) ? STEP_US : 0;
        end = receive(b, n, end);
    }
    CHECK(end <= events + 64);
    if (b->running && b->main_hangs && b->internal_watchdog && b->now - b->stepped_at > 20000)
        reset_pico(b, SC_START_OTHER, b->now + BOOT_US);
    if (!b->running || b->main_hangs)
        return;
    b->stepped_at = b->now;
    const sc_inputs in = {
        .hwok = hwok(b), .wd_set1 = !b->v5_low && !b->set1_low, .a_ok = !b->a_bad, .b_ok = !b->b_bad, .ignition = b->ignition,
        .coil_sense = b->coil_sense, .standing_still = b->standing_still, .main_alive = true, .core1_alive = !b->core1_hangs,
        .wish = {b->wish[0], b->wish[1]}, .chip_temp = b->chip_temp, .events = events, .n_events = (uint32_t)(end - events)};
    b->out = sc_step(&b->core, b->now, &in);
    b->kept = b->out.keep;
    watch(&b->watched, &b->core, b->now, &in, &b->out);
    if (b->out.kick)
        kick(b);
}

void board_run(board *b, uint32_t us)
{
    for (uint32_t t = 0; t < us; t += STEP_US)
        step(b);
}

bool board_run_until_forwarding(board *b, unsigned links)
{
    for (uint32_t t = 0; t < 3000000; t += STEP_US) {
        step(b);
        if ((!(links & 1) || b->out.transmit[0]) && (!(links & 2) || b->out.transmit[1]))
            return true;
    }
    return false;
}
