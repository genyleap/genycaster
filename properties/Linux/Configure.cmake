# The same desktop/icon files are consumed by CMake installs and AppImage CI.
include(GNUInstallDirs)
install(FILES "${CMAKE_SOURCE_DIR}/properties/Linux/genycaster.png"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/512x512/apps")
install(FILES "${CMAKE_SOURCE_DIR}/properties/Linux/genycaster.desktop"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")


# The opted-in session agent is a separate Qt Core/Network/DBus executable.
# No Qt Quick, QML, widgets, social provider or signer dependency.
find_package(Qt6 6.12 REQUIRED COMPONENTS DBus)
add_executable(genycaster_notify
    "${CMAKE_SOURCE_DIR}/ui/app/platform/push/linux_session_receiver.cpp")
target_compile_features(genycaster_notify PRIVATE cxx_std_26)
target_link_libraries(genycaster_notify PRIVATE Qt6::Core Qt6::Network Qt6::DBus)
set_target_properties(genycaster_notify PROPERTIES OUTPUT_NAME GenycasterNotify
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/../bin"
    AUTOMOC ON AUTORCC OFF AUTOUIC OFF CXX_SCAN_FOR_MODULES OFF)
farcaster_enable_warnings(genycaster_notify)
add_dependencies(genycaster genycaster_notify)
target_sources(genycaster PRIVATE "${CMAKE_SOURCE_DIR}/ui/app/platform/push/linux_push_bridge.cpp")
target_link_libraries(genycaster PRIVATE Qt6::DBus)
target_compile_definitions(genycaster PRIVATE GENYCASTER_LINUX_SESSION_PUSH=1)
install(TARGETS genycaster_notify RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
