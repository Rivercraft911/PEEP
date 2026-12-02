#include <Arduino.h>
#include <driver/gpio.h>
#include <driver/rmt_tx.h>
#include <soc/soc_caps.h>

#include "ir_timing.h"

#if !ARDUINO_USB_CDC_ON_BOOT
#error "Enable USB CDC On Boot for the maintenance transmitter"
#endif

namespace {
constexpr gpio_num_t kIrPin = static_cast<gpio_num_t>(D1);
constexpr uint32_t kBaud = 115200;
constexpr uint32_t kSerialSync = 0xa55a4952;
constexpr uint32_t kSerialTimeoutMs = 500;
constexpr uint8_t kAck = 0x06;
constexpr uint8_t kNak = 0x15;
constexpr int kTransmitTimeoutMs = 1300;

rmt_channel_handle_t tx_channel;
rmt_encoder_handle_t tx_encoder;
rmt_symbol_word_t symbols[IR_WIRE_RECORD_BITS + 2];
bool tx_ready;

uint32_t sync_window;
uint32_t frame_started_ms;
bool receiving;
size_t frame_size;
uint8_t frame[IR_WIRE_RECORD_SIZE + 2];

bool init_transmitter()
{
    gpio_set_level(kIrPin, 0);
    gpio_set_direction(kIrPin, GPIO_MODE_OUTPUT);

    rmt_tx_channel_config_t channel_config = {};
    channel_config.gpio_num = kIrPin;
    channel_config.clk_src = RMT_CLK_SRC_XTAL;
    channel_config.resolution_hz = 1000000;
    channel_config.mem_block_symbols = SOC_RMT_MEM_WORDS_PER_CHANNEL;
    channel_config.trans_queue_depth = 1;

    rmt_carrier_config_t carrier_config = {};
    carrier_config.frequency_hz = IR_WIRE_CARRIER_HZ;
    carrier_config.duty_cycle = 0.5f;
    rmt_copy_encoder_config_t encoder_config = {};

    return rmt_new_tx_channel(&channel_config, &tx_channel) == ESP_OK &&
           rmt_apply_carrier(tx_channel, &carrier_config) == ESP_OK &&
           rmt_new_copy_encoder(&encoder_config, &tx_encoder) == ESP_OK &&
           rmt_enable(tx_channel) == ESP_OK;
}

rmt_symbol_word_t mark_and_space(uint16_t interval_us)
{
    rmt_symbol_word_t symbol = {};
    symbol.level0 = 1;
    symbol.duration0 = IR_WIRE_MARK_US;
    symbol.duration1 = interval_us - IR_WIRE_MARK_US;
    return symbol;
}

bool transmit_record()
{
    if (!tx_ready) {
        return false;
    }

    size_t index = 0;
    symbols[index++] = mark_and_space(IR_WIRE_SYNC_US);
    for (size_t byte = 0; byte < IR_WIRE_RECORD_SIZE; ++byte) {
        for (unsigned bit = 0; bit < 8; ++bit) {
            symbols[index++] = mark_and_space(ir_wire_bit_interval(frame[byte], bit));
        }
    }
    // Falling edge of this terminal mark closes the final bit interval.
    symbols[index] = mark_and_space(IR_WIRE_MARK_US + 1);

    rmt_transmit_config_t tx_config = {};
    if (rmt_transmit(tx_channel, tx_encoder, symbols, sizeof symbols, &tx_config) != ESP_OK ||
        rmt_tx_wait_all_done(tx_channel, kTransmitTimeoutMs) != ESP_OK) {
        tx_ready = false;
        rmt_disable(tx_channel);
        gpio_reset_pin(kIrPin);
        gpio_set_level(kIrPin, 0);
        gpio_set_direction(kIrPin, GPIO_MODE_OUTPUT);
        return false;
    }

    // The receiver can erase two pages and program a chunk before taking another record.
    delay(frame[0] == 0 && frame[1] == 0 ? IR_WIRE_MANIFEST_GUARD_MS : IR_WIRE_RECORD_GUARD_MS);
    return true;
}

uint16_t serial_crc(const uint8_t *bytes, size_t size)
{
    uint16_t crc = 0xffff;
    for (size_t index = 0; index < size; ++index) {
        crc ^= static_cast<uint16_t>(bytes[index]) << 8;
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0);
        }
    }
    return crc;
}

void receive_byte(uint8_t byte)
{
    if (!receiving) {
        sync_window = (sync_window << 8) | byte;
        if (sync_window == kSerialSync) {
            sync_window = 0;
            receiving = true;
            frame_size = 0;
            frame_started_ms = millis();
        }
        return;
    }

    frame[frame_size++] = byte;
    if (frame_size == sizeof frame) {
        receiving = false;
        uint16_t expected_crc = frame[IR_WIRE_RECORD_SIZE] |
                                (static_cast<uint16_t>(frame[IR_WIRE_RECORD_SIZE + 1]) << 8);
        bool sent = serial_crc(frame, IR_WIRE_RECORD_SIZE) == expected_crc && transmit_record();
        Serial.write(sent ? kAck : kNak);
    }
}
}

void setup()
{
    Serial.begin(kBaud);
    tx_ready = init_transmitter();
}

void loop()
{
    if (receiving && static_cast<uint32_t>(millis() - frame_started_ms) >= kSerialTimeoutMs) {
        receiving = false;
        Serial.write(kNak);
    }

    int byte = Serial.read();
    if (byte >= 0) {
        receive_byte(static_cast<uint8_t>(byte));
    } else {
        delay(1);
    }
}
