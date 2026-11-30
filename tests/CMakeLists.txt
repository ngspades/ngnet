# SPDX-License-Identifier: MIT
set(NGNET_TEST_INCLUDES ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/include)
function(ngnet_test name)
    add_executable(${name} ${name}.c)
    target_include_directories(${name} PRIVATE ${NGNET_TEST_INCLUDES})
    target_link_libraries(${name} PRIVATE ngnet)
    add_test(NAME ${name} COMMAND ${name})
endfunction()

ngnet_test(test_core)

# a third-party server's view: the program's own ENet calls, with `-include ngnet/enet.h`
add_executable(test_shim test_shim.c)
target_include_directories(test_shim PRIVATE ${NGNET_TEST_INCLUDES} ${NGNET_ENET_INCLUDES})
target_compile_options(test_shim PRIVATE -include ngnet/enet.h)
target_link_libraries(test_shim PRIVATE ngnet)
add_test(NAME test_shim COMMAND test_shim)

add_executable(test_hello test_hello.c)
target_include_directories(test_hello PRIVATE ${NGNET_TEST_INCLUDES} ${NGNET_ENET_INCLUDES})
target_compile_options(test_hello PRIVATE -include ngnet/enet.h)
target_link_libraries(test_hello PRIVATE ngnet)
add_test(NAME test_hello COMMAND test_hello)

# the client's ENet transport (src/transport_enet.c) against a plain ENet server
if(NGNET_CLIENT AND NGNET_SHIM)
    add_executable(test_client_enet test_client_enet.c)
    target_include_directories(test_client_enet PRIVATE ${NGNET_TEST_INCLUDES} ${NGNET_ENET_INCLUDES})
    target_link_libraries(test_client_enet PRIVATE ngnet)
    add_test(NAME test_client_enet COMMAND test_client_enet)
endif()

# against the real master (Go): tests/run_master.sh starts it, runs the test, stops it. Skipped (77) without Go or the
# master's checkout: NGNET_MASTER_DIR (a checkout of the master server repository) or NGNET_MASTER_BIN (a built binary)
add_executable(test_e2e test_e2e.c)
target_include_directories(test_e2e PRIVATE ${NGNET_TEST_INCLUDES})
target_link_libraries(test_e2e PRIVATE ngnet)
add_test(NAME test_e2e COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/run_master.sh $<TARGET_FILE:test_e2e>)
set_tests_properties(test_e2e PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)

add_executable(test_e2e_shim test_e2e_shim.c)
target_include_directories(test_e2e_shim PRIVATE ${NGNET_TEST_INCLUDES} ${NGNET_ENET_INCLUDES})
target_compile_options(test_e2e_shim PRIVATE -include ngnet/enet.h)
target_link_libraries(test_e2e_shim PRIVATE ngnet)
add_test(NAME test_e2e_shim COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/run_master.sh $<TARGET_FILE:test_e2e_shim>)
set_tests_properties(test_e2e_shim PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)

# the header-only Lua binding, against whatever Lua the machine has (5.1 to 5.4)
find_package(Lua QUIET)
if(LUA_FOUND)
    add_executable(test_lua test_lua.c)
    target_include_directories(test_lua PRIVATE ${NGNET_TEST_INCLUDES} ${LUA_INCLUDE_DIR})
    target_link_libraries(test_lua PRIVATE ngnet ${LUA_LIBRARIES})
    add_test(NAME test_lua COMMAND test_lua)
else()
    message(STATUS "ngnet tests: no Lua found, test_lua skipped")
endif()
