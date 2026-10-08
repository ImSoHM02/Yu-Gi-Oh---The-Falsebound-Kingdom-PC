/*
 * The arithmetic of the emulated AX DSP: where a voice is after an AX frame, and what it sounded like.
 *
 * Addresses are in the units the DSP uses: nibbles for ADPCM (8 bytes = 16 nibbles = one frame of 14 samples, the first
 * two nibbles of a frame are its header), samples for PCM16, bytes for PCM8. The sound driver only plays ADPCM (it
 * refuses formats 10 and 25), the PCM paths are there for completeness and have no user.
 *
 * ADPCM decoding is the GameCube DSP's: for every sample, with the predictor and scale of the frame header,
 *     out = clamp16(((nibble << scale) << 11) + 1024 + coef1 * yn1 + coef2 * yn2) >> 11)
 * and yn2 = yn1, yn1 = out. The header of the next frame is read when a frame has been consumed; a voice that loops
 * continues with the loop context the CPU supplied (AXSetVoiceAdpcmLoop), a voice that starts uses the context of its PB.
 *
 * Sample-rate conversion (the DSP has a 4-tap polyphase filter with three coefficient sets and a linear mode) is a
 * Catmull-Rom cubic here: exact at ratio 1.0, smooth when a voice is slower, mild aliasing when it is faster. The
 * output of a voice is delayed by one source sample against the DSP's.
 *
 * Gain: every stage is Q15 with 0x8000 = unity, as on the console. A voice contributes
 *     sample * (volume envelope / 0x8000) * (mixer volume / 0x8000)
 * to each bus it is enabled for in AXPB::mixerCtrl. The surround bus is folded into left and right at -3 dB (the
 * driver runs the SDK in stereo mode). The two aux buses are not mixed: the sound driver never sends anything to them
 * (every aux volume it writes is 0), so the reverb it registers hears silence.
 */
#include <stdio.h>
#include <string.h>

#include "port_audio.h"
#include "snd_dsp.h"

namespace snd {

namespace {

/* ---- ADPCM addressing -------------------------------------------------------------------------------- */

/* Index (0 to 13) of the sample that nibble address `addr` holds inside its frame; the two header nibbles count as the first. */
inline uint32_t adpcm_sample_index(uint32_t addr)
{
    uint32_t r = addr & 15;

    return r < 2 ? 0 : r - 2;
}

uint64_t adpcm_samples_to_end(uint32_t cur, uint32_t end)
{
    int64_t n;

    if (end < cur) {
        return 0;
    }
    n = (int64_t)((end >> 4) - (cur >> 4)) * 14 + (int64_t)adpcm_sample_index(end) - (int64_t)adpcm_sample_index(cur) + 1;
    return n > 0 ? (uint64_t)n : 0;
}

uint32_t adpcm_advance(uint32_t addr, uint64_t samples)
{
    uint64_t total = adpcm_sample_index(addr) + samples;

    return (uint32_t)((addr & ~15u) + (total / 14) * 16 + 2 + total % 14);
}

uint32_t advance_addr(const DspVoice& d, uint32_t addr, uint64_t samples)
{
    return d.format == kFormatAdpcm ? adpcm_advance(addr, samples) : (uint32_t)(addr + samples);
}

inline int clamp_volume(int v)
{
    return v < 0 ? 0 : v > 0xFFFF ? 0xFFFF : v;
}

} // namespace

uint64_t samples_to_end(const DspVoice& d)
{
    if (d.format == kFormatAdpcm) {
        return adpcm_samples_to_end(d.cur_addr, d.end_addr);
    }
    return d.end_addr >= d.cur_addr ? (uint64_t)(d.end_addr - d.cur_addr) + 1 : 0;
}

void on_new_address(DspVoice& d)
{
    d.header_pending = false; /* the PB's pred_scale belongs to the frame the address is in */
}

void set_history(DspVoice& d, const uint16_t last_samples[4])
{
    for (int i = 0; i < 4; i++) {
        d.hist[i] = (int16_t)last_samples[i];
    }
}

/* ---- timing only -------------------------------------------------------------------------------------- */

void advance_timing(DspVoice& d, unsigned index)
{
    uint64_t acc = (uint64_t)d.ratio * kFrameSamples + d.frac;
    uint64_t n = acc >> 16;
    uint64_t to_end;

    d.frac = (uint32_t)(acc & 0xFFFF);
    d.volume = (uint16_t)clamp_volume((int)d.volume + (int)d.delta * (int)kFrameSamples);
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
        uint64_t loop_len;

        loop_view.cur_addr = d.loop_addr;
        loop_len = samples_to_end(loop_view);
        d.cur_addr = d.loop_addr;
        if (loop_len != 0) {
            d.cur_addr = advance_addr(d, d.loop_addr, (n - to_end) % loop_len);
        }
    } else {
        if (port_snd_trace()) {
            printf("[ax] voice %u reached its end (AX frame %u)\n", index, (unsigned)port_ax_frame_count());
        }
        d.state = kStateStop;
        d.cur_addr = d.loop_addr;
    }
}

