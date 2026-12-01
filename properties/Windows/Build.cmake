# Target-specific build policy, executed only in the selected build phase.
if(_genyPhase STREQUAL "TOOLCHAIN")
    include("${CMAKE_SOURCE_DIR}/cmake/platform/Windows/configure.cmake")
endif()
