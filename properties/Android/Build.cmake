# Target-specific build policy, executed only in the selected build phase.
if(_genyPhase STREQUAL "TOOLCHAIN")
    include("${CMAKE_SOURCE_DIR}/cmake/platform/Android/configure.cmake")
endif()
if(_genyPhase STREQUAL "TEST_POLICY")
    genycaster_android_apply_test_policy()
endif()
if(_genyPhase STREQUAL "MINIAPP_POLICY")
    # Full native mobile SDK is the product default. Migrate old public-only
    # developer caches so neither local nor release builds silently omit it.
    set(GENYCASTER_ANDROID_MINIAPP_SCOPE "native-sdk" CACHE STRING
        "Android Mini App host: native-sdk or public-only")
    set_property(CACHE GENYCASTER_ANDROID_MINIAPP_SCOPE PROPERTY STRINGS native-sdk public-only)
    if(GENYCASTER_ANDROID_MINIAPP_SCOPE STREQUAL "native-sdk")
        set(FARCASTER_ENABLE_MINIAPPS ON CACHE BOOL "Native Android SDK host" FORCE)
    elseif(GENYCASTER_ANDROID_MINIAPP_SCOPE STREQUAL "public-only")
        # Legacy cache migration: the product now requires native SDK.
        message(STATUS "Migrating Android Mini App public-only configuration to native SDK")
        set(GENYCASTER_ANDROID_MINIAPP_SCOPE "native-sdk" CACHE STRING "Android Mini App host" FORCE)
        set(FARCASTER_ENABLE_MINIAPPS ON CACHE BOOL "Native Android SDK host" FORCE)
    else()
        message(FATAL_ERROR "Unknown Android Mini App scope")
    endif()
endif()
if(_genyPhase STREQUAL "COMPILER_OPTIONS")
    genycaster_android_apply_toolchain_options()
endif()
if(_genyPhase STREQUAL "QT_VALIDATION")
    # The app can compile while Qt for Android was built with SSL disabled,
    # but every HTTPS provider will then fail at runtime. Reject that SDK
    # before building an APK that deceptively appears ready to connect.
    # Defined by the Android platform configure.cmake
    genycaster_require_android_qt_tls("${Qt6Network_INCLUDE_DIRS}")
endif()
if(_genyPhase STREQUAL "DEPENDENCIES")
    if(FARCASTER_BUILD_UI)
        genycaster_android_setup_openssl()
        genycaster_android_setup_boost_headers()
    endif()
endif()
