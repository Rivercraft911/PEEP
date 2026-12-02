#ifndef PEEP_OTA_H
#define PEEP_OTA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define OTA_FLASH_BASE 0x08000000u
#define OTA_APP_ADDRESS 0x08001800u
#define OTA_STAGE_ADDRESS 0x08004800u
#define OTA_APP_METADATA 0x08007800u
#define OTA_STAGE_METADATA 0x08007c00u
#define OTA_PAGE_SIZE 1024u
#define OTA_IMAGE_SIZE (12u * OTA_PAGE_SIZE)
#define OTA_KEY_SIZE 32u
#define OTA_HEADER_SIZE 48u
#define OTA_PAYLOAD_SIZE 64u
#define OTA_RECORD_SIZE 78u
/* Metadata contains the package header, a commit halfword, and the inverted release. */
#define OTA_META_COMMIT 0xb25eu
#define OTA_META_SIZE (OTA_HEADER_SIZE + 6u)

typedef struct {
    void *context;
    const uint8_t *(*read)(void *context, uint32_t address);
    bool (*erase)(void *context, uint32_t page_address);
    /* Address and size are even. Source bytes may lie in flash. */
    bool (*program)(void *context, uint32_t address, const uint8_t *bytes, size_t size);
} ota_flash_t;

typedef enum {
    OTA_IGNORED,
    OTA_ACCEPTED,
    OTA_STAGED,
} ota_result_t;

typedef struct {
    const ota_flash_t *flash;
    const uint8_t *key;
    uint32_t installed_release;
    uint16_t erased_pages;
    uint16_t remaining_chunks;
    bool active;
    bool staged;
    uint8_t header[OTA_HEADER_SIZE];
    uint8_t received[OTA_IMAGE_SIZE / OTA_PAYLOAD_SIZE / 8u];
} ota_receiver_t;

/* A selected manifest remains active until completion, flash failure, or reinitialization. */
void ota_receiver_init(ota_receiver_t *receiver, const ota_flash_t *flash,
                       const uint8_t key[OTA_KEY_SIZE]);
/* Pass an exact OTA_RECORD_SIZE-byte record. OTA_STAGED indicates a pending install. */
ota_result_t ota_receive(ota_receiver_t *receiver, const uint8_t record[OTA_RECORD_SIZE]);

/* Boot-time recovery/install, followed by an authenticated installed release or zero. */
uint32_t ota_boot(const ota_flash_t *flash, const uint8_t key[OTA_KEY_SIZE]);
uint32_t ota_installed_release(const ota_flash_t *flash, const uint8_t key[OTA_KEY_SIZE]);

#endif
