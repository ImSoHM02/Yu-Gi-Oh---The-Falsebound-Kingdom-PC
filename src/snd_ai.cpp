/*
 * The audio interface (AI): the DMA that plays the last stage of the audio chain, modelled so that the movie player's
 * AI callback (thp.c) runs unchanged on top of the sound driver's AX frame. See port/docs/audio.md, "THP".
 *
 * On the console the AI plays one buffer at a time out of main memory. When a buffer has been played the hardware starts
 * the one that the software programmed with AIInitDMA (its start and length registers) and raises an interrupt; the callback
 * registered with AIRegisterDMACallback then programs the buffer that follows. The SDK's AX registers a callback that
 * renders the next AX frame (5 ms, 160 stereo samples at 32 kHz = 0x280 bytes) and programs it; the movie player (thp.c)
 * registers its own and, in the modes where the sound driver runs, calls AX's first, reads back the buffer AX programmed
 * (AIGetDMAStartAddr), mixes the movie's decoded audio into a buffer of its own and programs that one instead. So the
 * chain is  AX frame -> (movie mix) -> AI -> device, and what reaches the device is whatever was programmed last.
 *
 * The port ticks the AI once per AX frame, 200 times per second of virtual time (snd_ax.cpp: port_audio_retrace), on the
 * main thread, where the console takes the interrupt. One tick is
 *   1. the DMA latches the registers and plays that buffer (it is handed to the output, audio_out.cpp), then
 *   2. the interrupt: the registered callback runs and programs the next buffer.
 * The first tick has nothing latched yet (the AX callback has not run), so it plays nothing; from the second on, the output
 * is the buffers in the order they were programmed, one AX frame behind the callback, as on the console. A callback that
 * does not program a new buffer makes the DMA play the previous one again (the registers keep their values), as the
 * hardware does.
 *
 * Buffers are plain host memory in host byte order: everything that fills or reads them is code compiled for the host
 * (the port's AX frame, thp.c's mixer), so nothing is swapped; the buffers' address is the host pointer, not the 32-bit
 * physical address the SDK's AIGetDMAStartAddr returns (port_AIGetDMAStartPtr gives thp.c the pointer; the decomp's
 * `AIGetDMAStartAddr() + 0x80000000` is guarded under TARGET_PC).
 */
#include <stdint.h>
#include <stdio.h>

extern "C" {
#include <dolphin/ai.h>
}

#include "port_audio.h"

namespace {

AIDCallback g_callback;     /* AIRegisterDMACallback */
uintptr_t g_start;          /* the DMA start register: the buffer programmed last */
u32 g_length;               /* the DMA length register, bytes */
bool g_running;             /* AIStartDMA has been called and the DMA has not been stopped */
u32 g_ticks;

} // namespace

extern "C" {

void AIInit(u8* stack)
{
    (void)stack;
}

AIDCallback AIRegisterDMACallback(AIDCallback callback)
{
    AIDCallback old = g_callback;

    g_callback = callback;
    return old;
}

void AIInitDMA(uintptr_t start_addr, u32 length)
{
    g_start = start_addr;
    g_length = length;
}

void AIStartDMA(void)
{
    g_running = true;
}

void AIStopDMA(void)
{
    g_running = false;
}

BOOL AIGetDMAEnableFlag(void)
{
    return g_running;
}

u32 AIGetDMALength(void)
{
    return g_length;
}

/* The SDK's value: the 32-bit physical address of the buffer. thp.c's PC branch asks for the pointer instead. */
u32 AIGetDMAStartAddr(void)
{
    return (u32)g_start & 0x3FFFFFFF;
}

uintptr_t port_AIGetDMAStartPtr(void)
{
    return g_start;
}

/* AXInit: the console's __AXOutInit starts the DMA on a silent buffer. The port starts the DMA with nothing programmed
 * (the first tick plays nothing), which keeps the output aligned with the AX frames. */
void port_ai_reset(void)
{
    g_start = 0;
    g_length = 0;
    g_running = true;
}

int port_ai_active(void)
{
    return g_running && g_callback != nullptr;
}

void port_ai_tick(void)
{
    if (!g_running) {
        return;
    }
    g_ticks++;
    if (g_start != 0 && g_length >= 4) {
        port_audio_ai_output(reinterpret_cast<const int16_t*>(g_start), g_length / 4);
    }
    if (g_callback != nullptr) {
        g_callback();
    }
}

uint32_t port_ai_tick_count(void)
{
    return g_ticks;
}

/* ---- the stream (the AI's second input, a streamed sound from the DVD): not used by the game --------------------------- */

static u32 ai_stream_play_state;
static u8 ai_stream_vol_left;
static u8 ai_stream_vol_right;

void AISetStreamPlayState(u32 state)
{
    ai_stream_play_state = state;
}

void AISetStreamVolLeft(u8 vol)
{
    ai_stream_vol_left = vol;
}

void AISetStreamVolRight(u8 vol)
{
    ai_stream_vol_right = vol;
}

} // extern "C"
