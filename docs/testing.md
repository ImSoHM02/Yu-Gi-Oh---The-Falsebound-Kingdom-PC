# Test runs

How to run the game for tests: the self test, the options of scripted and diagnostic runs, the trace switches, and how automated
runs of the game and the toolkit start their windows. Tests of single features are described with them (versus in
`versus-online.md`, the flight recorder in `flight-recorder.md`, the scripted player in `input.md` and `playability.md`).

The scripts that drive such runs (the story, card, cheat, menu, mouse, mod and versus flows, the loopback and
frame-generation tests, the tool unit tests) are in `tools/checks/`; each prints its usage with `--help`. The controller they share
(`tools/autoplay.py`, `story_*.py`) stays in `tools/`.

## Building and running

Build as in the README ("Building"); the program is `<build dir>/yugioh_fk.exe` (`yugioh_fk` on Linux), and
`python tools/pcbuild.py --build-dir <build dir> build yugioh_fk` builds only the game. A run needs the user's own disc image:

```
<build dir>/yugioh_fk.exe --disc <iso> [options]      (or set YUGIOH_DISC)
```

`yugioh_fk.exe` is a windowed program (GUI subsystem, `src/win_console.c`): starting it opens no console window. Log output goes to
the pipe or file the parent passes (scripts capture it, exit codes unchanged), or to the terminal it was started from; started from
Explorer it has none. `--help` lists every option.

## The self test

```
yugioh_fk --selftest --windowed --mute --data-dir <scratch dir> --disc <iso>
```

After `game_init` the self test runs its checks through the game's own entry points (`src/port_selftest*.c`: the host DVD loader, the
effect modules, the prim handles, the TPL, model archive and game file conversions, the input and display layers, the settings menu,
the host audio, mods, new monsters, missions, arenas and stages, versus, the flight recorder and more), prints one
`[selftest] PASS: ...` or `[selftest] FAIL: ...` line per check and `[selftest] N failure(s)` at the end, and exits (status 0 when all
pass). Every build must report 0 failures. It runs unpaced, never sends sound to the device, turns the Developer tab on for its own
checks and leaves the settings file alone.

- `PORT_SELFTEST_MANIFEST_DISC=1` adds the manifest's disc line (two whole-disc reads, about 18 s).
- `--selftest-versus` is the versus determinism soak (an AI-against-AI best of 3, unpaced and muted; exit status 1 when it fails;
  `versus-online.md`).

## Options for scripted and diagnostic runs

