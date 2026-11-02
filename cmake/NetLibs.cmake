# The libraries of the network layer (online versus, docs/netcore.md): ENet (MIT) for the UDP connection and Monocypher (BSD-2 or
# CC0) for the key exchange, the join code's stretching and the sealed messages. Both are pinned to a release tarball with its SHA-256
# (GitHub's archive of the tag), like Aurora (cmake/AuroraPin.cmake). Their licence texts are in dist/THIRD_PARTY_NOTICES.txt
# (tools/gen_notices.py). Bump the version and the hash together.
include_guard(GLOBAL)
include(FetchContent)

set(PORT_PIN_ENET_VERSION "1.3.18")
set(PORT_PIN_MONOCYPHER_VERSION "4.0.2")

FetchContent_Declare(enet
  URL "https://github.com/lsalzman/enet/archive/refs/tags/v${PORT_PIN_ENET_VERSION}.tar.gz"
  URL_HASH SHA256=28603c895f9ed24a846478180ee72c7376b39b4bb1287b73877e5eae7d96b0dd
  DOWNLOAD_EXTRACT_TIMESTAMP FALSE)
FetchContent_Declare(monocypher
  URL "https://github.com/LoupVaillant/Monocypher/archive/refs/tags/${PORT_PIN_MONOCYPHER_VERSION}.tar.gz"
  URL_HASH SHA256=bc1ca30b1b2654e4e7daf2492c0d204200e55137f23fda6b7142fd7d523bd6b4
  DOWNLOAD_EXTRACT_TIMESTAMP FALSE)

# ENet's own CMakeLists.txt (its configure checks pick the socket functions of the system: poll, getaddrinfo, socklen_t ...); it adds
# the static library `enet` and leaves its include directory to the caller. Added without being part of `all`.
FetchContent_GetProperties(enet)
if (NOT enet_POPULATED)
  FetchContent_MakeAvailable(enet)
endif ()
set_target_properties(enet PROPERTIES EXCLUDE_FROM_ALL ON)
target_include_directories(enet PUBLIC "${enet_SOURCE_DIR}/include")
if (WIN32)
  target_link_libraries(enet PUBLIC ws2_32 winmm)
  target_compile_definitions(enet PRIVATE _WINSOCK_DEPRECATED_NO_WARNINGS _CRT_SECURE_NO_WARNINGS)
endif ()

# Monocypher has no CMake build of its own: one C file (the optional Ed25519 file is not needed).
FetchContent_GetProperties(monocypher)
if (NOT monocypher_POPULATED)
  FetchContent_MakeAvailable(monocypher)
endif ()
add_library(monocypher STATIC "${monocypher_SOURCE_DIR}/src/monocypher.c")
target_include_directories(monocypher PUBLIC "${monocypher_SOURCE_DIR}/src")
set_target_properties(monocypher PROPERTIES C_STANDARD 99)
