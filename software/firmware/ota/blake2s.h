#ifndef PEEP_BLAKE2S_H
#define PEEP_BLAKE2S_H

#include <stddef.h>
#include <stdint.h>

void ota_image_mac(uint8_t output[32], const uint8_t key[32],
                   const uint8_t prefix[16], const uint8_t *image, size_t length);

#endif
