# Core: console-independent code (docs/02-architecture.md §1).
add_library(mhf_core STATIC
    base/dds.cpp
    base/version.cpp
    host/actions.cpp
    host/cores.cpp
    host/game_actions.cpp
    host/touch_buttons.cpp
    host/keymap.cpp
    host/padmap.cpp
    host/texture_use.cpp
    host/wishlist.cpp
)
target_include_directories(mhf_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(mhf_core PRIVATE MHF_VERSION_STRING="${PROJECT_VERSION}")
mhf_target_warnings(mhf_core)

# Rooms shared by every console's multiplayer adapter (docs/08-multiplayer.md §1.1).
add_library(mhf_net STATIC
    net/local_network.cpp
)
target_include_directories(mhf_net PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
mhf_target_warnings(mhf_net)

# Overlays drawn over a game: text and shapes (Painter) and the in-game menu (docs/07-launcher-ux.md section 3c).
# The launcher's fonts, inside the program (overlay/launcher_fonts.hpp), in the order of overlay::Face.
set(_fonts "")
set(_list "")
foreach(_font manrope/Manrope-Regular manrope/Manrope-SemiBold manrope/Manrope-Bold sora/Sora-Bold)
    set(_file ${PROJECT_SOURCE_DIR}/third_party/fonts/${_font}.ttf)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_file})
    file(READ ${_file} _bytes HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _bytes "${_bytes}")
    string(REGEX REPLACE "((0x..,){32})" "\\1\n" _bytes "${_bytes}")
    get_filename_component(_name ${_font} NAME)
    string(REPLACE "-" "_" _name ${_name})
    string(APPEND _fonts "constexpr unsigned char ${_name}[] = {\n${_bytes}};\n")
    string(APPEND _list "${_name}, ")
endforeach()
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/launcher_fonts.cpp @ONLY CONTENT
"#include \"overlay/launcher_fonts.hpp\"
namespace mhf::overlay {
namespace {
${_fonts}}
const std::span<const unsigned char> kLauncherFonts[4] = {${_list}};
}
")

add_library(mhf_overlay STATIC overlay/painter.cpp overlay/menu.cpp overlay/controls_page.cpp overlay/settings_page.cpp overlay/icon.cpp
            ${CMAKE_CURRENT_BINARY_DIR}/launcher_fonts.cpp)
