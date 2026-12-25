/* Check of commands. See command_check.h. */
#include "command_check.h"

void cc_init(cc_state *c, const cc_limits *limits)
{
    *c = (cc_state){.limits = *limits};
}

static cc_result judge(const cc_state *c, uint64_t now, bool transmit, uint64_t received, int32_t value, int32_t from_car)
{
    const cc_limits *l = &c->limits;
    /* after a pause of the host: start again at the car's own value */
    const bool active = c->active && now >= c->used_at && now - c->used_at <= l->oldest_us;
    if (!transmit)
        return CC_OFF;
    if (l->lowest >= l->highest || !l->change_per_s || !l->pause_us || l->oldest_us < l->pause_us)
        return CC_LIMITS;
    if (received > now || now - received > l->oldest_us)
        return CC_OLD;
    if (received <= c->received)
        return CC_USED;
    if (c->used && (now < c->used_at || now - c->used_at < l->pause_us))
        return CC_EARLY;
    if (value < l->lowest || value > l->highest)
        return CC_RANGE;
    const int64_t change = (int64_t)value - (active ? c->value : from_car);
    const uint64_t time = active ? now - c->used_at : l->pause_us;
    if ((uint64_t)(change < 0 ? -change : change) > l->change_per_s * time / 1000000u)
        return CC_CHANGE;
    return CC_OK;
}

cc_result cc_check(cc_state *c, uint64_t now, bool transmit, uint64_t received, int32_t value, int32_t from_car)
{
    const cc_result result = judge(c, now, transmit, received, value, from_car);
    c->active = result == CC_OK; /* otherwise the car's own value goes out, and the next command starts there */
    if (result == CC_OK) {
        c->used = true;
        c->value = value;
        c->used_at = now;
        c->received = received;
    }
    return result;
}
