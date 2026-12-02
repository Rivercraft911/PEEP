#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "ir_wire.h"

static void feed_bits(ir_wire_decoder_t *decoder, uint32_t *time_us,
                      const uint8_t record[IR_WIRE_RECORD_SIZE], bool expect_record)
{
    for (unsigned bit = 0; bit < IR_WIRE_RECORD_BITS; ++bit) {
        uint8_t byte = record[bit / 8u];
        uint32_t nominal = ir_wire_bit_interval(byte, bit % 8u);
        assert(nominal == ((byte & (1u << (bit % 8u))) ? 1750u : 1100u));
        *time_us += (bit % 2u == 0u) ? nominal - 250u : nominal + 250u;
        bool complete = ir_wire_falling_edge(decoder, *time_us);
        assert(complete == (expect_record && bit + 1u == IR_WIRE_RECORD_BITS));
    }

    if (expect_record) {
        assert(memcmp(record, decoder->record, IR_WIRE_RECORD_SIZE) == 0);
    }
}

int main(void)
{
    ir_wire_decoder_t decoder;
    uint8_t record[IR_WIRE_RECORD_SIZE];
    uint32_t time_us = UINT32_MAX - 5000u;

    assert(IR_WIRE_SYNC_US == 4000u);
    assert(IR_WIRE_MARK_US == 400u);
    ir_wire_reset(&decoder);
    ir_wire_expire(&decoder, time_us);
    assert(!ir_wire_falling_edge(&decoder, time_us));
    time_us += IR_WIRE_SYNC_US + 500u;
    assert(!ir_wire_falling_edge(&decoder, time_us));
    for (unsigned byte = 0; byte < IR_WIRE_RECORD_SIZE; ++byte) {
        record[byte] = (uint8_t)(19u + byte * 9u);
    }
    feed_bits(&decoder, &time_us, record, true);

    /* A second frame without an idle gap is discarded. */
    time_us += IR_WIRE_IDLE_US - 1u;
    assert(!ir_wire_falling_edge(&decoder, time_us));
    time_us += IR_WIRE_SYNC_US;
    assert(!ir_wire_falling_edge(&decoder, time_us));
    feed_bits(&decoder, &time_us, record, false);

    /* An invalid edge discards the current acquisition until the next gap. */
    time_us += IR_WIRE_IDLE_US;
    assert(!ir_wire_falling_edge(&decoder, time_us));
    time_us += IR_WIRE_SYNC_US;
    assert(!ir_wire_falling_edge(&decoder, time_us));
    time_us += 100u;
    assert(!ir_wire_falling_edge(&decoder, time_us));
    feed_bits(&decoder, &time_us, record, false);

    /* Poll-time expiry handles idle periods spanning multiple timer wraps. */
    ir_wire_expire(&decoder, time_us + IR_WIRE_IDLE_US);
    time_us += 1u;
    assert(!ir_wire_falling_edge(&decoder, time_us));
    time_us += IR_WIRE_SYNC_US - 500u;
    assert(!ir_wire_falling_edge(&decoder, time_us));
    memset(record, 0, sizeof record);
    feed_bits(&decoder, &time_us, record, true);
    return 0;
}
