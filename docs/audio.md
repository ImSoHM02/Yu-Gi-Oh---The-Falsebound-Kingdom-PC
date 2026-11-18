# Audio: the mixer behind the AX voices and the output to the device

The Konami sound driver (`decomp/src/sound`, decompiled, unchanged) has a mixer behind its AX voices and an SDL3 output. What the
console plays through the driver is mixed here: sound effects (one-shots), the streamed music (the title jingle, the story and battle
music), with volume, pan and fades; and the movie player's sound goes through a model of the console's audio interface (AI, "THP"
below). The logic side (voices, banks, streams, fades, the driver's state machines on the virtual clock) is `sound-host.md`. Not part
of it: reverb.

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
arithmetic only (below), so soaks cost nothing extra.

```
python tools/pcbuild.py ... build yugioh_fk
yugioh_fk.exe --disc <image> --input-script "150:START/3" --audio-wav title.wav          (title: START at frame 150 starts the jingle)
```

## Volume

Four settings (`port_settings.h`; the Audio tab of the settings menu is their UI, `settings-menu.md`): `audio.master` (0 to 100,
percent), `audio.music`, `audio.sfx` (the same), `audio.mute` (bool). They apply live, are saved in `yugioh_fk.ini`, and a flag or
`PORT_AUDIO_MASTER` and friends can force them for a run. The default is 100, 100, 100 and off, and at the defaults every sample
is bit for bit the unscaled mix. A fifth, `audio.menu_sounds` (on), lets the settings menu play the game's own interface sounds through
`snd_play` at the sound-effect volume, only where they cut no voice of the game (`settings-menu.md`); with the menu closed nothing changes.

* **Master and mute** multiply the whole output in `port_audio_ai_output` (`audio_out.cpp`), the last stage (the AX mix and the movie's
  sound are both in it), so a WAV dump shows them (the dump is the output, not the raw mix). Mute is a master gain of 0 (the game's
  sound keeps running underneath). The gain is linear in amplitude (50 percent is half the amplitude, -6 dB), the same law as the
  driver's own volumes; it scales the 16-bit samples.
* **The music / sound-effect split is the sound driver's own classification of its voices.** Every voice in the driver's table
  (`SndVoice::flags`, `decomp/include/sound/driver_state.h`) carries `SND_VF_STREAM_MASK` (0x180000: a streamed sound from `str.pac`: the
  title jingle, the map and battle music, the fanfares) or `SND_VF_GROUP_MASK` (0x600000: a one-shot of a group bank from
  `grp.pac`: menu sounds, attacks, hits, monster cries). `port_snd_voice_kinds` (`snd_host.cpp`) maps the driver's voice table to the AX
  voice indices; `port_ax_step` (`snd_ax.cpp`) renders a voice whose kind has a gain other than 1.0 into scratch buffers and adds
  them scaled, so voices at gain 1.0 take the exact same float additions as without the setting. A voice remembers its last kind for the
  de-pop tail after the driver has let go of it. A voice the driver does not list (not expected) is left at gain 1. The driver's
  own master volumes (`volume_a/b/c`, which the game's sound options and fades change) are separate and untouched.
* Streamed voices that are not music (if `str.pac` holds spoken lines or jingles, they count as music) are the one place the
  split can differ from a listener's idea of it; nothing in the bank headers says more than "stream".

To check the split: WAV dumps (`PORT_TURBO=1`, the title with START at frame 150 for the jingle and A at 480 and 560 for the "decide"
sound) with `audio.sfx=0` and with `audio.music=0` must add up to the default dump to within 1 LSB (every voice is in exactly one
class); `audio.master=50` halves every sample; `audio.mute` gives silence. No device is needed.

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

### THP (the movie player's audio): the AI model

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

The port models the AI the way the console works (`snd_ai.cpp`), and `thp.c` runs unchanged on top of it:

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
  pair around: the movie's first channel is the dump's left channel (sample for sample, below). The AX frame is written
  right first for the same reason, and `port_audio_ai_output` swaps each pair into the device's left-right order. No byte swap is
  needed anywhere: the AX buffer and THP's buffers are filled and read by host code (`THPAudioDecode` is Aurora's and writes host `s16`).
* **Master volume and mute** are applied in `port_audio_ai_output` (the last stage), so they cover the movie's sound as well; the AX
  frame itself is clipped to 16 bits but not scaled. At 100 percent every sample is untouched.
* **`AIGetDMAStartAddr`.** The SDK returns the 32-bit physical address of the buffer, and `thp.c` adds `0x80000000` to get a pointer, which
  a host buffer address cannot survive. `thp.c` has a `#ifdef TARGET_PC` branch for the two lines (`port_AIGetDMAStartPtr`, the
  register's full host pointer); the stripped GameCube text is byte for byte the original (`strip_check.py`). `AIGetDMAStartAddr` itself
  still returns the low 30 bits for any other caller (there is none).
* **The movie's thread** (priority 9, entry `movie_thread_main`) is run by `sdk_os.c` on the main thread, to its next self-suspend, wherever the
  DVD pump runs (`dvd_host.c`): see `playability.md`, "Movies".
* The driver's shutdown (`sd_shutdown`) pumps `port_ai_tick` instead of bare AX frames while it waits for its voices to fade, so the
  AI interrupt (and a chained movie callback) is delivered the way the console delivers it.

### THP: verification

Checked from WAV dumps (`--audio-wav`) against a reference decode written from the THP and DSP-ADPCM formats (not from Aurora's code)
and against Dolphin's audio dump of the idle title:

* The movie's sound (movie seconds 8 to 22 of the opening movie, and `fka_trial.thp`) is the reference decode **bit for bit**, and
  Dolphin plays the same samples, left and right (Dolphin's clock is 32,028 Hz, so that comparison is per window after alignment).
* Where the title starts the jingle over the movie and the player mixes it (mode 1), the output minus the decode equals the jingle of an
  AX-only run to 1 LSB: the mix, the AX buffer one call behind and the clamp are right.
* The AX path through the AI model is the plain AX output delayed by exactly one AX frame (160 samples, 5 ms), as on the console.
* `--selftest` opens and runs the player on the real movie through its thread and DVD callbacks and compares decoded frames with an
  independent C decoder, both channels, with pause, stop and shutdown.

**Not matched with Dolphin**: in Dolphin's dump an extra sound of about -13 dBFS (RMS) is mixed in at movie seconds 22 to 27 that the
port's dump does not have; it is not the movie's sound (that is exact up to second 22) and belongs to the sound driver's side; not
analysed. **Not compared with Dolphin**: the dimming the title applies over the movie from movie frame 360 to 660 (`dbg_overlay_set`), the
movie's start time relative to the title's own timeline, and anything on a real sound device.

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

The status line prints the AX voices as `N running, M in the driver table, P parked, A acquired`. The acquired count rises to 64 and
stays there; that is not a leak, in the port or in the driver:

* The driver never frees a voice back to the SDK (it never calls `AXFreeVoice`). When a sound ends it parks the voice
  (`sd_voice_free`: state 0 and `AXSetVoicePriority(vpb, 1)`).
* `AXAcquireVoice` takes a voice from the free stack first and steals only when there is none (`AXAlloc.c`, and the port's
  `snd_ax.cpp` does the same). So every new one-shot takes a fresh voice number until all 64 have been used once, then the
  oldest parked voice (lowest priority, oldest) is reused. The count rises by one per sound to 64 and stays there.
* The driver's own voice table (`g_sd->voice[]`, the real bookkeeping) holds only the sounds that are actually playing (up to about
  8 in a battle). The console does the same.

### `ARStartDMA` for the sound driver

`include/dolphin/ar.h` turns `ARStartDMA` into `port_ARStartDMA(type, uintptr_t, aram,
len)` (`snd_host.cpp`), so the host pointer of `sd_init.cpp:225` is not truncated; the 0x640-byte silent block is
copied to ARAM at `aram_chunk` at init, and every one-shot parks on it (the dumps are silent there). `thp.c`'s `AIGetDMAStartAddr() + 0x80000000` is guarded under
`TARGET_PC` (THP section, above).

## What the driver does that you will hear

* **The title jingle** (`0x1001`) is a looping stream pair (two mono streams, one per channel: the left voice has mixer
  volumes L 0x7F00 / R 0x100, the right one the reverse) of about 31 s with a fade-out over the next 2 to 3 s. It starts when START
  is pressed during the logo animation (`title.c`); in the real game it also follows the opening movie (the title starts it at
  movie frame 741, about 24.7 s into the movie, and the player mixes it into the movie's sound).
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

The mixer is checked from internal WAV dumps (`--audio-wav` / `PORT_AUDIO_WAV`), never from a loopback or a system recording, against
an independent decoder written from the DSP-ADPCM format and the AX documentation (not from the port's code; it reads the sound data from
the disc's `grp.pac` / `str.pac` and takes the driver's parameters from `PORT_TRACE_SND=1`, which prints every voice start: addresses,
ratio, volume, mixer volumes, control bits) and against Dolphin's own audio dump (`DumpAudio`, HLE AX):

* `--selftest`: the decoder against an independent frame-and-byte decoder (all 8 predictors), the timing path against the audio path
  (identical voice state frame by frame), gains, the loop context, de-pop, one-shots, loops and fades with the mixer on, the battle
  banks, shutdown and restart.
* Through the whole game (driver, AX, mixer, dump): the title "decide" sound (`grp.pac` bank 0xBC, sound 0) and sound 0 of each of the
  six battle banks match the reference to 1 LSB; the title jingle matches a continuous decode of `str.pac` to 2 LSB apart from the
  ring wrap (the quirk above).
* Against Dolphin, the title jingle (32 s, sample aligned): correlation 0.999 or better, gain within 0.05 dB, left and right; the
  residual is the converter (Dolphin's polyphase filter against the port's cubic). At the ring wrap the error is no larger than
  elsewhere, so Dolphin makes the same click.
* The output is deterministic (two runs give the same dump), the mixer costs about 1 percent of an unpaced run, and pacing is the
  same with and without a dump.

Not compared with Dolphin: the one-shot sounds (nothing in the idle title plays them), the battle sounds, the fade-out (the game's own
timing differs between a START press and the idle flow).

## The battle's own sounds

The hit and attack sounds of a battle are triggered by `battle_mon_cues` / `battle_skill_cues` (`battle.c`) when
`effect_slot_status(b->fx_slot)` says that the animation of the effect module in the slot has an event, so they play only when the
effect modules run (`effects.md`). With `PORT_EFFECTS=stub` every module finishes at once (`effect_module_host.c`), the condition is
never true, and battles have their music and menu sounds but no hit or attack sounds.

## Not verified

* A listening test: timing is judged from the dumps. Rate control against a device clock that drifts has been seen only against SDL's
  disk driver (which runs about 2 percent slow: the ratio goes to its 1 percent limit, the queue grows, and an overrun drops 250 ms
  once, as designed).
* PCM16 and PCM8 voices (the driver never starts them), the aux buses and the reverb (never fed), ITD, the surround bus beyond
  the -3 dB fold (the driver's `span` is under 0.4 percent).
* One-shot levels against Dolphin. The jingle matches to 0.05 dB and all voices share one gain law, so they should.
* The `0x8nbb` looping sounds and timed sequences (`0xFnnn`), stops and fades through `snd_fade`, pause and resume of the
  driver.
* The shutdown from the game's own soft reset: only `--selftest` calls it (the soft reset exits the process on PC).
