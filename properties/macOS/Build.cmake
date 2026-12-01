# Target-specific build policy, executed only in the selected build phase.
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
