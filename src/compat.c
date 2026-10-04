/*
 * Port-side glue for the places where the decomp's SDK/CodeWarrior assumptions
 * meet the host. Spike quality: each function says what the real version needs.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <math.h>

#include <dolphin/types.h>
#include <dolphin/gx.h>
#include <dolphin/card.h>

#undef GXSetArray
#undef CARDInit

/* unit_8009C110.c declares snprintf with a u32 count (prelude renames it). */
int port_snprintf(char* s, u32 n, const char* fmt, ...)
{
    va_list ap;
    int r;

    va_start(ap, fmt);
    r = vsnprintf(s, (size_t)n, fmt, ap);
    va_end(ap);
    return r;
}

/*
 * CodeWarrior __frsqrte: PowerPC reciprocal square root *estimate* (12 bits).
 * src/game/math.c refines it with three Newton steps, so a true rsqrt gives the
 * same converged result to float precision; bit-exact replay would need the
 * hardware's table.
 */
double __frsqrte(double x)
{
    return 1.0 / sqrt(x);
}

/*
 * src/sysdolphin/baselib/util.h defines `inline float fabsf(float)` (C99 inline
 * definition, no external symbol). Calls the compiler does not inline need one.
 */
float port_fabsf_external(float x)
{
    return __builtin_fabsf(x);
}
#if defined(_MSC_VER)
#pragma comment(linker, "/alternatename:fabsf=port_fabsf_external")
#endif

/* ---- GX vertex arrays ---------------------------------------------------- */

/*
 * Aurora's GXSetArray needs (size, little-endian flag). HSD only passes
 * (attr, base, stride). A real implementation keeps a registry of loaded model
 * archives (base, length, endianness after conversion) and returns the bytes
 * from `base` to the end of the owning allocation. Spike: registry not built;
 * report 0x10000 bytes, little-endian = converted data (see spike-report.md).
 */
void port_GXSetArray(GXAttr attr, const void* base, u8 stride)
{
    GXSetArray(attr, base, 0x10000u, stride, true);
}

void port_CARDInit(void)
{
    CARDInit("GYFE", "A4");
}
