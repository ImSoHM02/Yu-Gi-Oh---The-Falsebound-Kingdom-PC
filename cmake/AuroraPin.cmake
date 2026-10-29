# The Aurora version the port builds against, and the downloads Aurora's own CMake leaves without a hash (release blocker R8,
# port/docs/link-bringup.md "Aurora pin"). Bump all of it together: a new Aurora commit usually comes with new Dawn/SDL3/nod tags.
#
# Every value below can be checked from public sources: the Aurora archive is GitHub's tarball of that commit, the package
# hashes are the sha256 digests GitHub lists for the release assets (and the ones the review build downloaded, 2026-10-29).
include_guard(GLOBAL)

set(PORT_AURORA_COMMIT "77997d4591df5196bd81e5cc758a430864111988")   # encounter/aurora main, 2026-10-02 (#261)
set(PORT_AURORA_URL "https://github.com/encounter/aurora/archive/${PORT_AURORA_COMMIT}.tar.gz")
set(PORT_AURORA_SHA256 "9ec4c90a2f98968f80e12325ba3e39109b7f8441aaa79d2258ae4968dea0dfc3")

# The versions Aurora ${PORT_AURORA_COMMIT} names in cmake/AuroraDependencyVersions.cmake (checked after Aurora is added).
set(PORT_PIN_DAWN_VERSION "v20260807.225922")
set(PORT_PIN_SDL3_VERSION "3.4.10")
set(PORT_PIN_NOD_VERSION "v2.0.0-alpha.12")

# Aurora downloads these with a fixed URL but no URL_HASH. FetchContent keeps the first declaration of a name and ignores later
# ones, so declaring them here, before add_subdirectory(aurora), with Aurora's own URL and options plus a hash makes the download
# checked without changing Aurora. Windows x64 only (the port's one target); other platforms fall through to Aurora's declarations.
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
  endif ()
  # Fetched standalone when Dawn comes as a prebuilt package (always, for the port).
  FetchContent_Declare(abseil-cpp
    URL https://github.com/abseil/abseil-cpp/archive/refs/tags/20240722.0.tar.gz
    URL_HASH SHA256=f50e5ac311a81382da7fa75b97310e4b9006474f9560ac46f54a9967f07d4ae3
    DOWNLOAD_EXTRACT_TIMESTAMP FALSE
    EXCLUDE_FROM_ALL)

  # Aurora prefers an installed package over its pinned download for these (find_package / pkg-config). A copy from vcpkg or
  # MSYS on the build machine would then end up in the release with an unknown version, so the search is switched off.
  # ZLIB stays searchable: libpng finds the fetched zlib-ng through find_package(ZLIB); port_check_aurora_downloads() checks it.
  foreach (_pkg absl xxHash fmt PNG Freetype SQLite3 zstd Tracy BZip2 PkgConfig)
    set(CMAKE_DISABLE_FIND_PACKAGE_${_pkg} TRUE)
  endforeach ()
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
                    "instead?): ${_missing}. A release built like this has unknown library versions (port/docs/link-bringup.md).")
  endif ()
  foreach (_v DAWN SDL3 NOD)
    if (NOT "${AURORA_${_v}_VERSION}" STREQUAL "${PORT_PIN_${_v}_VERSION}")
      message(WARNING "port: Aurora asks for ${_v} ${AURORA_${_v}_VERSION}, the pin in port/cmake/AuroraPin.cmake is "
                      "${PORT_PIN_${_v}_VERSION}: update the pin together with the Aurora commit.")
    endif ()
    if (NOT "${AURORA_${_v}_PROVIDER}" STREQUAL "package")
      message(WARNING "port: AURORA_${_v}_PROVIDER is '${AURORA_${_v}_PROVIDER}', not 'package': the pinned download is not used.")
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
    message(WARNING "port: PORT_AURORA_DIR=${dir} is at ${_head}, the pin is ${PORT_AURORA_COMMIT} (port/cmake/AuroraPin.cmake). "
                    "Release builds use the pin: configure without PORT_AURORA_DIR.")
  elseif (_dirty)
    message(WARNING "port: PORT_AURORA_DIR=${dir} is at the pinned commit but has local changes.")
  else ()
    message(STATUS "port: Aurora checkout ${dir} matches the pin ${PORT_AURORA_COMMIT}")
  endif ()
endfunction()
