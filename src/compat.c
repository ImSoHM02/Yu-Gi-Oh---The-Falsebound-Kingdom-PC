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
