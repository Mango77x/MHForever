# rcheevos v12.5.0 (https://github.com/RetroAchievements/rcheevos, tag v12.5.0, 1433173), MIT (LICENSE).
# Unmodified sources, minus RAIntegration (a Windows DLL for set developers) and the libretro helpers, which are not used,
# and one fix in src/rc_client.c (rc_client_raise_mastery_event, marked "MHForever"): closing the game after the last
# achievement's award came back but before the next frame read a null game.
# RetroAchievements in casual mode (core/achievements, docs/21-retroachievements.md).
file(GLOB MHF_RCHEEVOS_SOURCES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/src/*.c
     ${CMAKE_CURRENT_SOURCE_DIR}/src/rapi/*.c
     ${CMAKE_CURRENT_SOURCE_DIR}/src/rcheevos/*.c
     ${CMAKE_CURRENT_SOURCE_DIR}/src/rhash/*.c)
add_library(mhf_rcheevos STATIC ${MHF_RCHEEVOS_SOURCES})
target_include_directories(mhf_rcheevos SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
# The client works out the RetroAchievements hash of the player's own disc image (rc_hash).
target_compile_definitions(mhf_rcheevos PUBLIC RC_CLIENT_SUPPORTS_HASH)
if(MSVC)
    target_compile_options(mhf_rcheevos PRIVATE /W0)
    target_compile_definitions(mhf_rcheevos PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(mhf_rcheevos PRIVATE -w)
    if(MHF_SANITIZE)
        # rcheevos sizes its allocations in a first pass over a null buffer (RC_ALLOC_WITH_TRAILING, src/rcheevos) and
        # walks empty lists from a null pointer: its design, which UBSan stops on. UBSan is left out for this library
        # only; AddressSanitizer still checks it.
        target_compile_options(mhf_rcheevos PRIVATE -fno-sanitize=undefined)
    endif()
endif()
set_target_properties(mhf_rcheevos PROPERTIES POSITION_INDEPENDENT_CODE ON)
