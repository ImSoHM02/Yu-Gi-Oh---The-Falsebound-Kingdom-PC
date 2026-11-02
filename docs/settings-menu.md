# Settings menu (Dear ImGui overlay, 2026-10-09)

An in-game menu in the style of the Harbour Masters ports (Ship of Harkinian and friends): a menu bar across the top and a
settings window with tabs, drawn with Dear ImGui over the running game. **F1 shows and hides it** (rebindable); holding the
gamepad's Back (Select) button for one second does the same. The game keeps running behind it. Every option is a setting of the
central store (`port_settings.h`, `display.md` "Settings"), applied live by the module that owns it and saved in `yugioh_fk.ini`.

Code: `src/port_menu.cpp` (frame integration, theme, widgets, Graphics / Audio / Enhancements / Help),
`port_menu_controls.cpp` (Controls, the rebinding capture and the fast-forward key and button), `port_menu_cheats.cpp` (Cheats and the `cheat=` script ops), `port_menu_mods.cpp` (Mods), `port_menu_dev.cpp` (Developer, overlay, screenshot),
`port_menu_internal.hpp` (shared pieces and the "how to add an option" notes), `port_menu.h` (the C API the rest of the port
calls); `port_debug.c/.h` (the trace switches), `port_card.c/.h` (the memory card folder), `port_input.c` (bindings),
`port_selftest_menu.c`. The menu is its own static library (`port_menu`, C++20, no decomp prelude or header shims); no Aurora
patch and no decomp edit.

## What each menu does

