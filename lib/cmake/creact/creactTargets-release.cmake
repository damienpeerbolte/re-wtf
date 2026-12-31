#----------------------------------------------------------------
# Generated CMake target import file for configuration "Release".
#----------------------------------------------------------------

# Commands may need to know the format version.
set(CMAKE_IMPORT_FILE_VERSION 1)

# Import target "creact::creact" for configuration "Release"
set_property(TARGET creact::creact APPEND PROPERTY IMPORTED_CONFIGURATIONS RELEASE)
set_target_properties(creact::creact PROPERTIES
  IMPORTED_IMPLIB_RELEASE "${_IMPORT_PREFIX}/lib/creact.lib"
  IMPORTED_LOCATION_RELEASE "${_IMPORT_PREFIX}/bin/creact.dll"
  )

list(APPEND _cmake_import_check_targets creact::creact )
list(APPEND _cmake_import_check_files_for_creact::creact "${_IMPORT_PREFIX}/lib/creact.lib" "${_IMPORT_PREFIX}/bin/creact.dll" )

# Commands beyond this point should not need to know the version.
set(CMAKE_IMPORT_FILE_VERSION)
