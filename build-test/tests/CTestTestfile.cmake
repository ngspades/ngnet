# CMake generated Testfile for 
# Source directory: /Users/gustavotoledodesouza/Projects/fun/ngspades/ngnet/tests
# Build directory: /Users/gustavotoledodesouza/Projects/fun/ngspades/ngnet/build-test/tests
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
add_test(test_core "/Users/gustavotoledodesouza/Projects/fun/ngspades/ngnet/build-test/tests/test_core")
set_tests_properties(test_core PROPERTIES  _BACKTRACE_TRIPLES "/Users/gustavotoledodesouza/Projects/fun/ngspades/ngnet/tests/CMakeLists.txt;7;add_test;/Users/gustavotoledodesouza/Projects/fun/ngspades/ngnet/tests/CMakeLists.txt;10;ngnet_test;/Users/gustavotoledodesouza/Projects/fun/ngspades/ngnet/tests/CMakeLists.txt;0;")
add_test(test_shim "/Users/gustavotoledodesouza/Projects/fun/ngspades/ngnet/build-test/tests/test_shim")
set_tests_properties(test_shim PROPERTIES  _BACKTRACE_TRIPLES "/Users/gustavotoledodesouza/Projects/fun/ngspades/ngnet/tests/CMakeLists.txt;17;add_test;/Users/gustavotoledodesouza/Projects/fun/ngspades/ngnet/tests/CMakeLists.txt;0;")
add_test(test_hello "/Users/gustavotoledodesouza/Projects/fun/ngspades/ngnet/build-test/tests/test_hello")
set_tests_properties(test_hello PROPERTIES  _BACKTRACE_TRIPLES "/Users/gustavotoledodesouza/Projects/fun/ngspades/ngnet/tests/CMakeLists.txt;23;add_test;/Users/gustavotoledodesouza/Projects/fun/ngspades/ngnet/tests/CMakeLists.txt;0;")
add_test(test_e2e "/Users/gustavotoledodesouza/Projects/fun/ngspades/ngnet/tests/run_master.sh" "/Users/gustavotoledodesouza/Projects/fun/ngspades/ngnet/build-test/tests/test_e2e")
set_tests_properties(test_e2e PROPERTIES  SKIP_RETURN_CODE "77" TIMEOUT "120" _BACKTRACE_TRIPLES "/Users/gustavotoledodesouza/Projects/fun/ngspades/ngnet/tests/CMakeLists.txt;30;add_test;/Users/gustavotoledodesouza/Projects/fun/ngspades/ngnet/tests/CMakeLists.txt;0;")
add_test(test_e2e_shim "/Users/gustavotoledodesouza/Projects/fun/ngspades/ngnet/tests/run_master.sh" "/Users/gustavotoledodesouza/Projects/fun/ngspades/ngnet/build-test/tests/test_e2e_shim")
set_tests_properties(test_e2e_shim PROPERTIES  SKIP_RETURN_CODE "77" TIMEOUT "120" _BACKTRACE_TRIPLES "/Users/gustavotoledodesouza/Projects/fun/ngspades/ngnet/tests/CMakeLists.txt;37;add_test;/Users/gustavotoledodesouza/Projects/fun/ngspades/ngnet/tests/CMakeLists.txt;0;")
add_test(test_lua "/Users/gustavotoledodesouza/Projects/fun/ngspades/ngnet/build-test/tests/test_lua")
set_tests_properties(test_lua PROPERTIES  _BACKTRACE_TRIPLES "/Users/gustavotoledodesouza/Projects/fun/ngspades/ngnet/tests/CMakeLists.txt;46;add_test;/Users/gustavotoledodesouza/Projects/fun/ngspades/ngnet/tests/CMakeLists.txt;0;")
