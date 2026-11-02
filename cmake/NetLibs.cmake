# The libraries of the network layer (online versus, docs/netcore.md): ENet (MIT) for the UDP connection and Monocypher (BSD-2 or
# CC0) for the key exchange, the join code's stretching and the sealed messages; miniupnpc (BSD-3, at the end) for the port mapping
# on the host's router (docs/upnp.md). Each is pinned to a release tarball with its SHA-256 (GitHub's archive of the tag), like Aurora
# (cmake/AuroraPin.cmake). Their licence texts are in dist/THIRD_PARTY_NOTICES.txt (tools/gen_notices.py). Bump the version and the
# hash together.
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

# miniupnpc (BSD-3, docs/upnp.md): asks the host's router (a UPnP Internet Gateway Device) to forward the versus port. GitHub's
# archive of the repository's tag; the library is its miniupnpc/ folder, built from its own CMakeLists.txt as a static library only
# (no shared library, samples, tests or install rules). Its target links ws2_32 and iphlpapi on Windows; elsewhere it defines the
# socket timeouts (MINIUPNPC_SET_SOCKET_TIMEOUT) itself.
set(PORT_PIN_MINIUPNPC_VERSION "2.3.3")
set(UPNPC_BUILD_STATIC ON)
set(UPNPC_BUILD_SHARED OFF)
set(UPNPC_BUILD_TESTS OFF)
set(UPNPC_BUILD_SAMPLE OFF)
set(UPNPC_NO_INSTALL ON)
FetchContent_Declare(miniupnpc
  URL "https://github.com/miniupnp/miniupnp/archive/refs/tags/miniupnpc_2_3_3.tar.gz"
  URL_HASH SHA256=8cf2c833b3e76fc4893ff29c2a376e3394962449e5970e373c0a91421724d222
  SOURCE_SUBDIR miniupnpc
  DOWNLOAD_EXTRACT_TIMESTAMP FALSE)
FetchContent_GetProperties(miniupnpc)
if (NOT miniupnpc_POPULATED)
  FetchContent_MakeAvailable(miniupnpc)
endif ()
set_target_properties(libminiupnpc-static PROPERTIES EXCLUDE_FROM_ALL ON)
