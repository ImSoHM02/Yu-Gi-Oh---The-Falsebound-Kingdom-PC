/*
 * Host AX: the voice side of the audio SDK that the Konami sound driver (src/sound) runs on, without mixing.
 *
 * Aurora has no AX. The driver does not only call AX functions, it also writes into the AXVPB parameter blocks
 * (`vp->pb.addr...`, `vp->pb.state`, `vp->sync |= 4`) and reads the DSP's results back out of them: it decides a
 * one-shot sound is over when the voice's current address reaches the silent loop block, it measures a streamed
 * sound's progress from the same address, and it frees a fading voice when `pb.ve.currentVolume` drops under
 * 0x780. So the stand-in has to be a voice emulation, not a set of empty functions:
 *
 *   - 64 AXVPB objects (the voice pool), priorities and stealing as in the SDK (AXAlloc.c);
 *   - the setters, with the SDK's sync flags;
 *   - per voice, the state the DSP would hold (a copy of the PB fields that the sync flags select, the sample
 *     position and the volume ramp), advanced by one AX frame of 160 samples per port_ax_step() at the voice's
 *     sample-rate ratio. A voice that reaches its end address loops to the loop address, or, when the loop flag
 *     is off, stops and jumps to the loop address (the driver points that at its silent block);
 *   - the frame order of AXOut.c: DSP frame, then the user callback, then __AXSyncPBs (a voice with pending
 *     sync flags gets them copied to the DSP side; a voice without gets the DSP's state, volume and current
 *     address copied back into its AXVPB, as __AXServiceVPB does).
 *
 * Nothing is mixed or decoded: a voice "plays" for exactly the time its samples last. A real backend adds the
 * mixer behind advance_voice() (decode ADPCM from ARAM at the position, apply pb.mix and the volume, resample)
 * and keeps everything else.
 *
 * Addresses are in the units the DSP uses: nibbles for ADPCM (8 bytes = 16 nibbles = one frame of 14 samples,
 * the first two nibbles of a frame are its header), samples for PCM16, bytes for PCM8. The driver only plays
 * ADPCM (it refuses formats 10 and 25), the other two are advanced one address per sample.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern "C" {
#include <dolphin/ax.h>
}

#include "port_audio.h"
#include "port_snd_vpb.h"
#include "port_vi.h"

namespace {

enum { AX_PB_STATE_STOP = 0, AX_PB_STATE_RUN = 1 };
enum { AX_FORMAT_ADPCM = 0 };

/* What the DSP holds for a voice (the part of the AXPB that the sync flags copy). */
struct DspVoice {
    u16 state;
    u16 loop_flag;
    u16 format;
    u32 loop_addr;
    u32 end_addr;
    u32 cur_addr;
    u32 ratio; /* 16.16 source samples per output sample */
    u32 frac;  /* fraction of the next source sample, 16 bits */
    u16 volume;
    s16 delta; /* volume change per output sample */
};

struct HostVoice {
    AXVPB vpb; /* first member: a pointer to the AXVPB is a pointer to the HostVoice */
    DspVoice dsp;
    u32 stamp; /* order inside its priority stack (a larger value is newer); the SDK steals the oldest */
};

HostVoice g_voice[AX_MAX_VOICES];
AXVPB g_null_vpb;

bool g_ready;                  /* AXInit has run */
void (*g_callback)();          /* AXRegisterCallback */
void (*g_aux_callback)(void*, void*);
void* g_aux_context;
u32 g_frames;
u32 g_stamp;
u32 g_retrace_acc;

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

/* ---- ADPCM addressing -------------------------------------------------------------------------------- */

/* Index (0 to 13) of the sample that nibble address `addr` holds inside its frame; the two header nibbles count as the first. */
u32 adpcm_sample_index(u32 addr)
{
    u32 r = addr & 15;

    return r < 2 ? 0 : r - 2;
}

/* Samples from `cur` through `end`, both included; 0 when the end lies behind the current address. */
u64 adpcm_samples_to_end(u32 cur, u32 end)
{
    s64 n;

    if (end < cur) {
        return 0;
    }
    n = (s64)((end >> 4) - (cur >> 4)) * 14 + (s64)adpcm_sample_index(end) - (s64)adpcm_sample_index(cur) + 1;
    return n > 0 ? (u64)n : 0;
}

u32 adpcm_advance(u32 addr, u64 samples)
{
    u64 total = adpcm_sample_index(addr) + samples;

    return (u32)((addr & ~15u) + (total / 14) * 16 + 2 + total % 14);
}

