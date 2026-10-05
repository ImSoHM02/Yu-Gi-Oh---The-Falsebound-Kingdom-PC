/*
 * Force-included before every decomp translation unit in the PC build
 * (`-include port_prelude.h`). It carries the CodeWarrior/PowerPC shims that
 * the decomp sources assume and that cannot be expressed as a header override.
 * Nothing here changes decomp semantics; each block says which decomp line it
 * works around.
 */
#ifndef PORT_PRELUDE_H
#define PORT_PRELUDE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Game code is written for 32-bit-pointer structs. The size/offset asserts in
 * include/game/*.h (GAME_STATIC_ASSERT, `#ifndef`-guarded in card.h) describe
 * the GameCube layout; they are only true for 32-bit pointers, so a 64-bit
 * build turns them off here. The 32-bit build keeps them (a free layout check).
 */
#if UINTPTR_MAX > 0xFFFFFFFFu
#define GAME_STATIC_ASSERT(name, cond) typedef char name[1]
#endif

/*
 * src/game/unit_8009C110.c declares `int snprintf(char*, u32, const char*, ...)`
 * itself (u32 count), which conflicts with the C library's size_t on 64-bit.
 * Rename the C library's after its header was seen and provide the u32 version
 * in port/src/compat.c.
 */
#define snprintf port_snprintf

/*
 * src/sysdolphin/baselib/util.h:11 does `#undef fabsf` and defines its own
 * `inline float fabsf(float)` on top of CodeWarrior's `__fabsf` intrinsic. The
 * UCRT already defines fabsf inline, so rename that one while <math.h> is
 * parsed.
 */
#define fabsf port_ucrt_fabsf
#include <math.h>
#undef fabsf

/*
 * CodeWarrior treats a plain `inline` function as file-local. In C99 (clang's C
 * mode) a plain `inline` definition emits nothing, and any call the optimizer
 * does not inline fails to link (HSD's jobj.h alone has ~60 of these, e.g.
 * HSD_JObjSetupMatrix). Make them static. The standard headers above were parsed
 * before this point, so their own `inline`s are untouched.
 */
#ifndef __cplusplus
#define inline static __inline
#endif

#define __fabsf(x) __builtin_fabsf(x)
#define __fabs(x) __builtin_fabs(x)
/* __frsqrte is declared by hand in src/game/math.c and used by its sqrtf; it is a
 * real function in port/src/compat.c (an exact PPC frsqrte estimate would go there). */

#endif
