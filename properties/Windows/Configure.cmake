# --- Windows application identity and embedded resources ---------------------
set(GENYCASTER_WINDOWS_ICON_PATH "${CMAKE_SOURCE_DIR}/properties/Windows/genycaster.ico")
configure_file("${CMAKE_SOURCE_DIR}/properties/Windows/Genycaster.rc.in"
    "${CMAKE_CURRENT_BINARY_DIR}/genycaster-app.rc" @ONLY)
target_sources(genycaster PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/genycaster-app.rc")
set_target_properties(genycaster PROPERTIES WIN32_EXECUTABLE TRUE)
unset(GENYCASTER_WINDOWS_ICON_PATH)
include("${CMAKE_CURRENT_LIST_DIR}/Push.cmake")
if(NOT GENYCASTER_ENABLE_WINDOWS_PUSH)
    include("${CMAKE_CURRENT_LIST_DIR}/../DesktopSessionPush.cmake")
endif()

include("${CMAKE_CURRENT_LIST_DIR}/Package.cmake")
