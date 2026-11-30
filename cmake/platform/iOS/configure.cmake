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

# Build and cache target-specific static dependencies, never host binaries.
function(genycaster_ios_provision_openssl output)
    set(_version "3.5.9")
    set(_sha "603f5602e2eef00d77fbd429d34dcd5822bb301757a1bc9cdb24c670f1eb859a")
    get_filename_component(_sdkName "${CMAKE_OSX_SYSROOT}" NAME)
    string(TOLOWER "${_sdkName}" _sdkName)
    if(_sdkName MATCHES "^iphonesimulator")
        set(_sdk "iphonesimulator")
        set(_target "iossimulator-${CMAKE_OSX_ARCHITECTURES}-xcrun")
        set(_minFlag "-mios-simulator-version-min")
    else()
        set(_sdk "iphoneos")
        set(_target "ios64-xcrun")
        set(_minFlag "-miphoneos-version-min")
    endif()
    if(IS_ABSOLUTE "${CMAKE_OSX_SYSROOT}")
        set(_sdkPath "${CMAKE_OSX_SYSROOT}")
    else()
        execute_process(COMMAND xcrun --sdk "${_sdk}" --show-sdk-path
            OUTPUT_VARIABLE _sdkPath OUTPUT_STRIP_TRAILING_WHITESPACE
            COMMAND_ERROR_IS_FATAL ANY)
    endif()
    execute_process(COMMAND xcrun --sdk "${_sdk}" --find clang
        OUTPUT_VARIABLE _cc OUTPUT_STRIP_TRAILING_WHITESPACE
        COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND "${_cc}" --version
        OUTPUT_VARIABLE _ccVersion OUTPUT_STRIP_TRAILING_WHITESPACE
        COMMAND_ERROR_IS_FATAL ANY)
    if(NOT EXISTS "${_sdkPath}/usr/include/stdlib.h")
        message(FATAL_ERROR "Incomplete Apple SDK: ${_sdkPath}")
    endif()
    find_program(_make NAMES make gmake REQUIRED NO_CMAKE_FIND_ROOT_PATH)
    find_program(_perl NAMES perl REQUIRED NO_CMAKE_FIND_ROOT_PATH)
    set(_minimum "${CMAKE_OSX_DEPLOYMENT_TARGET}")
    if(NOT _minimum)
        set(_minimum "18.0")
    endif()
    string(SHA256 _key "${_sha}|${_sdkPath}|${_cc}|${_ccVersion}|${_target}|${_minimum}")
    string(SUBSTRING "${_key}" 0 16 _key)
    set(_cache "${CMAKE_BINARY_DIR}/_deps/ios-openssl")
    set(_work "${_cache}/${_key}")
    set(_prefix "${_work}/install")
    file(MAKE_DIRECTORY "${_work}")
    file(LOCK "${_work}/build.lock" GUARD FUNCTION TIMEOUT 600)
    if(EXISTS "${_work}/complete"
       AND EXISTS "${_prefix}/lib/libcrypto.a"
       AND EXISTS "${_prefix}/lib/libssl.a"
       AND EXISTS "${_prefix}/include/openssl/opensslv.h")
        set(${output} "${_prefix}" PARENT_SCOPE)
        return()
    endif()
    set(_archive "${_cache}/openssl-${_version}.tar.gz")
    # Lock the shared archive separately across ABI-specific builds.
    file(LOCK "${_cache}/download.lock" TIMEOUT 600)
    file(DOWNLOAD
        "https://github.com/openssl/openssl/releases/download/openssl-${_version}/openssl-${_version}.tar.gz"
        "${_archive}" EXPECTED_HASH "SHA256=${_sha}" TLS_VERIFY ON
        TIMEOUT 600 INACTIVITY_TIMEOUT 90 SHOW_PROGRESS)
    file(LOCK "${_cache}/download.lock" RELEASE)
    file(REMOVE_RECURSE "${_work}/source" "${_prefix}")
    file(REMOVE "${_work}/complete")
    file(MAKE_DIRECTORY "${_work}/source")
    file(ARCHIVE_EXTRACT INPUT "${_archive}" DESTINATION "${_work}/source")
    set(_source "${_work}/source/openssl-${_version}")
    set(_flags "-isysroot \"${_sdkPath}\" ${_minFlag}=${_minimum}")
    # OpenSSL is C code; use Xcode's compiler with the explicit target SDK.
    set(_environment "${CMAKE_COMMAND}" -E env
        "SDKROOT=${_sdkPath}" "CC=${_cc}"
        "CFLAGS=-O3 ${_flags}" "LDFLAGS=${_flags}")
    message(STATUS "Genycaster: provisioning OpenSSL ${_version} for ${_sdk}/${CMAKE_OSX_ARCHITECTURES}")
    execute_process(COMMAND ${_environment} "${_perl}" Configure "${_target}"
        no-shared no-tests "--prefix=${_prefix}" --libdir=lib
        WORKING_DIRECTORY "${_source}"
        OUTPUT_FILE "${_work}/configure.log" ERROR_FILE "${_work}/configure.log"
        RESULT_VARIABLE _result)
    if(NOT _result STREQUAL "0")
        message(FATAL_ERROR "iOS OpenSSL configure failed: ${_work}/configure.log")
    endif()
    include(ProcessorCount)
    ProcessorCount(_jobs)
    if(_jobs LESS 1)
        set(_jobs 1)
    elseif(_jobs GREATER 4)
        set(_jobs 4)
    endif()
    execute_process(COMMAND ${_environment} "${_make}" "-j${_jobs}" build_libs
        WORKING_DIRECTORY "${_source}"
        OUTPUT_FILE "${_work}/build.log" ERROR_FILE "${_work}/build.log"
        RESULT_VARIABLE _result)
    if(NOT _result STREQUAL "0")
        message(FATAL_ERROR "iOS OpenSSL build failed: ${_work}/build.log")
    endif()
    execute_process(COMMAND ${_environment} "${_make}" install_dev
        WORKING_DIRECTORY "${_source}"
        OUTPUT_FILE "${_work}/install.log" ERROR_FILE "${_work}/install.log"
        RESULT_VARIABLE _result)
    if(NOT _result STREQUAL "0" OR NOT EXISTS "${_prefix}/lib/libcrypto.a"
       OR NOT EXISTS "${_prefix}/lib/libssl.a"
       OR NOT EXISTS "${_prefix}/include/openssl/opensslv.h")
        message(FATAL_ERROR "iOS OpenSSL install failed: ${_work}/install.log")
    endif()
    file(WRITE "${_work}/complete" "${_key}\n")
    set(${output} "${_prefix}" PARENT_SCOPE)
