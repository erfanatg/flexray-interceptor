/* Safety core for the FlexRay Interceptor: decides when a link may be split and when to let go of it.
 *
 * It follows the rules in docs/firmware.md. It is NOT a firmware: it does not receive, forward or inject anything, and it
 * touches no pin. It has been tested on a computer only and has never run on a board.
 *
 * No SDK, no malloc, no floating point, no global variables. Call sc_init() once and sc_step() at least every 1 ms, always from
 * the same core and never from an interrupt. Times are 64-bit microseconds (time_us_64() on the Pico), so they do not wrap.
 *
 * What the caller has to do:
 *   Rule 1   Make the first falling edge on WDI as the very first action in main(), and pass its time to sc_init().
 *   Rule 3   Feed the internal watchdog directly after the outputs of sc_step() have been written, and nowhere else.
 *   Rule 5   Hold TXEN of both transceivers of a link high while transmit[link] is false, by an override that the forwarder
 *            cannot undo. First hold TXEN, then write the requests, all three with ONE register write.
 *   Rule 7   Use one receiver per side that works on its own. Receivers that share a lock (pico-flexray) report each frame of
 *            a joined link on one side only. The core then finds no proof and never splits.
 *   Rule 9   Send every command through command_check.h, and inject only while transmit[link] is true.
 */
#ifndef SAFETY_CORE_H
#define SAFETY_CORE_H

#include <stdbool.h>
#include <stdint.h>

enum { SC_LINKS = 2 };              /* index 0 is link 1 (J1), index 1 is link 2 (J3) */
enum { SC_CAR = 0, SC_MODULE = 1 }; /* the two sides of a link */

/* Bits of sc_outputs.requests */
#define SC_BGE 1u
#define SC_RELAY_1 2u
#define SC_RELAY_2 4u

/* Time limits in microseconds. The number after each one is the rule in docs/firmware.md. */
#define SC_KICK_US 96000u       /* 1: from one kick to the next. The external watchdog accepts 75 to 116 ms */
#define SC_ALIVE_US 20000u      /* 2, 3: a split link needs a report of the main loop and of core 1 at least this often */
#define SC_STEP_US 10000u       /* 3: a split link needs a call of sc_step() at least this often */
#define SC_STABLE_US 500000u    /* 4: all conditions good for this long before a split */
#define SC_RELAY_US 10000u      /* 5: from the request until the relay has moved. No frame counts as proof before that */
#define SC_LATE_US 2000u        /* 7: a frame has to be reported within this time after its end */
#define SC_WD_TEST_US 500000u   /* without kicks the external watchdog has to reset the Pico within this time (379 ms) */
#define SC_SILENT_CYCLES 3u     /* 6: longest silence of one side, in FlexRay cycles: 15 ms for a 5 ms cycle */
#define SC_DAMAGED_FRAMES 3u    /* 6: damaged frames in a row that end a split */
#define SC_ALONE_FRAMES 3u      /* 7: frames in a row on one side only that show an open link where a joined one is expected */
#define SC_TEMP_STEP 50         /* 10: 0.1 degrees C. After too hot, this much below the limit before the next split */

/* Why the core let go, or why it stays in bypass. The order matters, see fault_is_latched() in safety_core.c. */
typedef enum {
    SC_NONE = 0,
    /* Normal ends. The link can be split again when rule 4 is met. */
    SC_WISH_ENDED,
    SC_IGNITION_OFF,
    SC_TOO_HOT,
    SC_TEST_STOPPED, /* the car moved, or another condition went away during the start test */
    /* Latched if a link was split or being split. During the start test they only stop the test. */
    SC_HWOK_LOST,
    SC_WATCHDOG_OFF, /* WD_SET1 low */
    SC_NOT_ALIVE,    /* the main loop or core 1 did not report */
    SC_STEP_LATE,    /* sc_step() was called too late */
    SC_NOT_PROVEN,   /* the traffic did not show the state of a relay in time */
    /* Always latched, until the power has been off. */
    SC_COIL,          /* COIL_SENSE does not fit the requests */
    SC_SILENT,        /* no valid frame from one side, or only late or incomplete reports */
    SC_DAMAGED,       /* damaged frames in a row */
    SC_LINE_LOW,      /* the bus hangs low */
    SC_STILL_JOINED,  /* split requested, but both sides carry the same frames */
    SC_STILL_SPLIT,   /* bypass expected, but the sides carry different frames */
    SC_WATCHDOG_DEAD, /* start test: without kicks, HWOK did not fall */
    SC_NO_RESET,      /* start test: HWOK fell, but the Pico was not reset. JP1 open? */
    SC_RESTARTED,     /* the Pico was restarted while the power stayed on */
    SC_CLOCK,         /* the time went backwards */
    SC_REASONS
} sc_reason;

/* Bits of sc_outputs.missing: what a split is still waiting for */
#define SC_NEEDS_SETTINGS 1u /* cycle_us or temp_limit is not set, or no link is used */
#define SC_NEEDS_HWOK 2u
#define SC_NEEDS_WATCHDOG 4u
#define SC_NEEDS_12V 8u /* both inputs */
#define SC_NEEDS_IGNITION 16u
#define SC_NEEDS_STANDSTILL 32u
#define SC_NEEDS_COOLING 64u
#define SC_NEEDS_TRAFFIC 128u /* a used link has no traffic that proves the bypass */
#define SC_NEEDS_TEST 256u    /* the start test (rule 8) has not passed yet */
#define SC_NEEDS_REPORTS 512u /* the main loop or core 1 does not report */

