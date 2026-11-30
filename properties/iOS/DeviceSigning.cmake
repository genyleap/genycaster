# Signing is a local development operation; CI may still build unsigned.
# Do not alter the simulator or any shared C++/Qt target configuration.
get_filename_component(_deviceSigningSdk "${CMAKE_OSX_SYSROOT}" NAME)
string(TOLOWER "${_deviceSigningSdk}" _deviceSigningSdk)
if(IOS AND _deviceSigningSdk MATCHES "^iphoneos"
   AND CMAKE_GENERATOR MATCHES "^Ninja( Multi-Config)?$")
    set(_signDefault OFF)
    if(GENYCASTER_LOCAL_IOS_DEVICE OR CMAKE_XCODE_ATTRIBUTE_DEVELOPMENT_TEAM)
        set(_signDefault ON)
    endif()
    if(DEFINED CMAKE_XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED
       AND NOT CMAKE_XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED)
        set(_signDefault OFF)
    endif()
    option(GENYCASTER_IOS_SIGN_DEVICE "Sign physical iOS development bundles" ${_signDefault})
    if(GENYCASTER_IOS_SIGN_DEVICE)
        if(DEFINED CMAKE_XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED
           AND NOT CMAKE_XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED)
            message(FATAL_ERROR "Device signing requested but CODE_SIGNING_ALLOWED is disabled")
        endif()
        set(GENYCASTER_IOS_DEVELOPMENT_TEAM "" CACHE STRING "Optional Apple development team ID")
        set(GENYCASTER_IOS_DEVICE_UDID "" CACHE STRING "Optional registered target device UDID")
        set(GENYCASTER_IOS_PROVISIONING_PROFILE "" CACHE FILEPATH "Optional explicit development profile")
        set(_signTeam "${GENYCASTER_IOS_DEVELOPMENT_TEAM}")
        if(NOT _signTeam)
            set(_signTeam "${CMAKE_XCODE_ATTRIBUTE_DEVELOPMENT_TEAM}")
        endif()
        set(_signScript "${CMAKE_CURRENT_LIST_DIR}/sign_device.py")
        set(_signArgs --bundle "$<TARGET_BUNDLE_DIR:genycaster>" --sdk "${CMAKE_OSX_SYSROOT}")
        if(GENYCASTER_ENABLE_APPLE_PUSH)
            list(APPEND _signArgs --push)
        endif()
        if(_signTeam)
            list(APPEND _signArgs --team "${_signTeam}")
        endif()
        if(GENYCASTER_IOS_DEVICE_UDID)
            list(APPEND _signArgs --device "${GENYCASTER_IOS_DEVICE_UDID}")
        endif()
        if(GENYCASTER_IOS_PROVISIONING_PROFILE)
            list(APPEND _signArgs --profile "${GENYCASTER_IOS_PROVISIONING_PROFILE}")
        endif()
        # Run after asset compilation and framework embedding. LINK_DEPENDS
        # also causes an already-built unsigned app to be relinked.
        set_property(TARGET genycaster APPEND PROPERTY LINK_DEPENDS "${_signScript}")
        add_custom_command(TARGET genycaster POST_BUILD
            COMMAND "${Python3_EXECUTABLE}" "${_signScript}" ${_signArgs}
            COMMENT "Signing iOS development app and embedded code"
            VERBATIM)
        # Ninja's all target must also handle expired/renewed profiles when
        # the application has no source changes. The script checks the seal
        # and selected profile before signing again.
        add_custom_target(genycaster_ios_device_sign ALL
            COMMAND "${Python3_EXECUTABLE}" "${_signScript}" ${_signArgs} --ensure
            DEPENDS genycaster
            COMMENT "Validating iOS device signing"
            VERBATIM)
        message(STATUS "Genycaster iOS device: local development signing enabled")
    else()
        message(STATUS "Genycaster iOS device: unsigned bundle (not installable)")
    endif()
endif()
