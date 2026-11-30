# Compile the existing universal icon for the selected Apple SDK.
# Install actool output before the FFmpeg embedding/signing step.
if(IOS AND CMAKE_GENERATOR MATCHES "^Ninja( Multi-Config)?$")
    get_filename_component(_iconSdk "${CMAKE_OSX_SYSROOT}" NAME)
    string(TOLOWER "${_iconSdk}" _iconSdk)
    if(_iconSdk MATCHES "^iphonesimulator")
        set(_iconPlatform iphonesimulator)
    else()
        set(_iconPlatform iphoneos)
    endif()
    set(_iconMinimum "${CMAKE_OSX_DEPLOYMENT_TARGET}")
    if(NOT _iconMinimum)
        set(_iconMinimum 18.0)
    endif()
    set(_catalog "${CMAKE_CURRENT_LIST_DIR}/Assets.xcassets")
    set(_stage "${CMAKE_CURRENT_BINARY_DIR}/ios-app-icon")
    set(_stamp "${_stage}/complete")
    set(_partial "${_stage}/asset-info.plist")
    set(_merge "${CMAKE_CURRENT_LIST_DIR}/install_app_icon.py")
    file(GLOB_RECURSE _iconInputs CONFIGURE_DEPENDS "${_catalog}/*")
    set(_iconCatalogs "${_catalog}")
    if(_genyLaunchCatalog)
        list(APPEND _iconCatalogs "${_genyLaunchCatalog}")
        file(GLOB_RECURSE _launchAssets "${_genyLaunchCatalog}/*")
        list(APPEND _iconInputs ${_launchAssets})
    endif()
    add_custom_command(OUTPUT "${_stamp}"
        BYPRODUCTS "${_partial}" "${_stage}/Assets.car"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${_stage}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_stage}"
        COMMAND xcrun --sdk "${_iconPlatform}" actool
            --compile "${_stage}" --platform "${_iconPlatform}"
            --minimum-deployment-target "${_iconMinimum}"
            --target-device iphone --target-device ipad
            --app-icon AppIcon --output-partial-info-plist "${_partial}"
            --output-format human-readable-text --notices --warnings ${_iconCatalogs}
        COMMAND "${CMAKE_COMMAND}" -E touch "${_stamp}"
        DEPENDS ${_iconInputs} "${CMAKE_CURRENT_LIST_FILE}"
        COMMENT "Compiling Genycaster iOS app icon catalog"
        VERBATIM)
    add_custom_target(genycaster_ios_app_icon DEPENDS "${_stamp}")
    add_dependencies(genycaster genycaster_ios_app_icon)
    set_property(TARGET genycaster APPEND PROPERTY LINK_DEPENDS
        "${_stamp}" "${_merge}" "${CMAKE_CURRENT_BINARY_DIR}/GenycasterMobileInfo.plist.in")
    add_custom_command(TARGET genycaster POST_BUILD
        COMMAND "${Python3_EXECUTABLE}" "${_merge}"
            --stage "${_stage}" --bundle "$<TARGET_BUNDLE_DIR:genycaster>"
        COMMENT "Installing compiled iOS icons and icon metadata before signing"
        VERBATIM)
endif()
