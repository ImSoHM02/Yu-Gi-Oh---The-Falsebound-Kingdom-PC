# Native PC port of Yu-Gi-Oh! The Falsebound Kingdom (spike).
#
# Builds the decompiled game units (src/game) and HSD (src/sysdolphin) with a
# host compiler against Aurora's SDK headers, plus host tests. The decomp's own
# build (configure.py + ninja) does not know about this directory.
#
#   cmake -S port -B <short build dir> -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo ^
#         -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl ^
#         -DPORT_AURORA_DIR=<path to an Aurora checkout>
#
# Run from a developer environment (vcvars64.bat, or vcvars32.bat for 32-bit
# without Aurora). Keep the build directory path short: abseil and Dawn object
# paths exceed MAX_PATH below a long project root (see port/docs/spike-report.md).
cmake_minimum_required(VERSION 3.25)
project(yugioh_fk_port LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)

set(PORT_AURORA_DIR "" CACHE PATH "Aurora checkout (https://github.com/encounter/aurora); empty = build without Aurora headers")
option(PORT_ENABLE_AURORA "Link Aurora (needs PORT_AURORA_DIR)" ON)

get_filename_component(DECOMP_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)

# ---------------------------------------------------------------------------
# Aurora
# ---------------------------------------------------------------------------
set(AURORA_LIBS "")
set(AURORA_INCLUDE "")
if (PORT_AURORA_DIR)
  # Headers are always used when a checkout is given, even without building the
  # library (the 32-bit experiment: Dawn has no 32-bit Windows prebuilt).
  set(AURORA_INCLUDE "${PORT_AURORA_DIR}/include")
endif ()
if (PORT_ENABLE_AURORA AND PORT_AURORA_DIR)
  # Aurora's DVD layer (nod) reads GameCube/Wii disc images (iso, rvz...) through
  # DVDOpen/DVDRead*; the game would then run against the user's own disc image.
  option(PORT_AURORA_DVD "Build Aurora's nod-backed DVD layer" ON)
  set(AURORA_ENABLE_DVD ${PORT_AURORA_DVD} CACHE BOOL "" FORCE)
  set(AURORA_ENABLE_THP OFF CACHE BOOL "" FORCE)   # not needed for the spike
  set(AURORA_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
  set(AURORA_ENABLE_EXAMPLES OFF CACHE BOOL "" FORCE)
  add_subdirectory("${PORT_AURORA_DIR}" aurora EXCLUDE_FROM_ALL)
  set(AURORA_LIBS aurora::core aurora::gx aurora::gd aurora::os aurora::pad aurora::mtx aurora::vi
                  aurora::card aurora::si aurora::ms aurora::main)
  if (PORT_AURORA_DVD)
    list(APPEND AURORA_LIBS aurora::dvd)
  endif ()
  include("${PORT_AURORA_DIR}/cmake/AuroraCopyRuntimeDLLs.cmake")
endif ()

# ---------------------------------------------------------------------------
# Decomp sources compiled for the host
# ---------------------------------------------------------------------------
file(GLOB GAME_SRC CONFIGURE_DEPENDS "${DECOMP_ROOT}/src/game/*.c")
file(GLOB HSD_SRC CONFIGURE_DEPENDS "${DECOMP_ROOT}/src/sysdolphin/baselib/*.c")

# math.c and debug.c use CodeWarrior inline asm / MSL internals; the generator
# writes patched copies (rules in tools/gen_pc_sources.py, no decomp edits).
set(GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/gen")
set(GEN_OUT "${GEN_DIR}/src/game/math.c" "${GEN_DIR}/src/sysdolphin/baselib/debug.c")
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_custom_command(
  OUTPUT ${GEN_OUT}
  COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_pc_sources.py" "${GEN_DIR}"
  DEPENDS "${DECOMP_ROOT}/src/game/math.c" "${DECOMP_ROOT}/src/sysdolphin/baselib/debug.c"
          "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_pc_sources.py"
  COMMENT "Generating PC copies of math.c and debug.c")
list(FILTER GAME_SRC EXCLUDE REGEX "/math\\.c$")
list(FILTER HSD_SRC EXCLUDE REGEX "/debug\\.c$")

add_library(decomp_game STATIC ${GAME_SRC} ${HSD_SRC} ${GEN_OUT})
set_target_properties(decomp_game PROPERTIES C_STANDARD 11 C_EXTENSIONS ON)

# Include order matters: port shims, then Aurora (replaces <dolphin/*.h>), then the
# decomp (its own dolphin headers must stay behind Aurora's).
target_include_directories(decomp_game PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
  ${AURORA_INCLUDE}
  "${DECOMP_ROOT}/src"
  "${DECOMP_ROOT}/include"
  "${DECOMP_ROOT}/src/sysdolphin/baselib")   # generated debug.c includes "debug.h"
target_compile_definitions(decomp_game PRIVATE
  TARGET_PC=1 AURORA=1 VERSION_GYFEA4 BUILD_VERSION=0 NDEBUG=1 _CRT_SECURE_NO_WARNINGS)

# The decomp was written for CodeWarrior's C: calls to functions with no prototype
# are accepted there (and a few units rely on it, see the report). clang rejects
# them; keep building so the rest can be measured, but tools/compile_survey.py
# --warn implicit-function-declaration lists every one (on 64-bit an implicit
# `int` return truncates pointers, so they must be fixed, not ignored).
if (MSVC)  # clang-cl and cl
  target_compile_options(decomp_game PRIVATE /FI "${CMAKE_CURRENT_SOURCE_DIR}/include/port_prelude.h" /w
    /clang:-Wno-implicit-function-declaration)
else ()
  target_compile_options(decomp_game PRIVATE -include "${CMAKE_CURRENT_SOURCE_DIR}/include/port_prelude.h" -w -fms-extensions
    -Wno-implicit-function-declaration)
endif ()
# main.c is `void main(void)` with the frame loop inside; the port supplies its own
# loop (tick accumulator, Aurora events), so rename the game's entry point.
set_source_files_properties("${DECOMP_ROOT}/src/game/main.c" PROPERTIES COMPILE_DEFINITIONS "main=game_main_original")

# ---------------------------------------------------------------------------
# Port-side glue and tests
# ---------------------------------------------------------------------------
add_library(port_glue STATIC src/compat.c)
target_include_directories(port_glue PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include" ${AURORA_INCLUDE} "${DECOMP_ROOT}/src" "${DECOMP_ROOT}/include")
target_compile_definitions(port_glue PRIVATE TARGET_PC=1 AURORA=1 _CRT_SECURE_NO_WARNINGS)
if (AURORA_LIBS)
  target_link_libraries(port_glue PUBLIC ${AURORA_LIBS})
endif ()

# HSD archive loading experiment (no GPU, no Aurora needed)
add_executable(archive_test src/archive_test.c)
target_include_directories(archive_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(archive_test PRIVATE _CRT_SECURE_NO_WARNINGS)
