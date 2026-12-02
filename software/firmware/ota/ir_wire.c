#include "ir_wire.h"

#include "ota.h"

_Static_assert(IR_WIRE_RECORD_SIZE == OTA_RECORD_SIZE, "IR and OTA record sizes must match");

void ir_wire_reset(ir_wire_decoder_t *decoder)
{
    decoder->last_edge_us = 0;
    decoder->state = IR_WIRE_IDLE;
}

void ir_wire_expire(ir_wire_decoder_t *decoder, uint32_t now_us)
{
    if (decoder->state != IR_WIRE_IDLE &&
        (uint32_t)(now_us - decoder->last_edge_us) >= IR_WIRE_IDLE_US) {
        ir_wire_reset(decoder);
    }
}

bool ir_wire_falling_edge(ir_wire_decoder_t *decoder, uint32_t now_us)
{
    uint32_t interval = now_us - decoder->last_edge_us;
    decoder->last_edge_us = now_us;

    if (decoder->state == IR_WIRE_IDLE || interval >= IR_WIRE_IDLE_US) {
        decoder->state = IR_WIRE_SYNC;
        return false;
    }

    if (decoder->state == IR_WIRE_SYNC) {
        decoder->state = interval >= IR_WIRE_SYNC_US - 500u &&
                         interval <= IR_WIRE_SYNC_US + 500u
                             ? IR_WIRE_DATA : IR_WIRE_DISCARD;
        decoder->bit_count = 0;
        return false;
    }

    if (decoder->state != IR_WIRE_DATA) {
        return false;
    }

    bool zero = interval >= IR_WIRE_ZERO_US - 250u && interval <= IR_WIRE_ZERO_US + 250u;
    bool one = interval >= IR_WIRE_ONE_US - 250u && interval <= IR_WIRE_ONE_US + 250u;
    if (!zero && !one) {
        decoder->state = IR_WIRE_DISCARD;
        return false;
    }

    uint8_t *byte = &decoder->record[decoder->bit_count / 8u];
    unsigned bit = decoder->bit_count % 8u;
    if (bit == 0u) {
        *byte = 0;
    }
    if (one) {
        *byte |= (uint8_t)(1u << bit);
    }

    if (++decoder->bit_count == IR_WIRE_RECORD_BITS) {
        decoder->state = IR_WIRE_DISCARD;
        return true;
    }
    return false;
}
