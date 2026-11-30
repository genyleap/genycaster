# WNS requires an externally signed MSIX or package-with-external-location.
# Default NSIS builds intentionally do not acquire a WNS registration.
option(GENYCASTER_ENABLE_WINDOWS_PUSH "Build the packaged C++/WinRT WNS adapter" OFF)
if(GENYCASTER_ENABLE_WINDOWS_PUSH)
    set(GENYCASTER_WNS_WINRT_INCLUDE_DIR "" CACHE PATH "Generated Windows App SDK C++/WinRT include directory")
    set(GENYCASTER_WNS_OBJECT_ID "" CACHE STRING "Microsoft Entra service principal object ID (public)")
    set(GENYCASTER_WNS_APP_ID "" CACHE STRING "Microsoft Entra application client ID (public)")
    set(GENYCASTER_WNS_TOAST_CLSID "" CACHE STRING "Stable distinct app notification COM CLSID")
    foreach(_id GENYCASTER_WNS_OBJECT_ID GENYCASTER_WNS_APP_ID GENYCASTER_WNS_TOAST_CLSID)
        string(LENGTH "${${_id}}" _length)
        if(NOT _length EQUAL 36 OR NOT "${${_id}}" MATCHES "^[0-9a-fA-F]+-[0-9a-fA-F]+-[0-9a-fA-F]+-[0-9a-fA-F]+-[0-9a-fA-F]+$")
            message(FATAL_ERROR "${_id} must be a GUID from the actual package registration")
        endif()
    endforeach()
    if(GENYCASTER_WNS_APP_ID STREQUAL GENYCASTER_WNS_TOAST_CLSID)
        message(FATAL_ERROR "Push and toast COM identities must differ")
    endif()
    foreach(_header Microsoft.Windows.PushNotifications Microsoft.Windows.AppLifecycle Microsoft.Windows.AppNotifications Microsoft.Windows.AppNotifications.Builder)
        if(NOT EXISTS "${GENYCASTER_WNS_WINRT_INCLUDE_DIR}/winrt/${_header}.h")
            message(FATAL_ERROR "Generate Windows App SDK C++/WinRT projections first: missing ${_header}.h")
        endif()
    endforeach()
    target_sources(genycaster PRIVATE "${CMAKE_SOURCE_DIR}/ui/app/platform/push/windows_push_bridge.cpp")
    target_include_directories(genycaster PRIVATE "${GENYCASTER_WNS_WINRT_INCLUDE_DIR}")
    target_compile_definitions(genycaster PRIVATE GENYCASTER_WINDOWS_PUSH=1
        "GENYCASTER_WNS_OBJECT_ID=\"${GENYCASTER_WNS_OBJECT_ID}\"")
    target_link_libraries(genycaster PRIVATE windowsapp runtimeobject)
    # Raw COM activation cannot depend on the Qt Quick translator.
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(_notificationGenerator "${CMAKE_SOURCE_DIR}/ci/generate_notification_catalog.py")
    file(GLOB _notificationCatalogs CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/ui/i18n/qml_*.ts")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${_notificationGenerator}" ${_notificationCatalogs})
    set(_notificationJson "${CMAKE_CURRENT_BINARY_DIR}/notification_catalog.json")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${_notificationGenerator}"
        --catalogs "${CMAKE_SOURCE_DIR}/ui/i18n" --json "${_notificationJson}"
        COMMAND_ERROR_IS_FATAL ANY)
    qt_add_resources(genycaster "notification_catalog" PREFIX "/notify"
        BASE "${CMAKE_CURRENT_BINARY_DIR}" FILES "${_notificationJson}")
    configure_file("${CMAKE_CURRENT_LIST_DIR}/PushExtensions.xml.in"
        "${CMAKE_CURRENT_BINARY_DIR}/GenycasterPushExtensions.xml" @ONLY)
    message(STATUS "WNS adapter enabled: a registered, signed package with matching COM extensions and Windows App SDK runtime is required")
endif()
