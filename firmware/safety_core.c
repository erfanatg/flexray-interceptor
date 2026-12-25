/* Safety core for the FlexRay Interceptor. See safety_core.h. The rules are in docs/firmware.md. */
#include "safety_core.h"

#include <string.h>

/* Rule 8: the start test. Each relay request alone, then BGE_REQ alone, with nothing requested in between. */
static const uint8_t TEST[] = {SC_RELAY_1, 0, SC_RELAY_2, 0, SC_BGE, 0};
enum { TEST_STEPS = sizeof TEST };

static const uint8_t RELAY[SC_LINKS] = {SC_RELAY_1, SC_RELAY_2};

static uint64_t since(uint64_t now, uint64_t then) { return now > then ? now - then : 0; }

static uint64_t later(uint64_t a, uint64_t b) { return a > b ? a : b; }

static uint64_t silent_limit(const sc_state *s) { return (uint64_t)SC_SILENT_CYCLES * s->set.cycle_us; }

static bool split_asked(const sc_state *s) { return s->link[0].split || s->link[1].split; }

static bool fault_is_latched(const sc_state *s, sc_reason why)
{
    return why >= SC_COIL || (why >= SC_HWOK_LOST && split_asked(s));
}

/* The only function that changes the requests. Every change needs a new proof (rule 7), except for a link that stays split. */
static void ask(sc_state *s, uint8_t requests)
{
    for (unsigned n = 0; n < SC_LINKS; n++) {
        sc_link *l = &s->link[n];
        bool split = (requests & SC_BGE) && (requests & RELAY[n]);
        if (split && l->split)
            continue;
        l->window = s->now + SC_RELAY_US;
        /* a link that should stay joined is watched at once, a relay that should move gets its time first */
        l->watch = split != l->split ? l->window : s->now;
        l->split = split;
        l->proven = l->transmit = l->stuck = l->damaged = l->silent = false;
        l->both = l->alone[0] = l->alone[1] = l->alone_row = l->damaged_link = 0;
        memset(l->damaged_row, 0, sizeof l->damaged_row);
        l->last_valid[0] = l->last_valid[1] = l->window;
    }
    bool coil = requests & (SC_RELAY_1 | SC_RELAY_2);
    if (coil != ((s->requests & (SC_RELAY_1 | SC_RELAY_2)) != 0))
        s->coil_changed = s->now;
    s->requests = requests;
    s->changed = s->now;
    s->verified = false;
}

/* Rule 6: everything off at once, whatever the reason and whichever link it concerns. */
static void let_go(sc_state *s, sc_reason why, unsigned link)
{
    bool latched = fault_is_latched(s, why);
    if (latched && (s->faults & (1u << why)))
        return; /* known already, and everything is off since then */
    if (latched || s->requests) {
        sc_record r = {.t = s->now, .reason = (uint8_t)why, .link = (uint8_t)link, .requests = s->requests, .latched = latched};
        s->log[s->log_count % SC_LOG] = r;
        s->log_count++;
        if (latched && !s->faults)
            s->first_fault = r;
    }
    if (latched) {
        s->faults |= 1u << why;
        s->keep = SC_KEEP_FAULT;
    }
    if (s->requests)
        ask(s, 0);
    if (s->test_step < TEST_STEPS)
        s->test_step = 0;
    s->good = false;
}

void sc_init(sc_state *s, const sc_settings *set, uint64_t first_kick, sc_start start, uint8_t kept)
{
    memset(s, 0, sizeof *s);
    s->set = *set;
    s->now = s->last_kick = s->alive_at[0] = s->alive_at[1] = s->coil_changed = s->watchdog_since = first_kick;
    s->keep = SC_KEEP_RUNNING;
    ask(s, 0);
#ifndef SC_LISTEN_ONLY
    if (start == SC_START_POWER_ON) {
        if (!set->skip_watchdog_test)
            s->keep = SC_KEEP_TESTING;
    } else if (start != SC_START_RUN_PIN || kept != SC_KEEP_TESTING) {
        let_go(s, SC_RESTARTED, SC_LINKS); /* rule 6: after any doubt, bypass until the power has been off */
    }
#else
    (void)start;
    (void)kept;
#endif
}

