# Qt's Android packager consumes the project resources and this kit's
# own Gradle template. Add the pinned AndroidX WebKit dependency only.
set(_genycasterAndroidPackage "${CMAKE_CURRENT_BINARY_DIR}/android-package")
get_filename_component(_genyAndroidSdk "${Qt6Core_DIR}/../../.." ABSOLUTE)
set(_genyGradle "${_genyAndroidSdk}/src/android/templates/build.gradle")
if(NOT EXISTS "${_genyGradle}")
    message(FATAL_ERROR "Qt Android Gradle template missing: ${_genyGradle}")
endif()
file(MAKE_DIRECTORY "${_genycasterAndroidPackage}")
file(COPY "${CMAKE_SOURCE_DIR}/properties/Android/" DESTINATION "${_genycasterAndroidPackage}"
    PATTERN "push-src" EXCLUDE PATTERN "push-res" EXCLUDE)
file(REMOVE_RECURSE "${_genycasterAndroidPackage}/push-src" "${_genycasterAndroidPackage}/push-res")
file(GLOB_RECURSE _genyAndroidSources CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/properties/Android/src/*.java"
    "${CMAKE_SOURCE_DIR}/properties/Android/res/*.xml")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_genyAndroidSources}
    "${CMAKE_SOURCE_DIR}/properties/Android/AndroidManifest.xml"
    "${CMAKE_SOURCE_DIR}/properties/Android/res/xml/miniapp_network_security.xml")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_genyGradle}")
file(READ "${_genyGradle}" _genyGradleContents)
string(APPEND _genyGradleContents "\n dependencies { implementation 'androidx.webkit:webkit:1.12.1' }\n")
# Discover the operator's client-only Firebase config on every configure.
# Official CI supplies the same input; server credentials never enter builds.
set(GENYCASTER_ANDROID_FCM_CONFIG "" CACHE FILEPATH "Firebase Android google-services.json override")
option(GENYCASTER_REQUIRE_ANDROID_FCM "Require Android FCM packaging" OFF)
file(GLOB _genyLocalFirebase CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/google-services.json")
set(_genyFirebaseConfig "${GENYCASTER_ANDROID_FCM_CONFIG}")

set(GENYCASTER_ANDROID_FCM_RESOURCES "" CACHE FILEPATH "Firebase client Android values XML")
if(_genyFirebaseConfig AND GENYCASTER_ANDROID_FCM_RESOURCES)
    message(FATAL_ERROR "Select either Firebase JSON or legacy Firebase XML, not both")
endif()
if(NOT _genyFirebaseConfig AND NOT GENYCASTER_ANDROID_FCM_RESOURCES)
    set(_genyFirebaseConfig "${_genyLocalFirebase}")
endif()
set(_genyFirebaseResources "${GENYCASTER_ANDROID_FCM_RESOURCES}")
if(_genyFirebaseConfig)
    set(_genyFirebaseResources "${CMAKE_CURRENT_BINARY_DIR}/geny_firebase_config.xml")
    set(_genyFirebaseGenerator "${CMAKE_SOURCE_DIR}/ci/generate_android_firebase_config.py")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${_genyFirebaseConfig}" "${_genyFirebaseGenerator}")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${_genyFirebaseGenerator}"
        "${_genyFirebaseConfig}" "${_genyFirebaseResources}" RESULT_VARIABLE _genyFirebaseResult)
    if(NOT _genyFirebaseResult STREQUAL "0")
        message(FATAL_ERROR "Firebase Android client configuration generation failed")
    endif()
endif()
if(GENYCASTER_REQUIRE_ANDROID_FCM AND NOT _genyFirebaseResources)
    message(FATAL_ERROR "Android FCM required: provide google-services.json")
endif()

foreach(_pushClass GenyPush GenyPushService GenyPushPermissionActivity GenyPushOpenActivity)
    file(REMOVE "${_genycasterAndroidPackage}/src/com/genyleap/genycaster/${_pushClass}.java")
endforeach()
file(REMOVE "${_genycasterAndroidPackage}/res/values/geny_firebase_config.xml"
    "${_genycasterAndroidPackage}/res/drawable/geny_push_status.xml")
file(GLOB _genyPreviousPushStrings "${_genycasterAndroidPackage}/res/values*/geny_push_strings.xml")
if(NOT _genyFirebaseResources AND _genyPreviousPushStrings)
    file(REMOVE ${_genyPreviousPushStrings})
endif()
if(_genyFirebaseResources)
    if(NOT EXISTS "${_genyFirebaseResources}")
        message(FATAL_ERROR "Firebase client resource file missing")
    endif()
    file(READ "${_genyFirebaseResources}" _firebaseValues)
    foreach(_firebaseKey google_app_id gcm_defaultSenderId google_api_key project_id)
        string(FIND "${_firebaseValues}" "name=\"${_firebaseKey}\"" _firebaseKeyOffset)
        if(_firebaseKeyOffset EQUAL -1)
            message(FATAL_ERROR "Firebase client resource file is incomplete")
        endif()
    endforeach()
    configure_file("${_genyFirebaseResources}"
        "${_genycasterAndroidPackage}/res/values/geny_firebase_config.xml" COPYONLY)
    file(COPY "${CMAKE_SOURCE_DIR}/properties/Android/push-src/" DESTINATION "${_genycasterAndroidPackage}/src")
    file(COPY "${CMAKE_SOURCE_DIR}/properties/Android/push-res/" DESTINATION "${_genycasterAndroidPackage}/res")
    file(GLOB_RECURSE _genyPushSources CONFIGURE_DEPENDS
        "${CMAKE_SOURCE_DIR}/properties/Android/push-src/*" "${CMAKE_SOURCE_DIR}/properties/Android/push-res/*")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_genyPushSources})
    # Independent native service needs Android resources even before Qt starts.
    # Generate every locale directly from the reviewed Qt ID catalogs.
    set(_genyNotificationGenerator "${CMAKE_SOURCE_DIR}/ci/generate_notification_catalog.py")
    file(GLOB _genyNotificationCatalogs CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/ui/i18n/qml_*.ts")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${_genyNotificationGenerator}" ${_genyNotificationCatalogs})
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${_genyNotificationGenerator}"
        --catalogs "${CMAKE_SOURCE_DIR}/ui/i18n"
        --android "${_genycasterAndroidPackage}/res"
        COMMAND_ERROR_IS_FATAL ANY)

    if(NOT _genyFirebaseConfig)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_genyFirebaseResources}")
    endif()
    file(READ "${CMAKE_SOURCE_DIR}/properties/Android/AndroidManifest.xml" _genyManifest)
    string(REPLACE "<!-- %%INSERT_PERMISSIONS -->"
        "<!-- %%INSERT_PERMISSIONS -->
    <uses-permission android:name=\"android.permission.POST_NOTIFICATIONS\"/>"
        _genyManifest "${_genyManifest}")
    string(REPLACE "</application>" [=[
        <meta-data android:name="firebase_messaging_auto_init_enabled" android:value="false"/>
        <meta-data android:name="firebase_analytics_collection_enabled" android:value="false"/>
        <service android:name=".GenyPushService" android:exported="false">
            <intent-filter><action android:name="com.google.firebase.MESSAGING_EVENT"/></intent-filter>
        </service>
        <activity android:name=".GenyPushPermissionActivity" android:exported="false" android:theme="@android:style/Theme.Translucent.NoTitleBar"/>
        <activity android:name=".GenyPushOpenActivity" android:exported="false" android:theme="@android:style/Theme.Translucent.NoTitleBar"/>
    </application>]=] _genyManifest "${_genyManifest}")
    file(WRITE "${_genycasterAndroidPackage}/AndroidManifest.xml" "${_genyManifest}")
    string(APPEND _genyGradleContents "\n dependencies { implementation platform('com.google.firebase:firebase-bom:35.2.0'); implementation 'com.google.firebase:firebase-messaging' }\n")
    # A standalone JNI receiver is intentionally not linked to Qt or the UI
    # executable. Android may load it on a cold Firebase service callback.
    add_library(genycaster_push_receiver SHARED
        "${CMAKE_SOURCE_DIR}/ui/app/platform/push/android_receiver_jni.cpp")
    target_compile_features(genycaster_push_receiver PRIVATE cxx_std_26)
    set_target_properties(genycaster_push_receiver PROPERTIES
        CXX_SCAN_FOR_MODULES OFF AUTOMOC OFF AUTORCC OFF AUTOUIC OFF
        CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON
        OUTPUT_NAME genycaster_push_receiver)
    farcaster_enable_warnings(genycaster_push_receiver)
    add_dependencies(genycaster genycaster_push_receiver)
    set_property(TARGET genycaster APPEND PROPERTY QT_ANDROID_EXTRA_LIBS
        "$<TARGET_FILE:genycaster_push_receiver>")
    target_sources(genycaster PRIVATE
        "${CMAKE_SOURCE_DIR}/ui/app/platform/push/android_push_bridge.cpp"
        "${CMAKE_SOURCE_DIR}/ui/app/platform/push/android_push_bridge.hpp")
    target_compile_definitions(genycaster PRIVATE GENYCASTER_ANDROID_FCM=1)
