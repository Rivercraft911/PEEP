#ifndef PEEP_IR_TIMING_H
#define PEEP_IR_TIMING_H

#include <stdint.h>

#define IR_WIRE_RECORD_SIZE 78u
#define IR_WIRE_RECORD_BITS (IR_WIRE_RECORD_SIZE * 8u)
#define IR_WIRE_CARRIER_HZ 38000u
#define IR_WIRE_MARK_US 400u
#define IR_WIRE_SYNC_US 4000u
#define IR_WIRE_ZERO_US 1100u
#define IR_WIRE_ONE_US 1750u
#define IR_WIRE_IDLE_US 20000u
#define IR_WIRE_RECORD_GUARD_MS 115u
#define IR_WIRE_MANIFEST_GUARD_MS 910u

static inline uint16_t ir_wire_bit_interval(uint8_t byte, unsigned bit)
{
    return (byte & (1u << bit)) ? IR_WIRE_ONE_US : IR_WIRE_ZERO_US;
}

#endif
