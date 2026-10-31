/*
 * Audio output of the port: where the mixed samples go.
 *
 * Producers hand over stereo 16-bit frames through a *source* (port_audio_source_open / _put). The sound driver's AX
 * mix (snd_ax.cpp, 32 kHz) is one source; the movie player's AI DMA buffers are meant to be a second one (see
 * port/docs/audio.md, "THP"). Each source has
 *   - an SDL3 audio stream bound to the default playback device (SDL mixes the streams and converts to the device's
 *     rate and format), unless audio is muted or the run is unpaced (PORT_TURBO), and
 *   - an optional WAV dump (PORT_AUDIO_WAV), written whatever the mute and turbo settings are, so a run can be checked
 *     without listening, and at any speed.
 *
 * Time. The producers run on the game's virtual clock: snd_ax.cpp renders 200 AX frames per second of virtual time,
 * driven by the retrace pacing in sdk_vi.c, and hands the frames over once per retrace. The device consumes in real
 * time. The two clocks drift apart by tens of parts per million, and the game thread stalls now and then (loading), so
 * the queue in front of the device is kept near a small target by two means:
 *   - rate control: the stream's frequency ratio follows the (averaged) queue level by a fraction of a percent, which
 *     absorbs drift without a click and without a visible change of pitch;
 *   - the edges: an empty queue (underrun) is refilled with a short stretch of silence before the next data, so that one
 *     stall costs one gap and not a stutter; a queue far over target (overrun, a burst after a long stall) is dropped.
 * When the run is paced the producer cannot run ahead of the device by more than a retrace or two, so overruns only
 * happen after a stall of the audio thread.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <strings.h>
#define _stricmp strcasecmp
#endif

#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_init.h>

#include "port_audio.h"
#include "port_settings.h"
#include "port_vi.h"

struct PortAudioSource {
    char name[16];
    int rate;
    SDL_AudioStream* stream; /* NULL: no device (muted, unpaced or unavailable) */
    FILE* wav;
    uint64_t wav_frames;
    uint64_t wav_synced;

    /* Statistics and rate control */
    uint64_t frames_put;
    uint32_t underruns;
    uint32_t overruns;
    uint32_t puts;
    double queued_avg_ms; /* running average of the queue level just before a put */
    double queued_last_ms;
    float ratio;
    bool started;
};

