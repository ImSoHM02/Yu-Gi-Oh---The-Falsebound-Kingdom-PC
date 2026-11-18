# Host audio, driver side: the sound driver runs on the main thread

State (2026-10-08): the Konami sound driver (`decomp/src/sound`, decompiled, unchanged) runs its own state machines on the
main thread. The game's sound interface (`sound_if.c`, matched, unchanged) becomes ready by itself, the title's jingle wait
ends by itself and sound effects play for the time their samples last. This document is the part of an audio backend that
the driver's logic needs: the AX voice emulation, the completion queue, the byte order of the driver's files. The mixer
behind the voices and the output to the device (SDL3, WAV dump) were added after it and are in `audio.md`; the voices'
timing model described here is still what runs when nothing listens (muted and unpaced runs). `--assume-sound-ready` and
`--assume-sound-done` are gone. Input is in `input.md`.

## What the driver needs from the SDK, and what the port does

| Driver use | Console | Port |
|---|---|---|
| AX frame callback (`AXRegisterCallback`, `sd_ax_callback`) | AI DMA interrupt every 5 ms (160 samples at 32 kHz), calls it | `port_ax_step()` (`snd_ax.cpp`), 200 per second of virtual time, on the main thread |
| Voices: `AXAcquireVoice`, `AXSetVoice*`, and direct reads and writes of `AXVPB::pb` and `sync` | the DSP plays them; `__AXSyncPBs` copies parameters down and the DSP's position, volume and state back | voice emulation with the DSP-side state kept per voice (below) |
| File reads: `DVDReadAsyncPrio` + callback | DVD interrupt | read on the main thread at once, callback queued, delivered by the next AX frame (`snd_host.cpp`) |
| ARAM: `ARStartDMA`, `ARQPostRequest` + callback | DMA, DSP interrupt | copy at once into Aurora's ARAM buffer (`ARGetStorageAddress()`, `mem2Size` = 16 MiB from `pc_main.c`), ARQ callback queued like the DVD ones |
| Big-endian pack, bank and stream headers | read as big-endian words | converted in place right after the read (below) |
| Reverb (`AXFXReverbStd*`), AI | DSP | stubs in `audio_stubs.c` (no callback is ever made without a mixer) |

### Threading

Everything runs on the main thread. Aurora completes its own `DVDReadAsyncPrio` on a worker thread, and before this
task the driver's header-read callbacks ran there (they only set flags, which is why `loaded` already worked); a
bank load, which moves state between callbacks and the frame callback, could not have. The driver units are compiled
with `DVDReadAsyncPrio` renamed to `port_snd_DVDReadAsyncPrio` (`CMakeLists.txt`, `target_compile_definitions`
on `decomp_sound`), which reads with `DVDReadPrio` (blocking on the worker, as the game's own loader in
`dvd_host.c` does) and queues the callback. `OSDisableInterrupts` and friends stay plain flags (`sdk_os.c`): the
driver's critical sections are mutually exclusive with the AX frame by construction, because both only run on the
main thread and the frame runs at one fixed point of the loop.

### Time

`VIWaitForRetrace` calls `port_audio_retrace()` before it sleeps for the rest of the 1/60 s retrace period. Each
retrace owes 200/60 AX frames (an accumulator: 3, 3, 4, 3, 3, 4, ...), so a 30 Hz game frame runs 6 or 7 and three
frames run exactly 20. The work runs in time that would be idle anyway; a slow frame delays the virtual clock as it
does for the game (`sdk_vi.c`). A paused window stops the audio clock too (the loop does not advance). The AX steps
are driven by the virtual retrace and not by the host clock so that `--frames N` runs are deterministic.

One AX frame (`port_ax_step`, in the order of `AXOut.c`): the emulated DSP advances every running voice; queued
DVD and ARQ completions are delivered; the driver's frame callback runs (it steps the bank loader `sd_bank_loader_step`
and the stream machine `sd_stream_loader_step`, ages voices, runs the fades); then `__AXSyncPBs`: a voice with pending sync
flags has them copied to its DSP side, a voice without gets the DSP's state, volume and current address copied back
into its `AXVPB` (as `__AXServiceVPB` does, so a pending write is never overwritten).

### Completions are never inside the call that queued them

The driver sets its next phase after it has started a read or a transfer (`DVDReadAsyncPrio(...); st->f10 = 0x14;`)
and its callback checks that phase (`sd_stream_arq_cb` waits for `f10 == 0x136`). Aurora's own `ARQPostRequest` calls the
callback before returning, which makes the stream machine wait forever; running the callbacks from the next AX frame
restores the console's order (a callback is an interrupt: it runs after the code that queued it has returned). The
data is already in place when the callback runs, so the driver sees what it would see after the DMA.

### Voices (`snd_ax.cpp`)

