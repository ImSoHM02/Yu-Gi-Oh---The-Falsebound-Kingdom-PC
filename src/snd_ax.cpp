/*
 * Host AX: the voice side of the audio SDK that the Konami sound driver (src/sound) runs on, with a mixer behind it.
 *
 * Aurora has no AX. The driver does not only call AX functions, it also writes into the AXVPB parameter blocks
 * (`vp->pb.addr...`, `vp->pb.state`, `vp->sync |= 4`) and reads the DSP's results back out of them: it decides a
 * one-shot sound is over when the voice's current address reaches the silent loop block, it measures a streamed
 * sound's progress from the same address, and it frees a fading voice when `pb.ve.currentVolume` drops under
 * 0x780. So the stand-in has to be a voice emulation, not a set of empty functions:
 *
 *   - 64 AXVPB objects (the voice pool), priorities and stealing as in the SDK (AXAlloc.c);
 *   - the setters, with the SDK's sync flags;
 *   - per voice, the state the DSP would hold (snd_dsp.h: a copy of the PB fields that the sync flags select, the
 *     decoder state, the sample position and the volume ramp), advanced by one AX frame of 160 samples per
 *     port_ax_step() at the voice's sample-rate ratio. A voice that reaches its end address loops to the loop address
 *     (with the loop context of the PB), or, when the loop flag is off, stops and jumps to the loop address (the driver
 *     points that at its silent block);
 *   - the frame order of AXOut.c: DSP frame, then the user callback, then __AXSyncPBs (a voice with pending
 *     sync flags gets them copied to the DSP side; a voice without gets the DSP's state, volume and current
 *     address copied back into its AXVPB, as __AXServiceVPB does).
 *
 * The DSP frame is either arithmetic only (snd_mix.cpp: advance_timing) or a real render (snd::render: ADPCM from ARAM,
 * resampling, volume envelope and mixer volumes) when something listens (audio_out.cpp: a device or a WAV dump). Both
 * move a voice the same way, so the driver cannot tell which one ran; port_selftest_snd.cpp checks that.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern "C" {
#include <dolphin/ai.h>
#include <dolphin/ax.h>
}
#include <dolphin/ar.h>

#include "port_audio.h"
#include "port_snd_vpb.h"
#include "port_vi.h"
#include "snd_dsp.h"

namespace {

using snd::DspVoice;

enum { AX_PB_STATE_STOP = 0, AX_PB_STATE_RUN = 1 };

struct HostVoice {
    AXVPB vpb; /* first member: a pointer to the AXVPB is a pointer to the HostVoice */
    DspVoice dsp;
    u32 stamp; /* order inside its priority stack (a larger value is newer); the SDK steals the oldest */
    u8 kind;   /* what the sound driver last used the voice for: 1 music (stream), 2 sound effect (one-shot), 0 unknown */
};

HostVoice g_voice[AX_MAX_VOICES];
AXVPB g_null_vpb;

/* __AXOutBuffer: the two buffers the AX frames alternate between (0x280 bytes = 160 stereo samples each). The movie player
 * reads the one programmed a call ago, so the second must not be written before the AI has been programmed with the first. */
alignas(32) int16_t g_ax_out[2][320];
int g_ax_out_index;

bool g_ready;                  /* AXInit has run */
void (*g_callback)();          /* AXRegisterCallback */
void (*g_aux_callback)(void*, void*);
void* g_aux_context;
u32 g_frames;
u32 g_stamp;
u32 g_retrace_acc;
u32 g_aux_sends_seen;          /* voices whose mixer volumes asked for an aux bus (not mixed, see snd_mix.cpp) */

HostVoice* host_voice(AXVPB* p)
{
    return reinterpret_cast<HostVoice*>(p);
}