namespace {

constexpr int kMaxSources = 4;
constexpr double kTargetMs = 40.0;     /* queue level just before a put that rate control steers to */
constexpr double kPrebufferMs = 40.0;  /* silence inserted after an underrun and before the first data */
constexpr double kOverrunMs = 250.0;   /* a queue above this is dropped */
constexpr float kMaxRatioShift = 0.01f;
constexpr int kPendingFrames = 4096;

bool g_configured;
bool g_mute;
char g_wav_path[512];
bool g_atexit;
bool g_sdl_audio;
SDL_AudioDeviceID g_device;
char g_device_name[96];
int g_device_rate;
PortAudioSource g_sources[kMaxSources];
bool g_used[kMaxSources];

PortAudioSource* g_ax;
int16_t g_pending[kPendingFrames * 2];
uint32_t g_pending_frames;
bool g_mixing;
bool g_force_mixing; /* the self test runs the mixer without a listener */
bool g_fast_forward; /* hold-to-fast-forward is on (port_fastfwd.c): nothing is mixed or output, the voices only advance */
constexpr int kFastForwardRamp = 640; /* sample frames (20 ms at 32 kHz) of fade-in after a fast-forward */
int g_ff_ramp;                        /* sample frames of the fade-in still to go */

/* AX mix statistics */
uint64_t g_ax_frames;
uint64_t g_clipped_samples;
float g_peak;

void configure_from_environment()
{
    const char* v;

    if (g_configured) {
        return;
    }
    g_configured = true;
    v = getenv("PORT_AUDIO");
    if (v != nullptr && v[0] == '0') {
        g_mute = true;
    }
    v = getenv("PORT_AUDIO_WAV");
    if (v != nullptr && v[0] != '\0' && g_wav_path[0] == '\0') {
        snprintf(g_wav_path, sizeof(g_wav_path), "%s", v);
    }
}

bool turbo()
{
    const char* v = getenv("PORT_TURBO");

    return v != nullptr && v[0] != '\0' && v[0] != '0';
}

/* ---- WAV dump -------------------------------------------------------------------------------------- */

void put_le32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

void write_wav_header(FILE* f, int rate, uint64_t frames)
{
    uint8_t h[44];
    uint32_t bytes = (uint32_t)(frames * 4);

    memcpy(h, "RIFF", 4);
    put_le32(h + 4, 36 + bytes);
    memcpy(h + 8, "WAVEfmt ", 8);
    put_le32(h + 16, 16);
    h[20] = 1; /* PCM */
    h[21] = 0;
    h[22] = 2; /* channels */
    h[23] = 0;
    put_le32(h + 24, (uint32_t)rate);
    put_le32(h + 28, (uint32_t)rate * 4);
    h[32] = 4; /* block align */
    h[33] = 0;
    h[34] = 16; /* bits */
    h[35] = 0;
    memcpy(h + 36, "data", 4);
    put_le32(h + 40, bytes);
    fwrite(h, 1, sizeof(h), f);
}

/* Rewrites the sizes in the header so that the file is valid even if the process dies. */
void sync_wav(PortAudioSource* s)
{
    if (s->wav == nullptr) {
        return;
    }
    fflush(s->wav);
    if (fseek(s->wav, 0, SEEK_SET) == 0) {
        write_wav_header(s->wav, s->rate, s->wav_frames);
    }
    fseek(s->wav, 0, SEEK_END);
    fflush(s->wav);
    s->wav_synced = s->wav_frames;
}

void open_wav(PortAudioSource* s, int index)
{
    char path[640];

    if (g_wav_path[0] == '\0') {
        return;
    }
    if (index == 0) {
        snprintf(path, sizeof(path), "%s", g_wav_path);
    } else {
        /* Further sources: <name>.<source name>.wav next to the first. */
        size_t n = strlen(g_wav_path);

        if (n > 4 && _stricmp(g_wav_path + n - 4, ".wav") == 0) {
            n -= 4;
        }
        snprintf(path, sizeof(path), "%.*s.%s.wav", (int)n, g_wav_path, s->name);
    }
    s->wav = fopen(path, "wb+");
    if (s->wav == nullptr) {
        fprintf(stderr, "[audio] cannot write %s\n", path);
        return;
    }
    write_wav_header(s->wav, s->rate, 0);
    printf("[audio] dumping source '%s' (%d Hz stereo) to %s\n", s->name, s->rate, path);
}

void close_wav(PortAudioSource* s)
{
    if (s->wav != nullptr) {
        sync_wav(s);
        fclose(s->wav);
        s->wav = nullptr;
    }
}

/* ---- device ---------------------------------------------------------------------------------------- */

bool open_device()
{
    SDL_AudioSpec have;
    const char* name;
    const char* driver;

    if (g_device != 0) {
        return true;
    }
    if (!g_sdl_audio) {
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
            fprintf(stderr, "[audio] SDL audio unavailable: %s (running silent)\n", SDL_GetError());
            return false;
        }
        g_sdl_audio = true;
    }
    g_device = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, nullptr);
    if (g_device == 0) {
        fprintf(stderr, "[audio] cannot open the playback device: %s (running silent)\n", SDL_GetError());
        return false;
    }
    name = SDL_GetAudioDeviceName(g_device);
    snprintf(g_device_name, sizeof(g_device_name), "%s", name != nullptr ? name : "?");
    driver = SDL_GetCurrentAudioDriver(); /* Linux: pipewire, pulseaudio or alsa, the first SDL could use */
    if (driver == nullptr) {
        driver = "?";
    }
    if (SDL_GetAudioDeviceFormat(g_device, &have, nullptr)) {
        g_device_rate = have.freq;
        printf("[audio] playback device '%s': %d Hz, %d channels (SDL driver %s)\n", g_device_name, have.freq, have.channels, driver);
    } else {
        printf("[audio] playback device '%s' (SDL driver %s)\n", g_device_name, driver);
    }
    SDL_ResumeAudioDevice(g_device);
    return true;
}