* A pool of 64 `AXVPB` (the decomp's `dolphin/ax.h` layout), priorities and stealing as in the SDK's `AXAlloc.c`:
  a free voice first, else the oldest voice of the lowest priority below the requested one (its callback is called).
  The driver never frees a voice; it sets state 0 and priority 1, which makes it the first to be stolen.
* The setters keep the SDK's sync flags (`COPYSTATE`, `COPYVOL`, `SWAPVOL` for `AXSetVoiceVeDelta`, `COPYLOOP`,
  `COPYLOOPADDR`, `COPYENDADDR`, `COPYADPCMLOOP`, `COPYAXPBMIX`|`COPYMXRCTRL` with the SDK's mixer-control bits). The
  driver also writes `pb` fields directly and sets `sync` itself (`0x16121E` for a new voice, `|= 4` for a state
  change, `|= 0x80000` for a new ratio).
* Per voice the DSP side holds state, loop flag, format, loop, end and current address, the sample-rate ratio
  (16.16, `ratioHi:ratioLo`), the fractional position and the volume with its per-sample delta. A running voice
  advances by `ratio * 160` source samples per frame. ADPCM addresses are nibbles (a frame of 14 samples occupies 16
  nibbles, the first two are the header), so the position is moved by whole frames. At the end address a looping
  voice continues at the loop address; a voice with the loop flag off stops (`pb.state = 0`) and sits on its loop
  address, which the driver points at its silent block (`aram_chunk * 2 + 2`): that is how `sd_ax_callback` notices that
  a one-shot is over (`currentAddress == aram_chunk * 2 + 2`) and frees it. Streams read their progress from the same
  address (`s->pos`, and `pos < pos_prev` is the wrap that makes the driver refill the ring).
* The volume ramp (`AXSetVoiceVeDelta(-0x18)` is how the driver fades a voice out) is `delta * 160` per frame; the driver
  frees the voice when `currentVolume < 0x780`.
* This timing model is `snd::advance_timing()` (`snd_mix.cpp`); a voice "plays" for exactly the length of its samples. When
  something listens, `snd::render()` moves the voice the same way and also decodes the ADPCM from ARAM, resamples, applies
  the envelope and the mixer volumes and adds the result to the frame (`audio.md`). The aux buses, ITD, FIR and the DSP's
  cycle budget do not exist.

Timing check: the title's "decide" sound (`0x9000`, 90,876 samples at 44.1 kHz) ends 2.06 s after it starts, 412
AX frames; the selftest has a 28,000-sample voice end after 175 frames (0.875 s).

### The state header on x64 (generated, no decomp edit)

The driver's state object (`SndState`, `decomp/include/sound/driver_state.h`) is laid out for 32-bit pointers, and the matched
code addresses it two ways: by member (`g_sd->voice[i]`) and by raw stride (`SND_VIEW`, `SND_HI_VIEW`, and
`(char*)g_sd + i * 0x40` in `sd_voice_alloc`). On x64, `AXVPB* vpb` made `SndVoice` 0x48 bytes instead of 0x40, so the two
ways found different records (voice `i` of one is not voice `i` of the other). `tools/gen_pc_sources.py` (the same
mechanism that patches `math.c` and `debug.c`; each rule fails the build when its anchor is missing) writes a host copy
of the header into the build directory that

* replaces `AXVPB* vpb` with `SndVpbRef` (`include/port_snd_vpb.h`), a 32-bit handle (index + 1 into the voice
  pool; null handles dereference to a zeroed stand-in, as a read near address 0 was harmless on the console), so
  `SndVoice` is 0x40 bytes again and the voice table keeps offset `0x30640` and stride `0x40`;
* takes the padding of the stride views from `offsetof(SndState, member)`. The members behind the four `DVDFileInfo`, the
  two `ARQRequest` and the `AXFX_REVERBSTD` members (`req`, `event`, `greq`, `seq_slot`, ...) move on the host because
  those hold pointers; the views follow them. By name every access was right already.

`snd_host.cpp` checks the resulting sizes and offsets with `static_assert`. `sd_init` clears only `0x32A28` bytes of
the (larger) host object when it initialises; the tail holds the reverb state, the random seed, the sequence slots and is
only non-zero after a run that shut the driver down and started it again (not exercised).

### Byte order

The pack headers (`grp.pac`, 0x300 bytes, offsets of the banks; `str.pac`, 0x160 bytes, offsets of the streams), the
0x6020-byte bank headers (size of the sample data, number of sounds, 256 sound entries with sample rate, addresses,
ADPCM coefficients, priority, volume, pan) and the 0xE0-byte stream headers (flags at +8, two sound entries) are
big-endian on the disc and read as host integers by the driver. Each is converted once, in place, in the read hook right
before its callback runs. The same buffer receives sample data, so the bank and stream headers are told apart by the
phase of the driver's own state machine at the time of the call (bank loader `bank_load_step == 1`, stream machine
`stream[ev_stream].load_step == 0xA`), the pack headers by file and destination. Sample data (ADPCM bytes) stays as it is: a
mixer reads it from ARAM as the DSP would. `PORT_TRACE_SND=1` names every converted read.

