# The Aurora version the port builds against, and the downloads Aurora's own CMake leaves without a hash (release blocker R8,
# docs/link-bringup.md "Aurora pin"). Bump all of it together: a new Aurora commit usually comes with new Dawn/SDL3/nod tags.
# A pin change also regenerates the starter pipeline cache (tools/make_pipeline_seed.py, docs/pipeline-seed.md): its
# rows are Aurora's pipeline configuration bytes at this commit.
#
# Every value below can be checked from public sources: the Aurora archive is GitHub's tarball of that commit, the package
# hashes are the sha256 digests GitHub lists for the release assets (and the ones the review build downloaded, 2026-10-29).
include_guard(GLOBAL)
set(PORT_PIN_CMAKE_DIR "${CMAKE_CURRENT_LIST_DIR}")

set(PORT_AURORA_COMMIT "77997d4591df5196bd81e5cc758a430864111988")   # encounter/aurora main, 2026-10-02 (#261)
set(PORT_AURORA_URL "https://github.com/encounter/aurora/archive/${PORT_AURORA_COMMIT}.tar.gz")
set(PORT_AURORA_SHA256 "9ec4c90a2f98968f80e12325ba3e39109b7f8441aaa79d2258ae4968dea0dfc3")

# The versions Aurora ${PORT_AURORA_COMMIT} names in cmake/AuroraDependencyVersions.cmake (checked after Aurora is added).
set(PORT_PIN_DAWN_VERSION "v20260807.225922")
set(PORT_PIN_SDL3_VERSION "3.4.10")
set(PORT_PIN_NOD_VERSION "v2.0.0-alpha.12")

