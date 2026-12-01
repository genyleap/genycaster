# Target-specific build policy, executed only in the selected build phase.
if(_genyPhase STREQUAL "TOOLCHAIN")
    include("${CMAKE_SOURCE_DIR}/cmake/platform/iOS/configure.cmake")
endif()
if(_genyPhase STREQUAL "MINIAPP_POLICY")
    set(FARCASTER_ENABLE_MINIAPPS ON CACHE BOOL "Native iOS SDK host" FORCE)
endif()
if(_genyPhase STREQUAL "COMPILER_OPTIONS")
    if(FARCASTER_ENABLE_PROTOCOL_SIGNING OR FARCASTER_ENABLE_COMPATIBILITY_PROVIDERS
       OR FARCASTER_ENABLE_BROWSER_WALLET_AUTHORIZER OR FARCASTER_ENABLE_BROWSER_WALLET_BRIDGE)
        genycaster_ios_validate_crypto()
    endif()
    if(FARCASTER_BUILD_UI)
        genycaster_ios_setup_boost_headers()
    endif()
endif()
if(_genyPhase STREQUAL "TESTS")
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(
        NAME macos_sdk_include_guard
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/ci/check_macos_sdk_includes.py"
            "${CMAKE_BINARY_DIR}/compile_commands.json"
    )
    set_tests_properties(macos_sdk_include_guard PROPERTIES LABELS "architecture;macos")
endif()
