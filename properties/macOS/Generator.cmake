# The named C++ module graph requires a module-aware CMake generator.
# Reject Xcode before Qt dependency probes obscure the underlying failure.
if(CMAKE_GENERATOR STREQUAL "Xcode")
    message(FATAL_ERROR
        "Genycaster requires C++26 named modules; the CMake Xcode generator "
        "cannot build their dependency graph. Use Ninja with LLVM Clang. "
        "For Apple targets, see the apple presets and docs/10-build-deployment-profiles.md. "
        "Use a fresh build directory when changing generators.")
endif()
