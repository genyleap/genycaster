# Xcode normally embeds simulated entitlements into Mach-O at link time.
# The Ninja generator needs the same simulator-only packaging boundary.
get_filename_component(_genySigningSdk "${CMAKE_OSX_SYSROOT}" NAME)
string(TOLOWER "${_genySigningSdk}" _genySigningSdk)
if(_genySigningSdk MATCHES "^iphonesimulator")
    get_target_property(_genyBundleId genycaster MACOSX_BUNDLE_GUI_IDENTIFIER)
    if(NOT _genyBundleId MATCHES "^[A-Za-z0-9.-]+$")
        message(FATAL_ERROR "Invalid iOS bundle identifier for simulated entitlements")
    endif()
    set(_genySimEntitlements "${CMAKE_CURRENT_BINARY_DIR}/Genycaster-Simulated.xcent")
    set(_genySimDer "${_genySimEntitlements}.der")
    configure_file("${CMAKE_CURRENT_LIST_DIR}/SimulatorEntitlements.plist.in"
        "${_genySimEntitlements}" @ONLY)
    add_custom_command(OUTPUT "${_genySimDer}"
        COMMAND /usr/bin/derq query -f xml -i "${_genySimEntitlements}"
            -o "${_genySimDer}" --raw
        DEPENDS "${_genySimEntitlements}"
        COMMENT "Encoding private iOS Simulator Keychain entitlements"
        VERBATIM)
    add_custom_target(genycaster_simulator_entitlements DEPENDS "${_genySimDer}")
    add_dependencies(genycaster genycaster_simulator_entitlements)
    set_property(TARGET genycaster APPEND PROPERTY LINK_DEPENDS
        "${_genySimEntitlements}" "${_genySimDer}")
    target_link_options(genycaster PRIVATE
        "LINKER:SHELL:-sectcreate __TEXT __entitlements \"${_genySimEntitlements}\""
        "LINKER:SHELL:-sectcreate __TEXT __ents_der \"${_genySimDer}\"")
    message(STATUS "Genycaster iOS Simulator: private Keychain entitlements enabled")
endif()
