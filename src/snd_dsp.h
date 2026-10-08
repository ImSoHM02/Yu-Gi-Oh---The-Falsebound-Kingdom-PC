/*
 * The DSP side of one AX voice (port/src/snd_ax.cpp owns the pool and the sync step, snd_mix.cpp the arithmetic).
 *
 * What the console's DSP holds for a voice is a copy of part of the AXPB (parameter block): the CPU edits its own
 * copy (AXVPB::pb), sets sync flags, and __AXSyncPBs copies the selected parts down at the end of an AX frame. The
 * emulated DSP keeps that copy in this struct and renders one frame (160 samples at 32 kHz) per AX frame.
 *
 * Two ways to advance a running voice by one frame; both move the same position, ramp the same volume and end the
 * voice at the same sample, so the sound driver (which reads the position and the volume back through the PB) sees no
 * difference:
 *   - advance_timing(): arithmetic only. Used when nothing listens (--mute without a dump, PORT_TURBO runs).
 *   - render():         decodes ADPCM from ARAM, resamples, applies the volume envelope and the mixer volumes, and adds
 *                       the result to the frame's left and right accumulators.
 * port_snd_dsp_selftest() (snd_ax.cpp, run by --selftest) checks that they stay in step.
 */
#ifndef PORT_SND_DSP_H
#define PORT_SND_DSP_H

#include <stddef.h>
#include <stdint.h>

namespace snd {

constexpr uint32_t kFrameSamples = 160; /* one AX frame */

enum : uint16_t { kStateStop = 0, kStateRun = 1 };
enum : uint16_t { kFormatAdpcm = 0, kFormatPcm16 = 10, kFormatPcm8 = 25 };

/* AXPBMIX word indices (the struct is 18 u16 in this order). */
enum MixWord {
    kMixL = 0, kMixDeltaL = 1, kMixR = 2, kMixDeltaR = 3, kMixAuxAL = 4, kMixDeltaAuxAL = 5, kMixAuxAR = 6,
    kMixDeltaAuxAR = 7, kMixAuxBL = 8, kMixDeltaAuxBL = 9, kMixAuxBR = 10, kMixDeltaAuxBR = 11, kMixAuxBS = 12,
    kMixDeltaAuxBS = 13, kMixS = 14, kMixDeltaS = 15, kMixAuxAS = 16, kMixDeltaAuxAS = 17, kMixWords = 18
};

/* AXPB::mixerCtrl bits that select what the DSP mixes (the SDK builds them in AXSetVoiceMix; see snd_ax.cpp). */
enum : uint16_t { kCtrlL = 0x1, kCtrlR = 0x2, kCtrlS = 0x4, kCtrlRamp = 0x8, kCtrlAux = 0x3FF0 };

struct DspVoice {
    uint16_t state;
    uint16_t loop_flag;
    uint16_t format;
    uint32_t loop_addr;
    uint32_t end_addr;
    uint32_t cur_addr; /* nibbles (ADPCM), samples (PCM16), bytes (PCM8) */
    uint32_t ratio;    /* 16.16 source samples per output sample */
    uint32_t frac;     /* fraction of the next source sample, 16 bits */
    uint16_t volume;   /* volume envelope (0x8000 = unity) */
    int16_t delta;     /* volume change per output sample */

    /* Mixer */
    uint16_t mixer_ctrl;
    uint16_t mix[kMixWords]; /* current mixer volumes (0x8000 = unity), ramped by their deltas when kCtrlRamp is set */

    /* ADPCM decoder state */
    int16_t coef[16]; /* a[8][2] */
    uint16_t pred_scale;
    int16_t yn1, yn2;
    uint16_t loop_pred_scale;
    int16_t loop_yn1, loop_yn2;
    bool header_pending; /* the frame header at the current address has to be read before its first sample */

    /* Sample-rate converter: the four newest source samples, oldest first; the output lies between [1] and [2]. */
    int16_t hist[4];

    /* De-pop: where the last frame's output stopped (the value is held, then ramped to zero over the next frame). */
    float last_l, last_r;
    float pop_l, pop_r;
};

/* Samples from the current address through the end address, both included; 0 when the end lies behind. */
uint64_t samples_to_end(const DspVoice& d);

/* The PB's current address was just copied in: reset what depends on it. */
void on_new_address(DspVoice& d);

/* The loop context (COPYADPCMLOOP) and the history samples (COPYSRC) as the CPU wrote them. */
void set_history(DspVoice& d, const uint16_t last_samples[4]);

/* One frame of position and volume, no audio. `index` only labels the trace line. */
void advance_timing(DspVoice& d, unsigned index);

/* One frame with audio: adds 160 samples to left[] and right[] (16-bit sample scale, may exceed it before clipping).
 * `aram` is the byte-addressed ARAM (`aram_size` bytes). */
void render(DspVoice& d, const uint8_t* aram, size_t aram_size, unsigned index, float* left, float* right);

/* A stopped voice's de-pop tail: adds the ramp to zero of its last output, once. */
void render_pop(DspVoice& d, float* left, float* right);

/* The voice was running and no longer is (stopped by the CPU or by its end address): start the de-pop. */
void begin_pop(DspVoice& d);

} // namespace snd

#endif