typedef struct {
    uint32_t cycle_us;         /* FlexRay cycle of the car, 1000 to 16000. 5000 in the cars we know of */
    int16_t temp_limit;        /* 0.1 degrees C, chip temperature. The right value is not known yet: 0 = never split */
    bool link_used[SC_LINKS];  /* is anything connected to this link? A used link without traffic blocks every split */
    bool skip_watchdog_test;   /* do not test the external watchdog after power-on */
} sc_settings;

/* How the Pico was started. If in doubt, use SC_START_OTHER. */
typedef enum {
    SC_START_POWER_ON, /* the power has been off */
    SC_START_RUN_PIN,  /* reset through the RUN pin: the external watchdog */
    SC_START_OTHER     /* internal watchdog, debugger, software */
} sc_start;

/* sc_outputs.keep: store it whenever it changes, where a reset through RUN does not erase it, and pass it to sc_init(). On the
 * RP2350 that means flash: RUN erases all scratch registers. If the stored value is lost, the board stays in bypass. */
enum { SC_KEEP_NOTHING = 0, SC_KEEP_TESTING = 0xA1, SC_KEEP_RUNNING = 0xA2, SC_KEEP_FAULT = 0xA3 };

typedef enum {
    SC_FRAME_VALID,   /* header CRC and frame CRC are right. Null frames are valid frames */
    SC_FRAME_DAMAGED, /* a frame started and ended without being valid. Not the empty echo after a frame, not a symbol */
    SC_FRAME_STUCK    /* RXD or TXEN has been low for more than 0.5 ms. Report it in every step while it lasts. Needs a timer,
                       * because there is no frame end */
} sc_kind;

typedef struct {
    uint64_t t;    /* time of the frame's end, taken in the interrupt, on the same clock as sc_step() */
    uint32_t crc;  /* the 24-bit frame CRC. With id and cycle it tells whether two frames are the same */
    uint16_t id;   /* 1 to 2047 */
    uint8_t cycle; /* 0 to 63 */
    uint8_t link;  /* 0 or 1 */
    uint8_t side;  /* SC_CAR or SC_MODULE: the transceiver that heard it */
    uint8_t kind;  /* sc_kind */
    bool own;      /* the board itself was sending to this side: RXD repeats what the board sends */
} sc_event;

typedef struct {
    bool hwok, wd_set1, a_ok, b_ok, ignition, coil_sense; /* the pins, read together with one register read */
    bool standing_still; /* from a fresh and checked wheel speed. A missing or old value means false */
    bool main_alive;     /* the main loop has reported since the last step */
    bool core1_alive;    /* core 1 has reported since the last step. It must also do so while the bus sleeps */
    bool wish[SC_LINKS]; /* split this link */
    int16_t chip_temp;   /* 0.1 degrees C */
    const sc_event *events; /* everything that was received since the last step */
    uint32_t n_events;
    bool events_lost;       /* the queue was full, so events are missing. What did arrive then counts as no sign of life */
} sc_inputs;

typedef enum { SC_BYPASS, SC_TESTING, SC_SPLITTING, SC_FORWARDING, SC_FAULT } sc_mode;

typedef struct {
    bool kick;               /* make one falling edge on WDI now */
    bool stbn;               /* always true: with STBN low the receivers are off */
    uint8_t requests;        /* SC_BGE, SC_RELAY_1, SC_RELAY_2: write all three pins with one register write */
    bool transmit[SC_LINKS]; /* false: hold TXEN of both transceivers of this link high */
    uint8_t keep;            /* see SC_KEEP_... */
    uint8_t mode;            /* sc_mode, for a light or a display */
    uint16_t missing;        /* SC_NEEDS_... */
    uint32_t faults;         /* one bit per latched sc_reason: 1u << reason. Not 0 = bypass until the power has been off */
} sc_outputs;

/* One entry per let-go or fault */
typedef struct {
    uint64_t t;
    uint8_t reason;   /* sc_reason */
    uint8_t link;     /* 0 or 1, SC_LINKS if it concerns both */
    uint8_t requests; /* what was requested at that moment */
    bool latched;
} sc_record;

enum { SC_LOG = 8, SC_WAITING = 128 };

/* Everything below is private to safety_core.c, except log and log_count. */
typedef struct {
    bool split, proven, transmit;
    bool stuck, damaged, silent; /* seen since the last request. A good frame in the same step does not hide them */
    uint64_t watch;          /* frames that ended earlier say nothing about the present state of the relay */
    uint64_t window;         /* start of the present window of the proof, never before watch */
    uint32_t both, alone[2]; /* frames in this window: on both sides, on this side only */
    uint32_t alone_row;
    uint32_t damaged_row[2][2], damaged_link; /* [side][own] */
    uint64_t last_valid[2];
    uint32_t n_waiting;
    sc_event waiting[SC_WAITING]; /* frames heard on one side, whose twin may still come */
} sc_link;

typedef struct {
    sc_settings set;
    sc_link link[SC_LINKS];
    uint64_t now, last_kick, changed, coil_changed, good_since, watchdog_since;
    uint64_t alive_at[2];
    bool alive[2], events_lost;
    bool good, hot, verified, hwok_fell;
    uint8_t requests, keep, test_step;
    uint32_t faults;
    uint32_t log_count;    /* entries written so far. Entry i is log[i % SC_LOG] */
    sc_record log[SC_LOG];
    sc_record first_fault; /* the first latched one, reason SC_NONE if there is none */
} sc_state;

/* first_kick: time of the unconditional kick at the start of main().
 * kept: the last stored sc_outputs.keep, 0 if there is none. */
void sc_init(sc_state *s, const sc_settings *set, uint64_t first_kick, sc_start start, uint8_t kept);

sc_outputs sc_step(sc_state *s, uint64_t now, const sc_inputs *in);

const char *sc_reason_text(sc_reason reason);

#endif