/* ---- audio -------------------------------------------------------------------------------------------- */

namespace {

inline uint8_t aram_byte(const uint8_t* aram, size_t size, size_t offset)
{
    return offset < size ? aram[offset] : 0;
}

inline void push_history(DspVoice& d, int16_t s)
{
    d.hist[0] = d.hist[1];
    d.hist[1] = d.hist[2];
    d.hist[2] = d.hist[3];
    d.hist[3] = s;
}

/* The address ran past the end address: wrap to the loop, or stop. False when no more samples can come. */
bool wrap_or_stop(DspVoice& d, unsigned index)
{
    if (d.loop_flag != 0) {
        d.cur_addr = d.loop_addr;
        d.pred_scale = d.loop_pred_scale;
        d.yn1 = d.loop_yn1;
        d.yn2 = d.loop_yn2;
        d.header_pending = false;
        return samples_to_end(d) != 0; /* a loop address behind the end address: frozen on the loop address */
    }
    if (port_snd_trace()) {
        printf("[ax] voice %u reached its end (AX frame %u)\n", index, (unsigned)port_ax_frame_count());
    }
    d.state = kStateStop;
    d.cur_addr = d.loop_addr;
    return false;
}

/* Decodes the sample at the current address and moves on; the caller has checked that one exists. */
int16_t decode_one(DspVoice& d, const uint8_t* aram, size_t size)
{
    uint32_t a = d.cur_addr;

    switch (d.format) {
    case kFormatAdpcm: {
        int nibble;
        int scale;
        const int16_t* c;
        int64_t v;

        if (d.header_pending || (a & 15) < 2) {
            d.pred_scale = aram_byte(aram, size, (a & ~15u) >> 1);
            d.header_pending = false;
            a = (a & ~15u) + 2;
        }
        {
            uint8_t b = aram_byte(aram, size, a >> 1);

            nibble = (a & 1) ? (b & 15) : (b >> 4);
            if (nibble >= 8) {
                nibble -= 16;
            }
        }
        scale = 1 << (d.pred_scale & 15);
        c = &d.coef[((d.pred_scale >> 4) & 7) * 2];
        v = ((int64_t)nibble * scale * 2048 + 1024 + (int64_t)c[0] * d.yn1 + (int64_t)c[1] * d.yn2) >> 11;
        v = v < -32768 ? -32768 : v > 32767 ? 32767 : v;
        d.yn2 = d.yn1;
        d.yn1 = (int16_t)v;
        if ((a & 15) == 15) {
            d.cur_addr = (a & ~15u) + 18;
            d.header_pending = true;
        } else {
            d.cur_addr = a + 1;
        }
        return (int16_t)v;
    }
    case kFormatPcm16: {
        size_t o = (size_t)a * 2;

        d.cur_addr = a + 1;
        return (int16_t)((aram_byte(aram, size, o) << 8) | aram_byte(aram, size, o + 1));
    }
    case kFormatPcm8:
        d.cur_addr = a + 1;
        return (int16_t)((int8_t)aram_byte(aram, size, a) * 256);
    default: /* a format the DSP does not know: consumed silently */
        d.cur_addr = a + 1;
        return 0;
    }
}

/* The next source sample, or false when the voice has ended or is frozen. */
bool pull(DspVoice& d, const uint8_t* aram, size_t size, unsigned index, int16_t* out)
{
    uint64_t left = samples_to_end(d);

    if (left == 0) {
        if (!wrap_or_stop(d, index)) {
            return false;
        }
        left = samples_to_end(d);
    }
    *out = decode_one(d, aram, size);
    if (left == 1) { /* that was the last sample: wrap now (or stop); the sample itself is good either way */
        wrap_or_stop(d, index);
    }
    return true;
}

inline float interpolate(const DspVoice& d)
{
    float h0 = d.hist[0], h1 = d.hist[1], h2 = d.hist[2], h3 = d.hist[3];
    float t;

    if (d.frac == 0) {
        return h1;
    }
    t = (float)d.frac * (1.0f / 65536.0f);
    return h1 + 0.5f * t * ((h2 - h0) + t * ((2.0f * h0 - 5.0f * h1 + 4.0f * h2 - h3) + t * (3.0f * (h1 - h2) + h3 - h0)));
}

constexpr float kUnity = 1.0f / 32768.0f;
constexpr float kSurround = 0.70710678f; /* -3 dB */

} // namespace