SDL_AudioStream* open_stream(int rate)
{
    SDL_AudioSpec spec;
    SDL_AudioStream* stream;

    if (g_mute || turbo() || !open_device()) {
        return nullptr;
    }
    spec.format = SDL_AUDIO_S16;
    spec.channels = 2;
    spec.freq = rate;
    stream = SDL_CreateAudioStream(&spec, nullptr);
    if (stream == nullptr) {
        fprintf(stderr, "[audio] cannot create an audio stream: %s\n", SDL_GetError());
        return nullptr;
    }
    if (!SDL_BindAudioStream(g_device, stream)) {
        fprintf(stderr, "[audio] cannot bind the audio stream: %s\n", SDL_GetError());
        SDL_DestroyAudioStream(stream);
        return nullptr;
    }
    return stream;
}

void push_silence(PortAudioSource* s, double ms)
{
    int frames = (int)(ms * 0.001 * s->rate);
    static const int16_t zeros[1024 * 2] = {};

    while (frames > 0) {
        int n = frames < 1024 ? frames : 1024;

        SDL_PutAudioStreamData(s->stream, zeros, n * 4);
        frames -= n;
    }
}

/* At process exit (the soft reset exits the process, a run can end in several places): finish the dumps only. SDL may be
 * gone by then (aurora_shutdown), so no SDL call is made here; port_run_game calls port_audio_shutdown() on its normal ends. */
void shutdown_atexit()
{
    port_audio_flush();
    for (int i = 0; i < kMaxSources; i++) {
        if (g_used[i]) {
            close_wav(&g_sources[i]);
        }
    }
}

} // namespace

/* ---- C API --------------------------------------------------------------------------------------- */

extern "C" void port_audio_configure(int mute, const char* wav_path)
{
    g_configured = false;
    configure_from_environment();
    if (mute) {
        g_mute = true;
    }
    if (wav_path != nullptr && wav_path[0] != '\0') {
        snprintf(g_wav_path, sizeof(g_wav_path), "%s", wav_path);
    }
}

extern "C" PortAudioSource* port_audio_source_open(const char* name, int rate_hz)
{
    int index = -1;
    PortAudioSource* s;

    configure_from_environment();
    for (int i = 0; i < kMaxSources; i++) {
        if (!g_used[i]) {
            index = i;
            break;
        }
    }
    if (index < 0) {
        return nullptr;
    }
    if (!g_atexit) {
        atexit(shutdown_atexit);
        g_atexit = true;
    }
    g_used[index] = true;
    s = &g_sources[index];
    memset(s, 0, sizeof(*s));
    snprintf(s->name, sizeof(s->name), "%s", name != nullptr ? name : "audio");
    s->rate = rate_hz;
    s->ratio = 1.0f;
    s->stream = open_stream(rate_hz);
    open_wav(s, index);
    if (s->stream == nullptr && s->wav == nullptr) {
        printf("[audio] source '%s': %s\n", s->name,
               g_mute ? "muted (no device, no dump)" : turbo() ? "unpaced run (no device, no dump)" : "no output");
    } else if (s->stream != nullptr) {
        printf("[audio] source '%s': %d Hz stereo to the device%s\n", s->name, rate_hz, s->wav != nullptr ? " and a dump" : "");
    }
    return s;
}

extern "C" void port_audio_source_close(PortAudioSource* s)
{
    if (s == nullptr) {
        return;
    }
    if (s == g_ax) {
        port_audio_flush();
        g_ax = nullptr;
        g_mixing = false;
    }
    close_wav(s);
    if (s->stream != nullptr) {
        SDL_DestroyAudioStream(s->stream);
        s->stream = nullptr;
    }
    g_used[s - g_sources] = false;
}

