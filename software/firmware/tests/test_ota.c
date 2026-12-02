#include "blake2s.h"
#include "ota.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#define FLASH_SIZE (32u * 1024u)
#define MAX_RECORDS (OTA_IMAGE_SIZE / OTA_PAYLOAD_SIZE + 1u)

typedef struct {
    uint8_t package[OTA_HEADER_SIZE + OTA_IMAGE_SIZE];
    uint8_t records[MAX_RECORDS][OTA_RECORD_SIZE];
    size_t length;
    size_t count;
} fixture_t;

enum cut_mode { BEFORE, DURING, AFTER };

static fixture_t original, replacement, other, bad_vector, bad_key;
static uint8_t storage[FLASH_SIZE], staged_snapshot[FLASH_SIZE], key[OTA_KEY_SIZE];
static uint8_t corrupt_record[OTA_RECORD_SIZE];
static int mutations, cut_at = -1;
static enum cut_mode mode;
static jmp_buf power_loss;

static uint8_t *map(uint32_t address)
{
    assert(address >= OTA_FLASH_BASE && address - OTA_FLASH_BASE < FLASH_SIZE);
    return storage + (address - OTA_FLASH_BASE);
}

static const uint8_t *read_flash(void *context, uint32_t address)
{
    (void)context;
    return map(address);
}

static bool erase_flash(void *context, uint32_t address)
{
    (void)context;
    assert(address >= OTA_APP_ADDRESS && address % OTA_PAGE_SIZE == 0);
    uint8_t *page = map(address);
    const bool cut = mutations++ == cut_at;
    if (cut && mode == BEFORE) {
        longjmp(power_loss, 1);
    }
    if (cut && mode == DURING) {
        if (address == OTA_APP_METADATA) {
            /* A torn erase can affect release bits while leaving the commit halfword. */
            page[7] |= 0x80;
        } else {
            memset(page, 0xff, OTA_PAGE_SIZE / 2);
        }
        longjmp(power_loss, 1);
    }
    memset(page, 0xff, OTA_PAGE_SIZE);
    if (cut) {
        longjmp(power_loss, 1);
    }
    return true;
}

static bool program_flash(void *context, uint32_t address, const uint8_t *bytes, size_t size)
{
    (void)context;
    assert(address >= OTA_APP_ADDRESS && address % 2 == 0 && size % 2 == 0);
    assert(address + size <= OTA_FLASH_BASE + FLASH_SIZE);
    uint8_t *target = map(address);
    const bool cut = mutations++ == cut_at;
    if (cut && mode == BEFORE) {
        longjmp(power_loss, 1);
    }
    size_t written = cut && mode == DURING ? size / 2 : size;
    for (size_t i = 0; i < written; ++i) {
        assert(target[i] == 0xff);
        target[i] = bytes[i];
    }
    if (cut) {
        longjmp(power_loss, 1);
    }
    return true;
}

static const ota_flash_t flash = {NULL, read_flash, erase_flash, program_flash};

static uint32_t read32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static void write32(uint8_t *bytes, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i) {
        bytes[i] = (uint8_t)(value >> (8 * i));
    }
}

static void load_fixture(FILE *file, fixture_t *fixture)
{
    uint8_t length[4];
    assert(fread(length, sizeof(length), 1, file) == 1);
    fixture->length = read32(length);
    assert(fixture->length <= OTA_IMAGE_SIZE);
    fixture->count = 1 + (fixture->length + OTA_PAYLOAD_SIZE - 1) / OTA_PAYLOAD_SIZE;
    assert(fread(fixture->package, fixture->length + OTA_HEADER_SIZE, 1, file) == 1);
    assert(fread(fixture->records, OTA_RECORD_SIZE, fixture->count, file) == fixture->count);
}

static void test_mac(FILE *file)
{
    uint8_t image[OTA_IMAGE_SIZE], prefix[16], length[2], expected[32], actual[32];
    for (size_t i = 0; i < sizeof(image); ++i) {
        image[i] = (uint8_t)(i * 37 + 1);
    }
    for (size_t i = 0; i < sizeof(prefix); ++i) {
        prefix[i] = (uint8_t)i;
    }

    while (fread(length, sizeof(length), 1, file) == 1) {
        size_t size = (size_t)length[0] | ((size_t)length[1] << 8);
        assert(size <= sizeof(image));
        assert(fread(expected, sizeof(expected), 1, file) == 1);
        ota_image_mac(actual, key, prefix, image, size);
        assert(memcmp(expected, actual, sizeof(actual)) == 0);
    }
    assert(feof(file));
}