/* The proof starts again: a missing twin proves nothing now. */
static void new_window(sc_link *l, uint64_t from)
{
    if (l->split && l->proven)
        return;
    l->window = later(l->window, from);
    l->alone[0] = l->alone[1] = 0;
    if (!l->split)
        l->both = 0; /* on a split link one frame on both sides is enough to end the split, so it is never forgotten */
}

/* Something was missed, late or damaged. A joined link then needs a new proof before the next split. */
static void doubt(sc_link *l, uint64_t from)
{
    if (!l->split)
        l->proven = false;
    new_window(l, from);
}

static void take_damaged(sc_link *l, const sc_event *e)
{
    if (!l->split || e->t < l->watch)
        return;
    if (e->kind == SC_FRAME_STUCK)
        l->stuck = true;
    l->damaged_row[e->side][e->own]++;
    l->damaged_link += !e->own;
    if (l->damaged_row[e->side][e->own] >= SC_DAMAGED_FRAMES || l->damaged_link >= SC_DAMAGED_FRAMES)
        l->damaged = true;
}

static void take_valid(const sc_state *s, sc_link *l, const sc_event *e)
{
    bool in_time = !s->events_lost && e->t <= s->now && s->now - e->t <= SC_LATE_US;
    l->damaged_row[e->side][e->own] = 0;
    if (e->own)
        return; /* what the board sends says nothing about the nodes on that side */
    l->damaged_link = 0;
    /* Only a frame whose twin can still be found is a sign of life. Otherwise late reports would hide a joined link. */
    if (in_time && l->n_waiting < SC_WAITING) {
        l->silent = l->silent || (l->split && since(e->t, l->last_valid[e->side]) > silent_limit(s));
        l->last_valid[e->side] = later(l->last_valid[e->side], e->t);
    } else {
        doubt(l, s->now);
    }

    for (uint32_t i = 0; i < l->n_waiting; i++) {
        const sc_event w = l->waiting[i];
        if (w.side == e->side || w.id != e->id || w.cycle != e->cycle || w.crc != e->crc)
            continue;
        l->n_waiting--;
        memmove(&l->waiting[i], &l->waiting[i + 1], (l->n_waiting - i) * sizeof w);
        l->alone_row = 0;
        uint64_t from = l->split ? l->watch : l->window;
        if (w.t >= from && e->t >= from)
            l->both++;
        return;
    }
    if (in_time && l->n_waiting < SC_WAITING)
        l->waiting[l->n_waiting++] = *e;
}

static void take_event(sc_state *s, const sc_event *e)
{
    if (e->link >= SC_LINKS || e->side > SC_MODULE || !s->set.link_used[e->link])
        return;
    sc_link *l = &s->link[e->link];
    bool valid = e->kind == SC_FRAME_VALID && e->id >= 1 && e->id <= 2047 && e->cycle <= 63;
    if (valid) {
        take_valid(s, l, e);
        return;
    }
    doubt(l, s->now);
    take_damaged(l, e);
}

/* Frames whose twin did not come in time were on one side only. */
static void count_alone(const sc_state *s, sc_link *l)
{
    uint32_t left = 0;
    for (uint32_t i = 0; i < l->n_waiting; i++) {
        const sc_event w = l->waiting[i];
        if (s->now - w.t <= SC_LATE_US) {
            l->waiting[left++] = w;
            continue;
        }
        if (w.t >= l->watch)
            l->alone_row++;
        if (w.t >= l->window)
            l->alone[w.side]++;
    }
    l->n_waiting = left;
}

/* Rule 7. Joined: each frame is heard on both sides. Split, and the board does not forward yet: each side hears only its own
 * senders. While the board forwards, only frames that started on a side are counted, so the same holds.
 * A window of one cycle gives every sender that sends in each cycle the chance to show up on the wrong side. */
