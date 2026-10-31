# Included at SDL's own project() call (CMAKE_PROJECT_SDL3_INCLUDE_BEFORE, set by port_pin_aurora_downloads() in AuroraPin.cmake)
# when Aurora builds SDL from source. It runs in SDL's directory scope: SDL may use pkg-config to find the system's PulseAudio,
# PipeWire, Wayland, libdecor, xkbcommon and its other optional backends. The pin keeps pkg-config off in Aurora's scope, so the
# libraries Aurora pins (zlib, libpng, FreeType, SQLite, zstd, ...) still come only from their downloads.
set(CMAKE_DISABLE_FIND_PACKAGE_PkgConfig FALSE)
