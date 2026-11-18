# Settings menu (Dear ImGui overlay, 2026-10-09)

An in-game menu in the style of the Harbour Masters ports (Ship of Harkinian and friends): since 2026-11-03 (lane SIDEMENU) a
full-height panel docked at the left over the running game, with a sidebar of categories (see "Layout" below), drawn with Dear
ImGui. **F1 shows and hides it** (rebindable); holding the
gamepad's Back (Select) button for one second does the same. The game keeps running behind it. Every option is a setting of the
central store (`port_settings.h`, `display.md` "Settings"), applied live by the module that owns it and saved in `yugioh_fk.ini`.

Code: `src/port_menu.cpp` (frame integration, the widgets over the settings store, Graphics / Audio / Enhancements / Help),
`port_menu_theme.cpp` (palette, fonts, style, the components: cards, rows, switches, sliders, select boxes, icons),
`port_menu_shell.cpp` (the panel: sidebar, search, footer, navigation, the slide),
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

There is no menu bar any more (2026-11-03): what it held is in the categories (the Cheats master switch in Cheats, Take screenshot
and Save settings now in Developer, the number of loaded mods in Mods), its frame rate and "F1 closes this menu" are in the
panel's footer. A frame-rate overlay (`dev.overlay`) stays up when the menu is closed.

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
  closed again; with the menu open every pixel outside the bar and the window is identical too (`tools/checks/menu_checks.py hud`);
* nothing in the menu allocates game memory or runs game code; with the menu closed and no overlay `port_menu_frame_draw`
  returns at once (it still pumps the script, the gamepad shortcut and the settings autosave);
* the font is the menu's own (see "Font" below), the same on every platform; the size of everything follows the window's height
  (900 px = 1.0, clamped to 0.85 to 2.5) times `menu.scale`, through the style, and the font atlas is rebuilt at that exact pixel
  size once the size has settled, so a resized window or fullscreen rescales it at the next frame and is crisp a moment later.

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

## Layout (2026-11-03, lane SIDEMENU)

The direction (the "category standard" of the modern native ports' menus: 2 Ship 2 Harkinian, Dusklight) was chosen by the owner
through the impeccable design process; its contract is in the main checkout's untracked `.impeccable/surfaces/src-port-menu-cpp.md`.

* **The panel** is one ImGui window (`##settings_menu`) docked at the left, full height: 620 x 900 px at scale 1 (43% of a 1440 x 900
  window). All sizes are in design pixels times `ui_scale()`, so the panel keeps its proportions at 4:3 and in very wide windows. The
  game stays visible: the panel is never wider than 62% of the window, and once the full panel would be wider than that (a large menu
  size, a narrow window: 250% in a 1440 x 900 window) the sidebar becomes an icon rail (64 design px; the name is the tooltip), which
  leaves the content its width. The sidebar scrolls when its rows do not fit.
* **Sidebar** (178 px, `#121316`): one row per category, icon and name, 44 px high: Graphics, Audio, Controls, Enhancements, Cheats,
  Mods, Versus, Developer (only with `--developer`), and Help pinned at its foot. The selected row has the card colour and an
  accent icon.
* **Content** (ground `#17181C`): the search field, the category's title (26 px semibold), the category's settings in cards
  (`#23252B`, 10 px radius; one card per `section()`, its title in 14 px semibold secondary), and a footer with "F1 to close" (the
  bound key) and the frame rate. The content scrolls inside its own child window, each category with its own scroll position.
* **Footer**: a help band (whole sentences only, at most four lines, the text at its top) of a stable height (FOOTER2,
  2026-11-05): as many lines as the longest help of any row in the view shown (the category, or the search results), at the
  current panel width and menu size, so the divider and the content's bottom do not move as the focus goes between rows or the
  content scrolls; no band, and the content gets the height, only when no row of the view has help (an empty search).
  `help_collect_begin`/`_end` around the content pass keep every text given to `help_line` that frame (rows scrolled out of
  view run their code too: nothing in the menu clips rows before their help is given), and the footer sizes the next frame's
  band from them (line counts cached per text until the width or menu size changes; at least the lines of the help shown now).
  A category or search change takes effect one frame later, with the old height held for that frame. A setting at its default
  is also measured with its "Changed from the default, ..." sentence (`help_measure` in `end_row`, never shown), so a change of
  value does not grow the band either. The text is for the row under the pointer (or, with the keyboard or gamepad, the focused one), in
  secondary text and the player's words (`player_help` in `port_menu.cpp` for the settings, the `tooltip()` texts of the other rows;
  a setting without an entry shows its definition's help through `clean_text`, which drops document references and fixes "(s)"
  plurals), then the prompts for the device used last: drawn glyphs "A Select, B Back (Close in the sidebar), Hold Back Close (in the
  content, where B goes back), LB RB Category" for the gamepad, "F1 Close, Esc Back, Ctrl+F Search" for the keyboard and mouse (on
  two lines when they do not fit on one; only past two lines do the later prompts give way: "Footer prompts" below), and the frame rate at the right. There are no floating tooltips over the panel any more (the icon rail's names
  excepted).
