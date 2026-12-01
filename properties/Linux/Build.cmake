# Target-specific build policy, executed only in the selected build phase.
if(_genyPhase STREQUAL "BUILD_POLICY")
    if(FARCASTER_BUILD_UI)
        include("${CMAKE_SOURCE_DIR}/cmake/platform/Linux/configure.cmake")
    endif()
endif()