The cue tables of the game's interface layer (`SndIfState::cues`, loaded from `sd_intr/SECTL.MRG` through the game's
loader) are the same kind of file image, with bit-fields: `dvd_host.c` rebuilds them through `SndCue`'s own fields after
the read (clang-cl allocates bit-fields from the low end, GameCube compilers from the high end, so a byte swap alone is
wrong).

### One quirk of the matched driver code

`sd_event_post` queues an event with `s->f3C = (s->f3C + 1) % s->f30` and a stream's `f30` (its number of ARAM pieces)
is only set when its header is parsed, after the first ("start") event. On the PowerPC that is a division by zero that
does not trap and that the parse overwrites; on x64 it traps. `AXInit` (which `sd_init` calls after clearing the
state) seeds `stream[i].f30 = 1` through `port_snd_on_ax_init()`. Since 2026-10-15 the decomp also writes the driver's divisions whose divisor
can be zero as `GAME_DIV`/`GAME_MOD`/`GAME_DIVU`/`GAME_MODU` (`decomp/include/game/gdiv.h`, which give the console's result under `TARGET_PC`; sites in
`decomp/docs/game-engine.md` 7.1, "Division sites"), so this seed is no longer the only protection; the random range `sd_rand_range(lo, lo - 1)` is the
other driver site that can see a zero divisor (`port_selftest_snd.cpp`, `test_random_range`).

## Verification

`yugioh_fk.exe --disc <image> --selftest` (`port_selftest_snd.cpp`, 35 checks): a one-shot voice ends after its samples
last (175 AX frames for 28,000 samples at 32 kHz) and parks on its loop address; the ratio scales time; a looping voice
wraps at the expected rate; the `-0x18` fade-out and `AXSetVoiceState(0)` behave; 64 voices, no voice at equal priority,
stealing order; a driver read and an ARQ request are queued, finished by the next AX frame, once; ARAM copies; the bank
and stream header conversions; and the driver through the game's own interface: the common bank loads and the interface is
`ready` after 41 AX frames (0.21 s of virtual time), group 7 loads, the title's jingle (`0x103D`) is ready after 14 more,
starting it (`0x1001`) runs its two stream voices and they are still running two seconds later; and the 1,728 cues of
`SECTL.MRG` (read by the game's own loader) decode into plausible types and sounds.

`PORT_TRACE_SND=1` prints the driver's reads, ARAM transfers, voice acquisition, voice starts (with their length) and
ends; `PORT_TRACE_SND=2` adds a state dump of the streams and voices every 100 AX frames. The status line shows the AX
frame count, acquired and running voices, the driver's reads and the slowest one.

## Not verified / next
(2026-10-29: the battle's hit and attack sounds play since the effect modules run their C, all 233 of them; `audio.md`, "The battle's own
sounds". The first item below is of its date.)


* Run in the game (the first battle, the title, the hero select and the map): the common bank, the title jingle, the menu
  sounds, the story's and the battle's music (a stream pair that starts at volume 0, and the four-voice map music), the
  result fanfare. Run in `--selftest`: sound 0 of each battle bank (groups 1 to 6), a shutdown with sounds playing and a
  second `sd_init`. Not exercised: the `0x8nbb` looping sounds, the timed sequences (`0xFnnn`), stops and fades through
  `snd_fade`, pause and resume (`AXRegisterCallback(0)` and back), and the battle's hit sounds (they come from the effect
  and hit animations, which the stubbed effect modules do not run: the battle demo is silent).
* `sd_shutdown` (driver shutdown, called from `sys_init.c`) busy-waited for fading voices to be freed by AX frames. Fixed:
  the port wraps it and delivers the frames its wait needs (`audio.md`, "Driver shutdown").
* Reads block the main thread for as long as the disc layer takes: up to 256 KiB per read, slowest 1.0 ms over the title
  boot (the status line prints it; warm disk cache, an ISO on a local disk). A cold or network disc could stall a frame; a
  worker thread that hands completions back at the next AX frame is the remedy and the completion queue already fits it.
* Disc errors and a missing disc (`DVDGetCommandBlockStatus` states) are not simulated.
* The movie player's audio is done (2026-10-09): `AXInit` registers the AX frame as the AI's DMA callback, the movie player chains to it
  and mixes into the frame (`audio.md`, "THP"; `port_ax_step` is now the AI interrupt's callback and runs once per AI tick).
