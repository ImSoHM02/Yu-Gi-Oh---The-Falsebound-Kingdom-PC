/*
 * SndVpbRef: the host form of SndVoice::vpb (C++ only, pulled in by the generated host copy of
 * include/sound/driver_state.h; see the rules in port/tools/gen_pc_sources.py).
 *
 * On the GameCube the voice table of the sound driver holds `AXVPB*` pointers. On x64 that member would
 * grow SndVoice from 0x40 to 0x48 bytes, and the driver's raw-stride code (`(char*)g_sd + i * 0x40`,
 * SND_ROW / SND_TAIL) would no longer find the voices that `g_sd->voice[i]` finds. SndVpbRef is a 32-bit
 * handle (index + 1 into the host AX voice pool of port/src/snd_ax.cpp, 0 = none) that converts to and
 * from `AXVPB*` and dereferences with `->`, so the driver code keeps compiling unchanged and SndVoice
 * keeps its GameCube size.
 *
 * Dereferencing a null handle yields a zeroed stand-in voice instead of crashing. The console read and
 * wrote the low memory around address 0 in that case (the driver's frame callback does it for a voice
 * that has flags but no AX voice); the stand-in keeps such a read harmless.
 */
#ifndef PORT_SND_VPB_H
#define PORT_SND_VPB_H

#ifdef __cplusplus

#include <stdint.h>

struct _AXVPB;

extern "C" {
/* snd_ax.cpp */
struct _AXVPB* port_ax_vpb_from_handle(uint32_t handle); /* NULL for 0 */
uint32_t port_ax_vpb_to_handle(const struct _AXVPB* vpb); /* 0 for NULL */
struct _AXVPB* port_ax_null_vpb(void);                    /* zeroed stand-in, never handed out by AXAcquireVoice */
}

class SndVpbRef {
public:
    uint32_t handle;

    SndVpbRef& operator=(struct _AXVPB* vpb)
    {
        handle = port_ax_vpb_to_handle(vpb);
        return *this;
    }
    /* `v->vpb = 0;` (the literal is an int, not a pointer, as far as overload resolution goes). */
    SndVpbRef& operator=(int zero)
    {
        (void)zero;
        handle = 0;
        return *this;
    }
    operator struct _AXVPB*() const { return port_ax_vpb_from_handle(handle); }
    struct _AXVPB* operator->() const
    {
        struct _AXVPB* vpb = port_ax_vpb_from_handle(handle);

        return vpb != 0 ? vpb : port_ax_null_vpb();
    }
};

#endif /* __cplusplus */

#endif /* PORT_SND_VPB_H */