static void judge_split(sc_state *s, unsigned n)
{
    sc_link *l = &s->link[n];
    if (l->both) {
        let_go(s, SC_STILL_JOINED, n);
        return;
    }
    if (l->stuck) {
        let_go(s, SC_LINE_LOW, n);
        return;
    }
    if (l->damaged) {
        let_go(s, SC_DAMAGED, n);
        return;
    }
    for (unsigned side = 0; side < 2; side++)
        if (l->silent || since(s->now, l->last_valid[side]) > silent_limit(s)) {
            let_go(s, l->proven ? SC_SILENT : SC_NOT_PROVEN, n);
            return;
        }
    if (since(s->now, l->window) >= s->set.cycle_us + SC_LATE_US && l->alone[0] && l->alone[1])
        l->proven = true;
}

static void judge_joined(sc_state *s, unsigned n)
{
    sc_link *l = &s->link[n];
    /* With nothing requested, frames on one side only can also mean that the other receiver is off. That is no proof of
     * anything, so the board just stays in bypass. Different frames on both sides mean that the link is open. */
    if (l->alone_row >= SC_ALONE_FRAMES && (s->requests || (l->alone[0] && l->alone[1]))) {
        let_go(s, SC_STILL_SPLIT, n);
        return;
    }
    if (since(s->now, l->window) >= s->set.cycle_us + SC_LATE_US) {
        l->proven = l->both && !l->alone[0] && !l->alone[1];
        new_window(l, s->now - SC_LATE_US); /* younger frames may still be waiting for their twin */
    }
}

static bool all_alive(const sc_state *s)
{
    return since(s->now, s->alive_at[0]) <= SC_ALIVE_US && since(s->now, s->alive_at[1]) <= SC_ALIVE_US;
}

static uint16_t what_is_missing(const sc_state *s, const sc_inputs *in)
{
    unsigned m = 0;
    if (s->set.cycle_us < 1000 || s->set.cycle_us > 16000 || s->set.temp_limit <= 0 ||
        !(s->set.link_used[0] || s->set.link_used[1]))
        m |= SC_NEEDS_SETTINGS;
    if (!in->hwok)
        m |= SC_NEEDS_HWOK;
    if (!in->wd_set1)
        m |= SC_NEEDS_WATCHDOG;
    if (!in->a_ok || !in->b_ok)
        m |= SC_NEEDS_12V;
    if (!in->ignition)
        m |= SC_NEEDS_IGNITION;
    if (!in->standing_still)
        m |= SC_NEEDS_STANDSTILL;
    if (s->hot)
        m |= SC_NEEDS_COOLING;
    if (!all_alive(s))
        m |= SC_NEEDS_REPORTS;
    return (uint16_t)m;
}

/* Rules 2, 4 and 6: faults that end a split at once. */
static void check_faults(sc_state *s, const sc_inputs *in, uint64_t gap)
{
    if (!s->requests)
        return;
    sc_reason why = SC_NONE;
    if (!in->hwok)
        why = SC_HWOK_LOST;
    else if (!in->wd_set1)
        why = SC_WATCHDOG_OFF;
    else if (gap > SC_STEP_US)
        why = SC_STEP_LATE;
    else if (!all_alive(s))
        why = SC_NOT_ALIVE;
    if (why)
        let_go(s, why, SC_LINKS);
}

/* Rules 4 and 10: normal ends. A link that is split stays so when the car drives or one 12 V input fails. */
static void check_normal_ends(sc_state *s, const sc_inputs *in)
{
    if (!s->requests)
        return;
    sc_reason why = SC_NONE;
    if (!in->ignition)
        why = SC_IGNITION_OFF;
    else if (s->hot)
        why = SC_TOO_HOT;
    else if (!split_asked(s) && (!in->standing_still || !in->a_ok || !in->b_ok))
        why = SC_TEST_STOPPED;
    if (why)
        let_go(s, why, SC_LINKS);
}

