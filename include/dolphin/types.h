/*
 * Port shim over Aurora's <dolphin/types.h>.
 *
 * The decomp writes `static u8 buf[N] ATTRIBUTE_ALIGN(32);` (attribute after
 * the declarator, CodeWarrior style). Aurora picks `__declspec(align)` when
 * the compiler is MSVC-compatible, which only works before the declarator, so
 * use the GNU attribute form (clang and clang-cl both accept it).
 */
#ifndef PORT_DOLPHIN_TYPES_H
#define PORT_DOLPHIN_TYPES_H

#include_next <dolphin/types.h>

#undef ATTRIBUTE_ALIGN
#define ATTRIBUTE_ALIGN(num) __attribute__((aligned(num)))

#endif
