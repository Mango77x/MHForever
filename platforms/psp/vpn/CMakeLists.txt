# mhf-vpn, the VPN of HunterVerse without root (docs/34-hunterverse.md). Linux only. It sits next to the games.
add_library(mhf_vpn_profile STATIC profile.cpp)
target_include_directories(mhf_vpn_profile PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
mhf_target_warnings(mhf_vpn_profile)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(mhf_vpn main.cpp)
    set_target_properties(mhf_vpn PROPERTIES OUTPUT_NAME mhf-vpn)
    target_link_libraries(mhf_vpn PRIVATE mhf_vpn_profile)
    mhf_target_warnings(mhf_vpn)
endif()

# OpenVPN itself, a program of its own under the GPL version 2, which mhf-vpn starts. Off: mhf-vpn uses the one installed on
# the computer. On: the release pinned here is built and sits next to the games as mhf-openvpn, so the player installs
# nothing. It needs make, pkg-config and the development files of OpenSSL, LZO, LZ4 and libcap-ng, with their static
# libraries: the program then needs nothing but the C library.
option(MHF_BUNDLED_OPENVPN "Build OpenVPN for the games' own VPN (HunterVerse)" OFF)
if(MHF_BUNDLED_OPENVPN AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    include(ExternalProject)
    set(MHF_OPENVPN_PROGRAM ${CMAKE_CURRENT_BINARY_DIR}/mhf-openvpn CACHE INTERNAL "The OpenVPN built for the games")
    ExternalProject_Add(mhf_openvpn
        URL https://github.com/OpenVPN/openvpn/releases/download/v2.6.24/openvpn-2.6.24.tar.gz
        URL_HASH SHA256=159bd402bac1dfba4aafb021bf788be6a18b2238d1214d60fdc6713a72cf1f32
        DOWNLOAD_NO_PROGRESS ON
        PREFIX ${CMAKE_BINARY_DIR}/_deps/openvpn
        BUILD_IN_SOURCE ON
        CONFIGURE_COMMAND ${CMAKE_COMMAND} -E env CC=${CMAKE_C_COMPILER} "CFLAGS=-O2"
            "OPENSSL_LIBS=-l:libssl.a -l:libcrypto.a -ldl -lpthread" "LZO_LIBS=-l:liblzo2.a" "LZ4_LIBS=-l:liblz4.a"
            "LIBCAPNG_LIBS=-l:libcap-ng.a" ./configure --quiet --disable-plugins --disable-dco --disable-management --disable-debug
        BUILD_COMMAND make -s -C include COMMAND make -s -C src/compat COMMAND make -s -C src/openvpn
        INSTALL_COMMAND ${CMAKE_COMMAND} -E copy src/openvpn/openvpn ${MHF_OPENVPN_PROGRAM}
        COMMAND ${CMAKE_COMMAND} -E cat ${CMAKE_CURRENT_SOURCE_DIR}/openvpn-source.txt COPYING > ${MHF_OPENVPN_PROGRAM}.LICENSE.txt
        BUILD_BYPRODUCTS ${MHF_OPENVPN_PROGRAM}
        LOG_CONFIGURE ON LOG_BUILD ON LOG_OUTPUT_ON_FAILURE ON)
endif()
