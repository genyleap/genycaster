# Qt generates the iOS Info.plist; keep signing/target metadata with the
# platform package, while leaving the shared app and C++ target unchanged.
set_target_properties(genycaster PROPERTIES
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_BUNDLE_NAME "Genycaster"
    MACOSX_BUNDLE_GUI_IDENTIFIER "com.genyleap.genycaster"
    XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2"
    XCODE_ATTRIBUTE_ASSETCATALOG_COMPILER_APPICON_NAME "AppIcon")

set(_genycasterIOSCatalog "${CMAKE_SOURCE_DIR}/properties/iOS/Assets.xcassets")
if(NOT CMAKE_GENERATOR MATCHES "^Ninja( Multi-Config)?$")
    target_sources(genycaster PRIVATE "${_genycasterIOSCatalog}")
    set_source_files_properties("${_genycasterIOSCatalog}"
        PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
endif()
unset(_genycasterIOSCatalog)

# The isolated wallet approval WebView stays in-process on mobile.
# Never weaken ATS for arbitrary web content.
get_target_property(_genyInfoTemplate genycaster MACOSX_BUNDLE_INFO_PLIST)
if(NOT _genyInfoTemplate)
    set(_genyInfoTemplate "${CMAKE_ROOT}/Modules/MacOSXBundleInfo.plist.in")
endif()
file(READ "${_genyInfoTemplate}" _genyInfo)
if(_genyInfo MATCHES "<key>NSAppTransportSecurity</key>")
    message(FATAL_ERROR "Review existing iOS ATS policy before adding wallet loopback exception")
endif()
# Ninja does not process XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY. Write the
# device families into the actual plist, while preserving existing Qt keys.
set(_genyDeviceMetadata "")
# Preserve an explicitly supplied launch configuration; otherwise ship our
# native storyboard, which is visible before Qt initializes.
set(_genyDefaultLaunchScreen FALSE)
if(NOT _genyInfo MATCHES "<key>UILaunchScreen</key>" AND
   NOT _genyInfo MATCHES "<key>UILaunchStoryboardName</key>" AND
   NOT _genyInfo MATCHES "<key>UILaunchScreens</key>")
    string(APPEND _genyDeviceMetadata "<key>UILaunchStoryboardName</key><string>LaunchScreen</string>")
    set(_genyDefaultLaunchScreen TRUE)
endif()
if(NOT _genyInfo MATCHES "<key>UIDeviceFamily</key>")
    string(APPEND _genyDeviceMetadata "<key>UIDeviceFamily</key><array><integer>1</integer><integer>2</integer></array>")
endif()
if(NOT _genyInfo MATCHES "<key>UISupportedInterfaceOrientations</key>")
    string(APPEND _genyDeviceMetadata "<key>UISupportedInterfaceOrientations</key><array><string>UIInterfaceOrientationPortrait</string><string>UIInterfaceOrientationLandscapeLeft</string><string>UIInterfaceOrientationLandscapeRight</string></array>")
endif()
if(NOT _genyInfo MATCHES "<key>UISupportedInterfaceOrientations~ipad</key>")
    string(APPEND _genyDeviceMetadata "<key>UISupportedInterfaceOrientations~ipad</key><array><string>UIInterfaceOrientationPortrait</string><string>UIInterfaceOrientationPortraitUpsideDown</string><string>UIInterfaceOrientationLandscapeLeft</string><string>UIInterfaceOrientationLandscapeRight</string></array>")
endif()
string(REGEX REPLACE "</dict>[ \t\r\n]*</plist>[ \t\r\n]*$"
    "${_genyDeviceMetadata}<key>NSAppTransportSecurity</key><dict><key>NSExceptionDomains</key><dict><key>127.0.0.1</key><dict><key>NSExceptionAllowsInsecureHTTPLoads</key><true/></dict></dict></dict></dict></plist>"
    _genyWalletInfo "${_genyInfo}")
if(_genyWalletInfo STREQUAL _genyInfo)
    message(FATAL_ERROR "Could not add scoped wallet ATS exception")
endif()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/GenycasterMobileInfo.plist.in" "${_genyWalletInfo}")
set_target_properties(genycaster PROPERTIES
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/GenycasterMobileInfo.plist.in")

include("${CMAKE_CURRENT_LIST_DIR}/SimulatorEntitlements.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/LaunchScreen.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/AppIcon.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/FFmpeg.cmake")

include("${CMAKE_CURRENT_LIST_DIR}/../ApplePush.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/DeviceSigning.cmake")
if(GENYCASTER_ENABLE_APPLE_PUSH AND CMAKE_GENERATOR MATCHES "^Ninja( Multi-Config)?$" AND NOT GENYCASTER_IOS_SIGN_DEVICE)
    message(FATAL_ERROR "Enable physical iOS signing to use APNs")
endif()