u64 samples_to_end(const DspVoice& d)
{
    if (d.format == AX_FORMAT_ADPCM) {
        return adpcm_samples_to_end(d.cur_addr, d.end_addr);
    }
    return d.end_addr >= d.cur_addr ? (u64)(d.end_addr - d.cur_addr) + 1 : 0;
}

u32 advance_addr(const DspVoice& d, u32 addr, u64 samples)
{
    return d.format == AX_FORMAT_ADPCM ? adpcm_advance(addr, samples) : (u32)(addr + samples);
}

/* One AX frame of one running voice: position and volume, no audio. */
void advance_voice(HostVoice* h)
{
    DspVoice& d = h->dsp;
    u64 acc = (u64)d.ratio * PORT_AX_FRAME_SAMPLES + d.frac;
    u64 n = acc >> 16;
    u64 to_end;
    s32 vol;

    d.frac = (u32)(acc & 0xFFFF);
    vol = (s32)d.volume + (s32)d.delta * PORT_AX_FRAME_SAMPLES;
    d.volume = (u16)(vol < 0 ? 0 : vol > 0xFFFF ? 0xFFFF : vol);
    if (n == 0) {
        return;
    }
    to_end = samples_to_end(d);
    if (n < to_end) {
        d.cur_addr = advance_addr(d, d.cur_addr, n);
        return;
    }
    /* The frame crosses the end address. */
    if (d.loop_flag != 0) {
        DspVoice loop_view = d;
        u64 loop_len;

        loop_view.cur_addr = d.loop_addr;
        loop_len = samples_to_end(loop_view);
        d.cur_addr = d.loop_addr;
        if (loop_len != 0) {
            d.cur_addr = advance_addr(d, d.loop_addr, (n - to_end) % loop_len);
        }
    } else {
        if (port_snd_trace()) {
            printf("[ax] voice %u reached its end (AX frame %u)\n", (unsigned)(h - g_voice), g_frames);
        }
        d.state = AX_PB_STATE_STOP;
        d.cur_addr = d.loop_addr;
    }
}

/* ---- the sync step (AXVPB.c: __AXServiceVPB) ------------------------------------------------------------ */

u32 addr32(u16 hi, u16 lo)
{
    return ((u32)hi << 16) | lo;
}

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
    }
    if (sync & (AX_SYNC_FLAG_COPYSRC | AX_SYNC_FLAG_COPYRATIO)) {
        d.ratio = addr32(p->pb.src.ratioHi, p->pb.src.ratioLo);
        if (sync & AX_SYNC_FLAG_COPYSRC) {
            d.frac = p->pb.src.currentAddressFrac;
        }
    }
    if (port_snd_trace() && (sync & AX_SYNC_FLAG_COPYSTATE) && d.state == AX_PB_STATE_RUN) {
        u64 n = samples_to_end(d);

        printf("[ax] voice %u runs: format %u loop %u cur 0x%X end 0x%X loop 0x%X ratio 0x%X volume 0x%X delta %d  "
               "%llu samples = %.3f s at the voice's rate (AX frame %u)\n",
               (unsigned)(h - g_voice), (unsigned)d.format, (unsigned)d.loop_flag, (unsigned)d.cur_addr,
               (unsigned)d.end_addr, (unsigned)d.loop_addr, (unsigned)d.ratio, (unsigned)p->pb.ve.currentVolume,
               (int)p->pb.ve.currentDelta,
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
    port_snd_on_ax_init();
}

void AXQuit(void)
{
    g_ready = false;
    g_callback = nullptr;
    g_aux_callback = nullptr;
    reset_pool();
}

void AXSetMode(u32 mode)
{
    (void)mode; /* TODO(audio backend): stereo / Dolby Pro Logic II output mode */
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
                h->vpb.depop = 1;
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
    /* 1. The DSP renders the frame for the voices that were running at the last sync. */
    for (u32 i = 0; i < AX_MAX_VOICES; i++) {
        HostVoice* h = &g_voice[i];

        if (h->vpb.priority == 0) {
            h->dsp.state = AX_PB_STATE_STOP; /* __AXSyncPBs keeps the voices on the free stack stopped */
        } else if (h->dsp.state == AX_PB_STATE_RUN) {
            advance_voice(h);
        }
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
    if (!g_ready) {
        return;
    }
    g_retrace_acc += PORT_AX_FRAMES_PER_SEC;
    while (g_retrace_acc >= PORT_VI_RETRACE_HZ) {
        g_retrace_acc -= PORT_VI_RETRACE_HZ;
        port_ax_step();
    }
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
