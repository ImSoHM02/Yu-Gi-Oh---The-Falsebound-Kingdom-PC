/*
 * Shims for call sites in decomp code whose prototypes are wrong for a 64-bit host (rule 1/2 of the PC port
 * rules): the decomp declares a pointer parameter as an integer, passes a small constant, and on x64 the
 * callee reads 8 bytes where the caller wrote 4. Each shim keeps the decomp's signature and widens the value
 * correctly. The CMake file redirects exactly the offending translation unit to the shim by name. Every entry
 * goes away when the prototype is fixed in the decomp (the rule-1 prototype task).
 */
#include <dolphin/gx.h>
#include <game/unit_80094AD8.h>

/* sys_init.c:game_init calls fn_80094EB4(1, 0, 0, 0, 0x5A, 0) with `s32 f` where the parameter is `GXColor*`. */
int port_fn_80094EB4_s32(int slot, int mode, int speed, int cur, int max, int color)
{
    return fn_80094EB4(slot, mode, speed, cur, max, (GXColor*)(uintptr_t)(unsigned int)color);
}