* **Rows**: label at the left, control at the right, 44 px at 100%, a 1 px divider between rows, a faint wash on the row under the
  pointer. The split comes from the row's content (`row_next_control` before the row): the control takes its natural width (a select
  its widest choice as shown, a slider 180 design px, a switch its 42, a read-only value its text), at most 55% of the row, with a gap
  of 12 design px; when the label fits on one line and the control has slack (a slider down to 110 px, a value down to six ems), the
  control gives the label that room. When a select would have to cut its choice, or the label's longest word does not fit beside the
  control (a large menu size), the row stacks: the label on top, the control under it. A read-only value that does not fit wraps in
  its column (the row grows); the frame rate reads "365 fps". Prose in a card is one
  secondary line at most; the explanations are the rows' help in the footer. A secondary line under the label
  carries a key hint ("Alt+Enter or F11"), "Set for this run by ..." for a value a flag or `PORT_*` variable forces (the row is
  greyed out), "Only with ..." for a row that does not apply, or the amber "Restart the game to apply" for a `PORT_SETTING_RESTART`
  setting that differs from its value at start. A greyed-out row dims only its label and control: the line that says why is drawn
  outside `DisabledAlpha`, in full secondary colour. The help text of a setting is in the footer; right-click still offers "Reset to
  default", and a changed setting has its marker and reset (below, "Changed from the default").
* **Controls**: switches for booleans (accent when on), select boxes with a chevron for choices (the stored names are shown as words:
  `edges` is "At the edges", `d3d12` is "Direct3D 12", a lowercase name gets a capital), slim sliders with a round handle and the
  value at the right, buttons in one shape (`#2E3038`, 8 px radius). Every control has hover, pressed, focused and disabled states.
  The keyboard or gamepad focus is a 2 px accent ring around the whole row (around the control itself outside a row).
* **Palette**: ground `#17181C`, sidebar `#121316`, cards `#23252B`, control wells `#2E3038`, text `#F2F2F2`, secondary `#A3A6AF`
  (6.2:1 on a card), accent `#4C8DFF` only for selection, focus and on-states, amber `#E3B341` for restart notes and warnings. `TextDisabled`
  is the secondary text colour; greyed-out controls use `DisabledAlpha` (0.45).
* **Motion**: the panel slides in over 180 ms and out over 150 ms (exponential ease-out) when the player toggles it (F1, Back held,
  Esc or B); opened by the program or a script (`open`, `tab=`, `port_menu_open_tab`) it appears at once, so scripted screenshots
  never catch it moving. Nothing else animates.
* The overlays outside the panel move aside while it is open: everything centred over the game (the win screen, the versus backdrop,
  the notes over a battle, the stall card) is centred on the part of the window right of the panel; the fast-forward indicator and the
  replay HUD sit beside it in the top left column (the indicator under the HUD during a replay: they overlapped before RESTYLE). The
  toasts and the shader message share the bottom right column.

### Overlays (2026-11-05, lane RESTYLE)

Everything the port draws over the game outside the panel uses the panel's design (`port_menu_theme.cpp`, section "surfaces over the
game"; helpers `text_size`, `draw_text`, `draw_text_wrapped`, `draw_prompt`, `draw_progress`, `input_is_pad`, `score_text`,
`overlay_corner_y`, tokens `kOverlayAlpha` 0.96 and `kScrimAlpha` 0.45, palette `border`, `on_accent`):

