# fk_modelview: model viewer and extractor for Yu-Gi-Oh! The Falsebound Kingdom (README.md). A separate program and its own
# repository; for now it builds inside the PC port's CMake project (port/CMakeLists.txt adds this directory when it exists).
# It reads the disc itself (nod), converts model archives with the port's converter (port_dat), draws them with the game's own
# HSD library (decomp_game, only the HSD objects the linker needs) through Aurora, and exports glTF and PNG.
get_filename_component(MV_PORT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)

add_library(mv_core STATIC
  mv_disc.c mv_catalog.c mv_scene.c mv_model.c mv_export.c
  mv_texdec.c mv_tpl.c mv_glue.c
  "${MV_PORT_DIR}/src/gx_chan.c" "${MV_PORT_DIR}/src/sdk_gx.c" "${MV_PORT_DIR}/src/sdk_os.c")
target_link_libraries(mv_core PUBLIC decomp_env port_dat ${AURORA_LIBS})
target_include_directories(mv_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
add_executable(fk_modelview WIN32 mv_main.cpp "${MV_PORT_DIR}/src/win_console.c" "${MV_PORT_DIR}/src/port_screenshot.c")
set_target_properties(fk_modelview PROPERTIES CXX_STANDARD 20 CXX_EXTENSIONS OFF
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
target_include_directories(fk_modelview PRIVATE "${MV_PORT_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}" ${AURORA_INCLUDE})
target_link_libraries(fk_modelview PRIVATE mv_core decomp_game ${AURORA_LIBS})
if (MSVC)
  target_link_options(fk_modelview PRIVATE /errorlimit:0)
endif ()
aurora_copy_runtime_dlls(fk_modelview)
