cmake_minimum_required(VERSION 3.30)
project(GenyCasterIconRasterTest LANGUAGES CXX)
find_package(Qt6 6.12 REQUIRED COMPONENTS Core Gui Quick Svg Qml Test)
qt_standard_project_setup(REQUIRES 6.12)
enable_testing()

add_executable(genycaster_android_icon_raster_test main.cpp)
target_compile_features(genycaster_android_icon_raster_test PRIVATE cxx_std_26)
target_include_directories(genycaster_android_icon_raster_test PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../../ui/app")
target_link_libraries(genycaster_android_icon_raster_test PRIVATE
    Qt6::Core Qt6::Gui Qt6::Quick Qt6::Svg Qt6::Qml Qt6::Test)
qt_add_resources(genycaster_android_icon_raster_test genycaster_icon_test
    PREFIX "/qt/qml/Farcaster/Client/assets/icons/genyleap/icons"
    BASE "${CMAKE_CURRENT_LIST_DIR}/../../ui/assets/icons/genyleap/icons"
    FILES
        "${CMAKE_CURRENT_LIST_DIR}/../../ui/assets/icons/genyleap/icons/system/check.svg"
        "${CMAKE_CURRENT_LIST_DIR}/../../ui/assets/icons/genyleap/icons/brands/geny.svg")
add_test(NAME icon.alpha_and_tint COMMAND genycaster_android_icon_raster_test)
set_tests_properties(icon.alpha_and_tint PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_program(XVFB_RUN xvfb-run)
    if(XVFB_RUN)
        add_test(NAME icon.rhi_equivalence COMMAND "${XVFB_RUN}" -a
            $<TARGET_FILE:genycaster_android_icon_raster_test> --compare-rhi
            "${CMAKE_CURRENT_LIST_DIR}/../../ui/components/controls/Icon.qml")
        set_tests_properties(icon.rhi_equivalence PROPERTIES TIMEOUT 30
            ENVIRONMENT "QT_QPA_PLATFORM=xcb;QT_QUICK_BACKEND=rhi;QSG_RHI_BACKEND=opengl;LIBGL_ALWAYS_SOFTWARE=1;QT_SCALE_FACTOR=1;QT_QUICK_CONTROLS_STYLE=Basic")
    endif()
endif()