extern "C" void port_audio_source_put(PortAudioSource* s, const int16_t* frames, uint32_t count)
{
    if (s == nullptr || count == 0) {
        return;
    }
    s->frames_put += count;
    s->puts++;
    if (s->wav != nullptr) {
        fwrite(frames, 4, count, s->wav);
        s->wav_frames += count;
        if (s->wav_frames - s->wav_synced >= (uint64_t)s->rate * 2) {
            sync_wav(s);
        }
    }
    if (s->stream == nullptr) {
        return;
    }

    /* Queue level in front of the device, before this put. */
    double queued_ms = (double)SDL_GetAudioStreamQueued(s->stream) / 4.0 * 1000.0 / (double)s->rate;

    if (!s->started) {
        s->started = true;
        s->queued_avg_ms = kTargetMs;
        push_silence(s, kPrebufferMs);
    } else if (queued_ms <= 0.0) {
        s->underruns++;
        if (s->underruns <= 10) { /* the counters keep counting, the log does not flood */
            printf("[audio] underrun of '%s' (the queue ran dry) at %.2f s of audio\n", s->name, (double)s->frames_put / s->rate);
        }
        push_silence(s, kPrebufferMs);
        s->queued_avg_ms = kTargetMs;
    } else if (queued_ms > kOverrunMs) {
        s->overruns++;
        if (s->overruns <= 10) {
            printf("[audio] overrun of '%s' (queue %.0f ms, dropped) at %.2f s of audio\n", s->name, queued_ms,
                   (double)s->frames_put / s->rate);
        }
        SDL_ClearAudioStream(s->stream);
        push_silence(s, kPrebufferMs);
        s->queued_avg_ms = kTargetMs;
    } else {
        s->queued_avg_ms += (queued_ms - s->queued_avg_ms) * (1.0 / 16.0);
    }
    s->queued_last_ms = queued_ms;
    {
        /* A queue longer than the target means the device is slow against the game's clock: play a bit faster.
         * 10 ms of average error is 0.3 percent of speed, a time constant of a few seconds. */
        double shift = (s->queued_avg_ms - kTargetMs) * 0.0003;
        float ratio;
        static int rate_control = -1; /* PORT_AUDIO_RATE_CONTROL=0: diagnostic, leaves the frequency ratio at 1 */

        if (rate_control < 0) {
            const char* v = getenv("PORT_AUDIO_RATE_CONTROL");

            rate_control = !(v != nullptr && v[0] == '0');
        }
        if (!rate_control) {
            shift = 0.0;
        }

        shift = shift < -kMaxRatioShift ? -kMaxRatioShift : shift > kMaxRatioShift ? kMaxRatioShift : shift;
        ratio = 1.0f + (float)shift;
        if (ratio != s->ratio) {
            s->ratio = ratio;
            SDL_SetAudioStreamFrequencyRatio(s->stream, ratio);
        }
    }
    SDL_PutAudioStreamData(s->stream, frames, (int)(count * 4));
}

extern "C" uint32_t port_audio_source_queued_ms(const PortAudioSource* s)
{
    return s != nullptr ? (uint32_t)(s->queued_last_ms + 0.5) : 0;
}

/* ---- the AX mix --------------------------------------------------------------------------------- */

extern "C" void port_audio_ax_open(void)
{
    if (g_ax != nullptr) {
        return;
    }
    g_ax = port_audio_source_open("ax", 32000);
    g_mixing = g_ax != nullptr && (g_ax->stream != nullptr || g_ax->wav != nullptr);
    g_pending_frames = 0;
}

extern "C" void port_audio_ax_close(void)
{
    /* AXQuit: what is queued plays out; the source stays for the next AXInit. */
    port_audio_flush();
}

extern "C" int port_audio_mixing(void)
{
    if (g_fast_forward && !g_force_mixing) {
        return 0; /* fast forward: the voices advance by arithmetic (snd_dsp.h: advance_timing), the AX frame is silence */
    }
    return g_mixing || g_force_mixing;
}

/*
 * Hold-to-fast-forward (port_fastfwd.c, port/docs/fast-forward.md). The sound driver keeps running on the virtual retrace clock,
 * which now goes N times faster than the host's, so mixing at that rate could not be played (the device takes one second of
 * sound per second). Instead nothing is mixed while the key is held: port_ax_step takes its arithmetic-only path, so the driver
 * sees exactly the state it would, and the output goes quiet. What was already queued at the device plays out (40 ms). When the
 * key is released the queue is emptied of that leftover and the next put prebuffers again, as after an underrun, but quietly (the
 * log does not count it as one).
 */
extern "C" void port_audio_set_fastforward(int on)
{
    const bool want = on != 0;

    if (want == g_fast_forward) {
        return;
    }
    port_audio_flush(); /* what the last retrace produced goes out before the switch */
    g_fast_forward = want;
    g_ff_ramp = want ? 0 : kFastForwardRamp;
    if (!want && g_ax != nullptr) {
        if (g_ax->stream != nullptr) {
            SDL_ClearAudioStream(g_ax->stream);
        }
        g_ax->started = false;
    }
}

