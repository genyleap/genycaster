# Shared opt-in desktop-session transport (no vendor push identity required).
# The wire transport retains its historical linux-session name for compatibility.
add_executable(genycaster_notify "${CMAKE_SOURCE_DIR}/ui/app/platform/push/desktop_session_receiver.cpp")
target_compile_features(genycaster_notify PRIVATE cxx_std_26)
target_link_libraries(genycaster_notify PRIVATE Qt6::Core Qt6::Network)
set_target_properties(genycaster_notify PROPERTIES OUTPUT_NAME GenycasterNotify
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/../bin"
    AUTOMOC ON AUTORCC OFF AUTOUIC OFF CXX_SCAN_FOR_MODULES OFF)
farcaster_enable_warnings(genycaster_notify)
add_dependencies(genycaster genycaster_notify)
target_sources(genycaster PRIVATE "${CMAKE_SOURCE_DIR}/ui/app/platform/push/desktop_session_bridge.cpp")
target_compile_definitions(genycaster PRIVATE GENYCASTER_DESKTOP_SESSION_PUSH=1)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(Qt6 6.12 REQUIRED COMPONENTS DBus)
    target_link_libraries(genycaster_notify PRIVATE Qt6::DBus)
    target_link_libraries(genycaster PRIVATE Qt6::DBus)
else()
    find_package(Qt6 6.12 REQUIRED COMPONENTS Widgets)
    target_link_libraries(genycaster_notify PRIVATE Qt6::Widgets)
    target_link_libraries(genycaster PRIVATE Qt6::Widgets)
    qt_add_resources(genycaster_notify "notification_icon" PREFIX "/notify"
        BASE "${CMAKE_SOURCE_DIR}/properties/Linux" FILES "${CMAKE_SOURCE_DIR}/properties/Linux/genycaster.png")
    if(WIN32)
        set_target_properties(genycaster_notify PROPERTIES WIN32_EXECUTABLE TRUE)
        target_link_libraries(genycaster_notify PRIVATE advapi32)
        target_link_libraries(genycaster PRIVATE advapi32)
        target_compile_definitions(genycaster_notify PRIVATE NOMINMAX)
    elseif(APPLE)
        enable_language(OBJCXX)
        target_sources(genycaster_notify PRIVATE
            "${CMAKE_SOURCE_DIR}/ui/app/platform/push/macos_receiver_activation.mm")
        set_target_properties(genycaster_notify PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
        target_link_libraries(genycaster_notify PRIVATE "-framework AppKit")
        # A companion in Contents/MacOS can use the containing app's Qt frameworks.
        set_target_properties(genycaster_notify PROPERTIES INSTALL_RPATH "@executable_path/../Frameworks" BUILD_RPATH "@executable_path/../Frameworks")
        # Ninja/Make must refresh the bundled copy even on a helper-only edit.
        set_property(TARGET genycaster APPEND PROPERTY LINK_DEPENDS "$<TARGET_FILE:genycaster_notify>")
        add_custom_command(TARGET genycaster POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:genycaster_notify>"
                "$<TARGET_BUNDLE_DIR:genycaster>/Contents/MacOS/GenycasterNotify" VERBATIM)
    endif()
endif()
if(NOT APPLE)
    include(GNUInstallDirs)
    install(TARGETS genycaster_notify RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
endif()
