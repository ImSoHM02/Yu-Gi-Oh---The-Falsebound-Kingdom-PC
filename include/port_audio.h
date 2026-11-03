/*
 * Port-side audio host: the AX voice emulation and the completion queue that run the Konami sound driver's own
 * state machines on the main thread (docs/sound-host.md), the mixer behind the voices (snd_mix.cpp) and the
 * output (audio_out.cpp: SDL3 device, WAV dump). See docs/audio.md.
 */
#ifndef PORT_AUDIO_H
#define PORT_AUDIO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The AX frame: 160 stereo samples at 32 kHz = 5 ms, 200 frames per second (the driver counts its timers in
 * 5 ms steps: SndStream::timer -= 5). */
#define PORT_AX_FRAME_SAMPLES 160
#define PORT_AX_FRAMES_PER_SEC 200

/*
 * Time advances with the virtual retrace (sdk_vi.c calls this once per retrace, before it sleeps): every
 * retrace owes 200 / 60 AX frames, so a 30 Hz game frame (two retraces) runs 6 or 7 AX frames and three game
 * frames run exactly 20. Does nothing until the driver has called AXInit.
 */
void port_audio_retrace(void);

/*
 * The audio interface (snd_ai.cpp), ticked once per AX frame: the DMA plays the buffer the software programmed last, then the
 * registered DMA callback runs and programs the next (the SDK's AX registers port_ax_step; the movie player chains to it and
 * programs a mix of it with the movie's sound instead). See docs/audio.md, "THP".
 */
void port_ai_tick(void);
void port_ai_reset(void);              /* AXInit: DMA on, nothing programmed yet */
int port_ai_active(void);              /* the DMA runs and a callback is registered: ticks do something */
uint32_t port_ai_tick_count(void);
uintptr_t port_AIGetDMAStartPtr(void); /* the host pointer of the buffer programmed last (thp.c's PC branch) */

/*
 * One AX frame: the emulated DSP advances every running voice by 160 samples, queued DVD and ARQ completions
 * are delivered, the driver's frame callback (AXRegisterCallback) runs, then pending voice parameters are
 * synchronised (AX's __AXSyncPBs). Used by port_audio_retrace and by the self test.
 */
void port_ax_step(void);

/* The frame callback the driver registered (the self test swaps it out while it drives voices by hand). */
void (*port_ax_get_callback(void))(void);

/* Byte-order conversion of the driver's headers as they come off the disc (snd_host.cpp), exposed for the self test. */
void port_snd_swap_group_bank(void* bank);  /* a 0x6020-byte SndGroupBank */
void port_snd_swap_stream_bank(void* bank); /* a 0xE0-byte SndStreamBank */

/* Statistics for the status line and the self test. */
uint32_t port_ax_frame_count(void);   /* AX frames run since AXInit */
uint32_t port_ax_running_voices(void); /* acquired voices whose DSP state is "running" */
uint32_t port_ax_acquired_voices(void);

/* The settings menu's own sounds (port_menu_sound.c, snd_host.cpp), reading the driver and the voices only: whether sound `slot`
 * of group `group` would start now without stopping or stealing a voice of the game's own sounds (0 = it would not; own[] are the
 * AX handles of the menu's own voices, which may be cut), the handle the call just made started, and whether a handle still
 * plays for the driver. */
int port_snd_menu_check(int group, int slot, const uint32_t* own, int own_n);
uint32_t port_snd_menu_started(int group, int slot);
int port_snd_voice_live(uint32_t handle);
int port_snd_sound_info(int group, int slot, int* priority, int* cls);
uint32_t port_ax_acquire_candidate(uint32_t priority);
uint32_t port_ax_parked_voices(void);   /* acquired, stopped, priority 1: what the driver leaves behind when it frees a voice */
uint32_t port_snd_driver_voices(void);  /* slots of the driver's own voice table in use (a sound is playing or fading) */

/*
 * Completion queue (snd_host.cpp): the driver's DVD read callbacks and ARQ callbacks are queued by the host
 * hooks and delivered at the start of the next AX frame, on the main thread, never inside the call that
 * queued them (the console runs them from the DVD / DSP DMA interrupt).
 */
void port_snd_deliver_completions(void);
uint32_t port_snd_pending_completions(void);

/* snd_host.cpp: what the sound driver says each AX voice (index 0..63) plays: 1 = a streamed sound (music), 2 = a one-shot
 * (sound effect), 0 = free or unknown. */
void port_snd_voice_kinds(uint8_t kinds[64]);

