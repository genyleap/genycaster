# Explicit target selection for a Qt Creator custom device kit.
option(GENYCASTER_LOCAL_IOS_DEVICE "Resolve the local physical iOS SDK before project()" OFF)
if(GENYCASTER_LOCAL_IOS_DEVICE)
    include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/platform/iOS/select-local-device.cmake")
endif()