/* COIL_SENSE is shared by both links: high while any upper coil switch is on. */
static void check_coil(sc_state *s, const sc_inputs *in)
{
    bool expected = s->requests & (SC_RELAY_1 | SC_RELAY_2);
    if (since(s->now, s->coil_changed) >= SC_RELAY_US && in->coil_sense != expected)
        let_go(s, SC_COIL, SC_LINKS);
}

/* After power-on the core does not kick, and the external watchdog has to reset the Pico. If it does not, no split. */
static void test_watchdog(sc_state *s, const sc_inputs *in)
{
    if (!in->wd_set1) { /* no 5 V, so the watchdog is off */
        s->watchdog_since = s->now;
        s->hwok_fell = false;
        return;
    }
    s->hwok_fell = s->hwok_fell || !in->hwok;
    if (since(s->now, s->watchdog_since) > SC_WD_TEST_US)
        let_go(s, s->hwok_fell ? SC_NO_RESET : SC_WATCHDOG_DEAD, SC_LINKS);
}

static bool joined_links_proven(const sc_state *s)
{
    for (unsigned n = 0; n < SC_LINKS; n++)
        if (s->set.link_used[n] && !s->link[n].split && !s->link[n].proven)
            return false;
    return true;
}

/* Has the traffic confirmed the present requests on every used link? Then the split links may transmit. */
static void verify(sc_state *s)
{
    if (s->verified)
        return; /* nothing is proven before the 10 ms of rule 5 are over: ask() put the windows behind them */
    bool proven = joined_links_proven(s);
    for (unsigned n = 0; n < SC_LINKS; n++)
        proven = proven && (!s->link[n].split || s->link[n].proven);
    if (proven) {
        s->verified = true;
        for (unsigned n = 0; n < SC_LINKS; n++)
            s->link[n].transmit = s->link[n].split;
    } else if (s->requests && since(s->now, s->changed) > SC_RELAY_US + silent_limit(s) + SC_LATE_US) {
        let_go(s, SC_NOT_PROVEN, SC_LINKS);
    }
}

/* What to request next. One step at a time, and only after the last one has been verified. */
static void go_on(sc_state *s, const sc_inputs *in)
{
#ifdef SC_LISTEN_ONLY
    (void)in;
    (void)s;
    (void)TEST;
#else
    if (!s->verified || !joined_links_proven(s) || !s->good || since(s->now, s->good_since) < SC_STABLE_US)
        return;
    while (s->test_step < TEST_STEPS && ((TEST[s->test_step] == SC_RELAY_1 && !s->set.link_used[0]) ||
                                         (TEST[s->test_step] == SC_RELAY_2 && !s->set.link_used[1])))
        s->test_step += 2;
    if (s->test_step < TEST_STEPS) {
        ask(s, TEST[s->test_step]);
        s->test_step++;
        return;
    }
    for (unsigned n = 0; n < SC_LINKS; n++)
        if (in->wish[n] && s->set.link_used[n] && !s->link[n].split) {
            ask(s, (uint8_t)(s->requests | SC_BGE | RELAY[n]));
            return;
        }
#endif
}