/* __AXSetPBDefault */
void set_pb_default(HostVoice* h)
{
    AXVPB* p = &h->vpb;

    p->pb.state = 0;
    p->pb.itd.flag = 0;
    p->sync = 0xA4;
    p->updateMS = p->updateCounter = 0;
    p->updateWrite = p->updateData;
    memset(p->pb.update.updNum, 0, sizeof(p->pb.update.updNum));
}

void reset_pool()
{
    memset(g_voice, 0, sizeof(g_voice));
    memset(&g_null_vpb, 0, sizeof(g_null_vpb));
    for (u32 i = 0; i < AX_MAX_VOICES; i++) {
        g_voice[i].vpb.index = i;
    }
    g_stamp = 0;
}

/* ---- the sync step (AXVPB.c: __AXServiceVPB) ------------------------------------------------------------ */

u32 addr32(u16 hi, u16 lo)
{
    return ((u32)hi << 16) | lo;
}

constexpr u32 kMaxRatio = 0x800000; /* 128 times the output rate; the driver stays under 4 */

void sync_voice(HostVoice* h)
{
    AXVPB* p = &h->vpb;
    DspVoice& d = h->dsp;
    u32 sync = p->sync;

    if (sync == 0) {
        /* Nothing pending: the CPU copy follows the DSP. */
        p->pb.state = d.state;
        p->pb.ve.currentVolume = d.volume;
        p->pb.addr.currentAddressHi = (u16)(d.cur_addr >> 16);
        p->pb.addr.currentAddressLo = (u16)d.cur_addr;
        p->pb.src.currentAddressFrac = (u16)d.frac;
        return;
    }
    if (sync & AX_SYNC_FLAG_COPYALL) {
        sync = 0xFFFFFFFFu;
    }
    if (sync & AX_SYNC_FLAG_COPYSTATE) {
        if (port_snd_trace() && d.state != p->pb.state) {
            printf("[ax] voice %u state %u -> %u (AX frame %u)\n", (unsigned)(h - g_voice), (unsigned)d.state,
                   (unsigned)p->pb.state, g_frames);
        }
        if (d.state == AX_PB_STATE_RUN && p->pb.state != AX_PB_STATE_RUN) {
            snd::begin_pop(d); /* stopped from outside: the output is held and ramped out, not cut */
        } else if (d.state != AX_PB_STATE_RUN && p->pb.state == AX_PB_STATE_RUN) {
            d.pop_l = d.pop_r = d.last_l = d.last_r = 0.0f;
        }
        d.state = p->pb.state;
    }
    if (sync & AX_SYNC_FLAG_COPYADDR) {
        d.loop_flag = p->pb.addr.loopFlag;
        d.format = p->pb.addr.format;
    }
    if (sync & AX_SYNC_FLAG_COPYLOOP) {
        d.loop_flag = p->pb.addr.loopFlag;
    }
    if (sync & (AX_SYNC_FLAG_COPYADDR | AX_SYNC_FLAG_COPYLOOPADDR)) {
        d.loop_addr = addr32(p->pb.addr.loopAddressHi, p->pb.addr.loopAddressLo);
    }
    if (sync & (AX_SYNC_FLAG_COPYADDR | AX_SYNC_FLAG_COPYENDADDR)) {
        d.end_addr = addr32(p->pb.addr.endAddressHi, p->pb.addr.endAddressLo);
    }
    if (sync & (AX_SYNC_FLAG_COPYADDR | AX_SYNC_FLAG_COPYCURADDR)) {
        d.cur_addr = addr32(p->pb.addr.currentAddressHi, p->pb.addr.currentAddressLo);
        d.frac = 0;
        snd::on_new_address(d);
    }
    if (sync & AX_SYNC_FLAG_COPYADPCM) {
        for (int i = 0; i < 8; i++) {
            d.coef[i * 2] = (int16_t)p->pb.adpcm.a[i][0];
            d.coef[i * 2 + 1] = (int16_t)p->pb.adpcm.a[i][1];
        }
        d.pred_scale = p->pb.adpcm.pred_scale;
        d.yn1 = (int16_t)p->pb.adpcm.yn1;
        d.yn2 = (int16_t)p->pb.adpcm.yn2;
    }
    if (sync & AX_SYNC_FLAG_COPYADPCMLOOP) {
        d.loop_pred_scale = p->pb.adpcmLoop.loop_pred_scale;
        d.loop_yn1 = (int16_t)p->pb.adpcmLoop.loop_yn1;
        d.loop_yn2 = (int16_t)p->pb.adpcmLoop.loop_yn2;
    }
    if (sync & (AX_SYNC_FLAG_COPYSRC | AX_SYNC_FLAG_COPYRATIO)) {
        d.ratio = addr32(p->pb.src.ratioHi, p->pb.src.ratioLo);
        if (d.ratio > kMaxRatio) {
            d.ratio = kMaxRatio;
        }
        if (sync & AX_SYNC_FLAG_COPYSRC) {
            d.frac = p->pb.src.currentAddressFrac;
            snd::set_history(d, p->pb.src.last_samples);
        }
    }
    if (sync & AX_SYNC_FLAG_COPYAXPBMIX) {
        static_assert(sizeof(AXPBMIX) == snd::kMixWords * sizeof(u16), "AXPBMIX is 18 u16");
        memcpy(d.mix, &p->pb.mix, sizeof(d.mix));
        if (g_aux_sends_seen == 0 &&
            (d.mix[snd::kMixAuxAL] | d.mix[snd::kMixAuxAR] | d.mix[snd::kMixAuxBL] | d.mix[snd::kMixAuxBR] |
             d.mix[snd::kMixAuxBS] | d.mix[snd::kMixAuxAS]) != 0) {
            g_aux_sends_seen++;
            fprintf(stderr, "[audio] a voice sends to an aux bus; aux buses are not mixed (docs/audio.md)\n");
        }
    }
    if (sync & AX_SYNC_FLAG_COPYMXRCTRL) {
        d.mixer_ctrl = p->pb.mixerCtrl;
    }
    if (port_snd_trace() && (sync & AX_SYNC_FLAG_COPYSTATE) && d.state == AX_PB_STATE_RUN) {
        u64 n = snd::samples_to_end(d);

        printf("[ax] voice %u runs: format %u loop %u cur 0x%X end 0x%X loop 0x%X ratio 0x%X volume 0x%X delta %d  "
               "mix L 0x%X R 0x%X S 0x%X ctrl 0x%X  %llu samples = %.3f s at the voice's rate (AX frame %u)\n",
               (unsigned)(h - g_voice), (unsigned)d.format, (unsigned)d.loop_flag, (unsigned)d.cur_addr,
               (unsigned)d.end_addr, (unsigned)d.loop_addr, (unsigned)d.ratio, (unsigned)p->pb.ve.currentVolume,
               (int)p->pb.ve.currentDelta, (unsigned)d.mix[snd::kMixL], (unsigned)d.mix[snd::kMixR],
               (unsigned)d.mix[snd::kMixS], (unsigned)d.mixer_ctrl,
               (unsigned long long)n, d.ratio != 0 ? (double)n / (32000.0 * (double)d.ratio / 65536.0) : 0.0, g_frames);
    }
    if (sync & AX_SYNC_FLAG_COPYVOL) {
        d.volume = p->pb.ve.currentVolume;
        d.delta = p->pb.ve.currentDelta;
    } else if (sync & AX_SYNC_FLAG_SWAPVOL) {
        d.delta = p->pb.ve.currentDelta; /* the DSP keeps its own current volume */
    }
    p->sync = 0;
    p->depop = 0;
    p->updateMS = p->updateCounter = 0;
    p->updateWrite = p->updateData;
}

} // namespace

