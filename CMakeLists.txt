# Native PC port of Yu-Gi-Oh! The Falsebound Kingdom.
#
# Builds the decompiled game units (src/game) and HSD (src/sysdolphin) with a
# host compiler against Aurora's SDK headers, plus host tests. The decomp's own
# build (configure.py + ninja) does not know about this directory.
#
#   cmake -S port -B <short build dir> -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo ^
#         -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl
#
# Aurora is downloaded at the pinned commit (cmake/AuroraPin.cmake); -DPORT_AURORA_DIR=<checkout> uses a local checkout instead.
#
# Run from a developer environment (vcvars64.bat, or vcvars32.bat for 32-bit
# without Aurora). Keep the build directory path short: abseil and Dawn object
# paths exceed MAX_PATH below a long project root.
cmake_minimum_required(VERSION 3.25)
project(yugioh_fk_port LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)

set(PORT_AURORA_DIR "" CACHE PATH "Aurora checkout (https://github.com/encounter/aurora) for Aurora work; empty = the pinned commit (cmake/AuroraPin.cmake)")
option(PORT_ENABLE_AURORA "Link Aurora" ON)

# The decomp (its src/, include/ and docs/): the decomp/ submodule, pinned to a commit; PORT_DECOMP_DIR points at another checkout.
set(PORT_DECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/decomp" CACHE PATH "Decomp checkout (default: the decomp/ submodule)")
get_filename_component(DECOMP_ROOT "${PORT_DECOMP_DIR}" ABSOLUTE)
if (NOT EXISTS "${DECOMP_ROOT}/src/game/main.c")
  message(FATAL_ERROR "No decomp sources in ${DECOMP_ROOT}: run `git submodule update --init` (or set PORT_DECOMP_DIR)")
endif ()

# ---------------------------------------------------------------------------
# Aurora
# ---------------------------------------------------------------------------
# Pinned (release blocker R8, docs/link-bringup.md "Aurora pin"): without PORT_AURORA_DIR the build downloads the commit named
# in cmake/AuroraPin.cmake and checks its hash; with PORT_AURORA_DIR it uses that checkout and warns when its HEAD differs.
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/AuroraPin.cmake")
port_pin_aurora_downloads()
if (PORT_AURORA_DIR)
  port_check_aurora_checkout("${PORT_AURORA_DIR}")
  port_check_aurora_checkout_patches("${PORT_AURORA_DIR}")
else ()
  # Downloaded, hash-checked and patched (cmake/aurora-patches) by AuroraPin.cmake; add_subdirectory below adds it.
  port_fetch_pinned_aurora(_aurora_src)
  set(PORT_AURORA_DIR "${_aurora_src}")   # normal variable: every use below reads the fetched tree
  message(STATUS "port: Aurora ${PORT_AURORA_COMMIT} (pinned, patched) in ${PORT_AURORA_DIR}")
endif ()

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
  set(AURORA_ENABLE_THP ON CACHE BOOL "" FORCE)    # thp.c calls THPInit/THPVideoDecode/THPAudioDecode
  set(AURORA_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
  set(AURORA_ENABLE_EXAMPLES OFF CACHE BOOL "" FORCE)
  add_subdirectory("${PORT_AURORA_DIR}" aurora EXCLUDE_FROM_ALL)
  set(AURORA_LIBS aurora::core aurora::gx aurora::gd aurora::os aurora::pad aurora::mtx aurora::vi
                  aurora::card aurora::si aurora::ms aurora::main aurora::thp)
  if (PORT_AURORA_DVD)
    list(APPEND AURORA_LIBS aurora::dvd)
  endif ()
  include("${PORT_AURORA_DIR}/cmake/AuroraCopyRuntimeDLLs.cmake")
  port_check_aurora_downloads()
endif ()

# ---------------------------------------------------------------------------
# Decomp sources compiled for the host
# ---------------------------------------------------------------------------
file(GLOB GAME_SRC CONFIGURE_DEPENDS "${DECOMP_ROOT}/src/game/*.c")
file(GLOB HSD_SRC CONFIGURE_DEPENDS "${DECOMP_ROOT}/src/sysdolphin/baselib/*.c")

# math.c and debug.c use CodeWarrior inline asm / MSL internals; the generator
# writes patched copies (rules in tools/gen_pc_sources.py, no decomp edits). battle.c gets the cheats' battle hooks (the eight
# places where it lowers a monster's hit points, every store of a monster's energy, the two places that add experience) and
# map.c the cheats' map hooks (the clock tick, the movement step) (docs/cheats.md). card_data.c is compiled without its
# mission tables (card_data_missions.inc): they are read from the disc's main.dol at start (docs/dol-data.md). hub.c and map.c
# ask port_missions.c for a story's ending, a new mission's script and its title (new missions of mods, docs/new-missions.md).
# battle.c, map.c, card_data.c and model.c (compiled inside src/model_host.c) ask port_arenas.c about the new arenas of mods
# (docs/new-arenas.md).
set(GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/gen")
set(GEN_OUT "${GEN_DIR}/src/game/math.c" "${GEN_DIR}/src/game/battle.c" "${GEN_DIR}/src/game/map.c"
            "${GEN_DIR}/src/game/card_data.c" "${GEN_DIR}/src/game/hub.c" "${GEN_DIR}/src/game/model.c" "${GEN_DIR}/src/game/sound_if.c"
            "${GEN_DIR}/src/sysdolphin/baselib/debug.c" "${GEN_DIR}/include/sound/driver_state.h")
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_custom_command(
  OUTPUT ${GEN_OUT}
  COMMAND ${CMAKE_COMMAND} -E env "PORT_DECOMP_DIR=${DECOMP_ROOT}" ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_pc_sources.py" "${GEN_DIR}"
  DEPENDS "${DECOMP_ROOT}/src/game/math.c" "${DECOMP_ROOT}/src/game/battle.c" "${DECOMP_ROOT}/src/game/map.c"
          "${DECOMP_ROOT}/src/game/card_data.c" "${DECOMP_ROOT}/src/game/hub.c" "${DECOMP_ROOT}/src/game/model.c"
          "${DECOMP_ROOT}/src/game/sound_if.c" "${DECOMP_ROOT}/src/sysdolphin/baselib/debug.c"
          "${DECOMP_ROOT}/include/sound/driver_state.h" "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_pc_sources.py"
  COMMENT "Generating PC copies of math.c, battle.c, map.c, card_data.c, hub.c, model.c, sound_if.c, debug.c and the sound driver state header")
list(FILTER GAME_SRC EXCLUDE REGEX "/math\\.c$")
# The decomp's battle.c must not be compiled next to the generated copy: both define the same 176 symbols in one library and the
# linker takes whichever member it meets first (the generated one with MSVC, the decomp's with GNU ld, so the cheats' battle hooks
# would be silently missing on Linux).
list(FILTER GAME_SRC EXCLUDE REGEX "/battle\\.c$")
list(FILTER GAME_SRC EXCLUDE REGEX "/effect\\.c$")
list(FILTER GAME_SRC EXCLUDE REGEX "/map\\.c$")
list(FILTER GAME_SRC EXCLUDE REGEX "/card_data\\.c$")
list(FILTER GAME_SRC EXCLUDE REGEX "/hub\\.c$")
# sound_if.c: snd_play_in_group passes sd_play_a the low byte of its sound (the callee's u8; System V callees do not narrow it).
list(FILTER GAME_SRC EXCLUDE REGEX "/sound_if\\.c$")
# card_tables.c is data only (the arenas, stages, monsters, marshals, skill cards, growth, experience and card numbers): the PC build
# reads every one of those tables from the disc's main.dol at start instead (src/port_dol_data.c), so the unit is not compiled and the
# executable carries no game content (docs/dol-data.md, release blocker R1).
list(FILTER GAME_SRC EXCLUDE REGEX "/card_tables\\.c$")
list(FILTER HSD_SRC EXCLUDE REGEX "/debug\\.c$")
# Units the port replaces (see port_runtime below): dvd_host.c includes the decomp's dvd_file.c itself with
# its one asynchronous SDK call redirected, asset_host.c includes asset_path.c with two calls redirected so that
# TPL files are converted to host layout, model_host.c includes model.c with the archive parse redirected so that
# HSD model archives are converted to host layout, gxstate_host.c includes gxstate.c with one stack record padded
# (gfx_draw_main_tex_fullscreen, see the file), effect_module_host.c stands in for the REL module loader, text_host.c includes text.c
# with its two message tables redirected to writable copies (text overrides of data mods, docs/mods.md).
list(FILTER GAME_SRC EXCLUDE REGEX "/(dvd_file|asset_path|effect_module|model|gxstate|text)\\.c$")

# Everything that compiles decomp headers or sources shares one interface target.
# Include order matters: port shims, then Aurora (replaces <dolphin/*.h>), then the
# decomp (its own dolphin headers must stay behind Aurora's).
add_library(decomp_env INTERFACE)
target_include_directories(decomp_env INTERFACE
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
  ${AURORA_INCLUDE}
  "${DECOMP_ROOT}/src"
  "${DECOMP_ROOT}/include"
  "${DECOMP_ROOT}/src/sysdolphin/baselib")   # generated debug.c includes "debug.h"
target_compile_definitions(decomp_env INTERFACE
  TARGET_PC=1 AURORA=1 VERSION_GYFEA4 BUILD_VERSION=0 NDEBUG=1 _CRT_SECURE_NO_WARNINGS
  PORT_GX3D_TRACE=1)   # PORT_TRACE_GX3D wrappers (include/port_gx3d.h); inert unless the environment variable is set
# The decomp was written for CodeWarrior's C: calls to functions with no prototype
# are accepted there. clang rejects them; the warning is off here, but the effect
# module wrappers turn it into an error (on 64-bit an implicit `int` return
# truncates pointers, so every one must be fixed, not ignored).
if (MSVC)  # clang-cl
  target_compile_options(decomp_env INTERFACE /FI "${CMAKE_CURRENT_SOURCE_DIR}/include/port_prelude.h" /w
    /clang:-Wno-implicit-function-declaration)
else ()
  target_compile_options(decomp_env INTERFACE -include "${CMAKE_CURRENT_SOURCE_DIR}/include/port_prelude.h" -w -fms-extensions
    -Wno-implicit-function-declaration)
endif ()

add_library(decomp_game STATIC ${GAME_SRC} ${HSD_SRC} "${GEN_DIR}/src/game/math.c" "${GEN_DIR}/src/game/battle.c"
  "${GEN_DIR}/src/game/map.c" "${GEN_DIR}/src/game/card_data.c" "${GEN_DIR}/src/game/hub.c" "${GEN_DIR}/src/game/sound_if.c"
  "${GEN_DIR}/src/sysdolphin/baselib/debug.c")
set_target_properties(decomp_game PROPERTIES C_STANDARD 11 C_EXTENSIONS ON)
target_link_libraries(decomp_game PUBLIC decomp_env)
# main.c is `void main(void)` with the frame loop inside; the port supplies its own
# loop (tick accumulator, Aurora events), so rename the game's entry point.
set_source_files_properties("${DECOMP_ROOT}/src/game/main.c" PROPERTIES COMPILE_DEFINITIONS "main=game_main_original")
# pad.c calls PADClamp on a single PADStatus; the SDK function clamps four channels and overruns the local. The shim also picks the
# clamp: Aurora's for a device, the SDK's own (src/sdk_padclamp.c compiles the decomp's PadClamp.c) for injected input (input.md).
set_source_files_properties("${DECOMP_ROOT}/src/game/pad.c" PROPERTIES COMPILE_DEFINITIONS "PADClamp=port_PADClamp_one")
# HSD's pad read goes through port_PADRead (src/port_input.c): no START while Alt is held (Alt+Enter is the fullscreen toggle).
set_source_files_properties("${DECOMP_ROOT}/src/sysdolphin/baselib/controller.c" PROPERTIES COMPILE_DEFINITIONS "PADRead=port_PADRead")
# The map scene asks map_sphere_visible whether a unit is in view before it draws its marker; the test knows only the 4:3 picture.
# The redirected version (src/port_widescreen_game.c) widens its x limit on a widescreen display.
set_source_files_properties("${GEN_DIR}/src/game/map.c" PROPERTIES COMPILE_DEFINITIONS "map_sphere_visible=port_on_screen_wide")
# The selection cursor (hud_draw_tile_cursor) is drawn by the wrapper in src/port_widescreen_game.c, which tells the display layer that the
# prims it submits are the cursor's (they must not join two HUD windows into one group; docs/display.md, "Anchor changes").
set_source_files_properties("${DECOMP_ROOT}/src/game/hud.c" PROPERTIES COMPILE_DEFINITIONS "hud_draw_tile_cursor=port_hud_cursor_orig")
# tobj.c asks for the inverse of the current camera's view only when it builds a shadow receiver's texture matrix (TEX_COORD_SHADOW).
# The redirected version (src/port_shadow_gx.c) marks the load that follows as a shadow matrix, which frame generation interpolates
# with the shadow pass (docs/frame-rate.md, "Shadows").
set_source_files_properties("${DECOMP_ROOT}/src/sysdolphin/baselib/tobj.c" PROPERTIES COMPILE_DEFINITIONS "HSD_CObjGetInvViewingMtxPtrDirect=port_shadow_inv_view")
# game_init's first scene switch (the title) goes through port_boot_scene_switch (src/port_debug_menu.c), which starts in the
# original debug menu (scene -1) instead when dev.debug_menu_boot is set: the PC form of the console patch li r3, 8 -> li r3, -1
# (docs/debug-menu.md).
set_source_files_properties("${DECOMP_ROOT}/src/game/sys_init.c" PROPERTIES COMPILE_DEFINITIONS "scene_switch=port_boot_scene_switch")

# The static data tables the game reads by name (`monster_defs`, `arena_defs`, `mission_defs`, `start_units`, ...) are defined by the
# port as writable arrays (src/port_data_tables.c), filled from the disc's main.dol at start (src/port_dol_data.c); the decomp's
# card_tables.c and the tables of card_data.c are not compiled (above).

# The event script player (event.c) reads its commands and their offset table through the two DOL symbols below; the port
# defines them as writable copies (src/port_events.c) so that a mod can provide a replacement block (docs/mods.md).
set_source_files_properties("${DECOMP_ROOT}/src/game/event.c" PROPERTIES COMPILE_DEFINITIONS
  "evt_commands=port_evt_code;evt_offsets=port_evt_offsets")

# GfxPrim.next is a 32-bit handle on the PC (gxstate.h under TARGET_PC, docs/prim-handles.md). Every
# store of NULL into a link slot (`q.hdr.next = NULL`) and the one texture pointer stored into a layer slot
# (`q.layer.tex`, title.c) has a guarded TARGET_PC form in the decomp source, so no file needs
# -Wno-int-conversion any more: clang's default error for an integer-from-pointer conversion is active
# everywhere, and a new prim builder that stores a pointer (or NULL) into a handle slot fails to compile
# here until it gets the guard. See "int-conversion audit" in prim-handles.md.

# The Konami sound driver (src/sound, C++). It calls AX/AXFX/AR/ARQ/AI/DVD, of which Aurora has only AR/ARQ/DVD,
# and those complete on the wrong thread or too early for the driver. The port provides a host audio
# (docs/sound-host.md): AX voice emulation (src/snd_ax.cpp), DVD reads and ARAM copies with completions
# on the main thread (src/snd_host.cpp), AI/AXFX stand-ins (src/audio_stubs.c); the mixer behind the voices
# (src/snd_mix.cpp) and the SDL3 output with its WAV dump (src/audio_out.cpp) are in docs/audio.md.
#
# Two build-time adaptations, neither edits a decomp file:
#   - the driver's state header is generated with a 32-bit voice handle and host-correct row views
#     (tools/gen_pc_sources.py), and the generated directory goes in front of the decomp's include path;
#   - DVDReadAsyncPrio is renamed to port_snd_DVDReadAsyncPrio in the driver units, so its reads are served on
#     the main thread (snd_host.cpp) instead of Aurora's disc worker.
#
# CodeWarrior does not decorate the names of C++ global variables, and the decomp refers to them by
# their `lbl_`/`fn_` address names from several units (some of them defined outside the file's
# `extern "C"` blocks, e.g. the script tables of sd_init.cpp). MSVC-ABI clang mangles variables, so
# each unit is compiled through a generated wrapper that puts the whole file in C linkage. The decomp
# sources stay untouched.
file(GLOB SOUND_SRC CONFIGURE_DEPENDS "${DECOMP_ROOT}/src/sound/*.cpp")
set(SOUND_WRAPPERS "")
foreach (src IN LISTS SOUND_SRC)
  get_filename_component(name "${src}" NAME)
  set(wrapper "${CMAKE_CURRENT_BINARY_DIR}/gen/sound/${name}")
  file(GENERATE OUTPUT "${wrapper}" CONTENT "// Generated by CMakeLists.txt: ${name} with C linkage for every symbol.\nextern \"C\" {\n#include \"${src}\"\n}\n")
  list(APPEND SOUND_WRAPPERS "${wrapper}")
endforeach ()
add_library(decomp_sound STATIC ${SOUND_WRAPPERS})
set_target_properties(decomp_sound PROPERTIES CXX_STANDARD 20 CXX_EXTENSIONS ON)
target_link_libraries(decomp_sound PUBLIC decomp_env)
target_include_directories(decomp_sound BEFORE PRIVATE "${GEN_DIR}/include")
# sd_shutdown (driver shutdown) waits in a bare loop for voices that only AX frames can free; the console runs those
# frames from an interrupt. The driver's own definition is renamed and the port defines sd_shutdown around it
# (snd_host.cpp: port_snd_shutdown_wrapper), see docs/audio.md "Driver shutdown".
target_compile_definitions(decomp_sound PRIVATE DVDReadAsyncPrio=port_snd_DVDReadAsyncPrio
                           sd_shutdown=port_snd_driver_shutdown)
# The generated header comes from the same custom command as math.c and debug.c.
set_source_files_properties(${SOUND_WRAPPERS} PROPERTIES OBJECT_DEPENDS "${GEN_DIR}/include/sound/driver_state.h")
# CodeWarrior accepts `case -1:` on an unsigned switch value; C++11 calls it a narrowing error.
if (MSVC)
  target_compile_options(decomp_sound PRIVATE /clang:-Wno-c++11-narrowing)
else ()
  target_compile_options(decomp_sound PRIVATE -Wno-c++11-narrowing)
endif ()

# ---------------------------------------------------------------------------
# Effect modules (the REL modules of effect/*_MODULE.MRG, decompiled in src/effect)
# ---------------------------------------------------------------------------
# Every module whose C source is complete runs on the host in place of the console's REL image
# (docs/effects.md). The generator (tools/gen_effect_modules.py) decides which modules are complete, writes
# one wrapper per module that renames the retail entry points `_prolog`/`_epilog`/`_unresolved`, and the
# (kind, id) table the loader (src/effect_module_host.c) looks modules up in. It runs at configure time, so
# CMake reconfigures when a module source changes (a module that becomes complete joins the build by itself).
# The module sources store NULL into the 32-bit prim link slots (`q.hdr.next = NULL`, GfxLink is a u32 on the
# PC), which clang rejects as an int conversion: the generator checks that every such store is NULL, and the
# library builds with -Wno-int-conversion (the rest of the decomp has no such flag any more).
set(EFFECT_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/gen/effect_modules")
file(GLOB EFFECT_MODULE_SRC CONFIGURE_DEPENDS "${DECOMP_ROOT}/src/effect/*.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${EFFECT_MODULE_SRC}
             "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_effect_modules.py")
execute_process(COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_effect_modules.py"
                --root "${DECOMP_ROOT}" --out "${EFFECT_GEN_DIR}"
                RESULT_VARIABLE EFFECT_GEN_RESULT ERROR_VARIABLE EFFECT_GEN_LOG)
if (NOT EFFECT_GEN_RESULT EQUAL 0)
  message(FATAL_ERROR "gen_effect_modules.py failed:
${EFFECT_GEN_LOG}")
endif ()
message(STATUS "${EFFECT_GEN_LOG}")
include("${EFFECT_GEN_DIR}/effect_modules.cmake")
add_library(decomp_effects STATIC ${PORT_EFFECT_WRAPPERS} "${EFFECT_GEN_DIR}/effect_modules_gen.c")
set_target_properties(decomp_effects PROPERTIES C_STANDARD 11 C_EXTENSIONS ON)
target_link_libraries(decomp_effects PUBLIC decomp_env)
target_include_directories(decomp_effects PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
if (MSVC)
  target_compile_options(decomp_effects PRIVATE /clang:-Wno-int-conversion "SHELL:/FI \"${CMAKE_CURRENT_SOURCE_DIR}/include/port_effect_prelude.h\"")
else ()
  target_compile_options(decomp_effects PRIVATE -Wno-int-conversion "SHELL:-include \"${CMAKE_CURRENT_SOURCE_DIR}/include/port_effect_prelude.h\"")
endif ()
# A call to a function with no prototype is an error in the effect modules (port rule 1). decomp_env silences the warning for the rest of
# the decomp, but in an effect body an implicit `int __frsqrte()` made fx_sqrtf return infinity on the host and every effect that aims
# from it (the funnel and beam families, the tails, the bolts) pointed level instead of at its target (docs/effects.md, "The
# aim of the effects"). The source-file option comes after decomp_env's -Wno-implicit-function-declaration, so it wins. (Only the module
# wrappers: effect_layout_asserts.c includes fxlib.h without the game declarations and never emits the inline bodies.)
set(EFFECT_MODULE_WRAPPERS ${PORT_EFFECT_WRAPPERS})
list(FILTER EFFECT_MODULE_WRAPPERS EXCLUDE REGEX "effect_layout_asserts\\.c$")
if (MSVC)
  set_source_files_properties(${EFFECT_MODULE_WRAPPERS}
                              PROPERTIES COMPILE_OPTIONS "/clang:-Werror=implicit-function-declaration")
else ()
  set_source_files_properties(${EFFECT_MODULE_WRAPPERS}
                              PROPERTIES COMPILE_OPTIONS "-Werror=implicit-function-declaration")
endif ()

# ---------------------------------------------------------------------------
# Port-side glue and tests
# ---------------------------------------------------------------------------
add_library(port_glue STATIC src/compat.c src/hsd_glue.c src/gx_chan.c src/port_settings.c src/port_paths.c src/port_card.c src/port_card_check.cpp src/port_debug.c src/port_display.c src/port_test_window.c src/port_display_gx.c src/port_gx_copy.c
                             src/port_disc.c src/port_sha256.c)
target_link_libraries(port_glue PUBLIC decomp_env port_dat)
if (AURORA_LIBS)
  target_link_libraries(port_glue PUBLIC ${AURORA_LIBS})
endif ()
# port_disc.c reads the disc header and hashes the whole disc through nod, the disc reader Aurora's DVD layer is built on
# (release blockers R2 and R3, docs/release-checklist.md).
# Aurora finds nod in its own directory scope (imported targets are not global), so the port looks the package up again.
if (AURORA_LIBS AND PORT_AURORA_DVD AND NOT TARGET nod::nod)
  include(FetchContent)
  FetchContent_GetProperties(nod_prebuilt)
  if (nod_prebuilt_POPULATED)
    set(_port_saved_bsl "${BUILD_SHARED_LIBS}")
    if (AURORA_NOD_LINKAGE STREQUAL "static")
      set(BUILD_SHARED_LIBS OFF)
    else ()
      set(BUILD_SHARED_LIBS ON)
    endif ()
    find_package(nod CONFIG PATHS "${nod_prebuilt_SOURCE_DIR}" NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
    set(BUILD_SHARED_LIBS "${_port_saved_bsl}")
  endif ()
endif ()
if (TARGET nod::nod)
  target_link_libraries(port_glue PRIVATE nod::nod)
  target_compile_definitions(port_glue PRIVATE PORT_HAVE_NOD=1)
else ()
  message(WARNING "nod not found: the disc header check and Verify disc are left out of this build")
endif ()

# SDK symbols that Aurora declares but does not define (OS threads and interrupts, reporting, VI
# retrace, a few GX calls) and silent stand-ins for AX/AXFX/AI and two ARAM calls. Each file says
# which parts are real and which are TODO(port-runtime) placeholders.
add_library(port_sdk STATIC src/sdk_os.c src/sdk_vi.c src/sdk_gx.c src/audio_stubs.c src/port_time.c
                            src/snd_ax.cpp src/snd_ai.cpp src/snd_mix.cpp src/snd_host.cpp src/audio_out.cpp)
target_link_libraries(port_sdk PUBLIC decomp_env)
if (AURORA_LIBS)
  # audio_out.cpp opens an SDL3 playback device (Aurora's SDL; aurora::core links it publicly).
  target_link_libraries(port_sdk PUBLIC aurora::core)
endif ()
# snd_host.cpp includes the generated host copy of the driver's state header.
target_include_directories(port_sdk BEFORE PRIVATE "${GEN_DIR}/include")
set_source_files_properties(src/snd_host.cpp PROPERTIES OBJECT_DEPENDS "${GEN_DIR}/include/sound/driver_state.h")
set_target_properties(port_sdk PROPERTIES CXX_STANDARD 20 CXX_EXTENSIONS ON)

# The port's replacements of game units (host DVD loader, effect module stub) and its main loop.
# The settings menu (Dear ImGui through Aurora's own integration). It is C++ and sees only Aurora, SDL, ImGui and the port's plain-C headers
# (settings, input, audio, debug switches, card), not the decomp's shims: no decomp_env, so none of the game prelude or the
# redirected <dolphin/*.h>. docs/settings-menu.md.
set(VERSION_DIR "${CMAKE_CURRENT_BINARY_DIR}/version")
file(MAKE_DIRECTORY "${VERSION_DIR}")
add_custom_target(port_version
  COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_version.py" "${VERSION_DIR}/port_version.h" "${CMAKE_CURRENT_SOURCE_DIR}"
  BYPRODUCTS "${VERSION_DIR}/port_version.h"
  COMMENT "Writing port_version.h (git describe)")
if (AURORA_LIBS)
  # The menu's fonts (third_party/fonts: Atkinson Hyperlegible Next, OFL; a subset of the Lucide icons, ISC) are compiled into the
  # program as byte arrays, so it needs no font files next to it and is the same on every platform.
  set(_menu_font_dir "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fonts")
  set(_menu_font_files "${_menu_font_dir}/AtkinsonHyperlegibleNext-Regular.ttf" "${_menu_font_dir}/AtkinsonHyperlegibleNext-SemiBold.ttf"
                       "${_menu_font_dir}/lucide-menu.ttf")
  set(_menu_fonts_c "${CMAKE_CURRENT_BINARY_DIR}/gen/port_menu_fonts.c")
  add_custom_command(OUTPUT "${_menu_fonts_c}"
    COMMAND ${CMAKE_COMMAND} -DOUT=${_menu_fonts_c}
            "-DFILES=port_menu_font_regular=${_menu_font_dir}/AtkinsonHyperlegibleNext-Regular.ttf;port_menu_font_semibold=${_menu_font_dir}/AtkinsonHyperlegibleNext-SemiBold.ttf;port_menu_font_icons=${_menu_font_dir}/lucide-menu.ttf"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_files.cmake"
    DEPENDS ${_menu_font_files} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_files.cmake"
    COMMENT "Embedding the menu's fonts"
    VERBATIM)   # the -DFILES list's semicolons stay inside one argument (a POSIX shell would end the command there)
  add_library(port_menu STATIC src/port_menu.cpp src/port_menu_theme.cpp src/port_menu_shell.cpp src/port_menu_controls.cpp src/port_menu_dev.cpp src/port_menu_mods.cpp src/port_menu_cheats.cpp src/port_menu_story.cpp src/port_menu_versus_check.cpp src/port_mouse.cpp
                        src/port_versus_ui.cpp src/port_menu_versus.cpp src/port_menu_replay.cpp src/port_vs_view_ui.cpp src/port_vs_cam_ui.cpp "${_menu_fonts_c}")
  set_target_properties(port_menu PROPERTIES CXX_STANDARD 20 CXX_EXTENSIONS OFF)
  target_include_directories(port_menu PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" ${AURORA_INCLUDE} "${VERSION_DIR}")
  target_link_libraries(port_menu PUBLIC aurora::core)
  add_dependencies(port_menu port_version)

  # The flight recorder (docs/flight-recorder.md): a ring of the last seconds of presented frames, read back from the GPU through
  # Aurora's encoder-task extension point. It includes ONE Aurora-internal header (lib/webgpu/gpu.hpp, for the texture the picture is
  # resolved into), so it is tied to this Aurora version. Like the menu it is its own library: C++20, no decomp prelude or header shims.
  add_library(port_flight STATIC src/port_flight.cpp src/port_flight_save.cpp src/port_menu_flight.cpp src/port_gpu_info.cpp)
  set_target_properties(port_flight PROPERTIES CXX_STANDARD 20 CXX_EXTENSIONS OFF)
  target_include_directories(port_flight PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" ${AURORA_INCLUDE} "${PORT_AURORA_DIR}/lib")
  target_link_libraries(port_flight PUBLIC aurora::core PRIVATE aurora::gx)
  if (TARGET ZLIB::ZLIB)
    target_link_libraries(port_flight PRIVATE ZLIB::ZLIB)
    target_compile_definitions(port_flight PRIVATE PORT_FLIGHT_HAVE_ZLIB=1)
  endif ()
endif ()

# The network layer of online versus (docs/netcore.md): ENet and Monocypher (cmake/NetLibs.cmake), the transport, the handshake and the
# lockstep. Plain C without the decomp prelude, like the menu: it sees only its libraries and the port's plain headers (port_time.h).
# The game side (the pad hook, the loop's stall path, the test hooks) is port_net_game.c in port_runtime.
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/NetLibs.cmake")
add_library(port_net STATIC src/port_net.c src/port_net_lockstep.c src/port_net_selftest.c)
target_include_directories(port_net PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(port_net PRIVATE enet monocypher)
if (WIN32)
  target_link_libraries(port_net PRIVATE bcrypt iphlpapi)   # BCryptGenRandom: the key pairs, the salt and the join code; the Host panel's addresses
  target_compile_definitions(port_net PRIVATE _CRT_SECURE_NO_WARNINGS)
endif ()
# Automatic port mapping on the host's router (docs/upnp.md): miniupnpc on a background thread, and its self test with a mock router
# on 127.0.0.1. Plain C like port_net.
add_library(port_upnp STATIC src/port_upnp.c src/port_upnp_selftest.c)
target_include_directories(port_upnp PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(port_upnp PRIVATE libminiupnpc-static)
if (WIN32)
  target_link_libraries(port_upnp PRIVATE ws2_32)
  target_compile_definitions(port_upnp PRIVATE _CRT_SECURE_NO_WARNINGS _WINSOCK_DEPRECATED_NO_WARNINGS)
else ()
  find_package(Threads REQUIRED)
  target_link_libraries(port_upnp PRIVATE Threads::Threads)
endif ()

add_library(port_runtime STATIC src/dvd_host.c src/asset_host.c src/model_host.c src/gxstate_host.c src/effect_module_host.c src/port_loop.c src/port_screenshot.c src/port_selftest.c src/port_selftest_tpl.c src/port_selftest_model.c src/port_selftest_ik.c src/port_selftest_files.c src/port_selftest_tables.c src/port_selftest_lights.c src/port_selftest_div.c src/port_selftest_battle_bits.c src/file_convert.c src/script_layout.c src/port_selftest_input.c src/port_selftest_snd.cpp src/port_debug_prims.c src/port_debug_models.c src/port_layout_check.c src/decomp_shims.c src/sdk_padclamp.c src/port_input.c src/gx3d_trace.c src/port_widescreen_game.c src/port_selftest_display.c src/port_selftest_menu.c src/thp_host.c src/thp_convert.c src/port_selftest_thp.c src/port_autoplay.c src/port_framegen.c src/port_framegen_inst.c src/port_framegen_offline.c src/port_fifo_tap.cpp src/port_shadow_gx.c src/port_selftest_framegen.c
                            src/port_mods.c src/port_mods_layouts.c src/port_mods_fs.c src/port_selftest_mods.c src/port_toml.c src/port_mods_validate.c src/port_arena_check.c src/port_engage.c src/port_enemy_routes.c src/port_selftest_routes.c src/port_events.c src/port_dol_data.c src/port_selftest_doldata.c src/port_data_tables.c src/text_host.c src/port_mods_data.c src/port_monsters.c src/port_missions.c src/port_stages.c src/port_arenas.c src/port_props.c src/port_props_build.c src/port_texref.c src/port_selftest_props.c src/port_selftest_vground.c src/port_fx_skin.c src/port_selftest_monsters.c src/port_selftest_newmission.c src/port_selftest_nmpolish.c src/port_selftest_stages.c src/port_selftest_arena.c src/port_selftest_newarena.c src/port_selftest_engage.c src/port_selftest_fxskin.c src/port_selftest_moddata.c src/port_selftest_effects.c src/effect_host.c src/port_fx_gallery.c
                            src/port_mouse_game.c src/port_mouse_ui.c src/port_selftest_mouse.c src/port_selftest_flight.c src/port_selftest_crash.c src/port_selftest_startup.c src/port_selftest_card.cpp src/port_selftest_gxcopy.c src/port_pipeline_seed.c src/port_shadermsg.c src/port_cardjump.c src/port_selftest_cardjump.c
                            src/port_fastfwd.c src/port_cheats.c src/port_cheats_world.c src/port_selftest_fastfwd.c src/port_selftest_cheats.c
                            src/port_selftest_cheats2.c src/port_debug_menu.c
                            src/port_mission_select.c src/port_selftest_missionsel.c
                            src/port_versus.c src/port_versus_record.c src/port_selftest_versus.c src/port_state_hash.c src/port_game_rand.c
                            src/port_manifest.c src/port_manifest_compare.c src/port_selftest_manifest.c
                            src/port_net_game.c
                            src/port_vs_online.c src/port_relaunch.c src/port_vs_replay.c src/port_vs_view.c src/port_vs_cam.c src/port_menu_sound.c)
# the versus manifest and the online lobby's handshake name this build's version (the generated port_version.h)
set_source_files_properties(src/port_manifest.c src/port_vs_online.c src/port_vs_replay.c PROPERTIES INCLUDE_DIRECTORIES "${VERSION_DIR}")
add_dependencies(port_runtime port_version)
# Aurora's private card header for the card self test's referee (port_selftest_card.cpp: lib/card/CardGciFolder.hpp)
if (PORT_AURORA_DIR)
  set_source_files_properties(src/port_selftest_card.cpp PROPERTIES INCLUDE_DIRECTORIES "${PORT_AURORA_DIR}")
endif ()
target_link_libraries(port_runtime PUBLIC decomp_env port_sdk port_dat port_net port_upnp)
# model_host.c includes the generated model.c (tools/gen_pc_sources.py: the new arenas' offset tables)
set_source_files_properties(src/model_host.c PROPERTIES INCLUDE_DIRECTORIES "${GEN_DIR}" OBJECT_DEPENDS "${GEN_DIR}/src/game/model.c")

# PNG pictures of mods (effect skins, docs/mods.md "Mods, stage 3b"): libpng is the copy Aurora builds for itself (aurora_gx links
# PNG::PNG), so the port adds no dependency of its own. Its own small library, without the decomp prelude, so png.h sees plain headers.
add_library(port_png STATIC src/port_png.c)
if (TARGET PNG::PNG)
  target_link_libraries(port_png PRIVATE PNG::PNG)
  target_compile_definitions(port_png PRIVATE PORT_HAVE_PNG=1)
endif ()
target_link_libraries(port_runtime PUBLIC port_png)
if (AURORA_LIBS)
  target_link_libraries(port_runtime PUBLIC ${AURORA_LIBS} port_flight)
endif ()
if (WIN32)
  target_link_libraries(port_runtime PUBLIC winmm)
endif ()

# The tables the decomp declares but does not define (the text bank, the font, the event scripts: dtk-extracted data in the console
# build) are read from the disc image's main.dol at start (src/port_dol_data.c, src/port_events.c), like every other game table: the
# build reads no main.dol and the executable carries no game content (docs/dol-data.md).

# Type-description archive loader and its host test. The descriptor tables are generated from the DAT_*
# annotations of the decomp headers (tools/gen_dat_types.py, input tools/dat_types.toml) into the build
# directory whenever one of those headers changes; the generator runs clang over them, so it needs the
# compiler's own MSVC environment (the same one this build runs in). The test links the decomp's own
# archive.c (unmodified) to show what the stock loader does on the host.
set(DAT_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/dat_gen")
file(GLOB_RECURSE DAT_GEN_HEADERS CONFIGURE_DEPENDS "${DECOMP_ROOT}/include/*.h" "${DECOMP_ROOT}/src/*.h")
set(DAT_GEN_ARGS --out-dir "${DAT_GEN_DIR}" --clang "${CMAKE_C_COMPILER}")
if (PORT_AURORA_DIR)
  list(APPEND DAT_GEN_ARGS --aurora "${PORT_AURORA_DIR}")
endif ()
add_custom_command(
  OUTPUT "${DAT_GEN_DIR}/dat_types_gen.c" "${DAT_GEN_DIR}/dat_types_gen.h"
  COMMAND ${CMAKE_COMMAND} -E env "PORT_DECOMP_DIR=${DECOMP_ROOT}" ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_dat_types.py" ${DAT_GEN_ARGS}
          --listing "${DAT_GEN_DIR}/dat_types_listing.txt"
  DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_dat_types.py" "${CMAKE_CURRENT_SOURCE_DIR}/tools/dat_types.toml"
          "${CMAKE_CURRENT_SOURCE_DIR}/include/port_prelude.h" ${DAT_GEN_HEADERS}
  COMMENT "Generating archive type descriptors from the DAT_* annotations")
add_library(port_dat STATIC src/dat_convert.c src/dat_helpers.c src/tpl_convert.c "${DAT_GEN_DIR}/dat_types_gen.c")
target_link_libraries(port_dat PUBLIC decomp_env)
target_include_directories(port_dat PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src" "${DAT_GEN_DIR}")

# The HSD code runs matrix math through Aurora's (plain C) mtx library; compile it in
# directly so the test also works for the 32-bit build, where Aurora itself is not built.
file(GLOB AURORA_MTX_SRC CONFIGURE_DEPENDS "${PORT_AURORA_DIR}/lib/dolphin/mtx/*.c")
add_executable(archive_test src/archive_test.c ${AURORA_MTX_SRC})
# decomp_game provides the stock HSD loader (archive.c) and the HSD object code the test runs on
# the converted data. The remaining SDK references (GX, OS, VI...) are not needed by the code
# paths the test executes; unresolved symbols are tolerated at link time on purpose.
target_link_libraries(archive_test PRIVATE port_dat decomp_game decomp_env)
if (MSVC)
  target_link_options(archive_test PRIVATE /FORCE:UNRESOLVED)
else ()
  # (not position independent: in a PIE, GNU ld leaves an ignored symbol as a PLT entry the loader refuses)
  target_link_options(archive_test PRIVATE -no-pie -Wl,--unresolved-symbols=ignore-all)
endif ()

# ---------------------------------------------------------------------------
# The game executable (x64, links against Aurora)
# ---------------------------------------------------------------------------
if (AURORA_LIBS)
  # A windowed program (no console window of its own; SDL's WinMain calls Aurora's main). Log output goes to the
  # pipe or terminal the parent passes (src/win_console.c).
  add_executable(yugioh_fk WIN32 src/pc_main.c src/crash_handler.c src/crash_handler_posix.c src/win_console.c)
  target_include_directories(yugioh_fk PRIVATE ${AURORA_INCLUDE})
  # pc_main.c names the build's version (--version, crash reports, the online handshake) from the generated port_version.h
  set_source_files_properties(src/pc_main.c PROPERTIES INCLUDE_DIRECTORIES "${VERSION_DIR}")
  add_dependencies(yugioh_fk port_version)
  if (WIN32)
    target_link_libraries(yugioh_fk PRIVATE dbghelp)
  elseif (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # crash_handler_posix.c names stack frames with dladdr(): -rdynamic puts the executable's functions in its dynamic symbol table.
    set_target_properties(yugioh_fk PROPERTIES ENABLE_EXPORTS ON)
    set_source_files_properties(src/crash_handler_posix.c PROPERTIES COMPILE_DEFINITIONS _GNU_SOURCE=1)   # before the prelude's headers: dladdr, REG_RIP
    find_package(Threads REQUIRED)
    target_link_libraries(yugioh_fk PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
  endif ()
  if (MSVC)
    target_link_libraries(yugioh_fk PRIVATE decomp_effects decomp_game decomp_sound port_runtime port_menu port_glue port_sdk port_net ${AURORA_LIBS})
  else ()
    # The game and port libraries call each other both ways (game code calls port hooks, the port calls game functions). The MSVC linker
    # searches every library again until nothing new resolves; GNU ld reads each archive once, so they go into one rescanned group.
    target_link_libraries(yugioh_fk PRIVATE
      "$<LINK_GROUP:RESCAN,decomp_effects,decomp_game,decomp_sound,port_runtime,port_menu,port_flight,port_glue,port_sdk,port_dat,port_png,port_net>"
      ${AURORA_LIBS})
  endif ()
  if (MSVC)
    target_link_options(yugioh_fk PRIVATE /errorlimit:0)   # list every unresolved symbol, not the first 20
  endif ()
  aurora_copy_runtime_dlls(yugioh_fk)

  # Aurora's starter pipeline cache (docs/pipeline-seed.md): the listing data/pipeline_seed.txt (GX pipeline configurations only) becomes
  # initial_pipeline_cache.db next to the program. Aurora merges it into the player's pipeline_cache.db at start and compiles every listed
  # pipeline in the background, so a first play does not skip draws while they compile. Regenerate the listing when the Aurora pin changes.
  set(PIPELINE_SEED_LISTING "${CMAKE_CURRENT_SOURCE_DIR}/data/pipeline_seed.txt")
  set(PIPELINE_SEED_DB "${CMAKE_CURRENT_BINARY_DIR}/initial_pipeline_cache.db")
  add_custom_command(
    OUTPUT "${PIPELINE_SEED_DB}"
    COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tools/pipeline_seed.py" build "${PIPELINE_SEED_LISTING}"
            --gx-enum "${PORT_AURORA_DIR}/include/dolphin/gx/GXEnum.h" -o "${PIPELINE_SEED_DB}"
    DEPENDS "${PIPELINE_SEED_LISTING}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/pipeline_seed.py" "${PORT_AURORA_DIR}/include/dolphin/gx/GXEnum.h"
    COMMENT "Building initial_pipeline_cache.db (Aurora's starter pipeline cache)"
    VERBATIM)
  add_custom_target(pipeline_seed ALL DEPENDS "${PIPELINE_SEED_DB}")
  add_dependencies(yugioh_fk pipeline_seed)   # building only the game (pcbuild.py build yugioh_fk, "Making a release") makes it too
endif ()

# ---------------------------------------------------------------------------
# The Falsebound Kingdom Toolkit (viewer, extractor, importer, disc patcher; fk_isotool is its command-line twin): separate programs in
# their own repository (toolkit/README.md), ignored by this repository. When it is checked out at toolkit/ it builds as part of this project; without it nothing changes.
# ---------------------------------------------------------------------------
if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/toolkit/CMakeLists.txt")
  add_subdirectory(toolkit)
endif ()
