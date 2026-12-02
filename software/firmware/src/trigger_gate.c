#include "trigger_gate.h"

#define REARM_MS 250U
#define MARK_MAX_MS 14U
#define INTER_MARK_MIN_MS 33U
#define INTER_MARK_MAX_MS 47U
#define MARK_COUNT 3U
#define TRAILING_QUIET_MS 6U

static void disarm(trigger_gate_t *gate)
{
    gate->armed = false;
    gate->measuring_mark = false;
    gate->marks = 0;
}

void trigger_gate_update(trigger_gate_t *gate, uint32_t now_ms, bool allowed,
                         bool line_high)
{
    gate->allowed = allowed;
    if (!allowed) {
        gate->tracking_high = false;
        gate->fired = false;
        disarm(gate);
        return;
    }

    if (gate->armed) {
        /* An EXTI edge may be newer than the time sampled by the task. */
        int32_t since_mark = (int32_t)(now_ms - gate->mark_since);
        if (gate->marks == MARK_COUNT) {
            if (line_high && (int32_t)(now_ms - gate->high_since) >= (int32_t)TRAILING_QUIET_MS) {
                gate->fired = true;
                disarm(gate);
            }
        } else if ((gate->measuring_mark && since_mark > (int32_t)MARK_MAX_MS) ||
                   (gate->marks != 0U && since_mark > (int32_t)INTER_MARK_MAX_MS)) {
            disarm(gate);
        }
        return;
    }

    if (gate->fired) {
        return;
    }

    if (!line_high) {
        gate->tracking_high = false;
    } else if (!gate->tracking_high) {
        gate->tracking_high = true;
        gate->high_since = now_ms;
    } else if ((int32_t)(now_ms - gate->high_since) >= (int32_t)REARM_MS) {
        gate->armed = true;
    }
}

void trigger_gate_edge(trigger_gate_t *gate, uint32_t now_ms, bool line_high)
{
    if (!gate->allowed) {
        return;
    }

    gate->tracking_high = line_high;
    if (!line_high) {
        if (gate->armed) {
            uint32_t interval_ms = now_ms - gate->mark_since;
            if (gate->measuring_mark || gate->marks == MARK_COUNT ||
                (gate->marks != 0U &&
                 (interval_ms < INTER_MARK_MIN_MS || interval_ms > INTER_MARK_MAX_MS))) {
                disarm(gate);
            } else {
                gate->measuring_mark = true;
                gate->mark_since = now_ms;
            }
        }
        return;
    }

    gate->high_since = now_ms;
    if (gate->armed) {
        uint32_t mark_ms = now_ms - gate->mark_since;
        if (!gate->measuring_mark || mark_ms > MARK_MAX_MS) {
            disarm(gate);
        } else {
            gate->measuring_mark = false;
            ++gate->marks;
        }
    }
}

bool trigger_gate_take(trigger_gate_t *gate)
{
    bool fired = gate->fired;

    gate->fired = false;
    return fired;
}

bool trigger_gate_armed(trigger_gate_t const *gate)
{
    return gate->armed;
}
