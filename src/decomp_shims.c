/*
 * Shims for call sites in decomp code that break on a 64-bit host with the real SDK (Aurora): a pointer parameter
 * declared as an integer (rules 1/2 of the PC port rules), or an SDK call whose host implementation touches more
 * memory than the original did. Each shim keeps the decomp's signature and fixes the value or the buffer. The
 * CMake file redirects exactly the offending translation unit to its shim by name (a compile definition on that
 * one file), so the decomp sources stay untouched. An entry goes away when the decomp call is fixed.
 */
#include <string.h>

#include <dolphin/pad.h>

#include "port_input.h"

void port_sdk_PADClamp(PADStatus* status); /* sdk_padclamp.c: the decomp's PadClamp.c, the console's clamp */

/*
 * pad.c:game_pad_adjust_sticks calls PADClamp(&status) on ONE PADStatus local. The SDK's PADClamp clamps all four
 * channels (Aurora's does: it reads and writes status[0..3]), so on the host it writes 48 bytes past a 16-byte
 * local: the stack cookie check kills the process whenever the stack garbage behind it looks like a valid
 * channel (err == 0), which makes the failure intermittent. This clamps one entry through a four-entry scratch
 * array. (The same overrun existed on the console, where nothing checked it.)
 */
static void clamp_one(PADStatus* status, void (*clamp)(PADStatus*))
{
    PADStatus scratch[PAD_CHANMAX];
    int i;

    memset(scratch, 0, sizeof(scratch));
    for (i = 1; i < PAD_CHANMAX; i++) {
        scratch[i].err = PAD_ERR_NO_CONTROLLER; /* PADClamp skips channels with an error */
    }
    scratch[0] = *status;
    clamp(scratch);
    *status = scratch[0];
}

/* The clamp itself: Aurora's PADClamp for a device; for a stick pair that came from injected input alone (a script, autoplay, a
 * recorded input tape) the SDK's, so that recorded input gives the console's values (port_input.h, port_input_take_sdk_clamp; the
 * first call after each pad read is port 0's). The triggers are the same in both. */
void port_PADClamp_one(PADStatus* status)
{
    int sdk = port_input_take_sdk_clamp();
    PADStatus exact;

    if (sdk != 0) {
        exact = *status;
        clamp_one(&exact, port_sdk_PADClamp);
    }
    clamp_one(status, PADClamp);
    if ((sdk & PORT_SDK_CLAMP_MAIN) != 0) {
        status->stickX = exact.stickX;
        status->stickY = exact.stickY;
    }
    if ((sdk & PORT_SDK_CLAMP_C) != 0) {
        status->substickX = exact.substickX;
        status->substickY = exact.substickY;
    }
}
