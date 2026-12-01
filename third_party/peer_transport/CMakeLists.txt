# Data-only WebRTC. Keep the same static TLS backend on Windows and Linux.
include(FetchContent)
# Honor local options in dependencies with an older policy version.
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
set(BUILD_SHARED_LIBS OFF)
set(ENABLE_PROGRAMS OFF)
set(ENABLE_TESTING OFF)
set(MBEDTLS_FATAL_WARNINGS OFF)
# libdatachannel uses the DTLS-SRTP extension even with media disabled.
add_compile_definitions(MBEDTLS_SSL_DTLS_SRTP)
FetchContent_Declare(mhf_mbedtls
    GIT_REPOSITORY https://github.com/Mbed-TLS/mbedtls.git
    GIT_TAG 82e69999f91126589a28b70dd75b69fbcabe2711)
FetchContent_MakeAvailable(mhf_mbedtls)
add_library(MbedTLS::MbedTLS INTERFACE IMPORTED)
set_property(TARGET MbedTLS::MbedTLS PROPERTY INTERFACE_LINK_LIBRARIES mbedtls)
set(USE_MBEDTLS ON)
set(NO_WEBSOCKET ON)
set(NO_MEDIA ON)
set(NO_EXAMPLES ON)
set(NO_TESTS ON)
set(NO_SERVER ON)
FetchContent_Declare(mhf_datachannel
    GIT_REPOSITORY https://github.com/paullouisageneau/libdatachannel.git
    GIT_TAG 4e4f4892dccb2a57fe3a490d0c9d958de4244e74
    GIT_SUBMODULES deps/libjuice deps/plog deps/usrsctp
    PATCH_COMMAND "${CMAKE_COMMAND}" "-DJUICE_DIR=<SOURCE_DIR>/deps/libjuice"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/patch_libjuice.cmake")
FetchContent_MakeAvailable(mhf_datachannel)
