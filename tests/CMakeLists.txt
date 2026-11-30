add_subdirectory(unit)
add_subdirectory(protocol)
add_subdirectory(providers)

add_test(NAME macos_local_signing_identity
    COMMAND "${CMAKE_COMMAND}" -P
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/macos_local_signing_test.cmake")

if(FARCASTER_BUILD_UI)
    add_subdirectory(ui)
endif()


# The Android receiver's platform-independent logic is tested on every host,
# including provider-only builds, without Qt or Firebase.
if(NOT CMAKE_CROSSCOMPILING)
    add_executable(genycaster_push_receiver_policy_tests unit/push_receiver_policy_tests.cpp)
    target_compile_features(genycaster_push_receiver_policy_tests PRIVATE cxx_std_26)
    set_target_properties(genycaster_push_receiver_policy_tests PROPERTIES
        CXX_SCAN_FOR_MODULES OFF AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    farcaster_enable_warnings(genycaster_push_receiver_policy_tests)
    add_test(NAME push.receiver_policy COMMAND genycaster_push_receiver_policy_tests)
    set_tests_properties(push.receiver_policy PROPERTIES TIMEOUT 8 LABELS "push;security")
endif()


# Exercise the actual JNI ABI using a host JDK where available. The test
# deliberately has no Android or Firebase dependency and cannot replace APK QA.
if(NOT CMAKE_CROSSCOMPILING AND GENYCASTER_SANITIZER STREQUAL "none")
    find_package(Java 11 QUIET COMPONENTS Development Runtime)
    if(Java_FOUND)
        find_package(JNI QUIET COMPONENTS JVM)
        if(JNI_FOUND)
            add_library(genycaster_push_jni_fixture SHARED
                "${CMAKE_SOURCE_DIR}/ui/app/platform/push/android_receiver_jni.cpp")
            target_include_directories(genycaster_push_jni_fixture PRIVATE ${JNI_INCLUDE_DIRS})
            target_compile_features(genycaster_push_jni_fixture PRIVATE cxx_std_26)
            set_target_properties(genycaster_push_jni_fixture PROPERTIES
                OUTPUT_NAME genycaster_push_receiver
                CXX_SCAN_FOR_MODULES OFF AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
                CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
            farcaster_enable_warnings(genycaster_push_jni_fixture)
            set(_pushClasses "${CMAKE_CURRENT_BINARY_DIR}/push-jni-classes")
            set(_pushClass "${_pushClasses}/com/genyleap/genycaster/GenyPush.class")
            add_custom_command(OUTPUT "${_pushClass}"
                COMMAND "${CMAKE_COMMAND}" -E make_directory "${_pushClasses}"
                COMMAND "${Java_JAVAC_EXECUTABLE}" -d "${_pushClasses}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/native/push_receiver_jni/GenyPush.java"
                DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/native/push_receiver_jni/GenyPush.java"
                VERBATIM)
            add_custom_target(genycaster_push_jni_classes ALL DEPENDS "${_pushClass}")
            add_dependencies(genycaster_push_jni_fixture genycaster_push_jni_classes)
            add_test(NAME push.receiver_jni COMMAND "${Java_JAVA_EXECUTABLE}"
                "-Djava.library.path=$<TARGET_FILE_DIR:genycaster_push_jni_fixture>"
                -cp "${_pushClasses}" com.genyleap.genycaster.GenyPush)
            set_tests_properties(push.receiver_jni PROPERTIES TIMEOUT 15 LABELS "push;security;jni")
        endif()
    endif()
endif()
