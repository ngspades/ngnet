# libdatachannel (https://github.com/paullouisageneau/libdatachannel): the
# WebRTC of the server transport and of the desktop client. DataChannels only
# (no media), its WebSocket client (Atyha's relays, cmake/atyha.cmake: an
# installed libdatachannel must have been built with NO_WEBSOCKET OFF too),
# libjuice for ICE (the only backend with the UDP mux every peer shares),
# OpenSSL for DTLS and the relays' TLS.
#
# Order: an installed package (find_package(LibDataChannel)), else fetched and
# built here, as the game server does. Offline builds point
# FETCHCONTENT_SOURCE_DIR_LIBDATACHANNEL at a checkout with its submodules.
#
# Defines the target ngnet::datachannel to link.
if(TARGET ngnet::datachannel)
    return()
endif()

find_package(LibDataChannel CONFIG QUIET)
if(LibDataChannel_FOUND AND NOT NGNET_FETCH_LIBDATACHANNEL)
    add_library(ngnet::datachannel INTERFACE IMPORTED)
    target_link_libraries(ngnet::datachannel INTERFACE LibDataChannel::LibDataChannel)
    message(STATUS "ngnet: libdatachannel ${LibDataChannel_VERSION} (installed)")
    return()
endif()

include(FetchContent)
set(LIBDATACHANNEL_TAG "v0.24.6")
FetchContent_Declare(
    libdatachannel
    GIT_REPOSITORY https://github.com/paullouisageneau/libdatachannel.git
    GIT_TAG ${LIBDATACHANNEL_TAG}
    GIT_SHALLOW TRUE
    GIT_SUBMODULES deps/plog deps/usrsctp deps/libjuice deps/json
)
set(NO_MEDIA ON CACHE BOOL "" FORCE)
set(NO_WEBSOCKET OFF CACHE BOOL "" FORCE) # Atyha's relays (cmake/atyha.cmake)
set(NO_EXAMPLES ON CACHE BOOL "" FORCE)
set(NO_TESTS ON CACHE BOOL "" FORCE)
# its own static library (and its submodules'), whatever the project builds
set(_ngnet_shared_libs "${BUILD_SHARED_LIBS}")
set(BUILD_SHARED_LIBS OFF)
# a unity build of its C sources clashes (libjuice)
set(_ngnet_unity "${CMAKE_UNITY_BUILD}")
set(CMAKE_UNITY_BUILD OFF)
FetchContent_MakeAvailable(libdatachannel)
set(BUILD_SHARED_LIBS "${_ngnet_shared_libs}")
set(CMAKE_UNITY_BUILD "${_ngnet_unity}")
add_library(ngnet::datachannel INTERFACE IMPORTED)
target_link_libraries(ngnet::datachannel INTERFACE datachannel-static)
message(STATUS "ngnet: libdatachannel ${LIBDATACHANNEL_TAG} (fetched)")
