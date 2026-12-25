/* Rule 9 of docs/firmware.md: check range, rate and freshness of every command on the board itself.
 *
 * One cc_state per value that is changed. The unit is up to the caller. There are no limits for any car in here, and no frame:
 * the caller has to know both. Call cc_check() once for each frame that could be changed, with the newest command. If the answer
 * is not CC_OK, send the car's own frame unchanged. The next command then has to begin at the car's own value again. */
#ifndef COMMAND_CHECK_H
#define COMMAND_CHECK_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int32_t lowest, highest;
    uint32_t change_per_s; /* largest change of the value in one second */
    uint32_t oldest_us;    /* a command older than this is not used */
    uint32_t pause_us;     /* shortest time from one used command to the next */
} cc_limits;

typedef enum {
    CC_OK = 0,
    CC_OFF,    /* the link is not split and proven, see sc_outputs.transmit */
    CC_LIMITS, /* the limits make no sense */
    CC_OLD,    /* too old, or from the future */
    CC_USED,   /* each command is used once */
    CC_EARLY,  /* too soon after the last one */
    CC_RANGE,
    CC_CHANGE  /* too far away from the last value */
} cc_result;

typedef struct {
    cc_limits limits;
    bool used;          /* a command was used at used_at */
    bool active;        /* it is what was sent last, and not too long ago */
    int32_t value;      /* the last one that was used */
    uint64_t used_at, received;
} cc_state;

void cc_init(cc_state *c, const cc_limits *limits);

/* transmit: sc_outputs.transmit of this link. received: when the command arrived from the host. value: the command.
 * from_car: the value in the car's own frame. After a start, a pause or a refused command the next one has to begin there. */
cc_result cc_check(cc_state *c, uint64_t now, bool transmit, uint64_t received, int32_t value, int32_t from_car);

#endif
