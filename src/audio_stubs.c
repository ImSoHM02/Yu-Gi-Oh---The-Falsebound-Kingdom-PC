/*
 * Silent stand-ins for the audio SDK that the sound driver (src/sound) calls and that Aurora does not provide: AXFX reverb
 * and ARGetBaseAddress.
 *
 * The AX voices, the AR/ARQ transfers and the driver's DVD reads are not here: port/src/snd_ax.cpp (AX voice emulation, driven by
 * the virtual retrace) and port/src/snd_host.cpp (DVD reads, ARAM copies, completions on the main thread) make the driver's own
 * state machines run, with the mixer behind them (snd_mix.cpp, audio_out.cpp; port/docs/audio.md). The AI (the audio DMA and
 * its callback, which the movie player hooks) is port/src/snd_ai.cpp.
 *
 * What is left silent:
 *   - AXFX reverb: the driver sets up its reverb state and never feeds it (every aux volume it writes is 0).
 */
#include <dolphin/ar.h>
#include <dolphin/axfx.h>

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