/* snd_host.cpp: called by AXInit, once the driver has cleared its state (see the comment there). */
void port_snd_on_ax_init(void);

/* PORT_TRACE_SND=1: print the driver's reads, ARAM transfers and voice events. */
int port_snd_trace(void);   /* 0 off, 1 events, 2 events and state dumps */
void port_snd_dump_state(void);

/*
 * Output (audio_out.cpp).
 *
 * A *source* is a producer of interleaved stereo 16-bit frames at a fixed rate. The AX mix is one (opened by AXInit);
 * the movie player's AI DMA buffers are meant to be another (docs/audio.md, "THP"). Each source feeds its own SDL3
 * audio stream on the default playback device, which SDL mixes and converts, and optionally a WAV dump.
 */
typedef struct PortAudioSource PortAudioSource;

/*
 * Volume (settings audio.master, audio.music, audio.sfx, audio.mute; the settings menu's Audio tab). Gains are 0..1, read from
 * the store (cached per settings generation); 1.0 changes no sample. The master gain is applied to the whole AX mix in
 * port_audio_ax_frame (so a WAV dump shows it), the music and sound-effect gains to the voices of the sound driver's streamed
 * (str.pac) and one-shot (grp.pac) sounds in port_ax_step, told apart by the driver's own voice flags (snd_host.cpp).
 */
void port_audio_define_settings(void);
float port_audio_master_gain(void); /* 0 while audio.mute is on */
float port_audio_music_gain(void);
float port_audio_sfx_gain(void);
/* 1 when the run has no audio device by choice (--mute, PORT_AUDIO=0, or an unpaced PORT_TURBO run): the volumes then only
 * show in a WAV dump. */
int port_audio_output_disabled(void);

/* Options: mute = no device (a dump still works); wav_path = dump the AX mix there (further sources go to
 * <path without .wav>.<source>.wav). Call before the game starts. The environment variables PORT_AUDIO=0 and
 * PORT_AUDIO_WAV=<path> are read when this is not called (and under what it sets). PORT_TURBO=1 runs have no device. */
void port_audio_configure(int mute, const char* wav_path);

PortAudioSource* port_audio_source_open(const char* name, int rate_hz);
void port_audio_source_close(PortAudioSource* s);
void port_audio_source_put(PortAudioSource* s, const int16_t* frames, uint32_t count); /* stereo, interleaved */
uint32_t port_audio_source_queued_ms(const PortAudioSource* s);                          /* level before the last put */

/* The AX mix: a source at 32 kHz, opened by AXInit. port_audio_mixing() says whether anything listens (a device or a
 * dump); when it does not, voices only advance in time (snd_dsp.h: advance_timing). One AX frame is 160 samples. */
void port_audio_ax_open(void);
void port_audio_ax_close(void);
int port_audio_mixing(void);
void port_audio_test_mixing(int on);                              /* self test: run the mixer with no device and no dump */
/* Hold-to-fast-forward (port_fastfwd.c): while on, port_audio_mixing() answers 0 (the voices advance by arithmetic, the AX frame is
 * silence, nothing reaches the device or a dump) and the AI output is dropped; turning it off makes the next output prebuffer again. */
void port_audio_set_fastforward(int on);
int port_audio_fastforward(void);
/* One AX frame as the SDK leaves it for the AI: float samples at 16-bit scale in, 160 interleaved stereo int16 (host order)
 * out, clipped here. Not output yet: the AI plays what it was programmed with (port_audio_ai_output). */
void port_audio_ax_frame(const float* left, const float* right, int16_t* out);
/* What the AI plays this tick: `count` stereo frames in host order (snd_ai.cpp). Master volume and mute apply here. */
void port_audio_ai_output(const int16_t* frames, uint32_t count);
void port_audio_flush(void);                                      /* end of each retrace: hand the frames over */
void port_audio_shutdown(void);

typedef struct PortAudioStats {
    uint64_t ax_frames_mixed;
    uint64_t frames_put;
    uint64_t clipped_samples;
    uint32_t underruns;
    uint32_t overruns;
    float peak;
    float ratio;
    double queued_ms;
    int device;
    int dump;
} PortAudioStats;
void port_audio_stats(PortAudioStats* st);
void port_audio_describe(char* buf, size_t size); /* one line for the status line */

/* Reads of the sound driver served so far (statistics). */
uint32_t port_snd_dvd_reads(void);
double port_snd_dvd_read_ms_max(void);   /* longest single read, which blocks the main thread */
double port_snd_dvd_read_ms_total(void);

#ifdef __cplusplus
}
#endif

#endif
