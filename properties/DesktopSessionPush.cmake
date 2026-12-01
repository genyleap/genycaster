# Desktop session HTTPS delivery belongs to the existing application process.
# Preserve the historical linux-session wire name and scoped capabilities.
target_sources(genycaster PRIVATE
    "${CMAKE_SOURCE_DIR}/ui/app/platform/push/desktop_session_bridge.cpp"
    "${CMAKE_SOURCE_DIR}/ui/app/platform/push/desktop_session_receiver.cpp")
target_compile_definitions(genycaster PRIVATE GENYCASTER_DESKTOP_SESSION_PUSH=1)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(_notificationGenerator "${CMAKE_CURRENT_LIST_DIR}/../ci/generate_notification_catalog.py")
file(GLOB _notificationCatalogs CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/ui/i18n/qml_*.ts")
set(_notificationJson "${CMAKE_CURRENT_BINARY_DIR}/notification_catalog.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${_notificationGenerator}" ${_notificationCatalogs})
execute_process(COMMAND "${Python3_EXECUTABLE}" "${_notificationGenerator}"
    --catalogs "${CMAKE_SOURCE_DIR}/ui/i18n" --json "${_notificationJson}"
    COMMAND_ERROR_IS_FATAL ANY)
qt_add_resources(genycaster "notification_catalog" PREFIX "/notify"
    BASE "${CMAKE_CURRENT_BINARY_DIR}" FILES "${_notificationJson}")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(Qt6 6.12 REQUIRED COMPONENTS DBus)
    target_link_libraries(genycaster PRIVATE Qt6::DBus)
else()
    find_package(Qt6 6.12 REQUIRED COMPONENTS Widgets)
    target_link_libraries(genycaster PRIVATE Qt6::Widgets)
    if(WIN32)
        target_link_libraries(genycaster PRIVATE advapi32)
        target_compile_definitions(genycaster PRIVATE NOMINMAX)
    elseif(APPLE)
        enable_language(OBJCXX)
        target_sources(genycaster PRIVATE
            "${CMAKE_SOURCE_DIR}/ui/app/platform/push/macos_receiver_notifications.mm")
        target_link_libraries(genycaster PRIVATE "-framework AppKit" "-framework UserNotifications")
        set_target_properties(genycaster PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
    endif()
endif()