/* ---- voice handles (port_snd_vpb.h) ------------------------------------------------------------------------ */

extern "C" AXVPB* port_ax_vpb_from_handle(uint32_t handle)
{
    return handle >= 1 && handle <= AX_MAX_VOICES ? &g_voice[handle - 1].vpb : nullptr;
}

extern "C" uint32_t port_ax_vpb_to_handle(const AXVPB* vpb)
{
    if (vpb == nullptr) {
        return 0;
    }
    if (vpb < &g_voice[0].vpb || vpb > &g_voice[AX_MAX_VOICES - 1].vpb) {
        fprintf(stderr, "[audio] a pointer that is not an AX voice was stored in a voice slot\n");
        abort();
    }
    return (uint32_t)(reinterpret_cast<const HostVoice*>(vpb) - g_voice) + 1;
}

extern "C" AXVPB* port_ax_null_vpb(void)
{
    return &g_null_vpb;
}

/* ---- AX API ---------------------------------------------------------------------------------------------- */

extern "C" {

void AXInit(void)
{
    reset_pool();
    g_callback = nullptr;
    g_aux_callback = nullptr;
    g_aux_context = nullptr;
    g_frames = 0;
    g_retrace_acc = 0;
    g_ready = true;
    memset(g_ax_out, 0, sizeof(g_ax_out));
    g_ax_out_index = 0;
    /* __AXOutInit: AX takes the AI's DMA callback and starts the DMA. */
    AIRegisterDMACallback(port_ax_step);
    port_ai_reset();
    port_audio_ax_open();
    port_snd_on_ax_init();
}

void AXQuit(void)
{
    /* __AXOutQuit: the DMA stops (the callback stays registered, no interrupt comes). */
    AIStopDMA();
    g_ready = false;
    g_callback = nullptr;
    g_aux_callback = nullptr;
    port_audio_ax_close();
    reset_pool();
}

void AXSetMode(u32 mode)
{
    /* The driver always asks for AX_MODE_STEREO (0); the surround bus is folded into left and right (snd_mix.cpp). */
    (void)mode;
}

void AXRegisterCallback(void (*callback)())
{
    g_callback = callback;
}

void AXRegisterAuxACallback(void (*callback)(void*, void*), void* context)
{
    g_aux_callback = callback;
    g_aux_context = context;
}

/* AXAlloc.c: a free voice first, else the oldest voice of the lowest priority below the requested one. */
AXVPB* AXAcquireVoice(u32 priority, void (*callback)(void*), u32 userContext)
{
    HostVoice* h = nullptr;

    if (!g_ready || priority == 0 || priority >= AX_PRIORITY_STACKS) {
        return nullptr;
    }
    for (u32 i = 0; i < AX_MAX_VOICES && h == nullptr; i++) {
        if (g_voice[i].vpb.priority == 0) {
            h = &g_voice[i];
        }
    }
    for (u32 pri = 1; pri < priority && h == nullptr; pri++) {
        for (u32 i = 0; i < AX_MAX_VOICES; i++) {
            if (g_voice[i].vpb.priority == pri && (h == nullptr || g_voice[i].stamp < h->stamp)) {
                h = &g_voice[i];
            }
        }
        if (h != nullptr) {
            if (h->dsp.state == AX_PB_STATE_RUN) {
                /* The old sound is cut off here and the new one starts at the next sync: hold its last output and
                 * ramp it out instead of leaving a step. */
                h->vpb.depop = 1;
                snd::begin_pop(h->dsp);
                h->dsp.state = AX_PB_STATE_STOP;
            }
            if (h->vpb.callback != nullptr) {
                h->vpb.callback(&h->vpb);
            }
        }
    }
    if (h == nullptr) {
        return nullptr;
    }
    if (port_snd_trace()) {
        printf("[ax] acquire voice %u priority %u (AX frame %u)\n", (unsigned)(h - g_voice), (unsigned)priority, g_frames);
    }
    h->vpb.priority = priority;
    h->stamp = ++g_stamp;
    h->vpb.callback = callback;
    h->vpb.userContext = userContext;
    set_pb_default(h);
    return &h->vpb;
}

void AXFreeVoice(AXVPB* p)
{
    if (p == nullptr) {
        return;
    }
    if (p->pb.state == AX_PB_STATE_RUN) {
        p->depop = 1;
    }
    set_pb_default(host_voice(p));
    p->priority = 0;
}

void AXSetVoicePriority(AXVPB* p, u32 priority)
{
    if (p == nullptr || priority == 0 || priority >= AX_PRIORITY_STACKS) {
        return;
    }
    p->priority = priority;
    host_voice(p)->stamp = ++g_stamp; /* back on the head of its stack: the newest */
}

void AXSetVoiceState(AXVPB* p, u16 state)
{
    if (p == nullptr) {
        return;
    }
    p->pb.state = state;
    p->sync |= AX_SYNC_FLAG_COPYSTATE;
    if (state == 0) {
        p->depop = 1;
    }
}

void AXSetVoiceType(AXVPB* p, u16 type)
{
    if (p == nullptr) {
        return;
    }
    p->pb.type = type;
    p->sync |= AX_SYNC_FLAG_COPYTYPE;
}

void AXSetVoiceMix(AXVPB* p, AXPBMIX* mix)
{
    /* The mixer-control bit each of the 18 mix words switches on when it is non-zero (AXVPB.c). */
    static const u16 mixer_bits[18] = { 0x1,   0x8,   0x2,   0x8,   0x10,  0x40, 0x20,  0x40,  0x200,
                                        0x800, 0x400, 0x800, 0x1000, 0x2000, 0x4,  0x8,   0x80,  0x100 };
    const u16* src;
    u16* dst;
    u16 ctrl = 0;

    if (p == nullptr) {
        return;
    }
    src = reinterpret_cast<const u16*>(mix);
    dst = reinterpret_cast<u16*>(&p->pb.mix);
    for (int i = 0; i < 18; i++) {
        dst[i] = src[i];
        if (src[i] != 0) {
            ctrl |= mixer_bits[i];
        }
    }
    p->pb.mixerCtrl = ctrl;
    p->sync |= AX_SYNC_FLAG_COPYAXPBMIX | AX_SYNC_FLAG_COPYMXRCTRL;
}

void AXSetVoiceVe(AXVPB* p, AXPBVE* ve)
{
    if (p == nullptr) {
        return;
    }
    p->pb.ve.currentVolume = ve->currentVolume;
    p->pb.ve.currentDelta = ve->currentDelta;
    p->sync |= AX_SYNC_FLAG_COPYVOL;
}

void AXSetVoiceVeDelta(AXVPB* p, s16 delta)
{
    if (p == nullptr) {
        return;
    }
    p->pb.ve.currentDelta = delta;
    p->sync |= AX_SYNC_FLAG_SWAPVOL;
}

void AXSetVoiceLoop(AXVPB* p, u16 loop)
{
    if (p == nullptr) {
        return;
    }
    p->pb.addr.loopFlag = loop;
    p->sync |= AX_SYNC_FLAG_COPYLOOP;
}

void AXSetVoiceLoopAddr(AXVPB* p, u32 addr)
{
    if (p == nullptr) {
        return;
    }
    p->pb.addr.loopAddressHi = (u16)(addr >> 16);
    p->pb.addr.loopAddressLo = (u16)addr;
    p->sync |= AX_SYNC_FLAG_COPYLOOPADDR;
}

void AXSetVoiceEndAddr(AXVPB* p, u32 addr)
{
    if (p == nullptr) {
        return;
    }
    p->pb.addr.endAddressHi = (u16)(addr >> 16);
    p->pb.addr.endAddressLo = (u16)addr;
    p->sync |= AX_SYNC_FLAG_COPYENDADDR;
}

void AXSetVoiceAdpcmLoop(AXVPB* p, AXPBADPCMLOOP* adpcmloop)
{
    if (p == nullptr) {
        return;
    }
    p->pb.adpcmLoop = *adpcmloop;
    p->sync |= AX_SYNC_FLAG_COPYADPCMLOOP;
}

} // extern "C"