| Option | Meaning |
|---|---|
| `--frames N`, `--seconds S` | stop after N game frames / S seconds in the frame loop (exit code 0) |
| `--log-every N` | status line every N frames: scene, retrace count, ms per frame, fade, sound, DVD queue (default 60) |
| `--shot-dir D --shot f1,f2` | PNG screenshots of the window at those game frames (Windows; `PrintWindow` asks the compositor for the window's own content, so windows in front do not show; the window must not be minimized: use `--offscreen`, below) |
| `--window-pos X,Y` or `PORT_WINDOW_POS=X,Y` | place the window at desktop coordinates X,Y (the flag wins over the variable; without either the system places it) |
| `--window WxH`, `--fullscreen`, `--windowed`, `--aspect 4:3\|wide\|stretch`, `--hud-anchor edges\|center`, `--set key=value`, `--settings <file>`, `--settings-script "FRAME:key=value,..."` | display and window settings, any key of the settings store, and a test hook that changes settings at game frames (`display.md`) |
| `--data-dir D`, `--card-dir D`, `--cache-dir D` | where the run keeps its files (below, "Where a test run's files go"); every test run uses a scratch folder so that it never touches a real save |
| `--input-script S` | scripted pad input injected below `PADRead`, for example `"400:START,470:DOWN/3"` (`input.md`) |
| `--autoplay` | the state line out, the pad line in: the controller of `tools/autoplay.py` and the story tools (`input.md`) |
| `--menu-script "FRAME:op,..."` | test hook for the settings menu: open it, pick a tab, press keys, start a rebind, take its screenshot at game frames (`settings-menu.md`) |
| `--movie-file <disc path>` or `none` (`PORT_MOVIE_FILE`) | the title's opening movie from another disc file, or none (`playability.md`) |
| `--set graphics.fps=...`, `--set graphics.interpolation=<on\|off>` | frame rate above the game's 30 Hz ticks, interpolated frames on or off (`frame-rate.md`) |
| `--mute`, `--audio-wav <path>` | no audio device (`PORT_AUDIO=0`); write the mixed sound of the driver to a WAV file (`PORT_AUDIO_WAV=<path>`); both in `audio.md` |
| `--effects c\|stub`, `PORT_EFFECTS`, `PORT_EFFECT_STUB=b032,z061`, `PORT_TRACE_EFFECTS=1\|2`, `PORT_FX_GALLERY=<dir>` | the decompiled effect modules or the stub, single modules back to the stub, a trace of every module load and effect start, and the gallery that runs every module in a battle and takes shots (`effects.md`) |
| `--debug-clear` | diagnostic: set HSD's copy-clear colour to blue through the game's own setter (`game_set_clear_color`) |
| `--skip-prim-flush` | diagnostic: draw no prims at all (the pass is still reset) |
| `--skip-text` | diagnostic: skip the fade text (`fade_screen_text`) |
| `--debug-prims` | diagnostic: four test rectangles through the game's own prim functions, direct and queued (`prim-handles.md`) |
| `--debug-models` | diagnostic: loads every model of `MONSTER.MRG` in turn into slot 0x10 (one per `PORT_DEBUG_MODELS_PERIOD` frames, default 20) and submits its draw in the 3D pass (`port_debug_models.c`) |

Typical runs (screenshots are written to `--shot-dir`):

```
yugioh_fk.exe --disc <iso> --frames 150 --shot-dir <dir> --shot 20,100                              the fade text
yugioh_fk.exe --disc <iso> --frames 420 --shot-dir <dir> --shot 220,400                             the title logo, PUSH START
yugioh_fk.exe --disc <iso> --frames 560 --input-script "400:START" --shot-dir <dir> --shot 500      the NEW GAME / LOAD GAME menu
```

## Trace switches

The `PORT_TRACE_*` switches can also be flipped while the game runs from the menu's Developer tab (`settings-menu.md`, "Developer").

- `PORT_TRACE_DVD=1` prints every loader request and every path the disc does not have. `PORT_TRACE_FRAME=1` announces the phases of
  the first frame (for failures that kill the process without a stack).
- `PORT_TRACE_SND=1` (or `2`) prints the sound driver's reads, ARAM transfers and voice events (`sound-host.md`; every voice start with
  its addresses, ratio and volumes: `audio.md`).
- `PORT_TRACE_EVT=1` (`port_loop.c`) traces the event script player (script id, position, window texts) and, in the story hub and the
  map scene, the mission script interpreters: one `[script]` line whenever the command the context points at, the context's mode or
  the map scene's mode or phase changes (command index, kind, opcode, first three argument words in host order, map mode and phase).
- `PORT_TRACE_MAP=<n>` prints, every n game frames in the map scene, the flags, base, position, target and velocity of every unit that
  exists.
- `PORT_TRACE_MODEL=1` prints every archive conversion (`model-archives.md`); `PORT_TRACE_PRIM=1` describes every prim, drains
  Aurora's command stream after it and prints the call stack of non-rectangle prims; `PORT_GX_SYNC=1` drains the stream after each
  phase of the frame and names the phase. The last two find the writer of a stream that Aurora's worker thread aborts on. The final
  summary line of every run prints the model, `GXSetArray`, display list and prim counters.
- `PORT_TURBO=1` (`sdk_vi.c`) turns the 30 Hz pacing off: `VIWaitForRetrace` delivers its retrace at once instead of sleeping to the
  virtual clock. The game and the audio count retraces, not host time, so an unpaced run is the same run frame for frame (same scene
  changes, same draw call counts) at 500 to 1000 game frames per second instead of 30; it makes scripted runs of tens of thousands of
  frames practical. Not for playing: nothing limits the speed to the display.

