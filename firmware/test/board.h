/* A simple model of the board, two FlexRay links and the Pico around the safety core, for tests on a computer.
 *
 * It knows the gates, the relays with their delay, COIL_SENSE, the external watchdog with its window, and who hears which frame.
 * The faults are put in here, on the board side, and the core has to notice them. It is a logic model: no voltages, no bus
 * signals, no bit timing. What a receiver shows while two transmitters fight is an assumption (see fight_hangs_low).
 * Relay and watchdog times come from the datasheets and docs/design.md. Nothing in here has been measured. */
#ifndef BOARD_H
#define BOARD_H

#include "../frame_check.h"
#include "../safety_core.h"

enum {
    RELAY_MOVES_US = 3000,      /* G6K-2F-Y: operate and release time, 3 ms at most */
    WATCHDOG_EARLIEST_US = 75000,
    WATCHDOG_LATEST_US = 116000, /* a kick after this may be too late */
    WATCHDOG_SLOWEST_US = 149000, /* without a kick the watchdog has tripped by now */
    WATCHDOG_RESET_US = 200000,
    BOOT_US = 5000,
    FOREVER = 0x7FFFFFFF
};

typedef struct {
    uint32_t end; /* microseconds after the start of the recording */
    uint8_t side; /* the side of the sender */
    uint16_t length;
    const uint8_t *raw;
    fc_frame frame;
} bus_frame;

typedef struct {
    const bus_frame *frames; /* sorted by end */
    uint32_t n, period;      /* repeated after this time */
} bus_traffic;

/* Checks what must always hold, from the inputs and outputs alone. Stops the program if something is wrong. */
typedef struct {
    uint64_t now, changed, split_since[SC_LINKS], last_kick, last_valid[SC_LINKS][2];
    bool main_seen, core1_seen, started;
    uint8_t requests;
    uint32_t faults, log_count;
    uint32_t splits, forwards; /* how often a link was split, how often it was allowed to transmit */
    bool transmit[SC_LINKS];
} watcher;

void watch(watcher *w, const sc_state *core, uint64_t now, const sc_inputs *in, const sc_outputs *out);

typedef struct {
    /* Set by the tests: the car and its supply */
    bool power, a_bad, b_bad, rail_low, v5_low, ignition, standing_still, wish[SC_LINKS];
    int16_t chip_temp;
    bus_traffic traffic[SC_LINKS];
    bool silent[SC_LINKS][2];     /* the nodes on this side do not send */
    uint16_t silent_id;           /* the sender of this frame does not send */
    uint32_t bus_ahead;           /* the bus was running for so long when the board starts, less than one period */
    uint32_t damage[SC_LINKS][2]; /* so many frames of this side are damaged from now on */
    /* Faults on the board */
    bool watchdog_dead, set1_low, jp1_open, hwok_high, bge_high, bridge_8_9;
    bool request_high[SC_LINKS], relay_net_high[SC_LINKS];
    bool bridge_bge[SC_LINKS]; /* U11 pins 4-5 or 9-10: BGE pulls the relay request up */
    bool lower_shorted[SC_LINKS], upper_shorted[SC_LINKS], coil_open[SC_LINKS];
    bool welded_open[SC_LINKS], welded_closed[SC_LINKS];
    bool receiver_dead[SC_LINKS][2];
    /* Behaviour of the rest of the firmware */
    bool main_hangs, core1_hangs, internal_watchdog;
    bool locked_receivers;  /* each frame of a joined link is recorded on one side only, as in pico-flexray */
    bool echo_not_marked;   /* what the board sends is reported as if a node had sent it */
    bool fight_hangs_low;   /* two transmitters on one bus: it hangs low. Otherwise: damaged frames */
    uint32_t report_age;    /* events are reported this late */

    /* State */
    sc_settings settings;
    sc_state core;
    sc_outputs out;
    watcher watched;
    uint64_t now;
    bool running, wdo, wd_first, coil[SC_LINKS], open[SC_LINKS], relay_net[SC_LINKS], coil_sense;
    uint64_t boot_at, wd_start, wd_until, coil_at[SC_LINKS], moved_at[SC_LINKS], stepped_at, fight_since[SC_LINKS];
    sc_start start;
    uint8_t kept;
    uint32_t next[SC_LINKS], resets;
    uint64_t base[SC_LINKS];
    /* Measured */
    uint64_t fight_us[SC_LINKS]; /* the board was sending onto a joined link */
    uint64_t cut_us[SC_LINKS];   /* a link was open and nothing was forwarded */
} board;

/* A healthy board and car: everything on, standing still, no wish. Both links carry traffic. */
void board_init(board *b);
void board_power_on(board *b); /* the power has been off: forgets everything except the faults and the car */
void board_run(board *b, uint32_t us);
/* Runs until the core forwards on the given links (bit 0, bit 1). Returns false after 3 s. */
bool board_run_until_forwarding(board *b, unsigned links);
bool board_link_open(const board *b, unsigned link);

/* 64 cycles of 5 ms. Module side of link 1: one frame in each cycle and one in every fourth. */
bus_traffic made_up_traffic(unsigned link);

void fail(const char *file, int line, const char *what);
#define CHECK(x) ((x) ? (void)0 : fail(__FILE__, __LINE__, #x))

#endif
