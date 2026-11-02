Yu-Gi-Oh! The Falsebound Kingdom for Windows
============================================

WHAT YOU NEED

- Windows 10 or 11, 64-bit, with a graphics card that supports Direct3D 12 or Vulkan.
- The Microsoft Visual C++ Redistributable (x64), 2015-2022 or later. Most PCs already have it; if the game
  says VCRUNTIME140.dll or MSVCP140.dll is missing, install it from Microsoft's website.
- Your own copy of the GameCube game, USA version (game ID GYFEA4), as a disc image file. The game opens
  ISO (.iso, .gcm), RVZ, WIA, GCZ, CISO, NKit and TGC images. This download contains no game data: everything
  the game shows and plays comes from your disc image. Other regions are refused. A disc edited with a
  modding tool runs as long as its data passes the game's checks.

FIRST START

1. Unpack this folder anywhere, for example to your Documents folder.
2. Start yugioh_fk.exe.
3. The first time, the game asks for your disc image in a file dialog. It remembers the image you pick.
   To use another image later: F1 > Help > "Change disc...". The Help tab also has "Verify disc", an
   optional check of the image.
   (Other ways to name the image: the command line option --disc <file>, or the YUGIOH_DISC environment
   variable. These win over the remembered image.)

PLAYING

- F1 opens and closes the menu: graphics (widescreen, resolution, frame rate), audio, controls, mods and help.
- Alt+Enter or F11 switches between a window and full screen.
- Keyboard: arrow keys = D-pad, W A S D = control stick, Space = A, Left Shift = B, F = X, R = Y, Tab = Z,
  Q / E = L / R, Enter = START, hold ` (backtick) to fast-forward. A gamepad works too. Change any of it in
  F1 > Settings > Controls.
- Online versus (F1 > Versus): online-connect.md, next to yugioh_fk.exe, says how to let the other player
  reach you when you host.

WHERE THINGS ARE

- Settings (yugioh_fk.ini) and mods (the mods folder): next to yugioh_fk.exe. If that folder cannot be
  written to (for example under Program Files), they go to the per-user folder
  %APPDATA%\Yu-Gi-Oh! The Falsebound Kingdom\ instead.
- Saves (the memory card): the USA folder in that per-user folder.
- Crash reports: the crash folder next to yugioh_fk.exe, or the crash folder in the per-user folder when
  the game's own folder cannot be written to.
- The Help tab shows every folder in use.

IF THE GAME CRASHES

The game writes a report named crash-<date>-<time>.txt (see above). Send the newest one to wherever you got
this release from, and say what you were doing when it happened. The report lists your settings and the
command line, which includes the path of your disc image: check it before you post it in public.

The libraries this program uses and their licences are listed in THIRD_PARTY_NOTICES.txt.
