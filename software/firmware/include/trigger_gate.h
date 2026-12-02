#ifndef PEEP_TRIGGER_GATE_H
#define PEEP_TRIGGER_GATE_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t high_since;
    uint32_t mark_since;
    uint8_t marks;
    bool allowed;
    bool tracking_high;
    bool measuring_mark;
    bool armed;
    bool fired;
} trigger_gate_t;

void trigger_gate_update(trigger_gate_t *gate, uint32_t now_ms, bool allowed,
                         bool line_high);
void trigger_gate_edge(trigger_gate_t *gate, uint32_t now_ms, bool line_high);
bool trigger_gate_take(trigger_gate_t *gate);
bool trigger_gate_armed(trigger_gate_t const *gate);

#endif