static void set_fixture(const fixture_t *f, uint32_t image, uint32_t metadata)
{
    memcpy(map(image), f->package + OTA_HEADER_SIZE, f->length);
    uint8_t *meta = map(metadata);
    memcpy(meta, f->package, OTA_HEADER_SIZE);
    meta[OTA_HEADER_SIZE] = OTA_META_COMMIT & 0xff;
    meta[OTA_HEADER_SIZE + 1] = OTA_META_COMMIT >> 8;
    write32(meta + OTA_HEADER_SIZE + 2, ~read32(f->package + 4));
}

static void reset_flash(void)
{
    memset(storage, 0xff, sizeof(storage));
    set_fixture(&original, OTA_APP_ADDRESS, OTA_APP_METADATA);
    mutations = 0;
    cut_at = -1;
}

static void expect_install(const fixture_t *f)
{
    const uint32_t version = read32(f->package + 4);
    assert(ota_installed_release(&flash, key) == version);
    assert(memcmp(map(OTA_APP_ADDRESS), f->package + OTA_HEADER_SIZE, f->length) == 0);
    for (size_t i = f->length; i < OTA_IMAGE_SIZE; ++i) {
        assert(map(OTA_APP_ADDRESS)[i] == 0xff);
    }
    assert(memcmp(map(OTA_APP_METADATA), f->package, OTA_HEADER_SIZE) == 0);
}

static void test_rejection(void)
{
    reset_flash();
    assert(ota_boot(&flash, key) == 3);
    uint8_t blank[OTA_KEY_SIZE];
    memset(blank, 0xff, sizeof(blank));
    assert(ota_boot(&flash, blank) == 0);

    ota_receiver_t rx;
    ota_receiver_init(&rx, &flash, key);
    for (size_t i = 0; i < original.count; ++i) {
        assert(ota_receive(&rx, original.records[i]) == OTA_IGNORED);
    }
    assert(mutations == 0);

    const fixture_t *invalid[] = {&bad_vector, &bad_key};
    for (size_t case_no = 0; case_no < sizeof(invalid) / sizeof(invalid[0]); ++case_no) {
        const fixture_t *candidate = invalid[case_no];
        for (size_t i = 0; i < candidate->count; ++i) {
            const ota_result_t expect = i + 1 < candidate->count ? OTA_ACCEPTED : OTA_IGNORED;
            assert(ota_receive(&rx, candidate->records[i]) == expect);
        }
        assert(map(OTA_STAGE_METADATA)[OTA_HEADER_SIZE] == 0xff);
        assert(ota_boot(&flash, key) == 3);
        expect_install(&original);
    }

    map(OTA_APP_ADDRESS)[original.length - 1] ^= 1;
    assert(ota_boot(&flash, key) == 0);
    ota_receiver_init(&rx, &flash, key);
    assert(ota_receive(&rx, original.records[0]) == OTA_IGNORED);
    assert(ota_receive(&rx, replacement.records[0]) == OTA_ACCEPTED);
}

static void test_retransmission(void)
{
    reset_flash();
    memset(map(OTA_STAGE_ADDRESS), 0, OTA_IMAGE_SIZE);
    ota_receiver_t rx;
    ota_receiver_init(&rx, &flash, key);
    assert(ota_receive(&rx, replacement.records[1]) == OTA_IGNORED);
    memcpy(corrupt_record, replacement.records[0], sizeof(corrupt_record));
    corrupt_record[18] ^= 0x80;
    assert(ota_receive(&rx, corrupt_record) == OTA_IGNORED);
    for (unsigned i = 0; i < 100; ++i) {
        assert(ota_receive(&rx, replacement.records[0]) == OTA_ACCEPTED);
        assert(ota_receive(&rx, other.records[0]) == OTA_IGNORED);
        assert(ota_receive(&rx, other.records[1]) == OTA_IGNORED);
    }
    assert(mutations == 0);

    /* Receive out of order, omit one record, then repeat from the manifest. */
    for (size_t i = replacement.count - 1; i >= 2; --i) {
        assert(ota_receive(&rx, replacement.records[i]) == OTA_ACCEPTED);
        assert(ota_receive(&rx, replacement.records[i]) == OTA_ACCEPTED);
    }
    assert(mutations == (int)(replacement.count - 2 + OTA_IMAGE_SIZE / OTA_PAGE_SIZE));
    assert(ota_boot(&flash, key) == 3);
    assert(ota_receive(&rx, replacement.records[0]) == OTA_ACCEPTED);
    assert(ota_receive(&rx, replacement.records[1]) == OTA_STAGED);
    expect_install(&original);

    ota_receiver_init(&rx, &flash, key);
    const int mutation_count = mutations;
    assert(ota_receive(&rx, other.records[0]) == OTA_STAGED);
    assert(ota_receive(&rx, other.records[1]) == OTA_STAGED);
    assert(mutations == mutation_count);
    memcpy(staged_snapshot, storage, sizeof(storage));
}