endif()
file(WRITE "${_genycasterAndroidPackage}/build.gradle" "${_genyGradleContents}")

set_target_properties(genycaster PROPERTIES
    QT_ANDROID_PACKAGE_SOURCE_DIR "${_genycasterAndroidPackage}"
    QT_ANDROID_APP_NAME "Genycaster")

# Preserve historical manifest identity when rebuilding legacy releases.
# Future versions use an ordered numeric code and canonical release name.
if(PROJECT_VERSION VERSION_GREATER "1.0.512")
    if(PROJECT_VERSION_MINOR GREATER 999 OR PROJECT_VERSION_PATCH GREATER 999
       OR PROJECT_VERSION_MAJOR GREATER 2099)
        message(FATAL_ERROR "Version exceeds Android versionCode encoding")
    endif()
    math(EXPR _genycasterAndroidVersionCode
        "${PROJECT_VERSION_MAJOR} * 1000000 + ${PROJECT_VERSION_MINOR} * 1000 + ${PROJECT_VERSION_PATCH}")
    set_target_properties(genycaster PROPERTIES
        QT_ANDROID_VERSION_CODE "${_genycasterAndroidVersionCode}"
        QT_ANDROID_VERSION_NAME "${GENYCASTER_RELEASE_VERSION}")
endif()
