# The Android build's HTTPS (curl over Mbed TLS, app/thirdparty) used by several threads at once, as the game does at
# every start (the lobby, the avatars, the country, the update): run.sh builds and runs it.
cmake_minimum_required(VERSION 3.20)
project(tls_test C CXX)
set(CMAKE_CXX_STANDARD 20)
set(THIRDPARTY "${CMAKE_CURRENT_SOURCE_DIR}/../../../app/thirdparty")
find_package(Threads REQUIRED)

# as app/CMakeLists.txt has them
file(GLOB MK9_MBEDTLS_SOURCES "${THIRDPARTY}/mbedtls/library/*.c")
add_library(mk9_mbedtls STATIC ${MK9_MBEDTLS_SOURCES})
target_include_directories(mk9_mbedtls PUBLIC "${THIRDPARTY}/mbedtls/include" PRIVATE "${THIRDPARTY}/mbedtls/library")
target_compile_options(mk9_mbedtls PRIVATE -w)
target_link_libraries(mk9_mbedtls PUBLIC Threads::Threads)
set(MBEDTLS_INCLUDE_DIR "${THIRDPARTY}/mbedtls/include" CACHE PATH "" FORCE)
set(MBEDTLS_LIBRARY mk9_mbedtls CACHE STRING "" FORCE)
set(MBEDX509_LIBRARY mk9_mbedtls CACHE STRING "" FORCE)
set(MBEDCRYPTO_LIBRARY mk9_mbedtls CACHE STRING "" FORCE)
foreach(off BUILD_CURL_EXE BUILD_SHARED_LIBS BUILD_TESTING BUILD_LIBCURL_DOCS BUILD_MISC_DOCS ENABLE_CURL_MANUAL
        CURL_USE_OPENSSL CURL_USE_LIBPSL CURL_USE_LIBSSH2 CURL_USE_LIBSSH CURL_ZLIB CURL_BROTLI CURL_ZSTD USE_NGHTTP2
        USE_LIBIDN2 CURL_USE_GSSAPI CURL_USE_PKGCONFIG CURL_USE_CMAKECONFIG CURL_ENABLE_EXPORT_TARGET
        ENABLE_UNIX_SOCKETS BUILD_EXAMPLES)
    set(${off} OFF CACHE BOOL "" FORCE)
endforeach()
foreach(on BUILD_STATIC_LIBS CURL_USE_MBEDTLS HTTP_ONLY CURL_DISABLE_INSTALL)
    set(${on} ON CACHE BOOL "" FORCE)
endforeach()
set(CMAKE_DISABLE_FIND_PACKAGE_Perl TRUE)
set(CURL_CA_BUNDLE "none" CACHE STRING "" FORCE)
set(CURL_CA_PATH "none" CACHE STRING "" FORCE)
add_subdirectory("${THIRDPARTY}/curl" curl EXCLUDE_FROM_ALL)

add_executable(tls_test tls_test.cpp)
target_link_libraries(tls_test PRIVATE CURL::libcurl_static Threads::Threads)
