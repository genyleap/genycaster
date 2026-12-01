# A native launch storyboard must be compiled and bundled before any code
# signing. Reuse the same transparent superellipse mark as the Qt startup surface.
if(IOS AND _genyDefaultLaunchScreen AND CMAKE_GENERATOR MATCHES "^Ninja( Multi-Config)?$")
    set(_genyLaunchCatalog "${CMAKE_CURRENT_BINARY_DIR}/GenycasterLaunchAssets.xcassets")
    file(REMOVE_RECURSE "${_genyLaunchCatalog}/GenycasterLaunchLogo.imageset")
    set(_genyLaunchImageSet "${_genyLaunchCatalog}/GenycasterLaunchMark.imageset")
    file(MAKE_DIRECTORY "${_genyLaunchImageSet}")
    configure_file("${CMAKE_CURRENT_LIST_DIR}/Assets.xcassets/Contents.json"
        "${_genyLaunchCatalog}/Contents.json" COPYONLY)
    configure_file("${CMAKE_CURRENT_LIST_DIR}/LaunchLogoContents.json"
        "${_genyLaunchImageSet}/Contents.json" COPYONLY)
    configure_file("${CMAKE_SOURCE_DIR}/ui/assets/branding/genycaster-launch.svg"
        "${_genyLaunchImageSet}/LaunchLogo.svg" COPYONLY)

    set(_launchSource "${CMAKE_CURRENT_LIST_DIR}/LaunchScreen.storyboard")
    set(_launchStage "${CMAKE_CURRENT_BINARY_DIR}/ios-launch-screen")
    set(_launchCompiled "${_launchStage}/LaunchScreen.storyboardc")
    # Track a real ibtool output, not a marker that may outlive the bundle.
    set(_launchInfo "${_launchCompiled}/Info.plist")
    set(_launchVerify "${CMAKE_CURRENT_LIST_DIR}/VerifyLaunchScreen.cmake")
    get_filename_component(_launchSdk "${CMAKE_OSX_SYSROOT}" NAME)
    string(TOLOWER "${_launchSdk}" _launchSdk)
    if(_launchSdk MATCHES "^iphonesimulator")
        set(_launchPlatform iphonesimulator)
    else()
        set(_launchPlatform iphoneos)
    endif()
    set(_launchMinimum "${CMAKE_OSX_DEPLOYMENT_TARGET}")
    if(NOT _launchMinimum)
        set(_launchMinimum 18.0)
    endif()

    add_custom_command(OUTPUT "${_launchInfo}"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${_launchStage}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_launchStage}"
        COMMAND xcrun --sdk "${_launchPlatform}" ibtool
            --minimum-deployment-target "${_launchMinimum}"
            --target-device iphone --target-device ipad
            --compile "${_launchCompiled}" "${_launchSource}"
        COMMAND "${CMAKE_COMMAND}" "-DLAUNCH_COMPILED=${_launchCompiled}" -P "${_launchVerify}"
        DEPENDS "${_launchSource}" "${CMAKE_CURRENT_LIST_FILE}" "${_launchVerify}"
        COMMENT "Compiling native Genycaster iOS launch storyboard"
        VERBATIM)
    add_custom_target(genycaster_ios_launch_screen DEPENDS "${_launchInfo}")
    add_dependencies(genycaster genycaster_ios_launch_screen)
    set_property(TARGET genycaster APPEND PROPERTY LINK_DEPENDS "${_launchInfo}")
    add_custom_command(TARGET genycaster POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_directory "${_launchCompiled}"
            "$<TARGET_BUNDLE_DIR:genycaster>/LaunchScreen.storyboardc"
        COMMENT "Installing native launch storyboard before signing"
        VERBATIM)
endif()