endfunction()

function(genycaster_ios_validate_crypto)
    # A complete explicitly supplied prefix is still supported; an incomplete
    # legacy IDE path must not stop automatic provisioning or be overwritten.
    if(OPENSSL_ROOT_DIR AND EXISTS "${OPENSSL_ROOT_DIR}/lib/libcrypto.a"
       AND EXISTS "${OPENSSL_ROOT_DIR}/lib/libssl.a"
       AND EXISTS "${OPENSSL_ROOT_DIR}/include/openssl/opensslv.h")
        set(_root "${OPENSSL_ROOT_DIR}")
    else()
        if(OPENSSL_ROOT_DIR)
            message(STATUS "Incomplete iOS OpenSSL override; provisioning a private build-cache copy")
        endif()
        genycaster_ios_provision_openssl(_root)
    endif()
    file(REAL_PATH "${_root}" _root)
    set(_crypto "${_root}/lib/libcrypto.a")
    set(_ssl "${_root}/lib/libssl.a")
    # Global imported targets bypass Qt Creator's host package provider.
    add_library(OpenSSL::Crypto STATIC IMPORTED GLOBAL)
    set_target_properties(OpenSSL::Crypto PROPERTIES IMPORTED_LOCATION "${_crypto}"
        INTERFACE_INCLUDE_DIRECTORIES "${_root}/include")
    add_library(OpenSSL::SSL STATIC IMPORTED GLOBAL)
    set_target_properties(OpenSSL::SSL PROPERTIES IMPORTED_LOCATION "${_ssl}"
        INTERFACE_INCLUDE_DIRECTORIES "${_root}/include"
        INTERFACE_LINK_LIBRARIES OpenSSL::Crypto)
    set(CMAKE_TRY_COMPILE_TARGET_TYPE EXECUTABLE)
    # This probe is a non-module translation unit. The application keeps
    # scanning enabled for all of its named modules.
    set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
    try_compile(_cryptoLinks
        SOURCE_FROM_CONTENT genycaster_ios_crypto_probe.cpp
            "#include <openssl/crypto.h>\n#include <openssl/ssl.h>\nint main() { return OpenSSL_version_num() == 0 || TLS_method() == nullptr; }\n"
        LINK_LIBRARIES OpenSSL::Crypto OpenSSL::SSL
        NO_CACHE OUTPUT_VARIABLE _cryptoLinkLog)
    if(NOT _cryptoLinks)
        message(FATAL_ERROR "OpenSSL cannot link for ${CMAKE_OSX_SYSROOT} / ${CMAKE_OSX_ARCHITECTURES}.\n${_cryptoLinkLog}")
    endif()
    message(STATUS "Genycaster iOS OpenSSL: ${_root}")
endfunction()

function(genycaster_ios_setup_boost_headers)
    if(TARGET Boost::headers)
        return()
    endif()
    # The providers compile Boost.JSON from source; only headers are portable.
    find_path(_boost NAMES boost/json/src.hpp
        HINTS /opt/homebrew/opt/boost/include /opt/homebrew/include
              /usr/local/opt/boost/include /usr/local/include
        NO_CMAKE_FIND_ROOT_PATH)
    if(NOT _boost OR NOT EXISTS "${_boost}/boost/version.hpp")
        include(FetchContent)
        FetchContent_Declare(genycaster_ios_boost
            URL "https://archives.boost.io/release/1.89.0/source/boost_1_89_0.tar.bz2"
            URL_HASH "SHA256=85a33fa22621b4f314f8e85e1a5e2a9363d22e4f4992925d4bb3bc631b5a0c7a"
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE
            SOURCE_SUBDIR "__genycaster_headers_only__")
        FetchContent_MakeAvailable(genycaster_ios_boost)
        set(_boost "${genycaster_ios_boost_SOURCE_DIR}")
    endif()
    if(NOT EXISTS "${_boost}/boost/json/src.hpp" OR NOT EXISTS "${_boost}/boost/version.hpp")
        message(FATAL_ERROR "Incomplete iOS Boost header distribution: ${_boost}")
    endif()
    add_library(genycaster_ios_boost_headers INTERFACE)
    add_library(Boost::headers ALIAS genycaster_ios_boost_headers)
    target_include_directories(genycaster_ios_boost_headers SYSTEM INTERFACE "${_boost}")
endfunction()