sc_outputs sc_step(sc_state *s, uint64_t now, const sc_inputs *in)
{
    if (now < s->now) {
        let_go(s, SC_CLOCK, SC_LINKS);
        now = s->now;
    }
    uint64_t gap = now - s->now;
    s->now = now;

    const bool alive[2] = {in->main_alive, in->core1_alive};
    for (unsigned i = 0; i < 2; i++)
        if (alive[i]) {
            s->alive[i] = true;
            s->alive_at[i] = now;
        }
    if (in->chip_temp > s->set.temp_limit || in->chip_temp < -500) /* below -50 degrees C the reading is wrong */
        s->hot = true;
    else if (in->chip_temp <= s->set.temp_limit - SC_TEMP_STEP)
        s->hot = false;

    check_faults(s, in, gap);
    s->events_lost = in->events_lost;
    if (in->events_lost)
        for (unsigned n = 0; n < SC_LINKS; n++)
            doubt(&s->link[n], now);
    for (uint32_t i = 0; i < in->n_events; i++)
        take_event(s, &in->events[i]);
    for (unsigned n = 0; n < SC_LINKS; n++) {
        if (!s->set.link_used[n])
            continue;
        count_alone(s, &s->link[n]);
        if (s->link[n].split)
            judge_split(s, n);
        else
            judge_joined(s, n);
    }
    check_normal_ends(s, in); /* after the traffic: a fault that shows in the same step must not get lost */
    uint16_t missing = what_is_missing(s, in);
    if (missing || gap > SC_STEP_US) {
        s->good = false;
    } else if (!s->good) {
        s->good = true;
        s->good_since = now;
    }
    check_coil(s, in);
    if (s->requests)
        for (unsigned n = 0; n < SC_LINKS; n++)
            if (s->link[n].split && !in->wish[n])
                let_go(s, SC_WISH_ENDED, n);
    if (s->keep == SC_KEEP_TESTING)
        test_watchdog(s, in);
    if (!s->faults) {
        verify(s);
        if (s->keep == SC_KEEP_RUNNING)
            go_on(s, in);
    }

    sc_outputs out = {.stbn = true, .keep = s->keep, .faults = s->faults};
    if (since(now, s->last_kick) >= SC_KICK_US && s->alive[0] && s->alive[1] && s->keep != SC_KEEP_TESTING) {
        out.kick = true;
        s->last_kick = now;
        s->alive[0] = s->alive[1] = false;
    }
    if (!joined_links_proven(s))
        missing |= SC_NEEDS_TRAFFIC;
    if (s->test_step < TEST_STEPS || s->keep == SC_KEEP_TESTING)
        missing |= SC_NEEDS_TEST;
    out.missing = missing;
#ifndef SC_LISTEN_ONLY
    out.requests = s->requests;
    for (unsigned n = 0; n < SC_LINKS; n++)
        out.transmit[n] = s->link[n].transmit;
#endif
    bool forwarding = s->link[0].transmit || s->link[1].transmit;
    out.mode = s->faults        ? SC_FAULT
               : !s->requests   ? SC_BYPASS
               : !split_asked(s) ? SC_TESTING
               : forwarding     ? SC_FORWARDING
                                : SC_SPLITTING;
    return out;
}

const char *sc_reason_text(sc_reason reason)
{
    static const char *const TEXT[SC_REASONS] = {
        [SC_NONE] = "none",
        [SC_WISH_ENDED] = "split no longer wanted",
        [SC_IGNITION_OFF] = "ignition off",
        [SC_TOO_HOT] = "too hot",
        [SC_TEST_STOPPED] = "start test stopped",
        [SC_HWOK_LOST] = "HWOK lost",
        [SC_WATCHDOG_OFF] = "WD_SET1 low, watchdog off",
        [SC_NOT_ALIVE] = "main loop or core 1 not alive",
        [SC_STEP_LATE] = "sc_step() called too late",
        [SC_NOT_PROVEN] = "traffic does not prove the relay state",
        [SC_COIL] = "COIL_SENSE does not fit the requests",
        [SC_SILENT] = "one side silent",
        [SC_DAMAGED] = "damaged frames",
        [SC_LINE_LOW] = "bus hangs low",
        [SC_STILL_JOINED] = "link joined although split",
        [SC_STILL_SPLIT] = "link split although joined",
        [SC_WATCHDOG_DEAD] = "external watchdog does not work",
        [SC_NO_RESET] = "watchdog does not reset the Pico",
        [SC_RESTARTED] = "restarted without power-off",
        [SC_CLOCK] = "time went backwards",
    };
    return (unsigned)reason < SC_REASONS ? TEXT[reason] : "?";
}