void render(DspVoice& d, const uint8_t* aram, size_t aram_size, unsigned index, float* left, float* right)
{
    int vol = d.volume;
    int mix[3] = { d.mix[kMixL], d.mix[kMixR], d.mix[kMixS] };
    const int mix_delta[3] = { (int16_t)d.mix[kMixDeltaL], (int16_t)d.mix[kMixDeltaR], (int16_t)d.mix[kMixDeltaS] };
    const bool ramp = (d.mixer_ctrl & kCtrlRamp) != 0;
    const bool en_l = (d.mixer_ctrl & kCtrlL) != 0;
    const bool en_r = (d.mixer_ctrl & kCtrlR) != 0;
    const bool en_s = (d.mixer_ctrl & kCtrlS) != 0;
    uint32_t j = 0;

    for (; j < kFrameSamples && d.state == kStateRun; j++) {
        float y = interpolate(d) * ((float)vol * kUnity);
        float l = en_l ? y * ((float)mix[0] * kUnity) : 0.0f;
        float r = en_r ? y * ((float)mix[1] * kUnity) : 0.0f;

        if (en_s) {
            float s = y * ((float)mix[2] * kUnity) * kSurround;

            l += s;
            r += s;
        }
        left[j] += l;
        right[j] += r;
        d.last_l = l;
        d.last_r = r;
        vol = clamp_volume(vol + d.delta);
        if (ramp) {
            for (int k = 0; k < 3; k++) {
                mix[k] = clamp_volume(mix[k] + mix_delta[k]);
            }
        }
        d.frac += d.ratio;
        while (d.frac >= 0x10000 && d.state == kStateRun) {
            int16_t s;

            if (!pull(d, aram, aram_size, index, &s)) {
                if (d.state == kStateRun) { /* frozen on a loop address behind the end */
                    d.frac &= 0xFFFF;
                }
                break;
            }
            d.frac -= 0x10000;
            push_history(d, s);
            if (d.state != kStateRun) { /* that sample was the last one and the voice stopped */
                break;
            }
        }
    }
    /* The rest of the frame, when the voice stopped: the ramps run on (the timing model applies the whole frame), the
     * last output is held and ramps out in the next frame. */
    if (j < kFrameSamples) {
        int rest = (int)(kFrameSamples - j);

        vol = clamp_volume(vol + d.delta * rest);
        if (ramp) {
            for (int k = 0; k < 3; k++) {
                mix[k] = clamp_volume(mix[k] + mix_delta[k] * rest);
            }
        }
        for (; j < kFrameSamples; j++) {
            left[j] += d.last_l;
            right[j] += d.last_r;
        }
    }
    if (d.state != kStateRun) {
        begin_pop(d);
    }
    d.volume = (uint16_t)vol;
    d.mix[kMixL] = (uint16_t)mix[0];
    d.mix[kMixR] = (uint16_t)mix[1];
    d.mix[kMixS] = (uint16_t)mix[2];
}

void begin_pop(DspVoice& d)
{
    d.pop_l = d.last_l;
    d.pop_r = d.last_r;
}

void render_pop(DspVoice& d, float* left, float* right)
{
    if (d.pop_l == 0.0f && d.pop_r == 0.0f) {
        return;
    }
    for (uint32_t j = 0; j < kFrameSamples; j++) {
        float k = 1.0f - (float)(j + 1) * (1.0f / (float)kFrameSamples);

        left[j] += d.pop_l * k;
        right[j] += d.pop_r * k;
    }
    d.pop_l = d.pop_r = 0.0f;
    d.last_l = d.last_r = 0.0f;
}

} // namespace snd
