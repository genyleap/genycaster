# ibtool must actually produce a non-empty compiled storyboard archive.
if(NOT IS_DIRECTORY "${LAUNCH_COMPILED}" OR NOT EXISTS "${LAUNCH_COMPILED}/Info.plist")
    message(FATAL_ERROR "ibtool did not produce ${LAUNCH_COMPILED}/Info.plist")
endif()
file(SIZE "${LAUNCH_COMPILED}/Info.plist" _launchInfoSize)
if(_launchInfoSize EQUAL 0)
    message(FATAL_ERROR "ibtool produced an empty launch storyboard Info.plist")
endif()
