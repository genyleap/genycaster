# iOS device/simulator toolchain ownership. Package identity and assets remain
# in properties/iOS/Configure.cmake. Use the same module-aware compiler path as CI.
if(NOT CMAKE_GENERATOR MATCHES "^Ninja( Multi-Config)?$")
    message(FATAL_ERROR "Genycaster iOS requires Ninja or Ninja Multi-Config.")
endif()

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang"
   OR NOT CMAKE_CXX_COMPILER_CLANG_SCAN_DEPS
   OR NOT EXISTS "${CMAKE_CXX_COMPILER_CLANG_SCAN_DEPS}")
    message(FATAL_ERROR
        "Genycaster iOS requires LLVM Clang with clang-scan-deps, as in CI. "
        "Select the ios-device or ios-simulator preset with GENYCASTER_LLVM_ROOT "
        "pointing to the LLVM installation. Use a fresh CMake build directory.")
endif()

get_filename_component(_genycasterIosSdk "${CMAKE_OSX_SYSROOT}" NAME)
string(TOLOWER "${_genycasterIosSdk}" _genycasterIosSdk)
if(_genycasterIosSdk MATCHES "^iphoneos([0-9.]*[.]sdk)?$")
    if(NOT CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
        message(FATAL_ERROR "iOS device builds require CMAKE_OSX_ARCHITECTURES=arm64.")
    endif()
elseif(_genycasterIosSdk MATCHES "^iphonesimulator([0-9.]*[.]sdk)?$")
    if(NOT CMAKE_OSX_ARCHITECTURES MATCHES "^(arm64|x86_64)$")
        message(FATAL_ERROR
            "Select one simulator architecture (arm64 or x86_64) matching the Qt SDK.")
    endif()
else()
    message(FATAL_ERROR
        "Set CMAKE_OSX_SYSROOT to iphoneos or iphonesimulator for the iOS target.")
endif()
unset(_genycasterIosSdk)

# Do not accidentally select Homebrew's macOS OpenSSL for an iOS build.
# Device and simulator static archives are not interchangeable, even on arm64.
set(OPENSSL_USE_STATIC_LIBS TRUE)

function(genycaster_ios_validate_crypto)
    if(NOT OPENSSL_ROOT_DIR OR NOT IS_DIRECTORY "${OPENSSL_ROOT_DIR}")
        message(FATAL_ERROR
            "Provide OPENSSL_ROOT_DIR for the selected iOS SDK and architecture. "
            "A macOS OpenSSL installation is not a valid iOS dependency.")
    endif()

    find_package(OpenSSL 3 REQUIRED COMPONENTS Crypto)
    file(REAL_PATH "${OPENSSL_ROOT_DIR}" _root)
    file(REAL_PATH "${OPENSSL_CRYPTO_LIBRARY}" _crypto)
    file(REAL_PATH "${OPENSSL_INCLUDE_DIR}" _headers)
    cmake_path(IS_PREFIX _root "${_crypto}" NORMALIZE _cryptoInRoot)
    cmake_path(IS_PREFIX _root "${_headers}" NORMALIZE _headersInRoot)
    if(NOT _cryptoInRoot OR NOT _headersInRoot OR NOT _crypto MATCHES "[.]a$")
        message(FATAL_ERROR
            "iOS OpenSSL must resolve to headers and a static libcrypto.a "
            "inside OPENSSL_ROOT_DIR; clear stale CMake cache entries.")
    endif()

    # Link (never execute) a real Crypto call using the active target SDK.
    # This catches a wrong Mach-O platform or architecture before the app build.
    set(CMAKE_TRY_COMPILE_TARGET_TYPE EXECUTABLE)
    try_compile(_cryptoLinks
        SOURCE_FROM_CONTENT genycaster_ios_crypto_probe.cpp
            "#include <openssl/crypto.h>\nint main() { return OpenSSL_version_num() == 0; }\n"
        LINK_LIBRARIES OpenSSL::Crypto
        NO_CACHE
        OUTPUT_VARIABLE _cryptoLinkLog)
    if(NOT _cryptoLinks)
        message(FATAL_ERROR
            "OpenSSL cannot link for ${CMAKE_OSX_SYSROOT} / ${CMAKE_OSX_ARCHITECTURES}. "
            "Use a static OpenSSL built for this exact iOS target.\n${_cryptoLinkLog}")
    endif()
endfunction()