* **Surfaces**: a card (`#23252B`) or the panel's ground (`#17181C`) at 96% over the running game, 10 px corners, no border, no
  shadow; opaque where nothing of the game is behind (the versus backdrop, the win screen at the root). A modal over the game dims it
  with black at 45% (the win screen over the battle's result phases). One decision is one card: the stall prompt's notice ("Bob is not
  responding (31 s)") is the first line of the card with [Keep waiting] [Claim the win].
* **Type**: the menu's fonts at their exact pixel sizes, never stretched. The notes over a battle ("Waiting for Bob…", "Bob is not
  responding", "You are the top side", "Bob is choosing…", the forfeit note) are all Strong (16 px). Title is for a surface's one main
  line (the win screen's result, the backdrop's score); Body and Small for the rest (the shader message and the card jump's position
  are Small). A new role, **Figure** (SemiBold, 40 px em, digits only), is the win screen's scores. No kicker or eyebrow line above a
  title: the win screen says the round in its headline ("Alice wins round 2", "Round 2 is a draw, played again").
* **Spelling**: a score is "2–0" (an en dash, no spaces) on every surface (the win screen, the backdrop, the end card, the pick
  screen, the replay list); `score_text` respells the versus core's and the replay files' "2-0" / "2 - 0" at drawing time (their own
  text, read by the tests, is unchanged). An ellipsis is "…" (U+2026), never "...".
* **Colour**: Paper White and Quiet Grey on the surface; amber only for a consequence for this player (a mod's refusal or warning, a
  replay that cannot play, a UPnP failure, a save error). The other player's going is good news for this one: "Bob left: you win the
  series. The battle ends after this turn." over the battle is Paper White, the end card drops the note when its heading already says
  it ("Alice wins: Bob left") and shows "Bob has left." in Quiet Grey. The accent only for an on-state or focus (the card jump's number
  being typed has the search field's 1.5 px typing outline). Progress and time left are a 4 px round Well Pressed track filled in
  Quiet Grey. The win screen has no side colours (it had a green and a red, said to be the HP plates'; the battle's plates are the same
  for both sides, so they matched nothing of the game).
* **Prompts and focus**: where an overlay takes a press it shows the footer's prompt for the device used last: the win screen's
  "A Continue" / "Enter Continue" at the right end of its last row, beside the time-left track (no band is kept for it), the stall
  card's "A Select" / "Enter Select". The stall card's buttons carry the menu's own focus ring (2 px accent, 3 px outside the
  button, 8 px corners); ImGui's nav highlight is off there.
* **Placement**: centred surfaces on the game's part of the window (right of the panel when it is open), wrapped at 640 px at the
  menu's size or 90% of that width; the top left column (replay HUD, then the fast-forward indicator, 12 px in, 8 px apart); the
  bottom right column (the shader message in the corner, the toasts above it, one right edge 8 px in, 8 px apart).
* **The surfaces**: the win screen (`port_vs_view_ui.cpp`), the versus backdrop (`port_versus_ui.cpp`; after a forfeit it shows the
  verdict alone, the end screen's heading word for word, without a 0–0 score), the notes over a battle and the stall card (`port_menu_versus.cpp`), the replay HUD
  ("Replay  Alice vs Bob, round 1, in step, checked 20 times", `port_menu_replay.cpp`), the fast-forward indicator ("Fast forward ×4"),
  the shader message, the card jump's prompt and position, the toasts and notices (`port_menu.cpp`). The developer's frame-rate
  overlay and route view are unchanged (Developer only).
* **Test hook**: `PORT_STALL_PRESS_SHOT=<folder>` takes a screenshot of the stall card when a test press (`--vs-auto`
  `not_responding` with `press_via` key or pad) has moved the navigation onto its button, before it activates it
  (`stall_press_<key|pad>_<wait|claim>.png`): the focus ring and the device's prompt. `PORT_VS_WIN_PAD_SHOT=<folder>`: on the first
  win screen that allows a skip a virtual gamepad presses Left on the D-pad (no skip key), then `win_pad_prompt_<host|guest>.png` shows
  the "A Continue" prompt. `PORT_VS_NOTE_SHOT=<folder>`: `forfeit_note.png` once the forfeit note over a battle has been up for 30
  frames. All three are for screenshot runs only (they attach a virtual gamepad or take screenshots).

### Navigation

* **Mouse**: as in any ImGui program; the wheel scrolls the content.
* **Keyboard**: the arrows move (Up and Down along the sidebar select its category at once), Right, Enter or Space on a category go
  into its content, Left with nothing to its left goes back to the sidebar, Esc goes back one level (content to sidebar, sidebar to
  closing the menu; an open select box, a slider being dragged, a text field or a rebind take Esc first). Ctrl+Tab and
  Ctrl+Shift+Tab (or Ctrl+Page Down / Page Up) are the next and previous category; ImGui's own Ctrl+Tab window switcher is off. A
  focused slider changes with Left and Right at once (5% steps for a percentage), and so does a focused select (the previous or next
  choice, applied at once as a pick from its list; it stops at the first and the last choice, so a held key does not run round).
  Delete resets a changed setting to its default. Ctrl+F, or typing a letter, goes to the search field.
* **Gamepad**: the D-pad moves (Left and Right change a focused select or slider), A activates, B goes back (as Esc), Y resets a
  changed setting to its default (Y is the menu's own on a setting row, so it no longer also presses the control as ImGui's "input"
  button), LB and RB are the previous and next category; holding Back for a
  second still shows and hides the menu, and the pad stays paused while the menu is open (`menu.block_input`).
* **Where the focus starts**: on the current category's row in the sidebar (the ring is shown when the player opened the menu from
  the keyboard or gamepad). A category the program opened by itself (the versus lobby's screens) still puts the focus on its main
  button (`take_open_focus`, after the panel's first frame, as before); a category that names none gets it on its first item.

### Search

The field at the top filters every setting of every category by its label, its card's title and the category's name (all the
words typed, in any order, case-insensitive). The results are grouped in a card per category, each row the setting's name with its
card's title at the right; choosing one opens its category, scrolls the row into the middle and puts the focus on its control.
The index is built by drawing every category once into an off-screen window (`index_all`, at most once a second while the query
changes; `take_open_focus` does nothing during it, `search_indexing()`), so a row that a category draws only in some state (a
versus lobby screen) is found only while it is shown. Esc clears the query (and then goes back as above).

### Font

* **Typeface**: Atkinson Hyperlegible Next (Braille Institute of America; SIL Open Font License 1.1), Regular and SemiBold, made for
  legibility at a distance; **icons**: Lucide (lucide-static 1.67.0, ISC License), one stroke weight; `third_party/fonts/lucide-menu.ttf`
  is a subset with only the icons the menu draws (the codepoints are listed in `kIconCodes`, `port_menu_theme.cpp`; to add one,
  re-run the subset with its codepoint from lucide-static's `font/info.json`; the script that made it is in the main decomp
  checkout's `build/cw/worker_tools/sidemenu/`). The licence texts are next to the files and in `dist/THIRD_PARTY_NOTICES.txt`
  (`tools/gen_notices.py`). The files are compiled into the program as byte arrays (`cmake/embed_files.cmake`), so nothing is
  needed next to it and Windows and Linux look the same.
* **Sizes**, as the em of the text at scale 1: body 16, small text and card titles 13 (semibold), category title 26 semibold; icons
  20 (16 for chevrons). ImGui sizes a font by its ascent minus descent, which for Atkinson Hyperlegible Next (hhea 984 / -316 per
  1000 units) is 1.3 ems, so the fonts are added at 1.3 times the em (`kTextEmToSize`): body 21 px, small 17 px, title 34 px at 100% in
  a 900 px window. (Until the finish review they were added at 17 / 14 / 26, which rendered ems of 13.1 / 10.8 / 20 px.) Each is
  rasterised at whole device pixels: round(size x `ui_scale()` x framebuffer scale), through FreeType with light hinting (Aurora
  builds Dear ImGui with `IMGUI_ENABLE_FREETYPE`), with `FontGlobalScale` = 1. The log line `[menu] fonts built` names the em.
* **Rebuild**: when `ui_scale()` or the framebuffer scale changes, the built fonts are stretched to the new size at once
  (`FontGlobalScale`), and once the new size has not changed for 250 ms with no mouse button held (a Menu size drag released, a window
  resize finished), `theme_frame_end` (called from `port_menu_frame_end`, after `aurora_end_frame`, where the atlas is not locked)
  waits for Aurora's render thread to finish the frames it was given (`aurora::gfx::render_worker::synchronize`, an Aurora internal:
  ImGui's WebGPU backend releases the old font texture when it makes the new one), clears the atlas and adds the fonts at the new
  size; Aurora's next `aurora_begin_frame` sees the atlas unbuilt and builds it with its texture. The log says `[menu] fonts rebuilt
  for scale ...`. The glyph ranges are Latin-1 and the punctuation the copy uses (the title font only ASCII), which keeps the atlas
  small at large sizes.
* Before this the menu used Segoe UI from the system (absent on Linux) built once at window height / 900 and stretched by
  `FontGlobalScale` for every other size, which made the text jagged at any size but the first (at the owner's 84%, for example).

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
| `audio.menu_sounds` | the menu plays the game's own interface sounds (below, "Menu sounds") | on | `port_menu_sound.c` |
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
4. A new category: add it to `menu::Tab`, `kTabNames`, `kTabIds`, the switch in `draw_tab_body` and an icon in `kTabIcons`
   (`port_menu_shell.cpp`; the icon must be in `third_party/fonts/lucide-menu.ttf`, see "Font").
5. Group a category's rows with `section("Title")`: each section is a card. Rows use `row_label` (or a `setting_*` widget), plain
   text `paragraph` (secondary), `note` (amber: a restart or a warning) or `strong`; `checkbox`, `slider_int`, `combo` take an
   ImGui-style "Label##id" and draw the menu's own switch, slider and select box; `flow(label)` instead of `SameLine()` before a
   button wraps it to the next line when the panel is too narrow.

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
`pipeline_cache.db`) are in `cache/` in the game's folder unless `--cache-dir` / `PORT_CACHE_DIR=<dir>` moves them (`port_card.c`: a run with an empty shader cache that leaves the player's own alone). Default: empty (`user/` in the game's folder since 2026-11-18, `disc.md` "Where the port's own files go"; Aurora's own location, the per-user folder, when the game's folder cannot be written).

## Test hooks

`--menu-script "FRAME:op[=arg],..."` drives the menu at game frames (`FRAME` as in `--shot`):

| Op | |
|---|---|
| `open`, `close`, `toggle` | show or hide the menu |
| `tab=graphics\|audio\|controls\|enhancements\|mods\|versus\|developer\|help` | open the menu on that tab |
| `panel=0\|1` | hide or show the panel (the menu stays open: the pad stays paused) |
| `key=<SDL key name>[:up\|:down]` | a synthetic key press, released two frames later (or only one of the two); with the menu open and `NavEnableKeyboard` the arrows and Enter drive the widgets |
| `capture=<slot>:kb\|pad` | start a rebind (`a`, `start`, `dpad_up`, `lstick_left`, ... or `menu` for the menu key); the next key (or gamepad input) completes it |
| `disc=change\|verify` | the Help tab's **Change disc...** and **Verify disc** (the dialog's answer comes from `PORT_DISC_DIALOG`, `disc.md`) |
| `cancel`, `toast=<text>`, `shot` | cancel a rebind, show a toast, take a screenshot as the menu item does |
| `mouse=X:Y` | a pointer movement to X, Y (window pixels) pushed into the event queue: hovers what is there (the test window has no focus, so ImGui's backend takes the event; a real pointer over the window would win) |
| `search=<text>` | the panel's search field holds `<text>` (pushed key events make no text, so a script cannot type into it); `tab=` or choosing a result clears it |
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
  wide (1600x900), one contact sheet per tab (`tools/checks/menu_checks.py shots`; the sheets of the 2026-10-09 run are in
  `%LOCALAPPDATA%/Temp/ps/fbkn_shots/matrix/sheet_<tab>.png`: game content, not in the repository).
* `tools/checks/menu_checks.py audio` and `hud` repeat the volume and the pixel-identity checks below against a build without the
  menu (`--baseline-exe`).
* The graphics options (`graphics.*`) were run live (`--settings-script`, 1x then back to window then VSync on, in one run) and from
  the command line: 1x, 3x, 4x and the area filter change the picture, 2x at a 1280x960 window is identical to the native
  render (it is that size), MSAA 4x and 8x change the edges, VSync on runs, and 1x also at 16:9 wide; none crashes.
* Volume: dumps of the title audio (`audio.md`, "Volume").
* A 14,000-frame story run that opens and closes the menu every 11 frames (tabs cycled, keyboard navigation inside), and a
  38,500-frame story run with 30,000 frames of random pad input and the menu closed: see the report.

## Changed from the default, Left and Right on selects, menu sounds (2026-11-04, lane MENUPLUS)

The owner's three additions after the sidebar panel.

* **Selects change with Left and Right.** A focused select (keyboard arrows, the pad's D-pad or left stick) steps to the previous or
  next choice and applies it at once, exactly as picking it from the list (`combo_step` after the `begin_combo` block; every select
  of the menu uses it: the settings' `setting_enum`, `combo`, the window size presets, the versus choices, the cheats' monster and
  card, the mission select). It stops at the ends (no wrap: a held key stops on the last choice instead of running round, as a
  slider does). A restart-only setting changes only its value for the next start and shows its amber note, as a pick does. The keys
  belong to the select while it has the focus (`SetKeyOwner`, as the sliders do), so Left on a select no longer goes back to the
  sidebar. Sliders are unchanged. A custom window size steps to the first preset with either key.
* **Changed from the default.** A setting row whose value differs from its definition's default shows a marker: a 6 px dot
  (radius 3 design px) in the secondary text colour `#A3A6AF`, its centre 11 px after the end of the label's last line, in the middle
  of that line. Every setting row keeps 22 design px after its label for it, changed or not, so a change never moves the label. While
  the row is under the pointer (or its control has the mouse's focus) the dot becomes a reset button: 22 x 22 px from 3 px after the
  label, the Lucide `rotate-ccw` icon at the 16 px size in the secondary colour, no fill at rest, Well Hover `#383B44` with the icon in
  Paper White under the pointer, Well Pressed `#434650` while pressed, 6 px radius; it is not a navigation stop. The keyboard resets
  the focused row with Delete, the pad with Y; the footer then shows "Del Reset" or "Y Reset". The footer's help of a changed row ends
  with "Changed from the default, <value>." and the button's help is "Reset to the default, <value>.". Y or Delete on a row that is
  at its default plays the game's refusal sound and does nothing. A forced row ("Set for this run by how the game was started")
  shows no marker and offers no reset. Right-click "Reset to default" stays. The categories' own "Reset ... to defaults" buttons stay
  as they were (Graphics, Audio, Controls); no new per-category reset was added, so that each card does not carry another button.
  The accent is not used: the marker is a state of the value, not a selection.
* **Footer prompts.** With a select or a slider focused: drawn arrow glyphs (a round Well Pressed pill per arrow, the pill's height
  square, with a filled Paper White triangle 40% of the pill's height tall and 34% wide, drawn, not a font character) and "Change";
  with a changed setting focused: "Y Reset" (pad) or "Del Reset" (keyboard). Pad: A Select, ◀ ▶ Change, Y Reset, B Back, Hold Back
  Close, LB RB Category; keyboard: F1 Close, ◀ ▶ Change, Del Reset, Esc Back, Ctrl+F Search. The way to close and the way back always stay (pad: A Select, B Back, Hold Back Close; keyboard: the close key and Esc Back).
  **Two prompt lines (FOOTER2, 2026-11-04).** When the content's whole list for the device in use (as if the focused row offered
  both Change and Reset) is longer than the room left of the frame rate (kept for "000 fps" at least), the footer has two prompt
  lines (`prompt_lines`). The count depends only on the device, the panel's width and the menu size, never on the focused row or
  the zone, so the footer does not change height as the focus moves (the help band above still follows its own lines). On two
  lines the bottom one starts at the way back (pad: B Back, Hold Back Close, LB RB Category; keyboard: Esc Back, Ctrl+F Search,
  next to the frame rate) and the top one holds what comes before it (pad: A Select, ◀ ▶ Change, Y Reset; keyboard: F1 Close,
  ◀ ▶ Change, Del Reset); when a half does not fit its line, the top line takes what fits in order and the bottom line the rest
  (the top line has the content's whole width). The lines are the small font's size plus 10 px apart (a glyph's pill plus 6 px).
  Only when two lines are not enough (the icon rail, small windows, large menu sizes) do the others give way, in this order: the
  category or search prompt first, then the reset, then the change (`draw_prompt_lines`). At 1440 x 900 and 100% both devices use
  two lines and show every prompt (shots in `<scratch>/review/files/footer2/`).
* **Menu sounds** (`audio.menu_sounds`, Audio, card "Menu", on by default; `src/port_menu_sound.c`). The menu plays the game's own
  interface sounds of the common bank (group 0, bank 0xBC of the disc's `sd_intr/grp.pac`) through the game's `snd_play`; nothing is
  embedded. The ids and where the game's menus play them:

  | Menu action | Id | The game's own use |
  |---|---|---|
  | the focus moves | `0x9006` | the title menu's cursor (`title.c`, states 4 and 5), the card menu's cursor, the debug menu's row |
  | Left or Right changes a select or a slider | `0x9006` | the debug menu's value change (`scene.c`: `if (cur != rest) snd_play(0x9006)`) |
  | a button, a select opened, a choice taken, a reset | `0x9002` | A on the title menu (`title.c`), the hub's card menu opening |
  | a switch or a chip | `0x9003` | X marking or unmarking an entry in the map's shops (`map.c`, phases 0x20, 0x28, 0x33) |
  | the previous or next category | `0x9004` | the card menu's page (the stick pages the grid, `card_menu.c`; handbook 3.8) |
  | Y or Delete with nothing to reset | `0x900A` | the shop's "cannot afford" (`map.c`), the battle's refused commands |
  | Esc or B goes back | `0x9001` | B on the title menu, the battle's sub-menus' B |
  | the player opens the menu | `0x9000` | START on the title's press-start screen (`title.c`) |
  | the player closes it | `0x9001` | as back |

  Opening and closing play only on the player's own toggle (F1, Back held, Esc or B), not when the program or a script opens it. The
  volume is the sound effects' (`audio.sfx`: the voice is a one-shot of the driver like the game's), and nothing plays while the
  master or the sound-effect volume is 0 or Mute is on, or the game's sound is not running.
  * **Where it is called.** The menu only asks (`port_menu_sound`, from its draw); the sound starts in `port_menu_sound_tick`, which
    `port_loop.c` calls right after `scene_update` (and on the pause screen after its START check), the point in the tick where the
    game itself calls `snd_play`, on the main thread. A request older than 150 ms is dropped (the lockstep wait, a stalled tick).
  * **No noise from repeats.** One sound per tick: the most important request of the tick (close, open, back, error, decide,
    toggle, page, change, move, in that order); the focus and value sounds at most every 80 ms (a held direction ticks at a steady
    pace: holding Down for two seconds asked 29 times and played 14), any other kind at most every 60 ms. After a press that moves
    the focus (into a category, back to the sidebar) the focus sound of the next two frames is skipped.
  * **Game state stays as it was.** A `0x9nbb` id runs `sd_play_a` (a one-shot voice) and draws no random number: `sd_rand` (the
    driver's LCG) is called only by the timed sequences (`0xFnnn`, which hold no entries), and its seed (from `OSGetTick` at start) is
    in no hash. No game logic reads the voices (`snd_is_done` looks only at the title's stream); the versus hash covers the battle
    state and the HSD and C random seeds; replays check that hash. The sound starts only where it cuts nothing of the game's own:
    `port_snd_menu_check` (`snd_host.cpp`) walks what `sd_play_voice` would do, reading only (the same-class stop of `sd_make_room`
    by `SndSound::excl_class`, its one-shot cap `SndState::one_shot_max` and the 64-voice pool, then the voice `AXAcquireVoice` would hand out,
    `port_ax_acquire_candidate` in `snd_ax.cpp`), and skips the sound when it would stop or steal a voice that is not one of the
    menu's own last eight. With `PORT_TRACE_MENU_SOUND=1` the log names each sound played or not played and why (`=2` also each
    request).
* **Verification.** `--selftest` 2,376 PASS / 0 FAIL (11 new: the queue's choice and pacing, the drop of an old request and of
  the setting off in `port_menu_sound.c`; on the real driver while the title jingle's two stream voices play, in
  `port_selftest_snd.cpp`: the cursor sound starts on a voice of the menu's own, the stream voices keep running, a playing game
  sound of the same class is never cut, the logic hash is unchanged; the cursor sound has priority 16 and class 0 on the disc).
  `--selftest-versus` 9/9; `tools/checks/vs_online_test.py all` 20/20 (menu sounds on by default in every session; no hash or replay check changed). A scripted run (`--menu-script` keys and a virtual
  pad, `--audio-wav`) played the expected id for each of 22 actions in order; its WAV and log, and the screenshots of the marker
  (at rest, focused, the row under the pointer, the button under the pointer) and of the footer on a select (keyboard and pad,
  at the default and changed) are in `<scratch>/review/files/menuplus/` (game content, not in the repository); the scripts in the main
  decomp checkout's `build/cw/worker_tools/menuplus/`.
* **Not verified.** A real mouse click on the reset button (scripts move the pointer but cannot click), a real gamepad's Y and
  stick, the sounds by ear on speakers (only WAV dumps), the menu sounds during an online battle by two people (the gates ran
  scripted sessions), Linux.

## The sidebar panel (2026-11-03, lane SIDEMENU)

* `--selftest` 2,365 PASS / 0 FAIL, `--selftest-versus` 9/9, `tools/checks/vs_online_test.py all` 20/20 (its `menu_focus` case checks that
  every lobby screen still puts the navigation on its main button: Start hosting, Cancel, Offer these rules, Lock in, Rematch,
  Back to Host / Join).
* In-app screenshots of every category at 1440 x 900, the search (results, no results, a result chosen with the keyboard landing on
  its row), the focus ring from the keyboard and from a virtual gamepad (a slider changed with the D-pad, RB to the next category),
  the Controls capture state, the Mods list with five mods and the selected mod's details, the amber restart note, menu sizes 60%,
  100% and 250%, 250% at 1920 x 1080, a live change from 100% to 250% (the log shows the atlas rebuilt at 51 px), the icon-only
  sidebar at 800 x 600 and 200%, and the versus lobby (hosting, rules, the guest's review, picks, the end screen with Rematch
  focused, the closed screen; `vs_online_test.py --shots`, which since this lane also takes `end_screen` before the end screen's test
  press): kept for the review in `<scratch>/review/files/sidemenu/` (game content, not in the repository). The script is in the main
  decomp checkout's `build/cw/worker_tools/sidemenu/evidence.py`. No `[imgui-error]` line in any of those runs.
* After the finish review (fonts by em, the 62% cap, the footer): the same gates again (2,365 / 0, 9/9, 20/20) and every screenshot
  retaken under the same names, plus `hover_row_mouse.png` (a pushed pointer movement, `mouse=X:Y`).
* Not verified: a real mouse on the new controls (hover states, slider drag, the wheel), a real gamepad, a display with a
  framebuffer scale other than 1.0, Linux (the fonts are compiled in, so it should look the same), and the slide itself by eye (scripted
  runs open the menu without it).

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
* High-DPI displays (the layout follows the window height in SDL window units; the font is rasterised at the framebuffer's pixels
  per point, which was 1.0 in every run); platforms other than Windows (the screenshot item needs Windows; the rest is cross-platform code that was only built here).
* Fullscreen on the primary monitor (only the second monitor was used).
* The Help tab's **Change disc...** with a real file dialog (every run answered it through `PORT_DISC_DIALOG`; owner check C10 in
  `release-checklist.md`).
* MSAA 2x had no effect I could tell from the title's own run-to-run animation noise (about 20,000 pixels differ between two
  identical runs; 4x changed 44,000 and 8x 49,000, at the edges), VSync's effect on tearing, and the internal resolution in every
  scene (the title, at 4:3 and at 16:9, was compared; 3x and 4x also differ from native, as they should).
* Alt+Enter while the menu is open: ImGui's keyboard navigation may focus the menu bar when Alt is released.
* The Developer tab's PrintWindow screenshot while the window is covered by another (the compositor draws it anyway) or minimised
  (it fails and says so).