extern "C" int port_audio_fastforward(void)
{
    return g_fast_forward ? 1 : 0;
}

extern "C" void port_audio_test_mixing(int on)
{
    g_force_mixing = on != 0;
}

/* ---- volume settings ----------------------------------------------------------------------------- */

namespace {

const PortSettingDef k_audio_settings[] = {
    { "audio.master", PORT_SETTING_INT, "Audio", "Master volume", 100, 0, nullptr, 0, 100, 0, 0, nullptr,
      "percent of the game's own output level, applied to everything the port plays (100 = unchanged)" },
    { "audio.music", PORT_SETTING_INT, "Audio", "Music volume", 100, 0, nullptr, 0, 100, 0, 0, nullptr,
      "the sound driver's streamed sounds (str.pac: the title jingle, map and battle music, fanfares); 100 = unchanged" },
    { "audio.sfx", PORT_SETTING_INT, "Audio", "Sound effects volume", 100, 0, nullptr, 0, 100, 0, 0, nullptr,
      "the sound driver's one-shot sounds (grp.pac: menu sounds, attacks, hits, monster cries); 100 = unchanged" },
    { "audio.mute", PORT_SETTING_BOOL, "Audio", "Mute", 0, 0, nullptr, 0, 0, 0, 0, nullptr,
      "silences the output (the game's sound keeps running)" },
};

unsigned g_gain_generation;
float g_gain_master = 1.0f;
float g_gain_music = 1.0f;
float g_gain_sfx = 1.0f;

void refresh_gains()
{
    unsigned gen = port_settings_generation();

    if (gen == g_gain_generation) {
        return;
    }
    g_gain_generation = gen;
    g_gain_master = port_settings_get_int("audio.mute") ? 0.0f : (float)port_settings_get_int("audio.master") * 0.01f;
    g_gain_music = (float)port_settings_get_int("audio.music") * 0.01f;
    g_gain_sfx = (float)port_settings_get_int("audio.sfx") * 0.01f;
}

} // namespace

extern "C" void port_audio_define_settings(void)
{
    for (const PortSettingDef& d : k_audio_settings) {
        port_settings_define(&d);
    }
}

extern "C" float port_audio_master_gain(void)
{
    refresh_gains();
    return g_gain_master;
}

extern "C" float port_audio_music_gain(void)
{
    refresh_gains();
    return g_gain_music;
}

extern "C" float port_audio_sfx_gain(void)
{
    refresh_gains();
    return g_gain_sfx;
}

extern "C" int port_audio_output_disabled(void)
{
    configure_from_environment();
    return g_mute || turbo();
}

/*
 * One AX frame as the SDK's AX leaves it for the AI: 160 interleaved stereo 16-bit samples, clipped as the console clips
 * (the AX buffer is 16 bits). The master volume is not applied here: it belongs to the last stage (port_audio_ai_output), so
 * that it covers what the movie player mixes into the frame as well.
 */
extern "C" void port_audio_ax_frame(const float* left, const float* right, int16_t* out)
{
    for (int i = 0; i < 160; i++) {
        float l = left[i];
        float r = right[i];
        float a = l < 0 ? -l : l;
        float b = r < 0 ? -r : r;

        if (a > g_peak) {
            g_peak = a;
        }
        if (b > g_peak) {
            g_peak = b;
        }
        if (l > 32767.0f) {
            l = 32767.0f;
            g_clipped_samples++;
        } else if (l < -32768.0f) {
            l = -32768.0f;
            g_clipped_samples++;
        }
        if (r > 32767.0f) {
            r = 32767.0f;
            g_clipped_samples++;
        } else if (r < -32768.0f) {
            r = -32768.0f;
            g_clipped_samples++;
        }
        /* The AI's sample order is right first, then left (the SDK's AX writes its frame that way, and the movie player's
         * buffers follow it: THPAudioDecode puts the file's left channel in the odd slots and its right in the even ones).
         * port_audio_ai_output turns it into the device's left-right order. */
        out[i * 2] = (int16_t)lrintf(r);
        out[i * 2 + 1] = (int16_t)lrintf(l);
    }
    g_ax_frames++;
}

/*
 * What the AI plays: `count` interleaved stereo frames (host byte order), the buffer that was programmed last. This is the
 * AX frame when nothing hooks the AI and the movie player's mix of it when one does. The master volume and mute apply here,
 * to the whole output; at the default 100 percent the samples go through untouched.
 */