# Aurora downloads these with a fixed URL but no URL_HASH. FetchContent keeps the first declaration of a name and ignores later
# ones, so declaring them here, before add_subdirectory(aurora), with Aurora's own URL and options plus a hash makes the download
# checked without changing Aurora. Windows x64 and Linux x64; other platforms fall through to Aurora's declarations.
macro(port_pin_aurora_downloads)
  include(FetchContent)
  if (WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|arm64|aarch64")
    FetchContent_Declare(dawn_prebuilt
      URL "https://github.com/encounter/dawn/releases/download/${PORT_PIN_DAWN_VERSION}/dawn-windows-amd64.tar.gz"
      URL_HASH SHA256=42a7a295c87b2e8a36312e2f84a5823aac63325e8e1d271bc7ced6f83bfb075f
      DOWNLOAD_EXTRACT_TIMESTAMP FALSE)
    FetchContent_Declare(sdl3_prebuilt
      URL "https://github.com/encounter/sdl3-build/releases/download/v${PORT_PIN_SDL3_VERSION}/SDL3-windows-amd64.tar.gz"
      URL_HASH SHA256=5a641c2355b4cf3e710662f1b29d1255448ca55d9f34f1c62cd29668eaa3aabb
      DOWNLOAD_EXTRACT_TIMESTAMP FALSE)
    FetchContent_Declare(nod_prebuilt
      URL "https://github.com/encounter/nod/releases/download/${PORT_PIN_NOD_VERSION}/libnod-windows-x86_64.tar.gz"
      URL_HASH SHA256=c9dfecf8e52066a5222f3cb1cad18d0740c958ce65bf60cb84e780a3856ed881
      DOWNLOAD_EXTRACT_TIMESTAMP FALSE
      EXCLUDE_FROM_ALL)
  elseif (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
    # Linux x64 (docs/linux.md "Making a Linux release"): the same releases' Linux packages. SDL3 has no Linux package; Aurora
    # builds it from the SDL source tarball (provider "vendor", with Aurora's own patch steps), which stays unhashed.
    FetchContent_Declare(dawn_prebuilt
      URL "https://github.com/encounter/dawn/releases/download/${PORT_PIN_DAWN_VERSION}/dawn-linux-x86_64.tar.gz"
      URL_HASH SHA256=2a4523426ab9b3a8970b4e151c3b005304ad37c2c01bcff80c78fffe486fc768
      DOWNLOAD_EXTRACT_TIMESTAMP FALSE)
    FetchContent_Declare(nod_prebuilt
      URL "https://github.com/encounter/nod/releases/download/${PORT_PIN_NOD_VERSION}/libnod-linux-x86_64.tar.gz"
      URL_HASH SHA256=920adb1d2386c8728e0521f8d52809057c04bd46913433a0000ee0931d08d69f
      DOWNLOAD_EXTRACT_TIMESTAMP FALSE
      EXCLUDE_FROM_ALL)
  endif ()
  # Fetched standalone when Dawn comes as a prebuilt package (always, for the port).
  FetchContent_Declare(abseil-cpp
    URL https://github.com/abseil/abseil-cpp/archive/refs/tags/20240722.0.tar.gz
    URL_HASH SHA256=f50e5ac311a81382da7fa75b97310e4b9006474f9560ac46f54a9967f07d4ae3
    DOWNLOAD_EXTRACT_TIMESTAMP FALSE
    EXCLUDE_FROM_ALL)

  # Aurora prefers an installed package over its pinned download for these (find_package / pkg-config). A copy from vcpkg or
  # MSYS on the build machine would then end up in the release with an unknown version, so the search is switched off.
  foreach (_pkg absl xxHash fmt PNG Freetype SQLite3 zstd Tracy BZip2 PkgConfig)
    set(CMAKE_DISABLE_FIND_PACKAGE_${_pkg} TRUE)
  endforeach ()

  # SDL built from source (Linux and other platforms without a pinned SDL package) finds the system's sound and window libraries
  # (PulseAudio, PipeWire, Wayland, libdecor, xkbcommon, ...) through pkg-config, and loads them at run time. The file runs at
  # SDL's project() call, in SDL's directory scope only, and turns pkg-config back on there; Aurora's scope keeps it off.
  # No effect where SDL comes as the pinned package (Windows).
  set(CMAKE_PROJECT_SDL3_INCLUDE_BEFORE "${PORT_PIN_CMAKE_DIR}/sdl-system-libs.cmake")

  # zlib stays searchable, because libpng and FreeType find Aurora's fetched zlib-ng with find_package(ZLIB), through the config
  # file Aurora writes into CMake's redirect directory. Aurora's own find_package(ZLIB) comes before that file exists and would
  # take an installed zlib (Linux's zlib1g-dev, a vcpkg copy). A placeholder there answers that one call as found without a
  # target, so Aurora goes on to its pinned zlib-ng download (pkg-config being off) and overwrites the file with its own.
  file(WRITE "${CMAKE_FIND_PACKAGE_REDIRECTS_DIR}/ZLIBConfig.cmake"
       "# cmake/AuroraPin.cmake: placeholder until Aurora fetches zlib-ng and writes its redirect here.\n"
       "set(ZLIB_FOUND TRUE)\n")
endmacro()

# After add_subdirectory(aurora): every library the release links or ships must come from a pinned download.
function(port_check_aurora_downloads)
  include(FetchContent)
  set(_missing "")
  foreach (_dep abseil-cpp xxhash fmt zlib png freetype imgui sqlite3 zstd tracy dawn_prebuilt sdl3_prebuilt nod_prebuilt)
    FetchContent_GetProperties(${_dep})
    string(TOLOWER "${_dep}" _lc)
    if (NOT ${_lc}_POPULATED)
      list(APPEND _missing ${_dep})
    endif ()
  endforeach ()
  if (_missing)
    message(WARNING "port: these Aurora dependencies did not come from a pinned download (found on the build machine "
                    "instead?): ${_missing}. A release built like this has unknown library versions (docs/link-bringup.md).")
  endif ()
  foreach (_v DAWN SDL3 NOD)
    if (NOT "${AURORA_${_v}_VERSION}" STREQUAL "${PORT_PIN_${_v}_VERSION}")
      message(WARNING "port: Aurora asks for ${_v} ${AURORA_${_v}_VERSION}, the pin in cmake/AuroraPin.cmake is "
                      "${PORT_PIN_${_v}_VERSION}: update the pin together with the Aurora commit.")
    endif ()
    if (NOT "${AURORA_${_v}_PROVIDER}" STREQUAL "package")
      message(WARNING "port: AURORA_${_v}_PROVIDER is '${AURORA_${_v}_PROVIDER}', not 'package': the pinned download is not used.")
    endif ()
  endforeach ()
endfunction()

# ---------------------------------------------------------------------------------------------------------------------------
# Patches on the pinned Aurora (cmake/aurora-patches/*.patch, applied in name order; docs/link-bringup.md "Aurora pin").
# Each is a fix the port needs before upstream has it; each names its upstream report in its header.
set(PORT_AURORA_PATCH_DIR "${CMAKE_CURRENT_LIST_DIR}/aurora-patches")

# The patch files and a key over the pin and their contents. Editing, adding or removing a patch re-runs configure.
function(port_aurora_patches out_files out_key)
  file(GLOB _patches LIST_DIRECTORIES false CONFIGURE_DEPENDS "${PORT_AURORA_PATCH_DIR}/*.patch")
  list(SORT _patches)
  set(_key "aurora ${PORT_AURORA_COMMIT} sha256 ${PORT_AURORA_SHA256}\n")
  foreach (_p IN LISTS _patches)
    file(SHA256 "${_p}" _h)
    get_filename_component(_n "${_p}" NAME)
    string(APPEND _key "${_n} ${_h}\n")
  endforeach ()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_patches})
  set(${out_files} "${_patches}" PARENT_SCOPE)
  set(${out_key} "${_key}" PARENT_SCOPE)
