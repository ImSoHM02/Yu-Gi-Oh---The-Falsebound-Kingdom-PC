Yu-Gi-Oh! The Falsebound Kingdom for Linux
==========================================

WHAT YOU NEED

- Linux on a 64-bit PC (x86-64) with glibc 2.38 or later (Ubuntu 24.04, Fedora 39, Debian 13, SteamOS 3.6,
  Bazzite and newer have it), and a graphics driver that supports Vulkan (Mesa's radv, anv or nvk, or
  NVIDIA's driver).
- An X11 or Wayland desktop. Sound goes through PipeWire, PulseAudio or ALSA, whichever the system has.
- Your own copy of the GameCube game, USA version (game ID GYFEA4), as a disc image file. The game opens
  ISO (.iso, .gcm), RVZ, WIA, GCZ, CISO, NKit and TGC images. This download contains no game data: everything
  the game shows and plays comes from your disc image. Other regions are refused. A disc edited with a
  modding tool runs as long as its data passes the game's checks.

TWO DOWNLOADS, THE SAME GAME

- yugioh_fk-<version>-linux-x86_64.tar.gz: a plain folder. Unpack it anywhere you can write to and start
  ./yugioh_fk in it. Everything the game writes stays inside that folder.
- yugioh_fk-<version>-x86_64.AppImage: one file. Make it executable (chmod +x) and start it. The image itself
  cannot be written to, so the game keeps everything it writes in the folder yugioh_fk-data next to the
  .AppImage file (created at the first start). If FUSE is missing on your system, start it with
  --appimage-extract-and-run.

FIRST START

1. Start the game (see above).
2. The first time, the game asks for your disc image in a file dialog. It remembers the image you pick.
   To use another image later: F1 > Help > "Change disc...". The Help tab also has "Verify disc", an
   optional check of the image.
   (Other ways to name the image: the command line option --disc <file>, or the YUGIOH_DISC environment
   variable. These win over the remembered image.)

COMMAND LINE

- --disc <file>: the disc image to use.
- --data-dir <folder>: keep everything the game writes (settings, saves, mods, caches, crash reports) in
  this one folder. Works for both downloads; for the AppImage it replaces yugioh_fk-data. Launchers can
  pass it to keep each game in its own folder.
- --windowed: start in a window instead of full screen.

PLAYING

- F1 opens and closes the menu: graphics (widescreen, resolution, frame rate), audio, controls, mods and help.
- Alt+Enter or F11 switches between a window and full screen.
- Keyboard: arrow keys = D-pad, W A S D = control stick, Space = A, Left Shift = B, F = X, R = Y, Tab = Z,
  Q / E = L / R, Enter = START, hold ` (backtick) to fast-forward. A gamepad works too. Change any of it in
  F1 > Settings > Controls.
- Online versus (F1 > Versus): online-connect.md, next to yugioh_fk, says how to let the other player
  reach you when you host.
- The Help tab shows every folder in use.

IF THE GAME CRASHES

The game writes a report named crash-<date>-<time>.txt into the crash folder of its data folder, and prints
the same report in the terminal. Send the newest one to wherever you got this release from, and say what
you were doing when it happened. The report lists your settings and the command line, which includes the
path of your disc image: check it before you post it in public. yugioh_fk.debug (in the .tar.gz only) holds
the debug information that turns the report's addresses into source lines.

WHAT IS IN THE FOLDER

yugioh_fk (the game), lib/libz.so.1 (zlib-ng, found by the game in its own lib folder), the starter shader
cache initial_pipeline_cache.db, this file, online-connect.md and THIRD_PARTY_NOTICES.txt (the libraries
this program uses and their licences).
