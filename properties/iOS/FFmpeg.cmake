# Qt's iOS FFmpeg helper links the matching XCFramework slice, but its
# embedding properties only create copy phases with the Xcode generator.
# Ninja must explicitly embed the same frameworks in the iOS app bundle.
if(TARGET Qt6::QFFmpegMediaPlugin)
    qt6_add_ios_ffmpeg_libraries(genycaster)
    if(CMAKE_GENERATOR MATCHES "^Ninja( Multi-Config)?$")
        get_target_property(_genyFFmpegFrameworks genycaster XCODE_EMBED_FRAMEWORKS)
        if(NOT _genyFFmpegFrameworks)
            message(FATAL_ERROR "Qt iOS FFmpeg plugin requires its deployed XCFrameworks")
        endif()
        set(_genyFFmpegEmbedScript "${CMAKE_CURRENT_LIST_DIR}/embed_ffmpeg.py")
        # Qt's FFmpeg install names may already contain Frameworks/.
        # Support both layouts without embedding host SDK search paths.
        set_target_properties(genycaster PROPERTIES
            BUILD_WITH_INSTALL_RPATH TRUE
            INSTALL_RPATH "@executable_path;@executable_path/Frameworks"
            INSTALL_RPATH_USE_LINK_PATH FALSE)
        set_property(TARGET genycaster APPEND PROPERTY LINK_DEPENDS "${_genyFFmpegEmbedScript}")
        add_custom_command(TARGET genycaster POST_BUILD
            COMMAND "${Python3_EXECUTABLE}" "${_genyFFmpegEmbedScript}"
                --bundle "$<TARGET_BUNDLE_DIR:genycaster>"
                --executable "$<TARGET_FILE:genycaster>"
                --sdk "${CMAKE_OSX_SYSROOT}"
                --arch "${CMAKE_OSX_ARCHITECTURES}"
                --frameworks ${_genyFFmpegFrameworks}
            COMMENT "Embedding and validating Qt iOS FFmpeg frameworks"
            VERBATIM)
        unset(_genyFFmpegEmbedScript)
        unset(_genyFFmpegFrameworks)
    endif()
endif()
