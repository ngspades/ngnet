#----------------------------------------------------------------
# Generated CMake target import file for configuration "Debug".
#----------------------------------------------------------------

# Commands may need to know the format version.
set(CMAKE_IMPORT_FILE_VERSION 1)

# Import target "LibDataChannel::usrsctp" for configuration "Debug"
set_property(TARGET LibDataChannel::usrsctp APPEND PROPERTY IMPORTED_CONFIGURATIONS DEBUG)
set_target_properties(LibDataChannel::usrsctp PROPERTIES
  IMPORTED_LINK_INTERFACE_LANGUAGES_DEBUG "C"
  IMPORTED_LOCATION_DEBUG "${_IMPORT_PREFIX}/lib/libusrsctp.a"
  )

list(APPEND _cmake_import_check_targets LibDataChannel::usrsctp )
list(APPEND _cmake_import_check_files_for_LibDataChannel::usrsctp "${_IMPORT_PREFIX}/lib/libusrsctp.a" )

# Import target "LibDataChannel::LibJuice" for configuration "Debug"
set_property(TARGET LibDataChannel::LibJuice APPEND PROPERTY IMPORTED_CONFIGURATIONS DEBUG)
set_target_properties(LibDataChannel::LibJuice PROPERTIES
  IMPORTED_LINK_INTERFACE_LANGUAGES_DEBUG "C"
  IMPORTED_LOCATION_DEBUG "${_IMPORT_PREFIX}/lib/libjuice.a"
  )

list(APPEND _cmake_import_check_targets LibDataChannel::LibJuice )
list(APPEND _cmake_import_check_files_for_LibDataChannel::LibJuice "${_IMPORT_PREFIX}/lib/libjuice.a" )

# Import target "LibDataChannel::LibDataChannel" for configuration "Debug"
set_property(TARGET LibDataChannel::LibDataChannel APPEND PROPERTY IMPORTED_CONFIGURATIONS DEBUG)
set_target_properties(LibDataChannel::LibDataChannel PROPERTIES
  IMPORTED_LINK_INTERFACE_LANGUAGES_DEBUG "CXX"
  IMPORTED_LOCATION_DEBUG "${_IMPORT_PREFIX}/lib/libdatachannel.a"
  )

list(APPEND _cmake_import_check_targets LibDataChannel::LibDataChannel )
list(APPEND _cmake_import_check_files_for_LibDataChannel::LibDataChannel "${_IMPORT_PREFIX}/lib/libdatachannel.a" )

# Commands beyond this point should not need to know the version.
set(CMAKE_IMPORT_FILE_VERSION)
