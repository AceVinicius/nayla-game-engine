/* The triangle's SPIR-V. ADR-014 Decision 5: each generated header is
 * included in exactly one .c file, so the application and the tests reach the
 * words through this one. */
#ifndef NAYLA_TRIANGLE_SPV_H
#define NAYLA_TRIANGLE_SPV_H

#include <stddef.h>
#include <stdint.h>

extern const uint32_t triangle_vert_spv[];
extern const uint32_t triangle_frag_spv[];
extern const size_t triangle_vert_spv_size; /* bytes */
extern const size_t triangle_frag_spv_size;

#endif