/* ---- time ------------------------------------------------------------------------------------------------ */

extern "C" void port_ax_step(void)
{
    if (!g_ready) {
        return;
    }
    /* 1. The DSP renders the frame for the voices that were running at the last sync: audio when something listens,
     *    position and volume only otherwise (the same movement, see snd_dsp.h). */
    const bool mixing = port_audio_mixing() != 0;
    const u8* aram = static_cast<const u8*>(ARGetStorageAddress());
    const size_t aram_size = aram != nullptr ? (size_t)ARGetSize() : 0;
    float left[snd::kFrameSamples];
    float right[snd::kFrameSamples];
    /* The settings menu's music and sound-effect volumes (audio.music, audio.sfx): a voice whose kind has a gain other than 1.0
     * renders into scratch buffers that are added scaled, so that at the default 100 percent the mix is the same float
     * additions in the same order as before the menu existed (the WAV dumps stay bit for bit). */
    float gains[3] = { 1.0f, 1.0f, 1.0f }; /* by kind: 0 other, 1 music, 2 sound effect */
    uint8_t kinds[AX_MAX_VOICES];
    bool scaled = false;

    if (mixing) {
        memset(left, 0, sizeof(left));
        memset(right, 0, sizeof(right));
        gains[1] = port_audio_music_gain();
        gains[2] = port_audio_sfx_gain();
        scaled = gains[1] != 1.0f || gains[2] != 1.0f;
        if (scaled) {
            port_snd_voice_kinds(kinds);
        }
    }
    for (u32 i = 0; i < AX_MAX_VOICES; i++) {
        HostVoice* h = &g_voice[i];
        float g = 1.0f;

        if (scaled) {
            if (kinds[i] != 0) {
                h->kind = kinds[i]; /* remembered for the de-pop tail after the driver has let go of the voice */
            }
            g = gains[h->kind];
        }
        if (mixing) {
            if (g == 1.0f) {
                snd::render_pop(h->dsp, left, right); /* the tail of a voice that stopped in an earlier frame */
            } else {
                float tl[snd::kFrameSamples] = {}, tr[snd::kFrameSamples] = {};

                snd::render_pop(h->dsp, tl, tr);
                for (u32 j = 0; j < snd::kFrameSamples; j++) {
                    left[j] += tl[j] * g;
                    right[j] += tr[j] * g;
                }
            }
        }
        if (h->vpb.priority == 0) {
            if (h->dsp.state == AX_PB_STATE_RUN) {
                snd::begin_pop(h->dsp);
            }
            h->dsp.state = AX_PB_STATE_STOP; /* __AXSyncPBs keeps the voices on the free stack stopped */
        } else if (h->dsp.state == AX_PB_STATE_RUN) {
            if (mixing && g != 1.0f) {
                float tl[snd::kFrameSamples] = {}, tr[snd::kFrameSamples] = {};

                snd::render(h->dsp, aram, aram_size, i, tl, tr);
                for (u32 j = 0; j < snd::kFrameSamples; j++) {
                    left[j] += tl[j] * g;
                    right[j] += tr[j] * g;
                }
            } else if (mixing) {
                snd::render(h->dsp, aram, aram_size, i, left, right);
            } else {
                snd::advance_timing(h->dsp, i);
            }
        }
    }
    /* The frame goes into the AX output buffer and is programmed into the AI (AIInitDMA), as __AXOutNewFrame does with
     * __AXNextFrame and AIInitDMA; the AI plays it one tick later, and a hook on the AI (the movie player) can read it,
     * mix into it and program its own instead. Without a listener the buffer is silence: only the movie player reads it. */
    {
        int16_t* out = g_ax_out[g_ax_out_index];

        if (mixing) {
            port_audio_ax_frame(left, right, out);
        } else {
            memset(out, 0, sizeof(g_ax_out[0]));
        }
        AIInitDMA(reinterpret_cast<uintptr_t>(out), sizeof(g_ax_out[0]));
        g_ax_out_index ^= 1;
    }
    /* 2. Interrupt-time work that finished since the last frame, then the driver's frame callback. */
    port_snd_deliver_completions();
    g_frames++;
    if (port_snd_trace() >= 2 && g_frames % 100 == 0) {
        port_snd_dump_state();
    }
    if (g_callback != nullptr) {
        g_callback();
    }
    /* 3. __AXSyncPBs. */
    for (u32 i = 0; i < AX_MAX_VOICES; i++) {
        if (g_voice[i].vpb.priority != 0) {
            sync_voice(&g_voice[i]);
        }
    }
}

