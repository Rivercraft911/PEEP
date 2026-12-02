#include "ota.h"

#include "blake2s.h"

#include <string.h>

#define HEADER_PREFIX_SIZE 16u
#define RELEASE_OFFSET 4u
#define LENGTH_OFFSET 8u
#define RECORD_ID_OFFSET 2u
#define RECORD_ID_SIZE 8u
#define RECORD_PAYLOAD_OFFSET (RECORD_ID_OFFSET + RECORD_ID_SIZE)
#define RECORD_CRC_OFFSET (RECORD_PAYLOAD_OFFSET + OTA_PAYLOAD_SIZE)
#define APP_RAM_START 0x200000d0u
#define APP_RAM_END 0x20001800u
#define VECTOR_TABLE_SIZE 0xc0u
#define IMAGE_MIN_SIZE (VECTOR_TABLE_SIZE + 2u)

static uint16_t read16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t read32(const uint8_t *p)
{
    return (uint32_t)read16(p) | ((uint32_t)read16(p + 2) << 16);
}

static bool erased(const uint8_t *p, size_t length)
{
    for (size_t i = 0; i < length; ++i) {
        if (p[i] != 0xffu) {
            return false;
        }
    }
    return true;
}

static uint32_t crc32(const uint8_t *bytes, size_t length)
{
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < length; ++i) {
        crc ^= bytes[i];
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

static bool valid_header(const uint8_t *header)
{
    const uint32_t length = read32(header + LENGTH_OFFSET);
    return memcmp(header, "POP1", 4) == 0 && memcmp(header + 12, "PF42", 4) == 0 &&
           read32(header + RELEASE_OFFSET) != 0 && length >= IMAGE_MIN_SIZE && length <= OTA_IMAGE_SIZE;
}

static const uint8_t *committed_header(const ota_flash_t *flash, uint32_t address)
{
    const uint8_t *header = flash->read(flash->context, address);
    /* Partial erasure cannot change both halves of this complementary pair. */
    if (read16(header + OTA_HEADER_SIZE) != OTA_META_COMMIT || !valid_header(header) ||
        read32(header + RELEASE_OFFSET) != ~read32(header + OTA_HEADER_SIZE + 2u)) {
        return NULL;
    }
    return header;
}

static uint32_t release(const uint8_t *header)
{
    return header != NULL ? read32(header + RELEASE_OFFSET) : 0;
}

static bool authenticate(const uint8_t *header, const uint8_t *image, const uint8_t *key)
{
    const uint32_t length = read32(header + LENGTH_OFFSET);
    const uint32_t stack = read32(image);
    const uint32_t reset = read32(image + 4);
    if ((stack & 7u) != 0 || stack <= APP_RAM_START || stack > APP_RAM_END ||
        (reset & 1u) == 0 || reset < OTA_APP_ADDRESS + VECTOR_TABLE_SIZE + 1u ||
        reset >= OTA_APP_ADDRESS + length) {
        return false;
    }

    uint8_t mac[OTA_KEY_SIZE];
    ota_image_mac(mac, key, header, image, length);
    uint8_t different = 0;
    for (size_t i = 0; i < sizeof(mac); ++i) {
        different |= mac[i] ^ header[HEADER_PREFIX_SIZE + i];
    }
    return different == 0;
}

static bool commit_header(const ota_flash_t *flash, uint32_t address, const uint8_t *header)
{
    const uint8_t marker[2] = {OTA_META_COMMIT & 0xffu, OTA_META_COMMIT >> 8};
    const uint32_t inverse = ~release(header);
    const uint8_t complement[4] = {
        (uint8_t)inverse, (uint8_t)(inverse >> 8), (uint8_t)(inverse >> 16), (uint8_t)(inverse >> 24),
    };
    const uint8_t *mapped = flash->read(flash->context, address);
    if (!erased(mapped, OTA_META_SIZE) && !flash->erase(flash->context, address)) {
        return false;
    }
    if (!flash->program(flash->context, address, header, OTA_HEADER_SIZE) ||
        memcmp(mapped, header, OTA_HEADER_SIZE) != 0 ||
        !flash->program(flash->context, address + OTA_HEADER_SIZE + sizeof(marker), complement, sizeof(complement)) ||
        read32(mapped + OTA_HEADER_SIZE + sizeof(marker)) != inverse) {
        return false;
    }
    (void)flash->program(flash->context, address + OTA_HEADER_SIZE, marker, sizeof(marker));
    return read16(mapped + OTA_HEADER_SIZE) == OTA_META_COMMIT;
}

static bool install(const ota_flash_t *flash, const uint8_t *header, const uint8_t *key)
{
    size_t remaining = read32(header + LENGTH_OFFSET);
    for (uint32_t offset = 0; offset < OTA_IMAGE_SIZE; offset += OTA_PAGE_SIZE) {
        const uint32_t address = OTA_APP_ADDRESS + offset;
        const uint8_t *target = flash->read(flash->context, address);
        const uint8_t *source = flash->read(flash->context, OTA_STAGE_ADDRESS + offset);
        const size_t size = remaining < OTA_PAGE_SIZE ? remaining : OTA_PAGE_SIZE;
        if (memcmp(target, source, size) != 0 || !erased(target + size, OTA_PAGE_SIZE - size)) {
            if ((!erased(target, OTA_PAGE_SIZE) && !flash->erase(flash->context, address)) ||
                (size != 0 && !flash->program(flash->context, address, source, (size + 1u) & ~1u))) {
                return false;
            }
        }
        remaining -= size;
    }

    /* Keep the old release metadata until the replacement is complete. */
    return authenticate(header, flash->read(flash->context, OTA_APP_ADDRESS), key) &&
           commit_header(flash, OTA_APP_METADATA, header);
}

uint32_t ota_installed_release(const ota_flash_t *flash, const uint8_t key[OTA_KEY_SIZE])
{
    const uint8_t *header = committed_header(flash, OTA_APP_METADATA);
    if (header == NULL || erased(key, OTA_KEY_SIZE) ||
        !authenticate(header, flash->read(flash->context, OTA_APP_ADDRESS), key)) {
        return 0;
    }
    return release(header);
}

uint32_t ota_boot(const ota_flash_t *flash, const uint8_t key[OTA_KEY_SIZE])
{
    if (erased(key, OTA_KEY_SIZE)) {
        return 0;
    }
    const uint8_t *installed = committed_header(flash, OTA_APP_METADATA);
    const uint8_t *staged = committed_header(flash, OTA_STAGE_METADATA);
    const uint32_t staged_release = release(staged);
    if (staged_release > release(installed) &&
        authenticate(staged, flash->read(flash->context, OTA_STAGE_ADDRESS), key) &&
        install(flash, staged, key)) {
        (void)flash->erase(flash->context, OTA_STAGE_METADATA);
        return staged_release;
    }

    const uint32_t installed_release = ota_installed_release(flash, key);
    if (staged != NULL && staged_release <= installed_release) {
        (void)flash->erase(flash->context, OTA_STAGE_METADATA);
    }
    return installed_release;
}

void ota_receiver_init(ota_receiver_t *receiver, const ota_flash_t *flash,
                       const uint8_t key[OTA_KEY_SIZE])
{
    memset(receiver, 0, sizeof(*receiver));
    receiver->flash = flash;
    if (erased(key, OTA_KEY_SIZE)) {
        return;
    }
    receiver->key = key;
    receiver->installed_release = release(committed_header(flash, OTA_APP_METADATA));
    const uint8_t *staged = committed_header(flash, OTA_STAGE_METADATA);
    receiver->staged = release(staged) > receiver->installed_release &&
                       authenticate(staged, flash->read(flash->context, OTA_STAGE_ADDRESS), key);
}

static ota_result_t receive_header(ota_receiver_t *receiver, const uint8_t *id, const uint8_t *header)
{
    if (!valid_header(header) || release(header) <= receiver->installed_release ||
        memcmp(id, header + HEADER_PREFIX_SIZE, RECORD_ID_SIZE) != 0 ||
        !erased(header + OTA_HEADER_SIZE, OTA_PAYLOAD_SIZE - OTA_HEADER_SIZE)) {
        return OTA_IGNORED;
    }
    if (receiver->active) {
        return memcmp(receiver->header, header, OTA_HEADER_SIZE) == 0 ? OTA_ACCEPTED : OTA_IGNORED;
    }

    memcpy(receiver->header, header, OTA_HEADER_SIZE);
    memset(receiver->received, 0, sizeof(receiver->received));
    receiver->erased_pages = 0;
    receiver->remaining_chunks = (read32(header + LENGTH_OFFSET) + OTA_PAYLOAD_SIZE - 1u) / OTA_PAYLOAD_SIZE;
    receiver->active = true;
    return OTA_ACCEPTED;
}

static bool save_chunk(ota_receiver_t *receiver, uint32_t offset, const uint8_t *bytes)
{
    const ota_flash_t *flash = receiver->flash;
    const uint32_t page = offset / OTA_PAGE_SIZE;
    const uint16_t page_bit = (uint16_t)(1u << page);
    if ((receiver->erased_pages & page_bit) == 0) {
        const uint8_t *metadata = flash->read(flash->context, OTA_STAGE_METADATA);
        if (receiver->erased_pages == 0 && read16(metadata + OTA_HEADER_SIZE) == OTA_META_COMMIT &&
            !flash->erase(flash->context, OTA_STAGE_METADATA)) {
            return false;
        }
        const uint32_t address = OTA_STAGE_ADDRESS + page * OTA_PAGE_SIZE;
        if (!erased(flash->read(flash->context, address), OTA_PAGE_SIZE) &&
            !flash->erase(flash->context, address)) {
            return false;
        }
        receiver->erased_pages |= page_bit;
    }
    return flash->program(flash->context, OTA_STAGE_ADDRESS + offset, bytes, OTA_PAYLOAD_SIZE);
}

ota_result_t ota_receive(ota_receiver_t *receiver, const uint8_t record[OTA_RECORD_SIZE])
{
    if (receiver->key == NULL || crc32(record, RECORD_CRC_OFFSET) != read32(record + RECORD_CRC_OFFSET)) {
        return OTA_IGNORED;
    }
    if (receiver->staged) {
        return OTA_STAGED;
    }

    unsigned index = read16(record);
    const uint8_t *id = record + RECORD_ID_OFFSET;
    const uint8_t *payload = record + RECORD_PAYLOAD_OFFSET;
    if (index == 0) {
        return receive_header(receiver, id, payload);
    }
    if (!receiver->active || memcmp(id, receiver->header + HEADER_PREFIX_SIZE, RECORD_ID_SIZE) != 0) {
        return OTA_IGNORED;
    }

    --index;
    const uint32_t offset = (uint32_t)index * OTA_PAYLOAD_SIZE;
    const uint32_t length = read32(receiver->header + LENGTH_OFFSET);
    if (offset >= length) {
        return OTA_IGNORED;
    }
    const size_t size = length - offset;
    if (size < OTA_PAYLOAD_SIZE && !erased(payload + size, OTA_PAYLOAD_SIZE - size)) {
        return OTA_IGNORED;
    }

    const uint8_t chunk_bit = (uint8_t)(1u << (index % 8u));
    uint8_t *received = &receiver->received[index / 8u];
    if ((*received & chunk_bit) != 0) {
        const ota_flash_t *flash = receiver->flash;
        const uint8_t *stored = flash->read(flash->context, OTA_STAGE_ADDRESS + offset);
        return memcmp(stored, payload, OTA_PAYLOAD_SIZE) == 0 ? OTA_ACCEPTED : OTA_IGNORED;
    }
    if (!save_chunk(receiver, offset, payload)) {
        receiver->active = false;
        return OTA_IGNORED;
    }
    *received |= chunk_bit;
    if (--receiver->remaining_chunks != 0) {
        return OTA_ACCEPTED;
    }

    receiver->active = false;
    const ota_flash_t *flash = receiver->flash;
    if (!authenticate(receiver->header, flash->read(flash->context, OTA_STAGE_ADDRESS), receiver->key) ||
        !commit_header(flash, OTA_STAGE_METADATA, receiver->header)) {
        return OTA_IGNORED;
    }
    receiver->staged = true;
    return OTA_STAGED;
}
