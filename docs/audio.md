# Audio: the mixer behind the AX voices and the output to the device

State (2026-10-08): the Konami sound driver (`decomp/src/sound`, decompiled, unchanged) now has a mixer behind its AX voices
and an SDL3 output. What the console plays through the driver is mixed here: sound effects (one-shots), the streamed
music (the title jingle, the story and battle music), with volume, pan and fades. The logic side (voices, banks, streams,
fades, the driver's state machines on the virtual clock) is `sound-host.md` and did not change; this document is what was
added on top, and (2026-10-09) the AI model that the movie player's sound goes through ("THP" below). Not part of it: reverb.

## Run and switches

| Switch | Meaning |
|---|---|
| (none) | mixes and plays on the default playback device through SDL3 |
| `--mute` or `PORT_AUDIO=0` | no device; a dump is still written when one is asked for |
| `--audio-wav <path>` or `PORT_AUDIO_WAV=<path>` | writes the mixed sound of the driver to a WAV file: 32 kHz, stereo, 16 bit, valid at every moment (the header is rewritten every two seconds of audio and at exit, so a killed run leaves a usable file). Further sources go to `<path without .wav>.<source>.wav`. |
| `PORT_TURBO=1` | unpaced run: no device (the clock is not real time); the dump works and holds the whole run |
| `PORT_AUDIO_RATE_CONTROL=0` | diagnostic: the device stream keeps the frequency ratio 1.0 |
| `SDL_AUDIODRIVER=disk` + `SDL_AUDIO_DISK_OUTPUT_FILE=<raw>` | SDL's own switches: the "device" is a file (S16LE stereo at the device rate), for checking the device path without a sound card or without playing over anything. `dummy` discards the output. |

Mixing only happens when something listens (a device or a dump). A muted, unpaced run without a dump moves the voices by
arithmetic only (below), exactly as before this task, so soaks cost nothing extra.

```
python tools/pcbuild.py ... build yugioh_fk
yugioh_fk.exe --disc <image> --input-script "150:START/3" --audio-wav title.wav          (title: START at frame 150 starts the jingle)
```

## Volume (settings menu, 2026-10-09)

Four settings (`port_settings.h`; the Audio tab of the settings menu is their UI, `settings-menu.md`): `audio.master` (0 to 100,
percent), `audio.music`, `audio.sfx` (the same), `audio.mute` (bool). They apply live, are saved in `yugioh_fk.ini`, and a flag or
`PORT_AUDIO_MASTER` and friends can force them for a run. The default is 100, 100, 100 and off, and at the defaults every sample
is bit for bit what it was before the settings existed. A fifth, `audio.menu_sounds` (on), lets the settings menu play the game's own interface sounds through `snd_play` at the sound-effect volume, only where they cut no voice of the game (`settings-menu.md`, lane MENUPLUS); with the menu closed nothing changes.

* **Master and mute** multiply the whole output in `port_audio_ai_output` (`audio_out.cpp`), the last stage (since 2026-10-09: the AX
  mix and the movie's sound are both in it), so a WAV dump shows them (the dump is the output, not the raw mix). Mute is a master gain
  of 0 (the game's sound keeps running underneath). The gain is linear in amplitude (50 percent is half the amplitude, -6 dB), the same
  law as the driver's own volumes. Before 2026-10-09 the gain was applied to the float mix before the clip and the rounding; now it
  scales the 16-bit samples (rounded once more), which differs by at most one LSB.
* **The music / sound-effect split is the sound driver's own classification of its voices.** Every voice in the driver's table
  (`SndVoice::flags`, `decomp/include/sound/driver_state.h`) carries `SND_VF_STREAM_MASK` (0x180000: a streamed sound from `str.pac`: the
  title jingle, the map and battle music, the fanfares) or `SND_VF_GROUP_MASK` (0x600000: a one-shot of a group bank from
  `grp.pac`: menu sounds, attacks, hits, monster cries). `port_snd_voice_kinds` (`snd_host.cpp`) maps the driver's voice table to the AX
  voice indices; `port_ax_step` (`snd_ax.cpp`) renders a voice whose kind has a gain other than 1.0 into scratch buffers and adds
  them scaled, so voices at gain 1.0 take the exact same float additions as before. A voice remembers its last kind for the
  de-pop tail after the driver has let go of it. A voice the driver does not list (not expected) is left at gain 1. The driver's
  own master volumes (`volume_a/b/c`, which the game's sound options and fades change) are separate and untouched.
* Streamed voices that are not music (if `str.pac` holds spoken lines or jingles, they count as music) are the one place the
  split can differ from a listener's idea of it; nothing in the bank headers says more than "stream".

Checked with WAV dumps (`PORT_TURBO=1`, title: START at frame 150 starts the jingle, A at 480 and 560 play the "decide" sound):
this build at the default volumes against the build before the menu: identical SHA-1 (810,560 frames); `audio.music=50`: the dump's
RMS 0.62 of the default (the jingle halved, the sounds not); `audio.sfx=0` / `audio.music=0`: only the music / only the sounds, and
their sum equals the default dump to within 1 LSB (so every voice is in exactly one class); `audio.master=50`: every sample half
(within 0.5 LSB); `audio.mute`: silence. These need no device; with a device the same gains reach the SDL stream.

## The pipeline

```
sound driver (decomp/src/sound, unchanged)
   |  AXVPB parameter blocks, sync flags, AXSetVoice*           (snd_ax.cpp: the AX API, 64 voices, the sync step)
   v
DSP model, one AX frame (160 samples at 32 kHz = 5 ms) per port_ax_step()   (200 per second of virtual time)
   |  snd::render (snd_mix.cpp): ADPCM decode from ARAM, resample, volume envelope, mixer volumes, de-pop
   v
float L/R of the frame --> int16 --> pending frames                    (audio_out.cpp: port_audio_ax_frame)
   |  once per retrace (port_audio_retrace -> port_audio_flush): 3 or 4 frames in one piece
   v
source "ax" (32 kHz stereo) --> SDL3 audio stream bound to the default playback device (SDL converts and mixes)
                            --> WAV dump
```

### The DSP model (`snd_dsp.h`, `snd_mix.cpp`, `snd_ax.cpp`)

Per voice the model holds what the DSP holds: the part of the PB that the sync flags copy (state, loop flag, format, loop,
end and current address, ratio and fraction, volume envelope with its per-sample delta, mixer volumes and control bits), the
ADPCM decoder state (coefficients, predictor and scale, two history samples, the loop context) and the converter's four
history samples. `sync_voice` copies exactly what `__AXServiceVPB` copies: `COPYADPCM`, `COPYADPCMLOOP`, `COPYSRC`,
`COPYAXPBMIX`, `COPYMXRCTRL`, `COPYSTATE` ... and the DSP's position, volume and state go back to the PB when no sync is
pending, so the driver sees what the console would show it.

* **ADPCM** is the GameCube DSP's: header byte per 8-byte frame (predictor index 0 to 7, scale 0 to 15), 14 samples of 4
  bits, `out = clamp16(((nibble << scale) << 11) + 1024 + c1 * yn1 + c2 * yn2) >> 11)`. The header of the next frame is read when
  the frame has been consumed; a voice that starts uses the PB's predictor, scale and history; a voice that loops uses the
  loop context of the PB (`AXSetVoiceAdpcmLoop`) for the first frame after the wrap. PCM16 and PCM8 are in the model for
  completeness; the driver refuses both formats (`sd_stream_start_checked`, `sd_play_check`), so they never play.
* **Sample-rate conversion**: the voice's ratio (16.16, from `pitch / 32000`) is accumulated per output sample and whole
  steps pull source samples. The DSP has a 4-tap polyphase filter with three coefficient sets and a linear mode; the model
  has a Catmull-Rom cubic. It is exact at ratio 1.0, smooth when a voice is slower, and has mild aliasing when it is faster
  (most sounds are 44.1 kHz data at ratio 1.378). It delays the output by three source samples against the input (about 70
  microseconds at 44.1 kHz), and the last three samples of a one-shot are never output (the voice has stopped by then;
  the rest of the frame holds the last value, which the de-pop ramps out). The comparison below is sample exact with the same
  formula, and 22 dB (all bands) to 37 dB (below 3 kHz) from an ideal windowed-sinc converter on the HF-rich "decide"
  sound, which is what the cubic costs.
* **Gain**: every stage is Q15, 0x8000 = unity, as on the console (a u16 volume has to be able to hold unity; the driver
  keeps its envelope at or under 0x3FFF and the mixer volumes under 0x8EE0). A voice adds
  `sample * (envelope / 0x8000) * (mixer volume / 0x8000)` to the left and right buses that `AXPB::mixerCtrl` enables. The
  envelope ramps by `currentDelta` per output sample (the driver's fade-out is -0x18: about 20 ms), the mixer volumes by
  their deltas when the ramp bit is set (the driver sends none). The surround bus (the driver sets `span`, 0 to 0x7F, a
  gain under 0.4 percent) is added to both channels at -3 dB; the driver runs the SDK in stereo mode.
* **Aux buses and reverb are not mixed.** The driver sets up the AXFX reverb and registers it on aux A, but every aux
  volume it writes is 0 (`sd_stream.cpp`, `sd_group.cpp`, `sd_master.cpp`), so on the console the reverb input is
  silence and the dry mix is the whole output. The port says so on stderr if a voice ever asks for an aux bus.
* **De-pop**: a voice that stops or is stolen while it runs would leave a step in the output. The DSP's depop registers do
  the equivalent: the model holds the last output for the rest of the frame and ramps it to zero over the next one.
* **Clipping**: the frame is hard-clipped to 16 bits as on the console; the status line counts clipped samples (5 in the
  first battle, over 7 minutes of audio).

Two ways to advance a running voice by one frame, which the driver cannot tell apart:

* `snd::advance_timing`: position, loop wrap, end, envelope, by arithmetic (the model of `sound-host.md`);
* `snd::render`: the same movement sample by sample, with the audio.

`port_selftest_snd.cpp` runs 400 random voices (ADPCM and PCM, loops, end addresses behind the current one, ratios 0.06 to 4,
envelope ramps up and down) through both for up to 200 frames each and compares state, address, fraction and envelope after
every frame. They are identical (about 200 voices end, 4,000 loop wraps). The one-shot, loop and fade checks of the silent
model also run with the mixer on.

### The output (`audio_out.cpp`)

A **source** is a producer of interleaved stereo 16-bit frames at a fixed rate (`port_audio_source_open/_put/_close`). The AX mix
is one (opened by `AXInit`, kept over `AXQuit`). Each source has an SDL3 audio stream bound to one logical playback device
(`SDL_OpenAudioDevice(DEFAULT_PLAYBACK)`, Aurora's SDL, `SDL_InitSubSystem(SDL_INIT_AUDIO)` from the port: no second SDL), and
SDL converts to the device's rate and format and mixes the streams. The default device follows the system's.

The producer runs on the game's virtual clock and hands over 3 or 4 AX frames (about 17 ms) per retrace; the device consumes
in real time. The two clocks drift (tens of parts per million), and the game thread stalls now and then (loading), so:

* **Rate control.** Before each put the queue level in front of the device is read (`SDL_GetAudioStreamQueued`) and averaged
  (1/16 per put); the stream's frequency ratio is `1 + 0.0003 * (average - 40 ms)` (in milliseconds), limited to
  +/- 1 percent: 10 ms of error is 0.3 percent of speed, a time constant of a few seconds, no click, and a pitch change under
  17 cents even at the limit. In the one real-device run (17 s) the ratio stayed at 1.0000.
* **Underrun**: an empty queue is refilled with 40 ms of silence before the data (one stall costs one gap, not a stutter).
  **Overrun**: a queue over 250 ms is dropped and refilled the same way (this happens only when the consumer is far too slow,
  for example SDL's disk driver, which paces itself with delays and runs about 2 percent slow).
  Both are logged (the first ten) and counted in the status line.
* The first put prebuffers 40 ms, so the steady state is about 40 ms in the stream plus 17 ms of burst plus the device's own
  buffer (about 10 to 20 ms with WASAPI): sound effects follow the picture within about 70 ms.
* A paused or minimised window stops the loop, so the audio clock stops and the device gets silence; nothing to catch up.
* `PORT_TURBO` runs have no device (they are not real time); a dump still gets every frame.

Pacing is not touched: the mixer runs inside the time `VIWaitForRetrace` would sleep anyway, and a retrace costs a
few hundred microseconds of mixing (below).

### THP (the movie player's audio): the AI model (2026-10-09)

What `thp.c` does, read from `movie_init` / `movie_ai_dma_cb` / `movie_mix_audio`: it hooks the AI's DMA-done interrupt
(`AIRegisterDMACallback(movie_ai_dma_cb)`; the call returns the callback that was there, the SDK's AX registers one) and works in
double buffers of 0x280 bytes = 160 stereo frames = exactly one AX frame (5 ms):

* **mode 0** (no sound driver): the callback flips its buffer, fills it with the movie's decoded audio (`movie_mix_audio`),
  `AIInitDMA(buffer, 0x280)`. The AI plays THP's buffers only.
* **modes 1 and 2** (the sound driver runs during the movie; the title passes `snd_is_active() != 0`, so mode 1 in a normal run): the
  callback first calls the previous callback, which is AX's (it makes AX's output of the next frame and programs it with
  `AIInitDMA`), then reads that buffer (mode 1: the one from the call before) as `cur_src`, **mixes the movie's audio into it**
  into its own buffer and programs *that*. So in these modes THP is a filter between AX and the device, not a second source: the
  device plays what THP programmed.

The port now models the AI the way the console works (`snd_ai.cpp`), and `thp.c` runs unchanged on top of it:

* **The DMA registers and the tick.** `AIInitDMA` sets the start and length registers, `AIStartDMA` / `AIStopDMA` run or stop the DMA,
  and `port_ai_tick` is one DMA period (160 samples, 5 ms; 200 per second of virtual time, driven by `port_audio_retrace` from
  `VIWaitForRetrace` as the AX frames were before). A tick is (1) the DMA latches the registers and plays that buffer (handed to the
  output, `port_audio_ai_output`) and then (2) the interrupt: the registered callback runs and programs the next buffer. The first
  tick has nothing programmed and plays nothing; from the second on the output is the buffers in the order they were programmed, one
  AX frame behind the callback, as on the console. A callback that programs nothing makes the DMA play the last buffer again (the
  registers keep their values), as the hardware does. The callback runs whether or not anything listens (a muted or unpaced run
  too): the movie's video waits for its audio ring to drain (`movie_update` returns without decoding while the next audio slot is
  full), so the AI callback is the movie's clock.
* **AX is the AI's callback.** `AXInit` registers `port_ax_step` with `AIRegisterDMACallback` and starts the DMA (`__AXOutInit`), so
  `movie_init` gets the callback it chains to; `AXQuit` stops the DMA. `port_ax_step` renders its frame into one of two 0x280-byte
  buffers (`__AXOutBuffer`, alternating) and programs it with `AIInitDMA`, then runs the driver's frame callback and the voice
  sync as before. Without a listener the buffer is silence (only the movie player reads it).
* **Sample order and byte order.** A buffer is 160 stereo frames of `s16` in host byte order, **right sample first, then left**. That is
  the console's order (the SDK's `THPAudioDecode` puts a record's first channel in the odd slots and its second in the even ones, and
  the movie's own mixer, `movie_mix_audio`, adds `src[0]` to `cur[0]`), and it is what Dolphin's dump shows once its writer has turned the
  pair around: the movie's first channel is the dump's left channel, and was verified sample for sample (below). The AX frame is written
  right first for the same reason, and `port_audio_ai_output` swaps each pair into the device's left-right order. No byte swap is
  needed anywhere: the AX buffer and THP's buffers are filled and read by host code (`THPAudioDecode` is Aurora's and writes host `s16`).
* **Master volume and mute** are applied in `port_audio_ai_output` (the last stage), so they cover the movie's sound as well; the AX
  frame itself is clipped to 16 bits but not scaled. At 100 percent every sample is untouched. (Before this task the gain was applied
  to the float mix, before the clip and the rounding; the two differ by at most one LSB, and only below 100 percent.)
* **`AIGetDMAStartAddr`.** The SDK returns the 32-bit physical address of the buffer, and `thp.c` adds `0x80000000` to get a pointer, which
  a host buffer address cannot survive. `thp.c` has a `#ifdef TARGET_PC` branch for the two lines (`port_AIGetDMAStartPtr`, the
  register's full host pointer); the stripped GameCube text is byte for byte the original (`strip_check.py`). `AIGetDMAStartAddr` itself
  still returns the low 30 bits for any other caller (there is none).
* **The movie's thread** (priority 9, entry `movie_thread_main`) is run by `sdk_os.c` on the main thread, to its next self-suspend, wherever the
  DVD pump runs (`dvd_host.c`): see `playability.md`, "Movies".
* The driver's shutdown (`sd_shutdown`) pumps `port_ai_tick` instead of bare AX frames while it waits for its voices to fade, so the
  AI interrupt (and a chained movie callback) is delivered the way the console delivers it.

### THP: verification (2026-10-09)

Done with the real opening movie and Dolphin's dump, from WAV dumps (`--audio-wav`) of the port and a reference decode written from the
THP and DSP-ADPCM formats (not from Aurora's code): `tools/thp_checks/thp_audio_ref.py` decodes the movie's audio record of every frame (ffmpeg's `thp`
demuxer gives the same frames for the picture).

| Check | Result |
|---|---|
| the idle title's dump (the movie starts about 4 s into the run, its first 8 s are silent), movie seconds 8 to 24, against the reference decode | correlation 1.00000, gain 1.0000, error 205 to 216 dB below the signal: **bit for bit** (the residual is float rounding of the comparison) |
| the same movie in **Dolphin's dump** (`reference/dolphin_audio/..._21-53-43_dspdump.wav`: the opening movie is in it twice, movie second 10 at 16.82 s and at 196.63 s of the dump; each starts silent for 8 s) against the reference decode | correlation 1.00000, gain 1.0000, error 77 to 95 dB below the signal for movie seconds 8 to 22 (Dolphin's clock is 32,028 Hz, so the comparison is per window after alignment): Dolphin plays the same samples, left and right |
| port against Dolphin directly, movie seconds 8 to 22 | correlation 1.00000, gain 1.0000, error 74 to 95 dB below the signal, both channels |
| movie seconds 24 to 30, where the title starts the jingle (`0x1001`, an AX stream) over the movie and the player mixes it (mode 1) | the port's output minus the reference decode equals the jingle of an AX-only run (`base_title.wav`): correlation 1.000000, gain 1.00000, **max difference 1 LSB**, both channels: the mix, the AX buffer one call behind (mode 1) and the clamp are right |
| the jingle alone after the movie's sound ends (movie seconds 30.5 to 36), port against Dolphin's first instance | correlation 0.9997 and 0.9991, gain 0.996 and 0.993, error 32 and 27 dB below the signal (the same quality as the earlier title jingle comparison); the jingle starts 1,171 samples (37 ms) apart in the two runs |
| `fka_trial.thp` (`--movie-file`), movie seconds 6 to 24 | the same: correlation 1.00000, gain 1.0000, 197 to 217 dB below the signal |
| the AX-only path before and after the AI model (the same scripted title run, the opening movie off, 2,400 frames = 80 s, the user's earlier build `baseline/` against this one, both `--audio-wav` dumps of the AX source; `fbko_tools/ab_audio.sh`, `ab_cmp.py`) | **bit for bit**: 0 differing samples in 2,559,680 (both channels), the new dump delayed by exactly 160 samples (one AX frame, 5 ms: the AX frame is now handed over as a buffer the AI plays one call later, as on the console). Nothing of the sound driver's audio changed except that delay |
| `--selftest` | 29 new checks: the loader's conversion of the file's own words, the player opened and run on the real movie through its thread and DVD callbacks (288 game ticks, 1,900 AI ticks), 21,378 samples of frames 262 to 281 equal an independent C decoder's, both channels, pause, stop, shutdown, and AX frames once per AI tick before and after |
| a paced run of the opening movie with SDL's disk driver (`SDL_AUDIODRIVER=disk`, no sound played) | 33.3 ms per frame throughout (the decode of a 640 x 480 frame costs 3 to 9 ms), no underrun; the one overrun is the disk driver's known 2 percent slow pacing |

**Not matched with Dolphin**: in Dolphin's first instance an extra sound of about -13 dBFS (RMS) is mixed in at movie seconds 22 to 27 that the
port's dump does not have (the residual of the dump minus the decode is quiet there until the jingle starts at 24.5 s); it is not the movie's
sound (that is exact to 74 dB or more up to second 22) and not analysed; it belongs to the sound driver's side. **Not compared with Dolphin**: the dimming effect that the title applies over the movie from movie frame 360 to 660 (`dbg_overlay_set`; the
frames there differ from a plain decode by design), the movie's start time relative to the title's own timeline (the port starts it at
game frame 125 of a run; nothing in the dump pins Dolphin's start), and anything on a real sound device (only SDL's disk driver was used).

### Driver shutdown (`sd_shutdown`)

The driver's shutdown cancels all sounds in three groups (each under `OSDisableInterrupts`), then spins until
`g_sd->voice[i].flags` are all clear; the fading voices are freed by the AX frame callback, which on the console fires from
the AX interrupt inside that loop. Here AX frames come from `VIWaitForRetrace`, so the loop would never end.
The decomp's definition is compiled under another name (`sd_shutdown=port_snd_driver_shutdown` for `decomp_sound`) and the port defines
`sd_shutdown` as a wrapper (`snd_host.cpp`); while it runs, enabling interrupts again (`OSRestoreInterrupts` / `OSEnableInterrupts` in
`sdk_os.c`, which is where the console takes a pending interrupt) delivers AX frames until no voice that the driver has told to
stop (`state & 1`, set with the fade) is left. The spin loop then finds every voice free. A voice that is still there after
4,000 frames is released by force with a message, so a driver state the port did not foresee ends the shutdown. No decomp
source changed. `--selftest` plays the jingle's two streams and a one-shot, shuts the driver down (12 AX frames), starts it
again the way a boot does (`snd_reset_state`, `snd_init`: a second `AXInit` and `sd_init`), waits until it is ready (42
frames) and plays a one-shot.

### Voice count

The status line prints the AX voices as `N running, M in the driver table, P parked, A acquired`. The silent run's growth of the
count of "voices" from 7 to 42 over 4,000 frames was the acquired count and is not a leak, in the port or in the driver:

* The driver never frees a voice back to the SDK (it never calls `AXFreeVoice`). When a sound ends it parks the voice
  (`sd_voice_free`: state 0 and `AXSetVoicePriority(vpb, 1)`).
* `AXAcquireVoice` takes a voice from the free stack first and steals only when there is none (`AXAlloc.c`, and the port's
  `snd_ax.cpp` does the same). So every new one-shot takes a fresh voice number until all 64 have been used once, then the
  oldest parked voice (lowest priority, oldest) is reused. The count rises by one per sound to 64 and stays there.
* Measured over the first battle run (13,000 game frames, 433 s of audio): acquired 64 from frame 4000 on, parked 56 to 64,
  running 0 to 8; the driver's own voice table (`g_sd->voice[]`, the real bookkeeping) holds 0 to 8 and returns to the sounds
  that are actually playing. The console does the same.

### `ARStartDMA` for the sound driver

Already right before this task: `include/dolphin/ar.h` turns `ARStartDMA` into `port_ARStartDMA(type, uintptr_t, aram,
len)` (`snd_host.cpp`), so the host pointer of `sd_init.cpp:225` is not truncated; the 0x640-byte silent block is
copied to ARAM at `aram_chunk` at init, and every one-shot parks on it (the dumps are silent there). The `PC:` comment at
that call is stale; it is a decomp comment and was left alone. `thp.c`'s `AIGetDMAStartAddr() + 0x80000000` is guarded under
`TARGET_PC` (THP section, above).

## What the driver does that you will hear

* **The title jingle** (`0x1001`) is a looping stream pair (two mono streams, one per channel: the left voice has mixer
  volumes L 0x7F00 / R 0x100, the right one the reverse) of about 31 s with a fade-out over the next 2 to 3 s. It starts when START
  is pressed during the logo animation (`title.c`); in the real game it also follows the opening movie (the title starts it at
  movie frame 741, about 24.7 s into the movie, and the player mixes it into the movie's sound), which the port plays now.
* The menu sounds (`0x9000` and friends) are one-shots of the common bank (0xBC): "decide" 2.06 s, the cursor tick 0.078 s.
* Battle music is a stream pair that starts at volume 0 and is faded in by the driver, one-shots come from the six
  monster banks (groups 1 to 6).
* **A click at the ring wrap of a streamed track (a quirk of the original driver, reproduced).** A stream plays out of a ring of two 256 KiB
  pieces in ARAM that the driver refills; the voice loops over the ring, and at each wrap the DSP restarts with the loop
  context of the PB. `sd_stream_loader_step` builds that context from three raw bytes of the data it has just read
  (`st->adpcm_loop.loop_yn2 = tail[0x1E]` ...: `lbz` then `sth`, matched code), not from decoded samples, and the first
  wrap uses the initial context (predictor 0, scale 0, history 0). The decoder therefore restarts from a wrong history and
  needs about 100 samples to recover: 98 samples (6 ms) of error, up to 6,300 LSB at the title jingle's first wrap (20.8 s
  after its start), against a continuous decode of the file. Dolphin's AX produces the same samples there (below), so the
  console has the same click; it is not a mixer bug and nothing in the port tries to hide it.
* **The console's sample rate is 32,028 Hz** (48.6 MHz / 1517), Dolphin's dump says so; the port runs the AX frame at exactly
  32,000 Hz and 200 frames per second of virtual time, so it plays 0.09 percent slow (1.5 cents) against a console; the
  driver's own timers count 5 ms per frame either way.

## Verification

Everything below is checked from internal WAV dumps (`--audio-wav` / `PORT_AUDIO_WAV`), never from a loopback or a system
recording, with an independent decoder and with Dolphin's own audio dump. The scripts are in `build/cw/worker_tools/audio/`
(gitignored, main checkout): `run_game.py` (launcher with the dump), `wavstat.py`, `adpcm_ref.py`, `cmp_exact.py`,
`cmp_stream.py`, `cmp_dolphin.py`, `identify2.py` and a small C decoder (`adpcm_ref.c`) for the searches. The reference
code was written from the DSP-ADPCM format and the AX documentation, not from the port's code; it reads the sound data from
the disc's `grp.pac` / `str.pac` and takes the driver's parameters (`PORT_TRACE_SND=1` prints every voice start: addresses,
ratio, volume, mixer volumes, control bits).

| Check | Result |
|---|---|
| `--selftest` | 236 checks, 0 failures (30 new: decoder, gains, loop context, de-pop, timing equivalence, the one-shot / loop / fade checks with the mixer on, battle banks, shutdown and restart) |
| ADPCM decoder against an independent frame-and-byte decoder, random frames, all 8 predictors, scales 0 to 8, 1,400 samples | equal sample for sample |
| timing path against audio path, 400 random voices | identical state frame by frame (about 200 voices end, 4,000 loop wraps) |
| the title "decide" sound (`grp.pac` bank 0xBC, sound 0) through the whole game (driver, AX, mixer, dump) against the reference with the same cubic and 16.16 arithmetic | 65,943 samples, max 1 LSB, 99.99 % equal |
| the title jingle, 31 s, ring wraps and refills included, against a continuous decode of `str.pac` | equal to 2 LSB for the first 20.8 s and from 20.82 s to 31.2 s; 98 samples differ at the wrap (the quirk above); from 31.2 s the driver's own fade-out |
| sound 0 of the six battle banks (groups 1 to 6) through the game's interface (`snd_set_group_bank`, `snd_play_in_group`) against the reference | 6 of 6: correlation 1.00000, gain 1.0000, max 1 LSB |
| **Dolphin** (2609, HLE AX, Null video backend, own user directory, `DumpAudio`) against the port, the title jingle, 32 s, sample aligned (both count 160 samples per AX frame) | correlation 0.9990 to 1.0000 in every 2 s window (0.99965 in the first 2 s), gain Dolphin / port 0.989 to 0.998 (about -0.05 dB), error 24 to 51 dB below the signal, left and right. The residual is the converter: Dolphin's polyphase filter against the port's cubic. At the ring wrap (20.8 s) the error is the same as elsewhere (29 to 35 dB below), so Dolphin makes the same click. |
| the first battle (`story_input.py --battle 12600`, 13,000 game frames, 433 s) | 228 voice starts: menu sounds, the hero-select, map and battle music (stream pairs that start at volume 0 and are faded in), the result fanfare; peak 0 dBFS with 5 clipped samples; deterministic (two runs give the same SHA-1 of the dump) |
| frame pacing (900 game frames, paced) | 30.33 s muted without a dump, 30.30 s through SDL's disk device, 30.32 s with a dump: unchanged |
| cost of the mixer (13,000 game frames unpaced, the first battle) | 40.71 s without, 41.22 s with a dump: 1 percent |
| soaks (unpaced, muted) | story mode with random input, 30,000 frames with the mixer running: no crash; idle title and battle demos, 150,000 frames: no crash. Parked voices rise to 64 and stay; the driver's voice table follows the sounds that play. |
| `pcbuild.py census` | nothing missing |

The Dolphin run was 330 s of the idle title (`F:/Emulation/Emulators/Dolphin/Dolphin.exe -u <scratch> -b -e <iso>`, `[Core]
GFXBackend = Null`, `[DSP] Backend = No Audio Output`, `DumpAudio = True`; the window was moved to the second monitor; no
user configuration touched). Without input the idle title plays: the opening movie (its audio is THP; the first instance is at about
7 to 41 s of the dump, the music and the jingle after it to about 73 s), the title with its jingle (it begins at 144.13 s of the dump),
the movie again (186 to 220 s) and so on. The 2026-10-08 comparison used the jingle, the long streamed sound that covers the volume
envelope, the pan (the left stream voice at L 0x7F00 / R 0x100 and the right one the reverse), the converter and the loop. The movie's
sound in the same dump is what the THP comparison above uses (`dspdump.wav` in the scratch directory, not committed).

Not compared with Dolphin: the one-shot sounds (nothing in the idle title plays them), the battle sounds (see below), the
fade-out (the game's own timing differs between a START press and the idle flow).

## The battle's own sounds: back for the decompiled effect modules

The battle demo (idle title) and the first battle play their music and the menu sounds but none of the hit and attack
sounds that Dolphin makes at every attack (bursts of about 2 s, every 6.7 s in the demo). Those sounds are triggered by
`battle_mon_cues` / `battle_skill_cues` (`battle.c`) when `effect_slot_status(b->fx_slot)` says that the animation of the effect module in the
slot has an event; `effect_slot_status` and `effect_slot_age` are in `effect_module.c`, which the port replaces by
`effect_module_host.c`, where every module is a stub that is finished at once: the condition is never true, the functions are
never reached, and no cue is played. The six battle banks are loaded (groups 1 to 6) and play when asked (selftest). This
needs no audio work; it came back with the effect modules (2026-10-10, `effects.md`): modules whose C is complete run in a battle, `effect_slot_status`
sees their event, and the cues play. The battle demo with `PORT_SEED=1` starts 29 sound voices with the effects on and 2 with `PORT_EFFECTS=stub`; the two
mixed dumps are identical in 122 of 143 seconds, and in the other 21 (the attacks) the stub run is silent. Attacks whose module is not complete yet are
still silent.

(2026-10-29: every attack has its module now, all 233 run their C.)

## Not verified

* A listening test (no one listened; the machine was in use by the user for another game and Discord during the runs, and all
  timing was judged from the dumps). The real playback device was used for one short run only (17 s, the title jingle): queue 47 ms,
  frequency ratio 1.0000, no underrun or overrun. The rate control against a device clock that drifts has only been seen against
  SDL's disk driver, which runs about 2 percent slow: the ratio went to its 1 percent limit, the queue grew, and an overrun
  dropped 250 ms once, as designed.
* PCM16 and PCM8 voices (the driver never starts them), the aux buses and the reverb (never fed), ITD, the surround bus beyond
  the -3 dB fold (the driver's `span` is under 0.4 percent).
* One-shot levels against Dolphin (above). The jingle matches to 0.05 dB and all voices share one gain law, so they should.
* The `0x8nbb` looping sounds and timed sequences (`0xFnnn`), stops and fades through `snd_fade`, pause and resume of the
  driver.
* The shutdown from the game's own soft reset: only `--selftest` calls it (the soft reset exits the process on PC).
* Windows only: SDL's WASAPI device was used; other platforms use the same SDL3 calls but were not run.
