#ifndef PEEP_BOOT_H
#define PEEP_BOOT_H

#include <stdint.h>

#define PEEP_VECTOR_WORDS 48U

extern volatile uint32_t __boot_release;
extern volatile uint32_t __ram_vectors[PEEP_VECTOR_WORDS];

#endif