A crash, an `abort()` (Aurora's fatal log messages end there), a CRT invalid-parameter error or a stack-cookie failure (`/GS`, a
function wrote past a local) prints the reason and a symbolised stack (`crash_handler.c`, uses the PDB next to the exe;
`crash-reports.md`).

## Minimized test windows

Test runs start with the window minimized, so nothing appears on screen and nothing takes the focus:

```
PORT_WINDOW_POS=2080,100 SDL_WINDOW_ACTIVATE_WHEN_SHOWN=0 SDL_WINDOW_ACTIVATE_WHEN_RAISED=0 PORT_WINDOW_MINIMIZED=1 yugioh_fk --windowed --mute ...
```

| Mode | Game, toolkit | What still works |
|---|---|---|
| minimized | `--minimized` or `PORT_WINDOW_MINIMIZED=1` | everything except window screenshots: the frames are drawn and presented at the window's size, the self tests, versus, replays and the flight recorder (its pictures come from the GPU) |
| beyond the desktop | `--offscreen` or `PORT_WINDOW_MINIMIZED=offscreen` | everything, also window screenshots (`--shot`, the script `shot` op, the versus `shots =` hook, `PORT_VS_VIEW_SHOTS`, the toolkit's `--screenshot`); the pictures are the same bytes as on screen |

- Use `--offscreen` whenever the run takes window screenshots. A minimized window has no picture to capture: the screenshots use
  `PrintWindow` and the compositor keeps nothing of a minimized window, so each one fails (`screenshot ...: failed`).
- The flag wins over the variable. The variable reaches the processes a run starts itself (the versus lobby's second process, a
  replay's playback), which keep the mode.
- Give a position (`PORT_WINDOW_POS`, `--window-pos`, `window.x`/`window.y`) and a windowed start. The window is then made beyond the
  right edge of the desktop, so the second Aurora shows it before the port can act is not seen. Without a position the minimized
  mode shows the window for that second where the system places it, and the off-screen mode does nothing. A minimized window's restored place is the requested position (restore it from the taskbar to look at it); an
  off-screen one stays out of sight (Win+Shift+Left or Right brings it onto a monitor).
- Minimizing uses `SW_SHOWMINNOACTIVE`, never `SDL_MinimizeWindow`: on Windows that sends `SW_MINIMIZE`, which activates the next
  window in the Z order (one of the user's own).
- A start state in `STARTUPINFO` (`Start-Process -WindowStyle Minimized`, `STARTF_USESHOWWINDOW` + `SW_SHOWMINNOACTIVE`) is not enough on
  its own: SDL shows the window with `SW_SHOWNA`, which Windows does not replace, so the window opened normally and was minimized
  only by a later call, seconds in, or not at all (MINWIN, 2026-11-04).
- Code: `src/port_test_window.c`, called by `port_display.c` and the toolkit's `tk_main.cpp`.

`tools/checks/vs_online_test.py` starts both programs minimized, or beyond the desktop with `--shots`; `--window-mode
minimized|offscreen|normal` overrides it.

## Where a test run's files go

The game is portable by default (`disc.md`, "Where the port's own files go"): a run of a build folder writes `yugioh_fk.ini`, `user/`
(the memory card), `cache/`, `crash/` and `replays/` into that build folder, never into the per-user folder. To keep a run's files
apart, give it its own folder with `--data-dir <scratch>` (the whole layout there), or move single parts with `--card-dir`,
`--cache-dir` (`PORT_CACHE_DIR`), `--settings`, `--mods-dir` and `PORT_CRASH_DIR`. `--print-paths` (with the same options) shows where a
run would write, without creating anything. The test tools (`vs_online_test.py`, `vs_replay_test.py`, `framegen_stall_test.py`,
`make_pipeline_seed.py`) give each side `PORT_DATA_DIR`. Tests of the read-only fallback use `PORT_USER_DIR=<scratch>` in place of the per-user
folder, which since 2026-11-18 also takes Aurora's own files.