| Menu / tab | What is there | State |
|---|---|---|
| **Settings > Graphics** | aspect ratio (4:3 / wide / stretch), HUD in widescreen (edges / center), fullscreen (borderless; Alt+Enter and F11 too), window size (presets from 640x480 to 2560x1440 and an exact width x height applied with Enter), remember window size and position; internal resolution (window, 1x to 4x of 640x480), scaling filter (bilinear / area), VSync (always on in fullscreen and with the frame rate `display`), anti-aliasing (off / 2x / 4x / 8x MSAA, needs a restart); graphics API (auto / D3D12 / Vulkan / D3D11, needs a restart; display.md, "Graphics API"); show shader preparation (the "Preparing shaders N / M" message, pipeline-seed.md "The shader message"); the size of this menu (60 to 250 percent of the automatic size); a line with the window, the render size and the backend | all live except MSAA and the graphics API; all checked (the graphics API by its flag, 2026-10-21) |
| **Settings > Audio** | master volume, mute, music volume, sound-effect volume | live; split by the driver's own voice flags (`audio.md`, "Volume") |
| **Settings > Controls** | the menu key; pause the pad while the menu is open; open the menu from the gamepad; **Fast forward (hold)**: the speed (2x to 8x), the key (default the backtick; Tab is the Z button) and an optional gamepad button, both click-to-capture, and whether to show the indicator (`fast-forward.md`); a table of every GameCube input (A B X Y Z L R START, D-pad, main stick and C-stick directions) with its keyboard / mouse binding and its gamepad binding, click one and press the key, button or stick movement to rebind (Esc cancels, right-click clears); main and C-stick deadzones, and a second pair for GameCube controllers (an adapter, or the Switch Online one; default 0.15, the console's; a line says which pair the connected pad uses); reset to defaults | live; saved |
| **Enhancements** | frame rate (30, 60, 90, 120, 144, 165, 240, display, unlimited; the game's logic stays at 30 ticks per second and the frames in between are interpolated: `frame-rate.md`), interpolation on or off, a line with the frames per second being shown; battle effects (`effects.mode`: the decompiled effect modules or the stub, `effects.md`); a paragraph about fast forward (its settings are in Controls) | frame rate live |
| **Cheats** | the master switch "Enable cheats" (this run only, off at every start, nothing on the tab is saved in the settings file); gold (set, add, maximum); monster levels (all owned monsters, the teams' monsters, or one from a list with names, levels and stats); marshal levels (all unlocked, or one); invincible (the player's monsters never lose hit points) and one-hit wins (the first hit defeats an enemy monster) for battles; counters of what they did; the tab says that gold and levels are written into the game and saved with it. Details, the hook and the verification in `cheats.md` | live (the actions run when the button is pressed) |
| **Mods** | the mods of the mods folder in load order: a checkbox (enable), up and down arrows (order), the number of whole files and records, a count of refused files; the selected mod's `mod.ini` text (name, version, author, description) and its refusals and warnings (a file over its game buffer, a record over its room, a path that leaves the mod's folder); the conflicts between mods; **Open mods folder** (the system's file manager), **Rescan**, **Apply now**, **Reset load order**; a line with what is loaded this run. Order and enabled state are saved at once (`mods.order`, `mods.disabled`); **Apply now** installs them for files the game opens from then on (models and pictures already in memory stay until their scene is loaded again; a restart applies everything). Details in `mods.md` | live (apply now); mods folder read at start |
| **Versus** (2026-11-02, lane OV4, `versus-online.md`) | online versus. In the normal game: your name, the input delay (Auto or 1-8 ticks) and **Start online versus** (the program restarts into a session process, `--versus-lobby`). In the session process the tab is the whole lobby and opens by itself on every screen between battles: **Host** (port, Try UPnP, Start hosting; then this PC's addresses and the join code, with Try UPnP the router's answer and its internet address first) or **Join** (address, join code, Connect); the game check (OV3's panel when the games differ); the rules (the host edits them, the guest reads them and presses Accept or Leave); the team (marshal, three monsters, levels, cards; Lock in, "Opponent: locked in"); between rounds the same panel for whoever the rules let change; the end screen (the rounds, Rematch, Change rules for the host, Leave). Over the game, outside the menu: "Waiting for <name>..." during a lockstep wait, "<name> is choosing..." while the other player's command menu is hidden, the guest's "You are the top side" at the battle intro; after 30 s of waiting "<name> is not responding" with **Keep waiting** and **Claim the win** (OV4W: a small window over the stall frame, mouse, keyboard and gamepad) | live; settings `versus.name`, `versus.port`, `versus.delay`, `versus.address`, `versus.upnp` |
| **Developer** (only with `--developer`, 2026-10-29) | frame-rate overlay toggle, frame statistics (frames per second, frame time, the frame's own work time, worst of the last 120, Aurora's draw calls and pipelines), Take screenshot, Save settings now, where the settings file / screenshots / memory card are, the `PORT_TRACE_*` switches (below), "trace the next frame" buttons for GX3D and the HUD prims, and the switches that need a restart | live |
| **Help** | version (`git describe` at build time); **Game disc** (2026-10-29, `disc.md`): the disc image in use, where it came from (command line, environment, `disc.path`, picked at this start), whether its `main.dol` is the retail one or edited, **Change disc...** (a file dialog; the pick's header is checked and it is saved as `disc.path` for the next start) and **Verify disc** (the whole image against the retail disc in the background, a progress bar, a warning only); **Files**: portable or per-user, the settings file, the mods folder, the saves (memory card slot A) and the folder crash reports go to (text only, `crash-reports.md`); the keys (the flight recorder key only with `--developer`); a credits line (decompilation, Aurora, Dear ImGui, the Melee decompilation's HSD source; `CREDITS.md`) | |

The menu bar has Settings (Graphics, Audio, Controls, Save settings now), Enhancements, Cheats (the master switch and the page), Mods (says how many mods are loaded), Versus (the page), Developer
(overlay, Take screenshot; only with `--developer`) and Help; each opens or focuses the matching tab of the window. The window can be moved, resized and closed with its
X (the bar stays). A frame-rate overlay (`dev.overlay`) stays up when the menu is closed.

Options that a command-line flag or a `PORT_*` variable forces for the run are **greyed out** with a tooltip that says which one
(the saved value is not changed and the file is never written with the forced value). Hovering a label or widget shows the help
text of the setting; right-click offers "Reset to default"; a setting that is only read at start shows "restart to apply" once it
differs from the value the game started with.

## How it is built into the frame

Aurora owns the ImGui context. `aurora_initialize` creates it and calls `AuroraConfig.imGuiInitCallback` (the port's
`imgui_init`: font, theme, `IniFilename = NULL`, navigation flags); `aurora_begin_frame` runs `ImGui::NewFrame`; `aurora_end_frame`
freezes the draw data and renders it on the swapchain after the present blit of the game's picture. The port calls
`port_menu_frame_draw` between the game's last draw call and `aurora_end_frame` (`port_loop.c`), plus `port_menu_frame_begin` /
`port_menu_frame_end` around the frame for the timing. With a frame rate above 30 (`frame-rate.md`) the loop does not make the frame itself:
the frame generation layer presents the tick several times, and each presented frame gets its own `port_menu_frame_begin` / `_draw` / `_end`
(so the menu, its toasts and the overlay run at the presented rate and stay responsive). Consequences:

* the menu is drawn at the window's resolution on top of the finished picture, never through the game's GX state, the widescreen
  projection hook or the HUD deferral (`display.md`); the picture does not change when it opens. Checked: the title's STORY /
  CHALLENGE screen (HUD anchored) at 16:9 wide and at 4:3 is pixel-identical when the menu was never opened and when it was opened and
  closed again; with the menu open every pixel outside the bar and the window is identical too (`tools/menu_checks.py hud`);
* nothing in the menu allocates game memory or runs game code; with the menu closed and no overlay `port_menu_frame_draw`
  returns at once (it still pumps the script, the gamepad shortcut and the settings autosave);
* the font is Segoe UI from the system when it exists (else ImGui's default), built at the size for the window at start; the size
  of everything follows the window's height (900 px = 1.0, clamped to 0.85 to 2.5) times `menu.scale`, through the style and
  `FontGlobalScale`, so a resized window or fullscreen rescales it at the next frame. High-DPI displays were not tried.

### Input

* **Toggle**: `port_menu_handle_event` (called from the event pump, like Alt+Enter) reacts to the key in `menu.toggle_key`
  (default `F1`), unless a rebind is waiting or ImGui has a text field. The raw event is used, so it works whatever ImGui consumes.
* **The pad is paused while the menu is open** (`menu.block_input`, default on): `port_input_set_blocked` calls Aurora's
  `PADBlockInput`, which disables the PAD layer and drops held buttons, so the game sees no keyboard or gamepad input and nothing a
  scripted run injects. With the setting off the menu opens but the game keeps its pad. Closing re-enables it (nothing that was
  held is replayed).
* **ImGui's own capture**: Aurora registers an input layer for ImGui above the game's. While ImGui wants the keyboard or text
  input (`io.WantCaptureKeyboard` / `WantTextInput`: a field being typed in, a slider being edited, a keyboard-navigated widget) or the
  mouse (`WantCaptureMouse`: the pointer is over a menu window), the events do not reach the PAD layer at all, so Enter in the exact
  window-size field is not START and a mouse button bound in Controls is not pressed by a click on the menu. Aurora's router
  cancels what the game layer was holding when the capture starts.
* **Mouse, keyboard and gamepad in the menu**: the mouse works as in any ImGui program. Keyboard navigation (arrows, Enter or Space,
  Esc) and gamepad navigation (D-pad, A, B) are on (`NavEnableKeyboard | NavEnableGamepad`); they only take the keyboard while a
  menu window has the focus, so a closed menu leaves every key to the game.
* **Gamepad shortcut**: hold Back for one second (`menu.gamepad_open`, polled through SDL's gamepad state each frame, so it
  also works while the pad is paused). It toggles; a continued hold does not repeat; release and hold again toggles again.
* **Rebinding capture**: Aurora's `binding::capture_next` (a layer above every other, priority INT32_MAX): the next key, mouse
  button, gamepad button or axis pull goes to the rebind and to nobody else. A wrong kind of input for the cell waits on; Esc
  cancels; ten seconds without input cancels. The result is applied by `port_input_assign` (a swap when another input held it).

## Settings added with the menu

| Key | Meaning | Default | Applied by |
|---|---|---|---|
| `menu.toggle_key` | SDL key name that shows and hides the menu | `F1` | `port_menu.cpp` |
| `menu.scale` | multiplier of the automatic menu size, 0.6 to 2.5 | 1.0 | `port_menu.cpp` |
| `menu.block_input` | pause the game's pad while the menu is open | on | `port_input_set_blocked` |
| `menu.gamepad_open` | hold Back for a second to toggle the menu | on | `port_menu.cpp` |
| `dev.overlay` | frame-rate overlay | off | `port_menu_dev.cpp` |
| `dev.route_view` | draws the enemy routes of mods over the map (`PORT_ROUTE_VIEW=1` too; `enemy-routes.md` "The debug view") | off | `port_menu_dev.cpp`, `port_enemy_routes.c` |
| `dev.screenshot_dir` | folder for Take screenshot (empty: `screenshots` next to the exe); the flight recorder's `flight/` folder goes here too | empty | `port_menu_dev.cpp` |
| `dev.debug_menu_boot` | start in the original game's debug menu (scene -1) instead of the title (`debug-menu.md`; `--debug-menu`, `PORT_DEBUG_MENU=1`); restart only. The Developer tab's "The original debug menu" section also opens and leaves it while playing | off | `port_debug_menu.c` |
| `dev.flight_enabled`, `dev.flight_seconds`, `dev.flight_scale`, `dev.flight_key` | the flight recorder (`flight-recorder.md`): on or off, seconds kept (1 to 20), size of a recorded frame (full / half / quarter), the save key | off / 3 / half / F10 | `port_flight.cpp` (the Developer tab's Flight recorder section, `port_menu_flight.cpp`) |
| `graphics.resolution`, `graphics.filter`, `graphics.vsync`, `graphics.msaa` | `display.md` | | `port_display.c` |
| `graphics.shader_message` | the "Preparing shaders N / M" message with a progress bar in the bottom right corner while shaders compile for longer than half a second (`pipeline-seed.md`, "The shader message"); off in scripted runs, `PORT_SHADER_MSG=1` / `0` / `demo` overrides that | on | `port_shadermsg.c` (drawn by `port_menu.cpp`, the Graphics tab's Rendering section) |
| `graphics.fps`, `graphics.interpolation` | `frame-rate.md` | 30 / on | `port_framegen.c` (the menu's Enhancements tab) |
| `ff.speed`, `ff.key`, `ff.pad`, `ff.indicator` | hold-to-fast-forward (`fast-forward.md`): ticks per shown frame while held, the key (an SDL key name), the gamepad button (an SDL button name), the indicator | 4 / `` ` `` / none / on | `port_fastfwd.c` (the Controls tab's "Fast forward (hold)" section) |
| `effects.mode` | `effects.md` | c | `effect_module_host.c` (the Enhancements tab; applies to the next module load) |
| `audio.master`, `audio.music`, `audio.sfx`, `audio.mute` | `audio.md`, "Volume" | 100 / 100 / 100 / off | `audio_out.cpp`, `snd_ax.cpp` |
| `input.key.<slot>`, `input.pad.<slot>`, `input.deadzone`, `input.deadzone_c`, `input.deadzone_gc`, `input.deadzone_gc_c` | `input.md`, "Bindings as settings" | the default layout; deadzones 0.2441, GameCube controllers 0.15 | `port_input.c` |
| `input.card_jumps` | the card menu jumps in the monster grid: Page Up / Page Down, Home / End, typing a number, Z with the main stick (`input.md`, "Card menu jumps"); the Help tab lists the keys while it is on | on | `port_cardjump.c` (drawn by `port_menu.cpp`; the Controls tab's "Card menu jumps" section) |
| `mouse.enabled`, `mouse.cursor`, `mouse.left`, `mouse.right`, `mouse.middle`, `mouse.x1`, `mouse.x2`, `mouse.hover_select`, `mouse.edge_pan`, `mouse.edge_pan_speed`, `mouse.wheel_zoom`, `mouse.zoom_step`, `mouse.drag_rotate`, `mouse.rotate_speed`, `mouse.battle_camera` | `mouse.md` | off (experimental), show, a, b, y, x, start, on, on, 1, on, 40, on, 1, on | `port_mouse.cpp` (the Controls tab's "Mouse (experimental)" section; `--mouse` / `PORT_MOUSE=1` and `--no-mouse` / `PORT_MOUSE=0` for `mouse.enabled`) |
| `card.dir` | memory card folder (below) | empty | `port_card.c` |
| `disc.path` | the disc image used when neither `--disc` nor `YUGIOH_DISC` names one; written by the start-up dialog and **Change disc...**; read at start (`disc.md`) | empty | `port_disc.c` |
| `mods.enabled`, `mods.dir`, `mods.order`, `mods.disabled` | the mod loader (`mods.md`); `mods.dir` is read at start | on / empty / empty / empty | `port_mods.c` (the Mods tab) |

A string setting can now hold 1023 characters (it was 255; `mods.order` lists every mod's folder name, and the settings file's line buffer grew with it).
The store's capacity went from 96 to 192 entries. `PortSettingDef` has a trailing `flags` field (`PORT_SETTING_RESTART`; an
omitted initialiser is 0, so every existing definition is unchanged).

### Persistence

A change made in the menu goes through the store's setters (source "user") and is written to `yugioh_fk.ini` in three places:
about 0.7 s after the last change while the menu is open (so a crash does not lose it), when the menu closes, and at exit
(`port_display_shutdown`, unchanged). Flags and `PORT_*` variables never reach the file. `--selftest` no longer writes the settings
file at exit (its own test settings had been landing in it).

## How to add an option

1. Register the setting in the module that applies it: a `PortSettingDef` (key `group.name`, kind, label, default, range or enum
   names, one line of help, `PORT_SETTING_RESTART` if it is read once at start), defined from a `*_define_settings()` that
   `pc_main.c` calls before the file is read.
2. Show it: in the tab function (`draw_graphics_tab` and friends) call `menu::setting_bool("key")`, `setting_enum`, `setting_int`
   (a slider; the format argument is the display, for example `"%d%%"`) or `setting_float`. The widget takes label and help from the
   definition and does the greying, the tooltip, the reset on right click and the restart marker. A row that is not a plain
   setting (a button, a table) starts with `menu::row_label("text")` to line up with the others.
3. Apply it where it belongs: read it when `port_settings_generation()` changes (that is what the display, audio and input modules
   do each frame). The menu never applies a value itself.
4. A new tab: add it to `menu::Tab`, `kTabNames`, `kTabIds` and the switch in `draw_panel`.

## Controls tab

The tab has four parts since 2026-10-11: the menu key, a **Mouse** section (fifteen `mouse.*` settings since stage 3: on or off, which pad button each mouse button presses (left,
right, middle and the two side buttons), whether menus follow the pointer, edge scrolling and its speed, wheel zoom and its step, the middle-drag camera turn and its speed, the
battle camera on the wheel and the middle drag, and the system pointer's visibility; `mouse.md`), the
binding table and the gamepad deadzones. "Reset controls to defaults" resets the mouse settings too (`port_mouse_reset_defaults`). The tab's keyboard cells already accepted
a mouse button (Aurora's `capture_next`), saved as `Mouse1` to `Mouse5` and shown as "Mouse 1" (left), "Mouse 2" (middle), "Mouse 3" (right), "Mouse 4" and "Mouse 5" (the side buttons); a button bound there is the PAD
layer's and the mouse section's own mapping for that button steps aside. The menu has the mouse first: a click on it never reaches the game (the router's ImGui layer is
above the mouse layer; `mouse.md`, "Design"; `--selftest` forces `WantCaptureMouse` through `port_menu_test_force_capture_mouse` and checks that clicks, wheel and moves stop).
`PORT_TRACE_MOUSE` is in the Developer tab's list of trace switches.

See `input.md`, "Bindings as settings", for the setting format and how it reaches Aurora. In the table, a keyboard cell shows the
key's name (`Space`, `Left Shift`, `Mouse 1`), a gamepad cell the controller type's default in dim text with "(default)" or the
override in plain words ("Left bumper", "Left stick up"). While a rebind waits the cell is highlighted ("press a key..."). Taking a
key that another input has swaps the two and says so in a toast. The menu key's own cell warns when the key is also bound in the
game. "Reset controls to defaults" asks first.

## Developer tab

**Only with `--developer`** (release blocker R13, 2026-10-29): without the flag the tab and the menu bar's Developer menu are not
drawn, `--menu-script tab=developer` only logs "[menu] the Developer tab needs --developer", and the developer hotkeys do nothing
(the flight recorder's save key; the recorder itself still records when `dev.flight_enabled` is set). Every `dev.*` value in the
settings file keeps its effect (the overlay, the recorder, the debug-menu boot): only the controls are hidden. The Cheats tab is
unchanged (off by default), as are the `PORT_*` test hooks, `--autoplay`, the effect gallery and the `--menu-script` ops `shot` and
`debugmenu=`. `--selftest` turns developer mode on, and `menu_checks.py shots` passes `--developer`.

* **Frame statistics**: the menu times each presented frame (`port_menu_frame_begin` / `_end`; at 30 Hz that is one per game tick, above 30 one per
  presented frame): frames per second over the
  last 30 frames, the period between frame starts (it includes the pacing sleep: about 33 ms paced, much less unpaced), the frame's
  own work (`aurora_begin_frame` to the end of `aurora_end_frame`) and the worst work time of the last 120 frames, with a graph in the
  overlay. The overlay sits at the top right, below the bar when the menu is open.
* **Flight recorder** (`port_menu_flight.cpp`, `flight-recorder.md`): a checkbox ("Flight recorder": keeps the last N seconds of every presented frame in memory, **off by default**), seconds to keep, size of a recorded frame, the
  save key (F10), the state and what the ring holds (frames, seconds, memory, drops, cost), **Save now** and **Clear**, and the result of the last save with its folder. The key is also on the Help tab.
* **Take screenshot** (also `--menu-script shot`): the menu, the overlay and the toasts step aside for four frames so they are not in the picture, then the
  window's client area is written as a PNG into `dev.screenshot_dir` (default `screenshots` next to the exe) as
  `yugioh_fk_YYYYMMDD_HHMMSS.png` (`port_screenshot_png`, the same PrintWindow capture as `--shot`: Windows only, the window must not
  be minimised), and a toast names the file. Screenshots are game content; the folder is not in the repository.
* **Trace switches** (`port_debug.h`): `PORT_TRACE_DVD`, `_MODEL`, `_PRIM`, `_DISPLAY`, `_HUD_FLUSH`, `_BIGPRIMS`, `_EVT`, `_UI`,
  `_BATTLE`, `_MAP=<n>`, `_SND=<n>`, `_MODS` (every read a mod serves), `PORT_DEFER_HUD` and `PORT_GX_SYNC`. Each starts as its environment variable says and can be
  changed while the game runs; the sites read it with `port_debug(PORT_DBG_xxx)` (a plain array read, a few lines changed in each
  of `asset_host.c`, `dvd_host.c`, `gxstate_host.c`, `model_host.c`, `port_display.c`, `port_display_gx.c`, `port_loop.c`,
  `snd_host.cpp`). They are **not saved** (a trace left on in the file would flood a later run). Two buttons trace just the next
  game frame for `PORT_TRACE_GX3D` and `PORT_TRACE_HUD`. Switches read once at start (`PORT_TURBO`, `PORT_AUDIO`, `PORT_AUDIO_WAV`,
  `PORT_AUDIO_RATE_CONTROL`, `PORT_GX3D_NOLIGHT`, `PORT_GX3D_NOFOG`, `PORT_SKIP_DEPTH_COPY`, `PORT_SEED`, `PORT_TRACE_FRAME`, `PORT_WINDOW_POS`) are listed under "Needs a
  restart" with their current value.

## Memory card isolation

Test runs used to share Aurora's memory card (`%APPDATA%\Yu-Gi-Oh! The Falsebound Kingdom\USA\Card A`), the player's own save.
`--card-dir <dir>` (or `PORT_CARD_DIR`, or `card.dir` in the settings) moves it: the folder is created if missing and becomes
**`AuroraConfig.userPath`**, so the card ends up in `<dir>/USA/Card A` and Aurora's other per-user files (`imgui.ini` and the
controller mapping files) go there too. `port_card.c`; the effective path is printed at start (`[card] slot A: ...`) and shown in the
Developer tab. Aurora's `CARDSetBasePath` would have been the card-only call, but it builds its path from `aurora::g_gameName`, a
4-byte array that `aurora_dvd_open` fills without a terminator and that `get_card_region` reads with `strlen`: on this build it
silently fell back to the default location (found by running it), so it is not used. Aurora's caches (`dawn_cache.db`,
`pipeline_cache.db`) stay in the default folder unless the test hook `PORT_CACHE_DIR=<dir>` moves them (2026-10-29, `port_card.c`: a run with an empty shader cache that leaves the player's own alone). Default: empty (Aurora's own location).

## Test hooks

`--menu-script "FRAME:op[=arg],..."` drives the menu at game frames (`FRAME` as in `--shot`):

| Op | |
|---|---|
| `open`, `close`, `toggle` | show or hide the menu |
| `tab=graphics\|audio\|controls\|enhancements\|mods\|versus\|developer\|help` | open the menu on that tab |
| `panel=0\|1` | hide or show the settings window (the bar stays) |
| `key=<SDL key name>[:up\|:down]` | a synthetic key press, released two frames later (or only one of the two); with the menu open and `NavEnableKeyboard` the arrows and Enter drive the widgets |
| `capture=<slot>:kb\|pad` | start a rebind (`a`, `start`, `dpad_up`, `lstick_left`, ... or `menu` for the menu key); the next key (or gamepad input) completes it |
| `disc=change\|verify` | the Help tab's **Change disc...** and **Verify disc** (the dialog's answer comes from `PORT_DISC_DIALOG`, `disc.md`) |
| `cancel`, `toast=<text>`, `shot` | cancel a rebind, show a toast, take a screenshot as the menu item does |
| `vpad=attach\|detach\|down:<button>\|up:<button>` | a virtual SDL gamepad (SDL button names such as `back`, `a`, `dpdown`) |
| `cheat=<op>` | the Cheats tab without the mouse: `on`, `off`, `invincible:0\|1`, `onehit:0\|1`, `gold_set:N`, `gold_add:N`, `monsters:all\|teams:LEVEL`, `monster:ID:LEVEL`, `marshals:all:LEVEL`, `marshal:SLOT:LEVEL` (the same ops are `--autoplay`'s `CHEAT <op>` line; `cheats.md`) |
| `versus=start` | the Versus tab's **Start online versus**: the program ends and starts again as an online versus session process (`versus-online.md`) |
| `vscheck=<case>` | the Developer tab's online versus game check (`multiplayer-plan.md`, section 4, "Manifest"): builds this game's check and shows the panel against simulated case 0-10 (0 the same game, 1 battle effects, 2 a missing mod, 3 an extra mod, 4 a mod version, 5 mod order, 6 disc, 7 program build, 8 system, 9 cheats, 10 release) |

There is **no scripted mouse for the menu**. (The game's own mouse input has one since 2026-10-11: `--input-script` items `MX MY M1 M2 M3 MW` and the `--autoplay` lines `MOUSE`, `MBTN`, `WHEEL`
inject events into Aurora's router from a synthetic mouse source; they drive the mouse layer of the game, `mouse.md`, but ImGui still takes its pointer from the real mouse, so they
cannot click the menu.) ImGui's SDL backend asks SDL which window the real mouse is over (`SDL_GetMouseFocus`) to decide
which window ImGui's pointer is in, and takes the pointer position from the real mouse (`SDL_GetGlobalMouseState`) at every
frame while no button is down, so pushed pointer events are discarded. Moving the real pointer onto a test window would take it
from the person using the machine, so widgets are driven with the keyboard navigation instead (the same widget code runs).
`--settings-script` (`display.md`) sets settings at frames as a menu would. The unit-level checks are in `--selftest`
(`port_selftest_menu.c`).

## Verification

* `--selftest`: 353 checks, 0 failures (72 are new): the settings round trip through the file (audio, graphics, deadzone, menu
  key, key and pad bindings, enum written by name, floats), a forced value kept out of the file, the restart flag, the volume gains,
  bindings applied to the PAD layer by real SDL key events (rebind, swap, mouse button, clear, save, reset to defaults), the
  rebinding capture (the press does not reach the game; Esc; the wrong kind of input; the menu key), an open menu and a focused
  text field keeping Space and Enter from the game, the toggle key (repeat ignored, rebound), the gamepad shortcut's timer, the
  script parser, the diagnostic switches, and a virtual gamepad for the gamepad paths (`input.md`).
* Screenshots of every tab over the title, the first map's HUD and the battle demo (`PORT_SEED=1`), at 4:3 (1280x960) and 16:9
  wide (1600x900), one contact sheet per tab (`tools/menu_checks.py shots`; the sheets of the 2026-10-09 run are in
  `%LOCALAPPDATA%/Temp/ps/fbkn_shots/matrix/sheet_<tab>.png`: game content, not in the repository).
* `tools/menu_checks.py audio` and `hud` repeat the volume and the pixel-identity checks below against a build without the
  menu (`--baseline-exe`).
* The graphics options (`graphics.*`) were run live (`--settings-script`, 1x then back to window then VSync on, in one run) and from
  the command line: 1x, 3x, 4x and the area filter change the picture, 2x at a 1280x960 window is identical to the native
  render (it is that size), MSAA 4x and 8x change the edges, VSync on runs, and 1x also at 16:9 wide; none crashes.
* Volume: dumps of the title audio (`audio.md`, "Volume").
* A 14,000-frame story run that opens and closes the menu every 11 frames (tabs cycled, keyboard navigation inside), and a
  38,500-frame story run with 30,000 frames of random pad input and the menu closed: see the report.

## Added with the Cheats tab and fast forward (2026-10-13)

`--selftest` went from 854 to 1,018 checks, 0 failures (1,020 with a copy of the user's settings file): 66 for fast forward (`port_selftest_fastfwd.c`) and 98 for the cheats (`port_selftest_cheats.c`), among them the `cheat=` script ops and the new tab names. The tab was looked at in screenshots over the map scene (Cheats off, on and after the actions, the Controls tab's fast-forward section, the Enhancements paragraph and the indicator; `%LOCALAPPDATA%/Temp/ps/fbkcheat_review/`, game content). Not verified by a person: clicks on the tab's buttons and sliders, the click on the key and button cells (the capture itself is tested: `capture=ff:kb|pad` in `--menu-script`, and the self test presses a key and a virtual gamepad button).

## Not verified

* A real mouse in the menu (hover, click, drag, scroll): ImGui's SDL3 backend and Aurora's input layers are used unmodified, but no
  script can drive them (above) and nobody used a mouse on it.
* A real gamepad: its own mapping for its type, rumble, hot-plugging while the menu is open. Everything gamepad-related was run
  with an SDL virtual gamepad (`SDL_AttachVirtualJoystick`, a standard-layout device): the PAD layer and the settings' overrides,
  the rebind capture, the deadzone and the Back shortcut in `--selftest`, and in a paced run of the real frame loop (`vpad=` ops)
  holding Back for a second opened the menu, three D-pad presses moved ImGui's navigation cursor down to the "Exact size" field,
  and holding Back again closed it.
* High-DPI displays (the layout follows the window height in SDL window units); fonts other than Segoe UI and platforms other than
  Windows (the screenshot item needs Windows; the rest is cross-platform code that was only built here).
* Fullscreen on the primary monitor (only the second monitor was used).
* The Help tab's **Change disc...** with a real file dialog (every run answered it through `PORT_DISC_DIALOG`; owner check C10 in
  `release-checklist.md`).
* MSAA 2x had no effect I could tell from the title's own run-to-run animation noise (about 20,000 pixels differ between two
  identical runs; 4x changed 44,000 and 8x 49,000, at the edges), VSync's effect on tearing, and the internal resolution in every
  scene (the title, at 4:3 and at 16:9, was compared; 3x and 4x also differ from native, as they should).
* Alt+Enter while the menu is open: ImGui's keyboard navigation may focus the menu bar when Alt is released.
* The Developer tab's PrintWindow screenshot while the window is covered by another (the compositor draws it anyway) or minimised
  (it fails and says so).
