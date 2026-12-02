#include "blake2s.h"

#include <stdbool.h>
#include <string.h>

/* BLAKE2s-256 with a 32-byte key, per RFC 7693 (Saarinen and Aumasson). */
static const uint32_t iv[8] = {
    0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
};

static const uint8_t sigma[10][16] = {
    { 0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15},
    {14, 10,  4,  8,  9, 15, 13,  6,  1, 12,  0,  2, 11,  7,  5,  3},
    {11,  8, 12,  0,  5,  2, 15, 13, 10, 14,  3,  6,  7,  1,  9,  4},
    { 7,  9,  3,  1, 13, 12, 11, 14,  2,  6,  5, 10,  4,  0, 15,  8},
    { 9,  0,  5,  7,  2,  4, 10, 15, 14,  1, 11, 12,  6,  8,  3, 13},
    { 2, 12,  6, 10,  0, 11,  8,  3,  4, 13,  7,  5, 15, 14,  1,  9},
    {12,  5,  1, 15, 14, 13,  4, 10,  0,  7,  6,  3,  9,  2,  8, 11},
    {13, 11,  7, 14, 12,  1,  3,  9,  5,  0, 15,  4,  8,  6,  2, 10},
    { 6, 15, 14,  9, 11,  3,  0,  8, 12,  2, 13,  7,  1,  4, 10,  5},
    {10,  2,  8,  4,  7,  6,  1,  5, 15, 11,  9, 14,  3, 12, 13,  0},
};

static uint32_t rotate_right(uint32_t word, unsigned shift)
{
    return (word >> shift) | (word << (32u - shift));
}

static void mix(uint32_t v[16], unsigned a, unsigned b, unsigned c, unsigned d,
                uint32_t x, uint32_t y)
{
    v[a] += v[b] + x;
    v[d] = rotate_right(v[d] ^ v[a], 16);
    v[c] += v[d];
    v[b] = rotate_right(v[b] ^ v[c], 12);
    v[a] += v[b] + y;
    v[d] = rotate_right(v[d] ^ v[a], 8);
    v[c] += v[d];
    v[b] = rotate_right(v[b] ^ v[c], 7);
}

/* The OTA image size bounds the byte counter well below 2^32. */
static void compress(uint32_t h[8], const uint8_t block[64], uint32_t used, bool final)
{
    uint32_t v[16];
    uint32_t m[16];
    memcpy(v, h, sizeof(iv));
    memcpy(v + 8, iv, sizeof(iv));
    v[12] ^= used;
    if (final) {
        v[14] = ~v[14];
    }

    for (unsigned i = 0; i < 16; ++i) {
        const uint8_t *p = block + 4 * i;
        m[i] = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
               ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    }

    for (unsigned round = 0; round < 10; ++round) {
        const uint8_t *s = sigma[round];
        mix(v, 0, 4, 8, 12, m[s[0]], m[s[1]]);
        mix(v, 1, 5, 9, 13, m[s[2]], m[s[3]]);
        mix(v, 2, 6, 10, 14, m[s[4]], m[s[5]]);
        mix(v, 3, 7, 11, 15, m[s[6]], m[s[7]]);
        mix(v, 0, 5, 10, 15, m[s[8]], m[s[9]]);
        mix(v, 1, 6, 11, 12, m[s[10]], m[s[11]]);
        mix(v, 2, 7, 8, 13, m[s[12]], m[s[13]]);
        mix(v, 3, 4, 9, 14, m[s[14]], m[s[15]]);
    }

    for (unsigned i = 0; i < 8; ++i) {
        h[i] ^= v[i] ^ v[i + 8];
    }
}

void ota_image_mac(uint8_t output[32], const uint8_t key[32],
                   const uint8_t prefix[16], const uint8_t *image, size_t length)
{
    uint32_t h[8];
    uint8_t block[64];
    memcpy(h, iv, sizeof(h));
    h[0] ^= 0x01012020u;
    memcpy(block, key, 32);
    memset(block + 32, 0, 32);
    compress(h, block, 64, false);

    const size_t first = length < 48 ? length : 48;
    memcpy(block, prefix, 16);
    memcpy(block + 16, image, first);
    uint32_t used = 64u + 16u + (uint32_t)first;
    image += first;
    length -= first;

    if (length == 0) {
        memset(block + 16 + first, 0, 48 - first);
    } else {
        compress(h, block, used, false);
        while (length > sizeof(block)) {
            used += sizeof(block);
            compress(h, image, used, false);
            image += sizeof(block);
            length -= sizeof(block);
        }
        memcpy(block, image, length);
        memset(block + length, 0, sizeof(block) - length);
        used += (uint32_t)length;
    }
    compress(h, block, used, true);

    for (unsigned i = 0; i < 8; ++i) {
        for (unsigned j = 0; j < 4; ++j) {
            output[4 * i + j] = (uint8_t)(h[i] >> (8 * j));
        }
    }
}
