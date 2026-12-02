#ifndef PEEP_IR_WIRE_H
#define PEEP_IR_WIRE_H

#include <stdbool.h>
#include <stdint.h>

#include "../esp32-ota/ir_timing.h"

typedef struct {
    uint32_t last_edge_us;
    uint16_t bit_count;
    enum {
        IR_WIRE_IDLE,
        IR_WIRE_SYNC,
        IR_WIRE_DATA,
        IR_WIRE_DISCARD,
    } state;
    uint8_t record[IR_WIRE_RECORD_SIZE];
} ir_wire_decoder_t;

void ir_wire_reset(ir_wire_decoder_t *decoder);
void ir_wire_expire(ir_wire_decoder_t *decoder, uint32_t now_us);

/* A true return means record is ready to consume before the next frame. */
bool ir_wire_falling_edge(ir_wire_decoder_t *decoder, uint32_t now_us);

#endif
