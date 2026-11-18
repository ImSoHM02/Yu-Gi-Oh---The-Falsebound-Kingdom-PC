Yu-Gi-Oh! The Falsebound Kingdom for Linux
==========================================

WHAT YOU NEED

- Linux on a 64-bit PC (x86-64) with glibc 2.43 or later and the C++ library of GCC 15 or later
  (ldd --version shows the glibc version; Ubuntu 26.04 has both), and a graphics driver that supports
  Vulkan (Mesa's radv, anv or nvk, or NVIDIA's driver).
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

None of these is needed. ./yugioh_fk --help lists every option.
  --disc <file>          the disc image to use
  --fullscreen           full screen;  --windowed  a window
  --data-dir <folder>    keep everything the game writes in that folder (for the AppImage: instead of
                         yugioh_fk-data; launchers can pass it to keep each game in a folder of its own)
  --settings <file>      the settings file
  --mods-dir <folder>    the mods folder
  --card-dir <folder>    the saves (memory card) folder
  --cache-dir <folder>   the shader cache folder
  --no-mods              run without mods
  --mute                 no sound
  --set key=value        any setting of yugioh_fk.ini, for this run only
  --print-paths          print every folder and file the game would use, then exit
  --version, --help      print the version or every option, then exit
With the AppImage, the options go after the file name: ./yugioh_fk-<version>-x86_64.AppImage --disc <file>

PLAYING

- F1 opens and closes the menu: graphics (widescreen, resolution, frame rate), audio, controls, mods and help.
- Alt+Enter or F11 switches between a window and full screen.
- Keyboard: arrow keys = D-pad, W A S D = control stick, Space = A, Left Shift = B, F = X, R = Y, Tab = Z,
  Q / E = L / R, Enter = START, hold ` (backtick) to fast-forward. A gamepad works too. Change any of it in
  F1 > Settings > Controls.
- Online versus (F1 > Versus): online-connect.md, next to yugioh_fk, says how to let the other player
  reach you when you host.

WHERE THINGS ARE

Everything the game writes stays in its data folder (the tarball's folder, the AppImage's yugioh_fk-data, or
the --data-dir folder), so deleting it removes the game's files:
- yugioh_fk.ini: the settings.
- mods: the mods.
- user: the saves (user/USA/Card A, the memory card) and the controller mappings.
- cache: shader caches (safe to delete; the game builds them again).
- crash: crash reports.
- replays: online versus replays.
If that folder cannot be written to, they go to the per-user folder
~/.local/share/Yu-Gi-Oh! The Falsebound Kingdom/ instead. The Help tab shows every folder in use.
(The graphics driver keeps its own shader cache, for example ~/.cache/mesa_shader_cache.)

IF THE GAME CRASHES

The game writes a report named crash-<date>-<time>.txt into the crash folder (see above) and prints the
same report in the terminal. Send the newest one to wherever you got this release from, and say what
you were doing when it happened. The report lists your settings and the command line, which includes the
path of your disc image: check it before you post it in public. yugioh_fk.debug (in the .tar.gz only) holds
the debug information that turns the report's addresses into source lines.

WHAT IS IN THE FOLDER

yugioh_fk (the game), lib/libz.so.1 (zlib-ng, found by the game in its own lib folder), the starter shader
cache initial_pipeline_cache.db, this file, online-connect.md and THIRD_PARTY_NOTICES.txt (the libraries
this program uses and their licences).