target_include_directories(mhf_overlay PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(mhf_overlay PRIVATE mhf_stb_truetype)
mhf_target_warnings(mhf_overlay)

# The local link between the game program and the launcher (docs/07-launcher-ux.md section 3c).
add_library(mhf_link STATIC link/link.cpp link/protocol.cpp)
target_include_directories(mhf_link PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
if(WIN32)
    target_link_libraries(mhf_link PUBLIC ws2_32)
endif()
mhf_target_warnings(mhf_link)

# RetroAchievements in casual mode (docs/21-retroachievements.md): rcheevos and the system's HTTPS stack.
add_library(mhf_achievements STATIC achievements/achievements.cpp achievements/http.cpp achievements/sounds.cpp achievements/account.cpp)
target_include_directories(mhf_achievements PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}
    PRIVATE ${PROJECT_SOURCE_DIR}/third_party/rcheevos/src) # rhash/md5.h, rcheevos' own MD5 for the disc hash
target_link_libraries(mhf_achievements PRIVATE mhf_rcheevos mhf_stb_image)
if(WIN32)
    target_link_libraries(mhf_achievements PRIVATE winhttp)
elseif(NOT ANDROID)
    find_package(Threads REQUIRED)
    target_link_libraries(mhf_achievements PRIVATE Threads::Threads)
endif()
mhf_target_warnings(mhf_achievements)

if(MHF_BUILD_TESTS)
    add_executable(test_achievements tests/test_achievements.cpp)
    target_include_directories(test_achievements PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_achievements PRIVATE mhf_achievements)
    mhf_target_warnings(test_achievements)
    add_test(NAME achievements_casual COMMAND test_achievements)

    add_executable(test_link tests/test_link.cpp)
    target_include_directories(test_link PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_link PRIVATE mhf_link)
    mhf_target_warnings(test_link)
    add_test(NAME link_local COMMAND test_link)

    add_executable(test_menu tests/test_menu.cpp)
    target_include_directories(test_menu PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_compile_definitions(test_menu PRIVATE MHF_FONT_DIR="${PROJECT_SOURCE_DIR}/third_party/fonts/liberation-sans"
                                                 MHF_JAPANESE_FONT="${MHF_NOTO_SANS_JP}")
    target_link_libraries(test_menu PRIVATE mhf_overlay)
    mhf_target_warnings(test_menu)
    add_test(NAME overlay_menu COMMAND test_menu)

    add_executable(test_settings_page tests/test_settings_page.cpp)
    target_include_directories(test_settings_page PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_compile_definitions(test_settings_page PRIVATE MHF_FONT_DIR="${PROJECT_SOURCE_DIR}/third_party/fonts/liberation-sans")
    target_link_libraries(test_settings_page PRIVATE mhf_overlay)
    mhf_target_warnings(test_settings_page)
    add_test(NAME settings_page COMMAND test_settings_page)

    add_executable(test_actions tests/test_actions.cpp)
    target_include_directories(test_actions PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_actions PRIVATE mhf_core)
    mhf_target_warnings(test_actions)
    add_test(NAME host_actions COMMAND test_actions)

    add_executable(test_wishlist tests/test_wishlist.cpp)
    target_include_directories(test_wishlist PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_wishlist PRIVATE mhf_core)
    mhf_target_warnings(test_wishlist)
    add_test(NAME host_wishlist COMMAND test_wishlist)

    add_executable(test_link_protocol tests/test_link_protocol.cpp)
    target_include_directories(test_link_protocol PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_link_protocol PRIVATE mhf_link)
    mhf_target_warnings(test_link_protocol)
    add_test(NAME link_protocol COMMAND test_link_protocol)

    add_executable(test_local_network tests/test_local_network.cpp)
    target_include_directories(test_local_network PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_local_network PRIVATE mhf_net)
    mhf_target_warnings(test_local_network)
    add_test(NAME net_local_network COMMAND test_local_network)
endif()

# Launcher entry point. For now it only reports its version; see docs/07-launcher-ux.md.
add_executable(mhf app/main.cpp)
target_link_libraries(mhf PRIVATE mhf_core)
mhf_target_warnings(mhf)

# Desktop host (window, input, audio) on SDL3.
if(MHF_WITH_SDL)
    include(${PROJECT_SOURCE_DIR}/cmake/sdl3.cmake)
    add_library(mhf_core_host STATIC host/action_player.cpp host/audio_stretch.cpp host/sdl_host.cpp host/keymap_sdl.cpp host/padmap_sdl.cpp)
    target_include_directories(mhf_core_host PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(mhf_core_host PUBLIC SDL3::SDL3-static mhf_core)
    mhf_target_warnings(mhf_core_host)

    # The advanced controls in the in-game menu, every console's.
    add_library(mhf_action_menu STATIC host/action_menu.cpp)
    target_link_libraries(mhf_action_menu PUBLIC mhf_core_host mhf_overlay)
    mhf_target_warnings(mhf_action_menu)

    # The in-game menu of the consoles that show their picture themselves (platforms/3ds, platforms/ps2).
    add_library(mhf_game_menu STATIC host/game_menu.cpp)
    target_link_libraries(mhf_game_menu PUBLIC mhf_core_host mhf_action_menu mhf_overlay)
    mhf_target_warnings(mhf_game_menu)

    if(MHF_BUILD_TESTS)
        add_executable(test_audio_stretch tests/test_audio_stretch.cpp)
        target_include_directories(test_audio_stretch PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
        target_link_libraries(test_audio_stretch PRIVATE mhf_core_host)
        mhf_target_warnings(test_audio_stretch)
        add_test(NAME host_audio_stretch COMMAND test_audio_stretch)

        add_executable(test_keymap tests/test_keymap.cpp)
        target_include_directories(test_keymap PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
        target_link_libraries(test_keymap PRIVATE mhf_core_host)
        mhf_target_warnings(test_keymap)
        add_test(NAME host_keymap COMMAND test_keymap)

        add_executable(test_padmap tests/test_padmap.cpp)
        target_include_directories(test_padmap PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
        target_link_libraries(test_padmap PRIVATE mhf_core_host)
        mhf_target_warnings(test_padmap)
        add_test(NAME host_padmap COMMAND test_padmap)

        add_executable(test_action_menu tests/test_action_menu.cpp)
        target_include_directories(test_action_menu PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
        target_compile_definitions(test_action_menu PRIVATE MHF_FONT_DIR="${PROJECT_SOURCE_DIR}/third_party/fonts/liberation-sans")
        target_link_libraries(test_action_menu PRIVATE mhf_action_menu)
        mhf_target_warnings(test_action_menu)
        add_test(NAME host_action_menu COMMAND test_action_menu)
    endif()
endif()
