/*
 * Shims for call sites in decomp code that break on a 64-bit host with the real SDK (Aurora): a pointer parameter
 * declared as an integer (rules 1/2 of the PC port rules), or an SDK call whose host implementation touches more
 * memory than the original did. Each shim keeps the decomp's signature and fixes the value or the buffer. The
 * CMake file redirects exactly the offending translation unit to its shim by name (a compile definition on that
 * one file), so the decomp sources stay untouched. An entry goes away when the decomp call is fixed.
 */
#include <string.h>

#include <dolphin/gx.h>
#include <dolphin/pad.h>
#include <game/unit_80094AD8.h>

/* sys_init.c:game_init calls fn_80094EB4(1, 0, 0, 0, 0x5A, 0) with `s32 f` where the parameter is `GXColor*`. */
int port_fn_80094EB4_s32(int slot, int mode, int speed, int cur, int max, int color)
{
    return fn_80094EB4(slot, mode, speed, cur, max, (GXColor*)(uintptr_t)(unsigned int)color);
}

/*
 * pad.c:fn_80092DC8 calls PADClamp(&status) on ONE PADStatus local. The SDK's PADClamp clamps all four
 * channels (Aurora's does: it reads and writes status[0..3]), so on the host it writes 48 bytes past a 16-byte
 * local: the stack cookie check kills the process whenever the stack garbage behind it looks like a valid
 * channel (err == 0), which makes the failure intermittent. This clamps one entry through a four-entry scratch
 * array. (The same overrun existed on the console, where nothing checked it.)
 */
void port_PADClamp_one(PADStatus* status)
{
    PADStatus scratch[PAD_CHANMAX];
    int i;

    memset(scratch, 0, sizeof(scratch));
    for (i = 1; i < PAD_CHANMAX; i++) {
        scratch[i].err = PAD_ERR_NO_CONTROLLER; /* PADClamp skips channels with an error */
    }
    scratch[0] = *status;
    PADClamp(scratch);
    *status = scratch[0];
}
