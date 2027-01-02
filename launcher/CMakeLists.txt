# The launcher: the player-facing hub (docs/07-launcher-ux.md). A native host (native/) shows the web UI (ui/) in the
# system web view and does the real work: identifying the player's copy, settings, launching the game, play time.

if(NOT ANDROID) # Android's app shows the UI in its own WebView (platforms/android)
include(${PROJECT_SOURCE_DIR}/cmake/webview.cmake)
include(GNUInstallDirs)

# ------------------------------------------------------------------ UI bundle (one self-contained HTML file)
set(MHF_LAUNCHER_UI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/ui)
set(_ui_html ${MHF_LAUNCHER_UI_DIR}/dist/index.html)
file(GLOB_RECURSE _ui_sources CONFIGURE_DEPENDS ${MHF_LAUNCHER_UI_DIR}/src/*)
find_program(MHF_NPM NAMES npm npm.cmd)
if(MHF_NPM)
    add_custom_command(
        OUTPUT ${_ui_html}
        COMMAND ${MHF_NPM} ci --no-audit --no-fund
        COMMAND ${MHF_NPM} run build
        WORKING_DIRECTORY ${MHF_LAUNCHER_UI_DIR}
        DEPENDS ${_ui_sources} ${MHF_LAUNCHER_UI_DIR}/package.json ${MHF_LAUNCHER_UI_DIR}/package-lock.json
                ${MHF_LAUNCHER_UI_DIR}/index.html ${MHF_LAUNCHER_UI_DIR}/vite.config.ts
        COMMENT "Building the launcher UI (npm)"
        VERBATIM)
elseif(NOT EXISTS ${_ui_html})
    message(FATAL_ERROR "The launcher UI needs Node.js/npm to build (or a prebuilt ${_ui_html}).")
endif()
set(_ui_cpp ${CMAKE_CURRENT_BINARY_DIR}/ui_bundle.cpp)
add_custom_command(
    OUTPUT ${_ui_cpp}
    COMMAND ${CMAKE_COMMAND} -DINPUT=${_ui_html} -DOUTPUT=${_ui_cpp} -P ${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake
    DEPENDS ${_ui_html} ${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake
    COMMENT "Embedding the launcher UI"
    VERBATIM)

# Linux: embed the application icon so the window and the task bar show it without installing any file next to the program.
set(_icon_cpp "")
if(UNIX)
    set(_icon_png ${PROJECT_SOURCE_DIR}/assets/branding/icon-256.png)
    set(_icon_cpp ${CMAKE_CURRENT_BINARY_DIR}/app_icon.cpp)
    add_custom_command(
        OUTPUT ${_icon_cpp}
        COMMAND ${CMAKE_COMMAND} -DINPUT=${_icon_png} -DOUTPUT=${_icon_cpp} -DSYMBOL=kAppIconPng
                "-DCOMMENT=assets/branding/icon-256.png" -P ${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake
        DEPENDS ${_icon_png} ${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake
        COMMENT "Embedding the application icon"
        VERBATIM)
endif()
endif() # NOT ANDROID

# Mods (native/mods.hpp): reading and importing them, and the list of what the PSP games' equipment mods can replace.
set(_equipment_txt ${PROJECT_SOURCE_DIR}/assets/mods/equipment.txt)
set(_equipment_cpp ${CMAKE_CURRENT_BINARY_DIR}/equipment_list.cpp)
add_custom_command(
    OUTPUT ${_equipment_cpp}
    COMMAND ${CMAKE_COMMAND} -DINPUT=${_equipment_txt} -DOUTPUT=${_equipment_cpp} -DSYMBOL=kEquipmentList
            "-DCOMMENT=assets/mods/equipment.txt" -P ${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake
    DEPENDS ${_equipment_txt} ${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake
    COMMENT "Embedding the equipment list"
    VERBATIM)
add_library(mhf_mods STATIC native/mods.cpp native/mods_disc.cpp native/mods_title.cpp native/archive.cpp ${_equipment_cpp})
target_include_directories(mhf_mods PUBLIC native)
target_link_libraries(mhf_mods PUBLIC mhf_psp_tools mhf_3ds_tools mhf_ps2_tools PRIVATE mhf_stb_image mhf_unrar)
mhf_target_warnings(mhf_mods)

# ------------------------------------------------------------------ game catalog (from games/*/game.toml and regions)
# Identification data only (disc ids, sizes and SHA-1 hashes), which the legal rules allow (see CONTRIBUTING.md).
set(_catalog ${CMAKE_CURRENT_BINARY_DIR}/catalog.inc)
set(_catalog_text "")
# Every game in games/, whatever MHF_GAMES says: the launcher of a release is built once, in a tree that need not build
# every game, and the games' programs come from other trees (0.17.0 shipped Portable 3rd's program with a launcher that
# did not know its disc). A copy whose program is not there is told so when it is played. The 3DS games are in it too:
# their runtime (platforms/3ds) is always built, and their recompiled code is a library found at run time.
file(GLOB _catalog_tomls RELATIVE ${PROJECT_SOURCE_DIR}/games ${PROJECT_SOURCE_DIR}/games/*/game.toml)
set(_catalog_games)
foreach(toml IN LISTS _catalog_tomls)
    get_filename_component(_game ${toml} DIRECTORY)
    list(APPEND _catalog_games ${_game})
endforeach()
list(SORT _catalog_games)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/games)
foreach(game IN LISTS _catalog_games)
    set(_game_dir ${PROJECT_SOURCE_DIR}/games/${game})
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_game_dir}/game.toml)
    file(STRINGS ${_game_dir}/game.toml _lines REGEX "^platform")
    set(_platform "psp")
    if(_lines MATCHES "^platform *= *\"([^\"]*)\"")
        set(_platform "${CMAKE_MATCH_1}")
    endif()
    file(STRINGS ${_game_dir}/game.toml _lines REGEX "^short_title")
    string(REGEX REPLACE "^short_title *= *\"([^\"]*)\".*" "\\1" _title "${_lines}")
    file(STRINGS ${_game_dir}/game.toml _lines REGEX "^steamgriddb_id")
    set(_sgdb_id "0")
    if(_lines MATCHES "^steamgriddb_id *= *([0-9]+)")
        set(_sgdb_id "${CMAKE_MATCH_1}")
    endif()
    file(GLOB _regions LIST_DIRECTORIES true ${_game_dir}/regions/*)
    foreach(region_dir IN LISTS _regions)
        if(NOT EXISTS ${region_dir}/region.toml)
            continue()
        endif()
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${region_dir}/region.toml)
        file(STRINGS ${region_dir}/region.toml _lines)
        set(_section "")
        set(_disc "")
        set(_version "")
        set(_market "")
        set(_status "")
        set(_exe_size "0")
        set(_exe_sha1 "")
        set(_enc_size "0")
        set(_enc_sha1 "")
        set(_sfo_disc "")
        set(_marker "")
        set(_edition "")
        set(_edition_name "")
        set(_program_id "")
        set(_region_sgdb_id "")
        set(_art_lang "")
        set(_release_offset "0")
        set(_release_size "0")
        set(_release_sha1 "")
        set(_saves_disc "")
        set(_savedata "")
        set(_update_title "")
        set(_update_version "")
        set(_update_size "0")
        set(_update_sha1 "")
        set(_overlay_files "")
        set(_overlays_sha1 "")
        set(_elf_size "0")
        set(_elf_sha1 "")
        set(_prints "")
        set(_print_size "")
        foreach(line IN LISTS _lines)
            if(line MATCHES "^\\[\\[?([a-z_]+)\\]")
                set(_section "${CMAKE_MATCH_1}")
            elseif(_section STREQUAL "" AND line MATCHES "^languages *= *\\[ *\"([a-zA-Z_-]+)\"")
                set(_art_lang "${CMAKE_MATCH_1}")
            elseif(line MATCHES "^([a-z0-9_]+) *= *\"?([^\"#]*)\"?")
                set(_key "${CMAKE_MATCH_1}")
                string(STRIP "${CMAKE_MATCH_2}" _value)
                if(_section STREQUAL "")
                    if(_key STREQUAL "disc_id")
                        set(_disc "${_value}")
                    elseif(_key STREQUAL "disc_version")
                        set(_version "${_value}")
                    elseif(_key STREQUAL "market")
                        set(_market "${_value}")
                    elseif(_key STREQUAL "status")
                        set(_status "${_value}")
                    elseif(_key STREQUAL "sfo_disc_id")
                        set(_sfo_disc "${_value}")
                    elseif(_key STREQUAL "marker_file")
                        set(_marker "${_value}")
                    elseif(_key STREQUAL "edition")
                        set(_edition "${_value}")
                    elseif(_key STREQUAL "edition_name")
                        set(_edition_name "${_value}")
                    elseif(_key STREQUAL "saves_disc_id")
                        set(_saves_disc "${_value}")
                    elseif(_key STREQUAL "savedata_id")
                        set(_savedata "${_value}")
                    elseif(_key STREQUAL "program_id")
                        set(_program_id "${_value}")
                    elseif(_key STREQUAL "steamgriddb_id")
                        set(_region_sgdb_id "${_value}")
                    endif()
                elseif(_section STREQUAL "other_prints")
                    if(_key STREQUAL "size")
                        set(_print_size "${_value}")
                    elseif(_key STREQUAL "sha1")
                        string(APPEND _prints "{${_print_size}ULL, \"${_value}\"}, ")
                    endif()
                elseif(_section STREQUAL "code_overlays")
                    if(_key STREQUAL "files")
                        set(_overlay_files "${_value}")
                    elseif(_key STREQUAL "sha1")
                        set(_overlays_sha1 "${_value}")
                    endif()
                elseif(_section STREQUAL "release_bytes")
                    if(_key STREQUAL "offset")
                        set(_release_offset "${_value}")
                    elseif(_key STREQUAL "size")
                        set(_release_size "${_value}")
                    elseif(_key STREQUAL "sha1")
                        set(_release_sha1 "${_value}")
                    endif()
                elseif(_section STREQUAL "encrypted_executable")
                    if(_key STREQUAL "size")
                        set(_enc_size "${_value}")
                    elseif(_key STREQUAL "sha1")
                        set(_enc_sha1 "${_value}")
                    endif()
                elseif(_section STREQUAL "update")
                    if(_key STREQUAL "title_id")
                        set(_update_title "${_value}")
                    elseif(_key STREQUAL "version")
                        set(_update_version "${_value}")
                    elseif(_key STREQUAL "size")
                        set(_update_size "${_value}")
                    elseif(_key STREQUAL "sha1")
                        set(_update_sha1 "${_value}")
                    endif()
                elseif(_section STREQUAL "dev_executable")
                    if(_key STREQUAL "size")
                        set(_exe_size "${_value}")
                    elseif(_key STREQUAL "sha1")
                        set(_exe_sha1 "${_value}")
                    elseif(_key STREQUAL "elf_size")
                        set(_elf_size "${_value}")
                    elseif(_key STREQUAL "elf_sha1")
                        set(_elf_sha1 "${_value}")
                    endif()
                endif()
            endif()
        endforeach()
        if(_art_lang STREQUAL "")
            if(_market STREQUAL "JP")
                set(_art_lang "ja")
            else()
                set(_art_lang "en")
            endif()
        endif()
        set(_effective_sgdb_id "${_sgdb_id}")
        set(_fallback_sgdb_id "0")
        if(NOT _region_sgdb_id STREQUAL "" AND NOT _region_sgdb_id STREQUAL "${_sgdb_id}")
            set(_effective_sgdb_id "${_region_sgdb_id}")
            set(_fallback_sgdb_id "${_sgdb_id}")
        endif()
        string(APPEND _catalog_text
            "{\"${game}\", \"${_title}\", \"${_disc}\", \"${_version}\", \"${_market}\", \"${_status}\", ${_exe_size}ULL, \"${_exe_sha1}\", ${_enc_size}ULL, \"${_enc_sha1}\", \"${_sfo_disc}\", \"${_marker}\", \"${_edition}\", \"${_edition_name}\", \"${_platform}\", \"${_program_id}\", ${_effective_sgdb_id}u, ${_fallback_sgdb_id}u, \"${_art_lang}\", ${_release_offset}ULL, ${_release_size}ULL, \"${_release_sha1}\", \"${_saves_disc}\", \"${_update_title}\", \"${_update_version}\", ${_update_size}ULL, \"${_update_sha1}\", \"${_overlay_files}\", \"${_overlays_sha1}\", ${_elf_size}ULL, \"${_elf_sha1}\", {${_prints}}, \"${_savedata}\"},\n")
    endforeach()
endforeach()
file(CONFIGURE OUTPUT ${_catalog} CONTENT "${_catalog_text}")

if(NOT TARGET mhf_prx) # the PSP runtime may have added it
    add_subdirectory(${CMAKE_SOURCE_DIR}/third_party/ppsspp_prx ${CMAKE_BINARY_DIR}/third_party/ppsspp_prx)
endif()

# ------------------------------------------------------------------ Android
# The launcher is a library of the app (native/android_bridge.cpp): the app's WebView shows launcher/ui/dist and calls
# the same functions as the desktop's window (native/app.cpp). The game programs are libraries of the app too.
if(ANDROID)
    add_library(mhforever SHARED
        native/android_bridge.cpp
        native/app.cpp
        native/launcher.cpp native/action_settings.cpp native/discord_presence.cpp native/graphics_cards.cpp
        native/json.cpp
        native/hash.cpp
        native/platform.cpp
        native/probe.cpp
        native/steamgriddb.cpp
        native/updater.cpp
        native/install/data_dir.cpp
        native/install/executable_preparation.cpp
        native/install/installer.cpp
        native/install/program_check.cpp
        native/fuc_config.cpp native/fdx_config.cpp
        native/install/prx_decryptor.cpp
    )
    target_include_directories(mhforever PRIVATE native ${CMAKE_CURRENT_BINARY_DIR})
    target_link_libraries(mhforever PRIVATE mhf_core mhf_achievements mhf_psp_tools mhf_3ds_tools mhf_wiiu_tools mhf_prx mhf_texture_pack mhf_mods mhf_stb_image android log)
    target_compile_definitions(mhforever PRIVATE MHF_VERSION_STRING="${PROJECT_VERSION}" MHF_NO_GTK)
    target_link_options(mhforever PRIVATE -Wl,-z,max-page-size=16384 -Wl,--no-undefined)
    mhf_target_warnings(mhforever)
    if(MHF_BUILD_TESTS)
        add_executable(test_mods tests/test_mods.cpp)
        target_include_directories(test_mods PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
        target_link_libraries(test_mods PRIVATE mhf_mods)
        mhf_target_warnings(test_mods)
        # The installer on a synthetic disc image and a fake decryptor (runs on a device or the emulator).
        add_executable(test_install tests/test_install.cpp native/install/data_dir.cpp native/install/executable_preparation.cpp
                                    native/install/installer.cpp native/install/program_check.cpp native/install/prx_decryptor.cpp native/hash.cpp native/json.cpp)
        target_include_directories(test_install PRIVATE native)
        target_link_libraries(test_install PRIVATE mhf_psp_tools mhf_3ds_tools mhf_prx)
        mhf_target_warnings(test_install)
    endif()
    return()
endif()

# ------------------------------------------------------------------ executable

# What the launcher, its program without a window and its tests share. Not platform.cpp, which is another with GTK.
add_library(mhf_launcher_core STATIC
    native/cli.cpp
    native/launcher.cpp native/action_settings.cpp native/discord_presence.cpp native/graphics_cards.cpp
    native/json.cpp
    native/hash.cpp
    native/probe.cpp
    native/steamgriddb.cpp
    native/updater.cpp
    native/install/data_dir.cpp
    native/install/executable_preparation.cpp
    native/install/installer.cpp
    native/install/program_check.cpp
    native/fuc_config.cpp native/fdx_config.cpp
    native/install/prx_decryptor.cpp
)
target_include_directories(mhf_launcher_core PUBLIC native ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(mhf_launcher_core PUBLIC mhf_core mhf_achievements mhf_psp_tools mhf_3ds_tools mhf_wiiu_tools mhf_prx mhf_texture_pack mhf_mods mhf_stb_image)
target_link_libraries(mhf_launcher_core PRIVATE mhf_vpn_profile)
target_compile_definitions(mhf_launcher_core PUBLIC MHF_VERSION_STRING="${PROJECT_VERSION}")
if(WIN32)
    target_link_libraries(mhf_launcher_core PUBLIC comdlg32 dwmapi bcrypt crypt32 shell32 ole32 ws2_32)
endif()
mhf_target_warnings(mhf_launcher_core)

add_executable(mhf_launcher
    native/main.cpp
    native/app.cpp
    native/platform.cpp
    ${_ui_cpp}
    ${_icon_cpp}
)
target_link_libraries(mhf_launcher PRIVATE mhf_launcher_core mhf_webview)
if(UNIX AND NOT APPLE)
    # Linux: the window is MHForever-window, started by MHForever (native/starter_linux.cpp), which links no WebKitGTK and
    # makes the window use the copy bundled with the release where the system has none (the Steam Deck's SteamOS).
    set_target_properties(mhf_launcher PROPERTIES OUTPUT_NAME MHForever-window)
    add_executable(mhf_launcher_starter native/starter_linux.cpp)
    set_target_properties(mhf_launcher_starter PROPERTIES OUTPUT_NAME MHForever)
    mhf_target_warnings(mhf_launcher_starter)
    add_dependencies(mhf_launcher mhf_launcher_starter)
else()
    set_target_properties(mhf_launcher PROPERTIES OUTPUT_NAME MHForever) # MHForever.exe on Windows
endif()
if(WIN32)
    set_target_properties(mhf_launcher PROPERTIES WIN32_EXECUTABLE ON)
    target_sources(mhf_launcher PRIVATE ${MHF_WINDOWS_RESOURCES})
    if(MINGW OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_link_options(mhf_launcher PRIVATE -mwindows)
    endif()
endif()
if(APPLE)
    target_sources(mhf_launcher PRIVATE native/platform_mac.mm)
    set_source_files_properties(native/platform_mac.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    find_program(MHF_ICONUTIL iconutil REQUIRED)
    set(_iconset "${CMAKE_CURRENT_BINARY_DIR}/MHForever.iconset")
    set(_icns "${CMAKE_CURRENT_BINARY_DIR}/MHForever.icns")
    set(_icon_files)
    set(_icon_commands)
    foreach(size 16 32 128 256 512)
        set(png "${PROJECT_SOURCE_DIR}/assets/branding/icon-${size}.png")
        list(APPEND _icon_files "${png}")
        list(APPEND _icon_commands COMMAND ${CMAKE_COMMAND} -E copy "${png}" "${_iconset}/icon_${size}x${size}.png")
        if(size LESS 512)
            math(EXPR retina "${size} * 2")
            set(png "${PROJECT_SOURCE_DIR}/assets/branding/icon-${retina}.png")
            list(APPEND _icon_files "${png}")
            list(APPEND _icon_commands COMMAND ${CMAKE_COMMAND} -E copy "${png}" "${_iconset}/icon_${size}x${size}@2x.png")
        endif()
    endforeach()
    add_custom_command(
        OUTPUT "${_icns}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_iconset}"
        ${_icon_commands}
        COMMAND "${MHF_ICONUTIL}" --convert icns --output "${_icns}" "${_iconset}"
        DEPENDS ${_icon_files}
        VERBATIM)
    set_source_files_properties("${_icns}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    target_sources(mhf_launcher PRIVATE "${_icns}")
    set_target_properties(mhf_launcher PROPERTIES
        OBJCXX_STANDARD 20
        OBJCXX_STANDARD_REQUIRED ON
        MACOSX_BUNDLE ON
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/.macos-bundle"
        MACOSX_BUNDLE_GUI_IDENTIFIER "org.mhforever.launcher"
        MACOSX_BUNDLE_BUNDLE_NAME "MHForever"
        MACOSX_BUNDLE_ICON_FILE "MHForever.icns"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}")
endif()
mhf_target_warnings(mhf_launcher)

# The launcher without a window (cli.hpp): `--install`, `--list`, `--set`, `--play`, `--update`. It links no web view and,
# on Linux, no GTK (MHF_NO_GTK), so it starts where WebKitGTK is missing (SteamOS on the Steam Deck). It is built whenever
# the launcher is, into the same folder, because it starts the game programs that sit next to the launcher.
add_executable(mhf_launcher_cli
    native/cli_main.cpp
    native/platform.cpp
)
target_link_libraries(mhf_launcher_cli PRIVATE mhf_launcher_core ${CMAKE_DL_LIBS})
target_compile_definitions(mhf_launcher_cli PRIVATE MHF_NO_GTK)
set_target_properties(mhf_launcher_cli PROPERTIES OUTPUT_NAME MHForever-cli)
if(WIN32)
    target_sources(mhf_launcher_cli PRIVATE ${MHF_WINDOWS_MANIFEST})
endif()
mhf_target_warnings(mhf_launcher_cli)
add_dependencies(mhf_launcher mhf_launcher_cli)
set(_launcher_resources $<TARGET_FILE_DIR:mhf_launcher>)
if(APPLE)
    set(_launcher_resources $<TARGET_BUNDLE_CONTENT_DIR:mhf_launcher>/Resources)
    add_custom_target(mhf_place_launcher_cli
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:mhf_launcher_cli> $<TARGET_FILE_DIR:mhf_launcher>
        DEPENDS mhf_launcher_cli
        VERBATIM)
    add_dependencies(mhf_launcher mhf_place_launcher_cli)
endif()

# The launcher starts each game's program from its own folder, so building the launcher also builds every game program
# that exists (a game target exists only when its generated code is configured) and places it (with its fonts) next to the launcher.
# The copying is a target of its own that runs on every build of the launcher: a change to the game alone does not relink
# the launcher, and the folder would keep the previous game.
get_property(_programs GLOBAL PROPERTY MHF_GAME_PROGRAMS)
if(_programs)
    list(GET _programs 0 _first)
    set(_place_commands COMMAND ${CMAKE_COMMAND} -E copy_directory $<TARGET_FILE_DIR:${_first}>/fonts ${_launcher_resources}/fonts)
    foreach(program IN LISTS _programs)
        list(APPEND _place_commands COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:${program}> $<TARGET_FILE_DIR:mhf_launcher>)
    endforeach()
    if(WIN32 AND MHF_FFMPEG_WINDOWS_DLL_FILES) # the games load FFmpeg from their own folder, which is this one now
        list(APPEND _place_commands
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${MHF_FFMPEG_WINDOWS_DLL_FILES} $<TARGET_FILE_DIR:mhf_launcher>)
    endif()
    add_custom_target(mhf_place_games ${_place_commands}
        DEPENDS ${_programs}
        COMMENT "Placing the games, their fonts and their DLLs next to the launcher"
        VERBATIM)
    add_dependencies(mhf_launcher mhf_place_games)
endif()
# The VPN of a VPN server, which a PSP game starts from its own folder (docs/34-vpn-server.md).
if(TARGET mhf_vpn)
    set(_place_vpn COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:mhf_vpn> $<TARGET_FILE_DIR:mhf_launcher>)
    if(TARGET mhf_openvpn)
        list(APPEND _place_vpn COMMAND ${CMAKE_COMMAND} -E copy_if_different ${MHF_OPENVPN_PROGRAM} ${MHF_OPENVPN_PROGRAM}.LICENSE.txt
                                       $<TARGET_FILE_DIR:mhf_launcher>)
    endif()
    add_custom_target(mhf_place_vpn ${_place_vpn} COMMENT "Placing the VPN next to the launcher" VERBATIM)
    add_dependencies(mhf_place_vpn mhf_vpn)
    if(TARGET mhf_openvpn)
        add_dependencies(mhf_place_vpn mhf_openvpn)
    endif()
    add_dependencies(mhf_launcher mhf_place_vpn)
endif()
# The 3DS runtime, one program for every 3DS title (each title's recompiled code is a library it loads).
if(TARGET mhf_3ds_play)
    add_custom_target(mhf_place_3ds
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:mhf_3ds_play> $<TARGET_FILE_DIR:mhf_launcher>
        COMMAND ${CMAKE_COMMAND} -E copy_directory $<TARGET_FILE_DIR:mhf_3ds_play>/fonts ${_launcher_resources}/fonts
        DEPENDS mhf_3ds_play
        COMMENT "Placing the 3DS runtime next to the launcher"
        VERBATIM)
    add_dependencies(mhf_launcher mhf_place_3ds)
    foreach(game IN LISTS MHF_GAMES)
        if(TARGET mhf_place_${game})
            add_dependencies(mhf_place_${game} mhf_place_3ds)
        endif()
    endforeach()
endif()

# The macOS application contains its launcher, built game programs and runtime resources.
if(APPLE)
    install(TARGETS mhf_launcher BUNDLE DESTINATION .)
endif()
# The Wii U runtime, the same way, with FFmpeg, which plays its films.
if(TARGET mhf_wiiu_play)
    set(_place_wiiu $<TARGET_FILE:mhf_wiiu_play>)
    if(WIN32 AND MHF_FFMPEG_WINDOWS_DLL_FILES)
        list(APPEND _place_wiiu ${MHF_FFMPEG_WINDOWS_DLL_FILES})
    endif()
    add_custom_target(mhf_place_wiiu
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_place_wiiu} $<TARGET_FILE_DIR:mhf_launcher>
        COMMAND ${CMAKE_COMMAND} -E copy_directory $<TARGET_FILE_DIR:mhf_wiiu_play>/fonts $<TARGET_FILE_DIR:mhf_launcher>/fonts
        DEPENDS mhf_wiiu_play
        COMMENT "Placing the Wii U runtime next to the launcher"
        VERBATIM)
    add_dependencies(mhf_launcher mhf_place_wiiu)
endif()

# ------------------------------------------------------------------ install (Linux)
# `cmake --install build/linux-clang --prefix ~/.local` puts the launcher, the game (when it was built), the fonts,
# the desktop entry and the icon where the desktop finds them.
if(UNIX AND NOT APPLE)
    install(TARGETS mhf_launcher mhf_launcher_starter mhf_launcher_cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    if(TARGET mhf_vpn)
        install(TARGETS mhf_vpn RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    endif()
    if(TARGET mhf_openvpn)
        install(PROGRAMS ${MHF_OPENVPN_PROGRAM} DESTINATION ${CMAKE_INSTALL_BINDIR})
        install(FILES ${MHF_OPENVPN_PROGRAM}.LICENSE.txt DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/MHForever)
    endif()
    if(_programs)
        install(TARGETS ${_programs} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
        install(DIRECTORY ${PROJECT_SOURCE_DIR}/third_party/fonts/liberation-sans/
                DESTINATION ${CMAKE_INSTALL_BINDIR}/fonts
                FILES_MATCHING PATTERN "*.ttf" PATTERN "LICENSE")
        install(FILES ${MHF_NOTO_SANS_JP} DESTINATION ${CMAKE_INSTALL_BINDIR}/fonts RENAME NotoSansJP-Regular.otf)
        install(FILES ${PROJECT_SOURCE_DIR}/third_party/fonts/noto-sans-jp/LICENSE
                DESTINATION ${CMAKE_INSTALL_BINDIR}/fonts RENAME LICENSE-NotoSansJP)
        install(DIRECTORY ${PROJECT_SOURCE_DIR}/assets/hd-text/ DESTINATION ${CMAKE_INSTALL_BINDIR}/fonts/hd-text)
    endif()
    install(FILES ${PROJECT_SOURCE_DIR}/packaging/linux/MHForever.desktop
            DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    foreach(size 16 32 64 128 256 512)
        install(FILES ${PROJECT_SOURCE_DIR}/assets/branding/icon-${size}.png
                DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${size}x${size}/apps RENAME mhforever.png)
    endforeach()
    install(FILES ${PROJECT_SOURCE_DIR}/LICENSE ${PROJECT_SOURCE_DIR}/THIRD_PARTY.md
            DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/MHForever)
endif()

# ------------------------------------------------------------------ tests
if(MHF_BUILD_TESTS)
    add_executable(test_launcher tests/test_launcher.cpp native/platform.cpp ${_icon_cpp})
    target_link_libraries(test_launcher PRIVATE mhf_launcher_core mhf_webview)
    if(APPLE)
        target_compile_definitions(test_launcher PRIVATE MHF_NO_GTK)
    endif()
    add_test(NAME launcher_core COMMAND test_launcher)

    # The game shown on Discord, against a stand-in for Discord's program.
    add_executable(test_discord_presence tests/test_discord_presence.cpp native/discord_presence.cpp native/json.cpp)
    target_include_directories(test_discord_presence PRIVATE native)
    find_package(Threads REQUIRED)
    target_link_libraries(test_discord_presence PRIVATE Threads::Threads)
    mhf_target_warnings(test_discord_presence)
    add_test(NAME launcher_discord_presence COMMAND test_discord_presence)
    set_tests_properties(launcher_discord_presence PROPERTIES TIMEOUT 60)

    add_executable(test_mods tests/test_mods.cpp)
    target_include_directories(test_mods PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_mods PRIVATE mhf_mods)
    mhf_target_warnings(test_mods)
    add_test(NAME launcher_mods COMMAND test_mods)

    add_executable(test_steamgriddb tests/test_steamgriddb.cpp native/platform.cpp)
    target_link_libraries(test_steamgriddb PRIVATE mhf_launcher_core)
    target_compile_definitions(test_steamgriddb PRIVATE MHF_NO_GTK MHF_CLI_PATH="$<TARGET_FILE:mhf_launcher_cli>")
    add_dependencies(test_steamgriddb mhf_launcher_cli)
    mhf_target_warnings(test_steamgriddb)
    add_test(NAME launcher_steamgriddb COMMAND test_steamgriddb)

    # The program without a window, on an empty data folder of its own (never the player's): it reports its version, lists
    # no copies, and keeps a setting within what the game accepts.
    add_test(NAME launcher_cli_version COMMAND mhf_launcher_cli --version)
    set_tests_properties(launcher_cli_version PROPERTIES PASS_REGULAR_EXPRESSION "^MHForever ${PROJECT_VERSION}")
    if(TARGET mhf_launcher_starter) # Linux: MHForever hands the commands without a window to MHForever-cli
        add_test(NAME launcher_starter_cli COMMAND mhf_launcher_starter --version)
        set_tests_properties(launcher_starter_cli PROPERTIES PASS_REGULAR_EXPRESSION "^MHForever ${PROJECT_VERSION}")
    endif()
    add_test(NAME launcher_cli_list COMMAND mhf_launcher_cli --list)
    set_tests_properties(launcher_cli_list PROPERTIES PASS_REGULAR_EXPRESSION "No copy of the game yet"
                         ENVIRONMENT "MHF_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli_test_data")
    # The same in a folder no single code page of Windows can write (the manifest, assets/branding/MHForever.manifest).
    add_test(NAME launcher_cli_folder COMMAND mhf_launcher_cli --list)
    set_tests_properties(launcher_cli_folder PROPERTIES PASS_REGULAR_EXPRESSION "No copy of the game yet"
                         ENVIRONMENT "MHF_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/José モンハン")

    # The installer on a synthetic disc image and a fake decryptor: no game data.
    add_executable(test_install tests/test_install.cpp native/platform.cpp)
    target_link_libraries(test_install PRIVATE mhf_launcher_core)
    target_compile_definitions(test_install PRIVATE MHF_NO_GTK)
    mhf_target_warnings(test_install)
    add_test(NAME launcher_install COMMAND test_install)
endif()
