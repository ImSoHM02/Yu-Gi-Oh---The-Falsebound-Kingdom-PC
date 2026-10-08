/*
 * Silent stand-ins for the audio SDK that the movie player (thp.c) and the sound driver (src/sound) call and that
 * Aurora does not provide: AI (DMA and stream), AXFX reverb, and ARGetBaseAddress.
 *
 * The AX voices, the AR/ARQ transfers and the driver's DVD reads are not here any more: port/src/snd_ax.cpp
 * (AX voice emulation, driven by the virtual retrace) and port/src/snd_host.cpp (DVD reads, ARAM copies,
 * completions on the main thread) make the driver's own state machines run, silently
 * (port/docs/sound-host.md).
 *
 * What is left silent (the mixer behind the AX voices and the output to the device are snd_mix.cpp / audio_out.cpp,
 * port/docs/audio.md; "THP" there says how the movie player's AI side is meant to plug in):
 *   - AI: the movie player streams its audio through AIInitDMA/AIStartDMA double buffers and reads
 *     AIGetDMAStartAddr to see which half is playing (thp.c). Nothing consumes the buffers yet, and
 *     AIRegisterDMACallback returns no previous callback (the SDK's AX registers one), which keeps the movie
 *     player from starting (docs: boot-bringup.md, blocker 5).
 *   - AXFX reverb: the driver sets up its reverb state and never calls the callback without an audio backend.
 * TODO(port-runtime/thp): the AI side (an AI tick per AX frame, the DMA callback chain, the buffers THP mixes into).
 */
#include <dolphin/ai.h>
#include <dolphin/ar.h>
#include <dolphin/axfx.h>

/* ---- AI ------------------------------------------------------------------------- */

static AIDCallback ai_dma_callback;
static uintptr_t ai_dma_start;
static u32 ai_dma_length;

void AIInit(u8* stack)
{
    (void)stack;
}

AIDCallback AIRegisterDMACallback(AIDCallback callback)
{
    AIDCallback old = ai_dma_callback;

    ai_dma_callback = callback;
    return old;
}

void AIInitDMA(uintptr_t start_addr, u32 length)
{
    ai_dma_start = start_addr;
    ai_dma_length = length;
}

void AIStartDMA(void)
{
}

/* Physical address of the DMA buffer in progress (thp.c adds 0x80000000 to turn it into a cached one). */
u32 AIGetDMAStartAddr(void)
{
    return (u32)ai_dma_start & 0x3FFFFFFF;
}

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

/* ---- AR (the call Aurora's AR.cpp lacks) ------------------------------------------- */

/* First ARAM byte the game may use (the SDK reserves the low 16 KiB for the DSP). */
u32 ARGetBaseAddress(void)
{
    return 0x4000;
}

/* ---- AXFX ---------------------------------------------------------------------------- */

int AXFXReverbStdInit(struct AXFX_REVERBSTD* rev)
{
    (void)rev;
    return 1;
}

void AXFXReverbStdCallback(struct AXFX_BUFFERUPDATE* bufferUpdate, struct AXFX_REVERBSTD* reverb)
{
    (void)bufferUpdate;
    (void)reverb;
}