extern "C" void port_audio_retrace(void)
{
    if (!g_ready && !port_ai_active()) {
        return;
    }
    g_retrace_acc += PORT_AX_FRAMES_PER_SEC;
    while (g_retrace_acc >= PORT_VI_RETRACE_HZ) {
        g_retrace_acc -= PORT_VI_RETRACE_HZ;
        port_ai_tick(); /* the AI plays what was programmed, then its callback (AX's frame, or the movie player's mix) runs */
    }
    port_audio_flush(); /* the frames of this retrace go to the device and the dump in one piece */
}

extern "C" void (*port_ax_get_callback(void))()
{
    return g_callback;
}

extern "C" uint32_t port_ax_frame_count(void)
{
    return g_frames;
}

extern "C" uint32_t port_ax_running_voices(void)
{
    uint32_t n = 0;

    for (u32 i = 0; i < AX_MAX_VOICES; i++) {
        if (g_voice[i].vpb.priority != 0 && g_voice[i].dsp.state == AX_PB_STATE_RUN) {
            n++;
        }
    }
    return n;
}

extern "C" uint32_t port_ax_parked_voices(void)
{
    uint32_t n = 0;

    for (u32 i = 0; i < AX_MAX_VOICES; i++) {
        if (g_voice[i].vpb.priority == 1 && g_voice[i].dsp.state != AX_PB_STATE_RUN) {
            n++;
        }
    }
    return n;
}

