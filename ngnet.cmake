# SPDX-License-Identifier: MIT
# ngnet's sources-list entry point, for a project that compiles the library's
# sources itself (as the game server did with netlib.cmake) instead of linking
# libngnet.a:
#
#   include(path/to/ngnet/ngnet.cmake)
#   target_sources(app PRIVATE ${NGNET_SOURCES})
#   target_include_directories(app PRIVATE ${NGNET_INCLUDE_DIR} ${NGNET_PRIVATE_INCLUDE_DIR})
#   target_compile_definitions(app PRIVATE ${NGNET_DEFINITIONS})
#   target_link_libraries(app PRIVATE ${NGNET_LIBRARIES})
#
# Set before including (all default ON where the platform allows):
#   NGNET_WITH_WEBRTC   libdatachannel: browsers on the server (WebRTC direct and the room), the room by join code
#                       (Atyha, deps/atyha: needs libsodium) and the desktop's join of a room
#   NGNET_WITH_MASTER   the master server client (libcurl, OpenSSL)
#   NGNET_WITH_SHIM     the ENet shim (include/ngnet/enet.h)
#   NGNET_WITH_CLIENT   the client's transport_* driver, server list reader
#   NGNET_WITH_HTTP     libcurl (src/httpc.c): the master client and the list fetch. Off: a build with no libcurl
#                       (a phone, a console) that fetches the lists itself and calls ngnet_list_parse
#   NGNET_ENET_HEADER_NAME   "enet/enet.h" (default) or "enet6/enet.h"
#
# Outputs:
#   NGNET_INCLUDE_DIR           the public headers (#include <ngnet/ngnet.h>)
#   NGNET_PRIVATE_INCLUDE_DIR   src/, for the library's own sources
#   NGNET_SOURCES               C and C++ sources (the program's compiler must do C++17 for libdatachannel's face)
#   NGNET_DEFINITIONS           compile definitions the sources need
#   NGNET_LIBRARIES             targets/libraries to link (libdatachannel is taken from cmake/libdatachannel.cmake)
#   NGNET_BROWSER_JS            web/ngnet_web.js, for Emscripten (--js-library)
#   NGNET_BROWSER_ATYHA_JS      web/atyha.global.js, the global Atyha a room join needs in the page (--pre-js, or a
#                               <script> before the program)
get_filename_component(NGNET_DIR "${CMAKE_CURRENT_LIST_DIR}" ABSOLUTE)
set(NGNET_INCLUDE_DIR "${NGNET_DIR}/include")
set(NGNET_PRIVATE_INCLUDE_DIR "${NGNET_DIR}/src")
set(NGNET_BROWSER_JS "${NGNET_DIR}/web/ngnet_web.js")
set(NGNET_BROWSER_ATYHA_JS "${NGNET_DIR}/web/atyha.global.js")
foreach(_f WEBRTC MASTER SHIM CLIENT HTTP)
    if(NOT DEFINED NGNET_WITH_${_f})
        set(NGNET_WITH_${_f} ON)
    endif()
endforeach()
if(NOT NGNET_ENET_HEADER_NAME)
    set(NGNET_ENET_HEADER_NAME "enet/enet.h")
endif()

set(NGNET_SOURCES ${NGNET_DIR}/src/host.c ${NGNET_DIR}/src/p2p.c ${NGNET_DIR}/src/cfg.c ${NGNET_DIR}/src/json.c
                  ${NGNET_DIR}/src/server.c)
set(NGNET_DEFINITIONS "")
set(NGNET_LIBRARIES "")

if(EMSCRIPTEN)
    # the browser: the client's WebRTC transport and the list parser only
    list(APPEND NGNET_SOURCES ${NGNET_DIR}/src/transport.c ${NGNET_DIR}/src/transport_web.c ${NGNET_DIR}/src/masterlist.c
                              ${NGNET_DIR}/src/stubs.c)
    list(APPEND NGNET_DEFINITIONS NGNET_NO_WEBRTC NGNET_NO_MASTER)
    return()
endif()

find_package(Threads REQUIRED)
list(APPEND NGNET_LIBRARIES Threads::Threads)
if(NGNET_WITH_MASTER)
    set(NGNET_WITH_HTTP ON) # the master client needs libcurl
endif()
if(NGNET_WITH_HTTP AND (NGNET_WITH_MASTER OR NGNET_WITH_CLIENT))
    find_package(CURL REQUIRED)
    list(APPEND NGNET_SOURCES ${NGNET_DIR}/src/httpc.c)
    list(APPEND NGNET_LIBRARIES CURL::libcurl)
else()
    list(APPEND NGNET_DEFINITIONS NGNET_NO_HTTP)
endif()
if(NGNET_WITH_MASTER OR NGNET_WITH_WEBRTC)
    find_package(OpenSSL REQUIRED)
    list(APPEND NGNET_LIBRARIES OpenSSL::Crypto)
endif()
if(NGNET_WITH_MASTER)
    list(APPEND NGNET_SOURCES ${NGNET_DIR}/src/master.c ${NGNET_DIR}/src/sign.c)
else()
    list(APPEND NGNET_DEFINITIONS NGNET_NO_MASTER)
endif()
if(NGNET_WITH_WEBRTC)
    list(INSERT CMAKE_MODULE_PATH 0 "${NGNET_DIR}/cmake")
    include(libdatachannel)
    include(atyha)
    list(APPEND NGNET_SOURCES ${NGNET_DIR}/src/rtcsrv.c ${NGNET_DIR}/src/rtcpeer.cpp ${NGNET_DIR}/src/room.c)
    list(APPEND NGNET_LIBRARIES ngnet::datachannel ngnet::atyha)
else()
    list(APPEND NGNET_DEFINITIONS NGNET_NO_WEBRTC)
endif()
if(NGNET_WITH_CLIENT)
    list(APPEND NGNET_SOURCES ${NGNET_DIR}/src/transport.c ${NGNET_DIR}/src/masterlist.c)
    if(NGNET_WITH_WEBRTC)
        list(APPEND NGNET_SOURCES ${NGNET_DIR}/src/transport_rtc.c)
        list(APPEND NGNET_DEFINITIONS NGNET_CLIENT_WEBRTC)
    endif()
endif()
if(NGNET_WITH_CLIENT OR NGNET_WITH_SHIM)
    list(APPEND NGNET_SOURCES ${NGNET_DIR}/src/transport_enet.c)
    list(APPEND NGNET_DEFINITIONS "NGNET_ENET_HEADER=<${NGNET_ENET_HEADER_NAME}>")
    if(NGNET_ENET_HEADER_NAME MATCHES "enet6")
        list(APPEND NGNET_DEFINITIONS NGNET_ENET6)
    endif()
endif()
if(NGNET_WITH_SHIM)
    list(APPEND NGNET_SOURCES ${NGNET_DIR}/src/shim.c)
endif()
if(NOT NGNET_WITH_WEBRTC OR NOT NGNET_WITH_MASTER)
    list(APPEND NGNET_SOURCES ${NGNET_DIR}/src/stubs.c)
endif()
