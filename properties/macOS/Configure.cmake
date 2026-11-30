# macdeployqt requires an actual .app with Qt-generated Info.plist.
set_target_properties(genycaster PROPERTIES
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_BUNDLE_NAME "Genycaster"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_GUI_IDENTIFIER "com.genyleap.genycaster"
    MACOSX_BUNDLE_ICON_FILE "genycaster.icns")

set(_genycasterMacIcon "${CMAKE_SOURCE_DIR}/properties/macOS/genycaster.icns")
target_sources(genycaster PRIVATE "${_genycasterMacIcon}")
set_source_files_properties("${_genycasterMacIcon}"
    PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
unset(_genycasterMacIcon)

# Case-insensitive APFS may retain a pre-rename genycaster.app directory.
# Normalize physical casing only after the app has been linked.
add_custom_command(TARGET genycaster POST_BUILD
    COMMAND "${CMAKE_COMMAND}"
        "-DGENYCASTER_BUNDLE_PATH=$<TARGET_BUNDLE_DIR:genycaster>"
        -P "${CMAKE_SOURCE_DIR}/cmake/platform/macOS/configure.cmake"
    VERBATIM)

include("${CMAKE_CURRENT_LIST_DIR}/../ApplePush.cmake")
if(NOT GENYCASTER_ENABLE_APPLE_PUSH)
    include("${CMAKE_CURRENT_LIST_DIR}/../DesktopSessionPush.cmake")
endif()

# For repeated local Ninja builds, use the same real signing identity.
# CI signs its finalized bundle separately after macdeployqt.
set(GENYCASTER_MACOS_LOCAL_SIGNING_IDENTITY "" CACHE STRING
    "Stable code-signing certificate name or SHA-1 fingerprint for local macOS builds")
option(GENYCASTER_MACOS_AUTO_LOCAL_SIGNING
    "Select and pin a valid Apple Development identity for local builds" ON)
# An ad-hoc designated requirement is tied to the executable hash. After a
# rebuild the login Keychain no longer recognizes the previous Always Allow
# decision. Choose a stable *existing* development certificate when unambiguous;
# never create credentials, change ACLs, or alter the release CI signing policy.
if(NOT GENYCASTER_MACOS_LOCAL_SIGNING_IDENTITY AND NOT DEFINED ENV{CI})
    if(GENYCASTER_MACOS_AUTO_LOCAL_SIGNING)
        execute_process(COMMAND /usr/bin/security find-identity -v -p codesigning
            RESULT_VARIABLE _genycasterIdentityResult
            OUTPUT_VARIABLE _genycasterIdentities ERROR_QUIET)
        if(_genycasterIdentityResult EQUAL 0)
            include("${CMAKE_SOURCE_DIR}/cmake/platform/macOS/LocalSigningIdentity.cmake")
            genycaster_select_local_signing_identity("${_genycasterIdentities}"
                _genycasterDevelopmentFingerprint _genycasterSigningSelection)
            if(_genycasterSigningSelection STREQUAL "selected")
                set(GENYCASTER_MACOS_LOCAL_SIGNING_IDENTITY
                    "${_genycasterDevelopmentFingerprint}" CACHE STRING
                    "Stable code-signing certificate name or SHA-1 fingerprint for local macOS builds" FORCE)
                message(STATUS "Genycaster: selected and pinned Apple Development identity ${_genycasterDevelopmentFingerprint}")
            elseif(_genycasterSigningSelection STREQUAL "ambiguous")
                message(FATAL_ERROR "Genycaster: multiple different Apple Development identity names. "
                    "Set GENYCASTER_MACOS_LOCAL_SIGNING_IDENTITY to the desired certificate fingerprint, "
                    "or deliberately disable GENYCASTER_MACOS_AUTO_LOCAL_SIGNING for ad-hoc builds.")
            endif()
        endif()
    endif()
    if(NOT GENYCASTER_MACOS_LOCAL_SIGNING_IDENTITY)
        message(WARNING "Genycaster: no stable local signing identity selected. "
            "Ad-hoc rebuilds can invalidate Keychain Always Allow. "
            "Set GENYCASTER_MACOS_LOCAL_SIGNING_IDENTITY to an existing certificate fingerprint; "
            "see docs/MACOS_RELEASE_SIGNING.md.")
    endif()
endif()
if(GENYCASTER_MACOS_LOCAL_SIGNING_IDENTITY)
    if(GENYCASTER_MACOS_LOCAL_SIGNING_IDENTITY STREQUAL "-")
        message(FATAL_ERROR "Local stable Keychain identity requires a real signing certificate, not ad-hoc")
    endif()
    find_program(_genycasterCodesign codesign REQUIRED)
    set(_genycasterSigningEntitlements "")
    if(GENYCASTER_ENABLE_APPLE_PUSH)
        set(GENYCASTER_MACOS_PUSH_PROFILE "" CACHE FILEPATH "APNs-enabled macOS provisioning profile")
        if(NOT EXISTS "${GENYCASTER_MACOS_PUSH_PROFILE}")
            message(FATAL_ERROR "APNs requires an explicit macOS provisioning profile")
        endif()
        add_custom_command(TARGET genycaster POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${GENYCASTER_MACOS_PUSH_PROFILE}"
                "$<TARGET_BUNDLE_DIR:genycaster>/Contents/embedded.provisionprofile" VERBATIM)
        list(APPEND _genycasterSigningEntitlements --entitlements "${GENYCASTER_APPLE_PUSH_ENTITLEMENTS}")
    endif()
    if(TARGET genycaster_notify)
        add_custom_command(TARGET genycaster POST_BUILD
            COMMAND "${_genycasterCodesign}" --force --sign "${GENYCASTER_MACOS_LOCAL_SIGNING_IDENTITY}"
                "$<TARGET_BUNDLE_DIR:genycaster>/Contents/MacOS/GenycasterNotify" VERBATIM)
    endif()
    add_custom_command(TARGET genycaster POST_BUILD
        COMMAND "${_genycasterCodesign}" --force ${_genycasterSigningEntitlements}
            --sign "${GENYCASTER_MACOS_LOCAL_SIGNING_IDENTITY}"
            "$<TARGET_BUNDLE_DIR:genycaster>"
        COMMAND "${_genycasterCodesign}" --verify --strict "$<TARGET_BUNDLE_DIR:genycaster>"
        VERBATIM)
endif()

if(GENYCASTER_ENABLE_APPLE_PUSH AND NOT GENYCASTER_MACOS_LOCAL_SIGNING_IDENTITY AND NOT CMAKE_GENERATOR STREQUAL "Xcode")
    message(FATAL_ERROR "APNs requires a real macOS signing identity")
endif()