extern "C" uint32_t port_ax_acquired_voices(void)
{
    uint32_t n = 0;

    for (u32 i = 0; i < AX_MAX_VOICES; i++) {
        if (g_voice[i].vpb.priority != 0) {
            n++;
        }
    }
    return n;
}

/* The voice AXAcquireVoice(priority) would hand out now, without taking it (the same choice: a free voice, else the oldest of the
 * lowest priority stack below `priority`): its handle (port_snd_vpb.h), 0 when there is none. The menu's sounds
 * (port_menu_sound.c) use it to start only where no sound of the game is cut off. */
extern "C" uint32_t port_ax_acquire_candidate(uint32_t priority)
{
    HostVoice* h = nullptr;

    if (!g_ready || priority == 0 || priority >= AX_PRIORITY_STACKS) {
        return 0;
    }
    for (u32 i = 0; i < AX_MAX_VOICES && h == nullptr; i++) {
        if (g_voice[i].vpb.priority == 0) {
            h = &g_voice[i];
        }
    }
    for (u32 pri = 1; pri < priority && h == nullptr; pri++) {
        for (u32 i = 0; i < AX_MAX_VOICES; i++) {
            if (g_voice[i].vpb.priority == pri && (h == nullptr || g_voice[i].stamp < h->stamp)) {
                h = &g_voice[i];
            }
        }
    }
    return h != nullptr ? (uint32_t)(h - g_voice) + 1 : 0;
}
