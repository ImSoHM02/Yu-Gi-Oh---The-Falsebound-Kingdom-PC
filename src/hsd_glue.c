/*
 * Functions of the HSD library that the decomp only has as CodeWarrior
 * non-static `inline` definitions, which a host compiler does not turn into
 * linkable symbols.
 *
 * sysdolphin/baselib/jobj.h defines HSD_JObjSetupMatrix as `inline` for the
 * console build (a real function in the original library, emitted wherever it
 * is used) and as `static inline` everywhere else (PC rule 6: no reliance on
 * CodeWarrior inline linkage). The game's own units (src/game/model.c) call it
 * through include/game/hsd/jobj.h, which renames the header's copy and declares
 * the real function extern. On the host nothing defines that function, so it is
 * defined here, with the body of the header's inline copy.
 */
#include <game/hsd/jobj.h>

void HSD_JObjSetupMatrix(HSD_JObj* jobj)
{
    if (!jobj || !HSD_JObjMtxIsDirty_inline(jobj)) {
        return;
    }
    HSD_JObjSetupMatrixSub(jobj);
}
