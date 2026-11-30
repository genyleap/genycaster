# Opt-in native Apple receiver. Do not enable on unsigned/simulator builds.
option(GENYCASTER_ENABLE_APPLE_PUSH "Enable signed native APNs receiver" OFF)
if(GENYCASTER_ENABLE_APPLE_PUSH)
    if(IOS AND CMAKE_OSX_SYSROOT MATCHES "[Ss]imulator")
        message(FATAL_ERROR "APNs qualification requires a physical device build")
    endif()
    enable_language(OBJCXX)
    target_sources(genycaster PRIVATE "${CMAKE_SOURCE_DIR}/ui/app/platform/push/apple_push_bridge.mm")
    set_target_properties(genycaster PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
    set_source_files_properties("${CMAKE_SOURCE_DIR}/ui/app/platform/push/apple_push_bridge.mm"
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(genycaster PRIVATE "-framework Foundation" "-framework UserNotifications")
    if(IOS)
        target_link_libraries(genycaster PRIVATE "-framework UIKit")
    else()
        target_link_libraries(genycaster PRIVATE "-framework AppKit")
    endif()
    target_compile_definitions(genycaster PRIVATE GENYCASTER_APPLE_PUSH=1)
    # Ninja physical iOS builds select and verify the explicit APNs-enabled
    # development profile using sign_device.py. Xcode and macOS use operator
    # supplied, provisioning-compatible entitlement files.
    if(NOT IOS OR NOT CMAKE_GENERATOR MATCHES "^Ninja( Multi-Config)?$")
        set(GENYCASTER_APPLE_PUSH_ENTITLEMENTS "" CACHE FILEPATH "APNs signing entitlements plist")
        if(NOT EXISTS "${GENYCASTER_APPLE_PUSH_ENTITLEMENTS}")
            message(FATAL_ERROR "APNs requires an explicit signing entitlements file")
        endif()
        if(IOS)
            set(_pushEntitlementKey "aps-environment")
        else()
            set(_pushEntitlementKey "com.apple.developer.aps-environment")
        endif()
        execute_process(COMMAND /usr/libexec/PlistBuddy -c "Print :${_pushEntitlementKey}"
            "${GENYCASTER_APPLE_PUSH_ENTITLEMENTS}" RESULT_VARIABLE _pushResult
            OUTPUT_VARIABLE _pushEnvironment OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(NOT _pushResult EQUAL 0 OR NOT _pushEnvironment MATCHES "^(development|production)$")
            message(FATAL_ERROR "APNs entitlement is missing or invalid")
        endif()
        set_property(TARGET genycaster PROPERTY XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS
            "${GENYCASTER_APPLE_PUSH_ENTITLEMENTS}")
    endif()
endif()