endfunction()

# git apply <args> <patch> in <dir>, as a plain patch tool: GIT_CEILING_DIRECTORIES stops git from finding a repository above <dir>
# (inside one, git apply takes paths from that repository's root and skips files outside the current folder without an error).
function(_port_git_apply dir patch rc_var out_var)
  find_package(Git QUIET)
  if (NOT GIT_FOUND)
    message(FATAL_ERROR "port: git is needed to apply the Aurora patches in ${PORT_AURORA_PATCH_DIR} (any platform's git).")
  endif ()
  get_filename_component(_parent "${dir}" DIRECTORY)
  execute_process(COMMAND "${CMAKE_COMMAND}" -E env "GIT_CEILING_DIRECTORIES=${_parent}"
                          "${GIT_EXECUTABLE}" apply --whitespace=nowarn ${ARGN} "${patch}"
                  WORKING_DIRECTORY "${dir}" RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
  set(${rc_var} "${_rc}" PARENT_SCOPE)
  set(${out_var} "${_out}" PARENT_SCOPE)
endfunction()

# The pinned Aurora with its patches, in <FETCHCONTENT_BASE_DIR>/aurora-src. The archive is downloaded once and its SHA-256 checked
# on every (re)extraction; the tree carries a stamp (.port-aurora-pin) with the pin and every patch's hash, written only after all
# patches applied. A tree whose stamp differs (a patch added, changed or removed, the pin bumped, an interrupted extraction, a tree
# from before the patch step) is deleted and extracted again with fresh file times, so the build never keeps an old patch and
# rebuilds everything that came from the old tree. A patch that does not apply stops configure.
function(port_fetch_pinned_aurora out_dir)
  set(_base "${FETCHCONTENT_BASE_DIR}")
  if (NOT _base)
    set(_base "${CMAKE_BINARY_DIR}/_deps")
  endif ()
  set(_src "${_base}/aurora-src")
  set(_new "${_base}/aurora-src.new")
  set(_archive "${_base}/aurora-${PORT_AURORA_COMMIT}.tar.gz")
  port_aurora_patches(_patches _key)
  set(${out_dir} "${_src}" PARENT_SCOPE)

  if (EXISTS "${_src}/.port-aurora-pin")
    file(READ "${_src}/.port-aurora-pin" _have)
    if (_have STREQUAL _key)
      return()
    endif ()
    message(STATUS "port: Aurora tree ${_src} is not the pin with the current patches; extracting it again")
  endif ()

  if (EXISTS "${_archive}")
    file(SHA256 "${_archive}" _h)
    if (NOT _h STREQUAL PORT_AURORA_SHA256)
      file(REMOVE "${_archive}")
    endif ()
  endif ()
  if (NOT EXISTS "${_archive}")
    message(STATUS "port: downloading ${PORT_AURORA_URL}")
    file(DOWNLOAD "${PORT_AURORA_URL}" "${_archive}.part" STATUS _st)
    list(GET _st 0 _code)
    if (NOT _code EQUAL 0)
      file(REMOVE "${_archive}.part")
      message(FATAL_ERROR "port: downloading Aurora ${PORT_AURORA_COMMIT} failed: ${_st}")
    endif ()
    file(SHA256 "${_archive}.part" _h)
    if (NOT _h STREQUAL PORT_AURORA_SHA256)
      file(REMOVE "${_archive}.part")
      message(FATAL_ERROR "port: the Aurora archive's SHA-256 is ${_h}, the pin says ${PORT_AURORA_SHA256} (${PORT_AURORA_URL})")
    endif ()
    file(RENAME "${_archive}.part" "${_archive}")
  endif ()

  file(REMOVE_RECURSE "${_src}" "${_new}")
  file(ARCHIVE_EXTRACT INPUT "${_archive}" DESTINATION "${_new}" TOUCH)
  file(GLOB _top LIST_DIRECTORIES true "${_new}/*")
  list(LENGTH _top _n)
  if (NOT _n EQUAL 1 OR NOT IS_DIRECTORY "${_top}")
    message(FATAL_ERROR "port: ${_archive} does not hold one top folder")
  endif ()
  foreach (_p IN LISTS _patches)
    _port_git_apply("${_top}" "${_p}" _rc _out --verbose)
    if (NOT _rc EQUAL 0)
      message(FATAL_ERROR "port: Aurora patch ${_p} does not apply to Aurora ${PORT_AURORA_COMMIT}:\n${_out}\n"
                          "Rebase the patch on the pin (docs/link-bringup.md \"Aurora pin\").")
    endif ()
    get_filename_component(_name "${_p}" NAME)
    message(STATUS "port: applied Aurora patch ${_name}")
  endforeach ()
  file(WRITE "${_top}/.port-aurora-pin" "${_key}")
  file(RENAME "${_top}" "${_src}")
  file(REMOVE_RECURSE "${_new}")
endfunction()

# PORT_AURORA_DIR given: which of the port's patches the checkout has. It is never modified: a missing patch is a warning.
function(port_check_aurora_checkout_patches dir)
  port_aurora_patches(_patches _key)
  foreach (_p IN LISTS _patches)
    get_filename_component(_name "${_p}" NAME)
    _port_git_apply("${dir}" "${_p}" _rc _out --check --reverse)
    if (_rc EQUAL 0)
      message(STATUS "port: Aurora checkout ${dir} has patch ${_name}")
      continue()
    endif ()
    _port_git_apply("${dir}" "${_p}" _rc _out --check)
    if (_rc EQUAL 0)
      message(WARNING "port: PORT_AURORA_DIR=${dir} lacks the port's Aurora patch ${_name} (it applies: "
                      "git -C <checkout> apply ${_p}).")
    else ()
      message(WARNING "port: PORT_AURORA_DIR=${dir}: the port's Aurora patch ${_name} neither applies nor is in it "
                      "(the checkout differs from the pin there).")
    endif ()
  endforeach ()
endfunction()

# PORT_AURORA_DIR given: compare the checkout's HEAD with the pin (a warning, so local Aurora work still builds).
function(port_check_aurora_checkout dir)
  find_package(Git QUIET)
  if (NOT GIT_FOUND OR NOT EXISTS "${dir}/.git")
    message(WARNING "port: PORT_AURORA_DIR=${dir} is not a git checkout; cannot check it against the pin ${PORT_AURORA_COMMIT}.")
    return()
  endif ()
  execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${dir}" rev-parse HEAD
                  OUTPUT_VARIABLE _head OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE _rc ERROR_QUIET)
  execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${dir}" status --porcelain --untracked-files=no
                  OUTPUT_VARIABLE _dirty OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  if (NOT _rc EQUAL 0)
    message(WARNING "port: could not read HEAD of PORT_AURORA_DIR=${dir}.")
  elseif (NOT _head STREQUAL PORT_AURORA_COMMIT)
    message(WARNING "port: PORT_AURORA_DIR=${dir} is at ${_head}, the pin is ${PORT_AURORA_COMMIT} (cmake/AuroraPin.cmake). "
                    "Release builds use the pin: configure without PORT_AURORA_DIR.")
  elseif (_dirty)
    message(WARNING "port: PORT_AURORA_DIR=${dir} is at the pinned commit but has local changes (the port's own Aurora patches "
                    "count as such; which of them it has is reported next).")
  else ()
    message(STATUS "port: Aurora checkout ${dir} matches the pin ${PORT_AURORA_COMMIT}")
  endif ()
endfunction()
