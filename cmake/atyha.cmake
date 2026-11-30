# Atyha (deps/atyha, a submodule of https://github.com/ngspades/atyha, MIT;
# its C library is c/): a friend's room by its join code on public Nostr
# relays, with an optional password (CPace). The server hosts the room
# (src/room.c), the desktop client joins it (src/transport_rtc.c); the relays'
# WebSocket is libdatachannel's own (the one ngnet already builds, with
# NO_WEBSOCKET OFF), so no libcurl with WebSocket support is needed.
#
# Needs libsodium (brew install libsodium / apt install libsodium-dev, or
# -DSODIUM_ROOT=...); bitcoin-core/libsecp256k1 is fetched by Atyha's CMake.
# Include after cmake/libdatachannel.cmake. Defines the target ngnet::atyha.
if(TARGET ngnet::atyha)
    return()
endif()
set(_ngnet_atyha_dir "${CMAKE_CURRENT_LIST_DIR}/../deps/atyha/c")
get_filename_component(_ngnet_atyha_dir "${_ngnet_atyha_dir}" ABSOLUTE)
if(NOT EXISTS "${_ngnet_atyha_dir}/CMakeLists.txt")
    message(FATAL_ERROR "ngnet: deps/atyha is empty: run `git submodule update --init` (or build with WebRTC off)")
endif()
# Atyha's WebSocket backend links the libdatachannel ngnet links
if(NOT TARGET atyha::datachannel)
    add_library(atyha::datachannel INTERFACE IMPORTED)
    target_link_libraries(atyha::datachannel INTERFACE ngnet::datachannel)
endif()
set(ATYHA_TESTS OFF CACHE BOOL "" FORCE)
set(ATYHA_CURL OFF CACHE BOOL "" FORCE)
set(ATYHA_EXAMPLES OFF CACHE BOOL "" FORCE)
set(ATYHA_WITH_LIBDATACHANNEL ON CACHE BOOL "" FORCE)
set(_ngnet_atyha_shared "${BUILD_SHARED_LIBS}")
set(BUILD_SHARED_LIBS OFF)
add_subdirectory("${_ngnet_atyha_dir}" "${CMAKE_BINARY_DIR}/ngnet-atyha")
set(BUILD_SHARED_LIBS "${_ngnet_atyha_shared}")
add_library(ngnet::atyha INTERFACE IMPORTED)
target_link_libraries(ngnet::atyha INTERFACE atyha_libdatachannel)
message(STATUS "ngnet: Atyha (deps/atyha) for rooms by join code")