static void interrupted_boot(int operation, enum cut_mode cut_mode)
{
    mutations = 0;
    cut_at = operation;
    mode = cut_mode;
    if (setjmp(power_loss) == 0) {
        (void)ota_boot(&flash, key);
        assert(0 && "expected a reboot during installation");
    }
    cut_at = -1;
}

static void test_recovery(void)
{
    mutations = 0;
    assert(ota_boot(&flash, key) == 4);
    const int install_mutations = mutations;
    assert(install_mutations > 20);
    for (int operation = 0; operation < install_mutations; ++operation) {
        for (enum cut_mode cut_mode = BEFORE; cut_mode <= AFTER; ++cut_mode) {
            memcpy(storage, staged_snapshot, sizeof(storage));
            interrupted_boot(operation, cut_mode);
            switch (ota_installed_release(&flash, key)) {
            case 3: expect_install(&original); break;
            case 4: expect_install(&replacement); break;
            default: assert(ota_installed_release(&flash, key) == 0); break;
            }
            assert(ota_boot(&flash, key) == 4);
            expect_install(&replacement);
            assert(ota_boot(&flash, key) == 4);
            assert(map(OTA_STAGE_METADATA)[OTA_HEADER_SIZE] == 0xff);
        }
    }

    /* Repeated interruptions preserve the same authenticated staging source. */
    memcpy(storage, staged_snapshot, sizeof(storage));
    for (unsigned reboot = 0; reboot < 6; ++reboot) {
        interrupted_boot(0, AFTER);
    }
    assert(ota_boot(&flash, key) == 4);
    expect_install(&replacement);

    /* A corrupted committed stage must not cause any installed flash writes. */
    memcpy(storage, staged_snapshot, sizeof(storage));
    map(OTA_STAGE_ADDRESS)[replacement.length - 1] ^= 1;
    mutations = 0;
    assert(ota_boot(&flash, key) == 3);
    expect_install(&original);
    assert(mutations == 0);
}

static void receive_other(void)
{
    ota_receiver_t rx;
    ota_receiver_init(&rx, &flash, key);
    for (size_t i = 0; i < other.count; ++i) {
        const ota_result_t expected = i + 1 < other.count ? OTA_ACCEPTED : OTA_STAGED;
        assert(ota_receive(&rx, other.records[i]) == expected);
    }
}

static void interrupted_receive(int operation)
{
    cut_at = operation;
    mode = DURING;
    if (setjmp(power_loss) == 0) {
        receive_other();
        assert(0 && "expected a reboot during reception");
    }
    cut_at = -1;
}

static void test_staging_interruptions(void)
{
    reset_flash();
    receive_other();
    const int stage_mutations = mutations;
    for (int operation = stage_mutations - 4; operation < stage_mutations; ++operation) {
        reset_flash();
        interrupted_receive(operation);
        assert(ota_boot(&flash, key) == 3);
        expect_install(&original);
        receive_other();
        assert(ota_boot(&flash, key) == 5);
        expect_install(&other);
    }
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    for (size_t i = 0; i < sizeof(key); ++i) {
        key[i] = (uint8_t)i;
    }
    FILE *file = fopen(argv[1], "rb");
    assert(file != NULL);
    load_fixture(file, &original);
    load_fixture(file, &replacement);
    load_fixture(file, &other);
    load_fixture(file, &bad_vector);
    load_fixture(file, &bad_key);
    test_mac(file);
    fclose(file);

    test_rejection();
    test_retransmission();
    test_recovery();
    test_staging_interruptions();
    return 0;
}
