/* SPDX-License-Identifier: BSL-1.0 */
/* What the C core takes from <string.h> when it is built without a C library -
   the static core everywhere, and wasm32-freestanding - each of which the
   program it is linked into (or the compiler's runtime) supplies. */
#ifndef FX_SHADER_FREESTANDING_STRING_H
#define FX_SHADER_FREESTANDING_STRING_H
#include <stddef.h>
void *memcpy(void *to, const void *from, size_t size);
void *memset(void *to, int byte, size_t size);
int memcmp(const void *a, const void *b, size_t size);
#endif
