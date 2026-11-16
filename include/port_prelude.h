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
 * The sound driver (src/sound/*.cpp) is C++, and its header wraps the SDK includes in `extern "C"` with
 * `#define wchar_t` around them (the MSL typedefs wchar_t). Aurora's headers pull in C++ standard headers
 * (<cstdio> and friends), which break under both. Include them first: their guards then make the
 * driver header's later includes no-ops.
 */
#ifdef __cplusplus
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#endif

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
 * src/sysdolphin/baselib/util.h:11 does `#undef fabsf` and defines its own
 * `inline float fabsf(float)` on top of CodeWarrior's `__fabsf` intrinsic. The
 * UCRT already defines fabsf inline, so rename that one while <math.h> is
 * parsed.
 */
#ifndef __cplusplus
#define fabsf port_ucrt_fabsf
#include <math.h>
#undef fabsf
#endif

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
 * real function in src/compat.c (an exact PPC frsqrte estimate would go there). */

/* rand() and srand() of every C translation unit (the game, the effect modules, the port's own C files) are the console's own MSL
 * generator (src/port_game_rand.c), not the host C library's: the same stream on Windows and Linux, shared with nothing outside the
 * game, and its state can be read and set (online versus: docs/versus-core.md). The standard headers above were parsed first, so their
 * declarations keep the host names. */
#ifndef __cplusplus
int port_game_rand(void);
void port_game_srand(unsigned int seed);
#define rand port_game_rand
#define srand port_game_srand
#endif

/* The control-stick bits of the HSD controller's button words (game_pad_query, include/game/pad.h's PAD_DIR_*). The decomp's
 * <dolphin/pad.h> defines them; Aurora's, which the port compiles against, does not. Same values as the decomp's header. */
#ifndef PAD_STICK_UP
#define PAD_STICK_UP (1 << 16)
#define PAD_STICK_DOWN (1 << 17)
#define PAD_STICK_LEFT (1 << 18)
#define PAD_STICK_RIGHT (1 << 19)
#define PAD_SUBSTICK_UP (1 << 20)
#define PAD_SUBSTICK_DOWN (1 << 21)
#define PAD_SUBSTICK_LEFT (1 << 22)
#define PAD_SUBSTICK_RIGHT (1 << 23)
#endif

#endif