extern "C" void port_audio_ai_output(const int16_t* frames, uint32_t count)
{
    const float master = port_audio_master_gain();
    int16_t* out;

    if (g_force_mixing) { /* the self test's own frames are never output */
        return;
    }
    if (g_fast_forward) {
        return; /* fast forward: the AI would play silence N times faster than the device can take it */
    }
    if (g_ax == nullptr) {
        port_audio_ax_open(); /* a movie before the sound driver's AXInit: the AI has the output to itself */
        if (g_ax == nullptr) {
            return;
        }
    }
    if (!g_mixing) {
        return; /* nothing listens: no device, no dump */
    }
    if (count > (uint32_t)kPendingFrames) {
        count = (uint32_t)kPendingFrames;
    }
    if (g_pending_frames + count > (uint32_t)kPendingFrames) {
        port_audio_flush();
    }
    out = g_pending + g_pending_frames * 2;
    /* The AI's frames are right-then-left; the output (SDL, the WAV dump) is left-then-right. */
    if (master == 1.0f) {
        for (uint32_t i = 0; i < count; i++) {
            out[i * 2] = frames[i * 2 + 1];
            out[i * 2 + 1] = frames[i * 2];
        }
    } else {
        for (uint32_t i = 0; i < count * 2; i++) {
            float v = (float)frames[i ^ 1] * master;

            out[i] = (int16_t)lrintf(v < -32768.0f ? -32768.0f : v > 32767.0f ? 32767.0f : v);
        }
    }
    if (g_ff_ramp > 0) {
        /* The first sound after a fast-forward: the voices were advanced without decoding, so the ADPCM decoder resumes without its history and the
         * first milliseconds are off. A short fade-in (20 ms) hides that instead of a click. */
        for (uint32_t i = 0; i < count && g_ff_ramp > 0; i++, g_ff_ramp--) {
            const float gain = (float)(kFastForwardRamp - g_ff_ramp) / (float)kFastForwardRamp;

            out[i * 2] = (int16_t)lrintf((float)out[i * 2] * gain);
            out[i * 2 + 1] = (int16_t)lrintf((float)out[i * 2 + 1] * gain);
        }
    }
    g_pending_frames += count;
}

extern "C" void port_audio_flush(void)
{
    if (g_ax != nullptr && g_pending_frames != 0) {
        port_audio_source_put(g_ax, g_pending, g_pending_frames);
    }
    g_pending_frames = 0;
}

extern "C" void port_audio_shutdown(void)
{
    port_audio_flush();
    for (int i = 0; i < kMaxSources; i++) {
        if (g_used[i]) {
            port_audio_source_close(&g_sources[i]);
        }
    }
    g_ax = nullptr;
    g_mixing = false;
    if (g_device != 0) {
        SDL_CloseAudioDevice(g_device);
        g_device = 0;
    }
    if (g_sdl_audio) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        g_sdl_audio = false;
    }
}

extern "C" void port_audio_describe(char* buf, size_t size)
{
    if (g_ax == nullptr) {
        snprintf(buf, size, "audio off");
        return;
    }
    snprintf(buf, size, "audio %s q %ums ratio %.4f under %u over %u peak %.0f clip %llu",
             g_ax->stream != nullptr ? "device" : g_ax->wav != nullptr ? "dump" : "none", port_audio_source_queued_ms(g_ax),
             g_ax->ratio, (unsigned)g_ax->underruns, (unsigned)g_ax->overruns, (double)g_peak,
             (unsigned long long)g_clipped_samples);
}

extern "C" void port_audio_stats(PortAudioStats* st)
{
    memset(st, 0, sizeof(*st));
    st->ax_frames_mixed = g_ax_frames;
    st->clipped_samples = g_clipped_samples;
    st->peak = g_peak;
    if (g_ax != nullptr) {
        st->frames_put = g_ax->frames_put;
        st->underruns = g_ax->underruns;
        st->overruns = g_ax->overruns;
        st->queued_ms = g_ax->queued_last_ms;
        st->ratio = g_ax->ratio;
        st->device = g_ax->stream != nullptr;
        st->dump = g_ax->wav != nullptr;
    }
}
