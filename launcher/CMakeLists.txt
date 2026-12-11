# The launcher: the player-facing hub (docs/07-launcher-ux.md). A native host (native/) shows the web UI (ui/) in the
# system web view and does the real work: identifying the player's copy, settings, launching the game, play time.

if(NOT ANDROID) # Android's app shows the UI in its own WebView (platforms/android)
include(${PROJECT_SOURCE_DIR}/cmake/webview.cmake)
include(GNUInstallDirs)

# ------------------------------------------------------------------ UI bundle (one self-contained HTML file)
set(MHF_LAUNCHER_UI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/ui)
set(_ui_html ${MHF_LAUNCHER_UI_DIR}/dist/index.html)
file(GLOB_RECURSE _ui_sources CONFIGURE_DEPENDS ${MHF_LAUNCHER_UI_DIR}/src/*)
# Game-specific plaintext progress reader imported by the launcher UI.
list(APPEND _ui_sources ${CMAKE_CURRENT_SOURCE_DIR}/../games/mhfu/tools/plaintextProgress.ts)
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

# ------------------------------------------------------------------ game catalog (from games/*/game.toml and regions)
# Identification data only (disc ids, dump sizes and SHA-1 hashes), which the legal rules allow (see CONTRIBUTING.md).
set(_catalog ${CMAKE_CURRENT_BINARY_DIR}/catalog.inc)
set(_catalog_text "")
# The 3DS games too: their runtime (platforms/3ds) is always built, and their recompiled code is a library found at run
# time, so they need no entry in MHF_GAMES.
set(_catalog_games ${MHF_GAMES} mh4u)
list(REMOVE_DUPLICATES _catalog_games)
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
        set(_dumps "")
        set(_dump_size "")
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
                    elseif(_key STREQUAL "program_id")
                        set(_program_id "${_value}")
                    elseif(_key STREQUAL "steamgriddb_id")
                        set(_region_sgdb_id "${_value}")
                    endif()
                elseif(_section STREQUAL "accepted_dumps")
                    if(_key STREQUAL "size")
                        set(_dump_size "${_value}")
                    elseif(_key STREQUAL "sha1")
                        string(APPEND _dumps "{${_dump_size}ULL, \"${_value}\"}, ")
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
                elseif(_section STREQUAL "dev_executable")
                    if(_key STREQUAL "size")
                        set(_exe_size "${_value}")
                    elseif(_key STREQUAL "sha1")
                        set(_exe_sha1 "${_value}")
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
            "{\"${game}\", \"${_title}\", \"${_disc}\", \"${_version}\", \"${_market}\", \"${_status}\", {${_dumps}}, ${_exe_size}ULL, \"${_exe_sha1}\", ${_enc_size}ULL, \"${_enc_sha1}\", \"${_sfo_disc}\", \"${_marker}\", \"${_edition}\", \"${_edition_name}\", \"${_platform}\", \"${_program_id}\", ${_effective_sgdb_id}u, ${_fallback_sgdb_id}u, \"${_art_lang}\", ${_release_offset}ULL, ${_release_size}ULL, \"${_release_sha1}\", \"${_saves_disc}\"},\n")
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
        native/launcher.cpp
        native/json.cpp
        native/hash.cpp
        native/platform.cpp
        native/probe.cpp
        native/steamgriddb.cpp
        native/updater.cpp
        native/install/data_dir.cpp
        native/install/executable_preparation.cpp
        native/install/installer.cpp
        native/fuc_config.cpp native/fdx_config.cpp
        native/install/prx_decryptor.cpp
    )
    target_include_directories(mhforever PRIVATE native ${CMAKE_CURRENT_BINARY_DIR})
    target_link_libraries(mhforever PRIVATE mhf_core mhf_psp_tools mhf_3ds_tools mhf_prx mhf_texture_pack mhf_stb_image android log)
    target_compile_definitions(mhforever PRIVATE MHF_VERSION_STRING="${PROJECT_VERSION}" MHF_NO_GTK)
    target_link_options(mhforever PRIVATE -Wl,-z,max-page-size=16384 -Wl,--no-undefined)
    mhf_target_warnings(mhforever)
    if(MHF_BUILD_TESTS)
        # The installer on a synthetic disc image and a fake decryptor (runs on a device or the emulator).
        add_executable(test_install tests/test_install.cpp native/install/data_dir.cpp native/install/executable_preparation.cpp
                                    native/install/installer.cpp native/install/prx_decryptor.cpp native/hash.cpp native/json.cpp)
        target_include_directories(test_install PRIVATE native)
        target_link_libraries(test_install PRIVATE mhf_psp_tools mhf_prx)
        mhf_target_warnings(test_install)
    endif()
    return()
endif()

# ------------------------------------------------------------------ executable
# Prepared launcher-side adapter for authenticated game progress messages.
# Kept independent of the GUI so synthetic loopback tests need no game data.
add_library(mhf_launcher_progress STATIC native/progress_session.cpp
    ${PROJECT_SOURCE_DIR}/games/mhfu/host/hunter_progress.cpp
    ${PROJECT_SOURCE_DIR}/games/mhfu/host/hunter_progress_wire.cpp)
target_include_directories(mhf_launcher_progress PUBLIC native ${PROJECT_SOURCE_DIR}/games/mhfu/host)
target_link_libraries(mhf_launcher_progress PUBLIC mhf_link)
mhf_target_warnings(mhf_launcher_progress)

add_executable(mhf_launcher
    native/main.cpp
    native/app.cpp
    native/cli.cpp
    native/launcher.cpp
    native/json.cpp
    native/hash.cpp
    native/platform.cpp
    native/probe.cpp
    native/steamgriddb.cpp
    native/updater.cpp
    native/install/data_dir.cpp
    native/install/executable_preparation.cpp
    native/install/installer.cpp
    native/fuc_config.cpp native/fdx_config.cpp
    native/install/prx_decryptor.cpp
    ${_ui_cpp}
    ${_icon_cpp}
)
target_include_directories(mhf_launcher PRIVATE native ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(mhf_launcher PRIVATE mhf_core mhf_psp_tools mhf_3ds_tools mhf_webview mhf_prx mhf_texture_pack mhf_stb_image mhf_launcher_progress)
target_compile_definitions(mhf_launcher PRIVATE MHF_VERSION_STRING="${PROJECT_VERSION}")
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
    target_sources(mhf_launcher PRIVATE ${MHF_WINDOWS_ICON_RC})
    target_link_libraries(mhf_launcher PRIVATE comdlg32 dwmapi bcrypt shell32 ole32 ws2_32)
    if(MINGW OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_link_options(mhf_launcher PRIVATE -mwindows)
    endif()
endif()
mhf_target_warnings(mhf_launcher)

# The launcher without a window (cli.hpp): `--install`, `--list`, `--set`, `--play`, `--update`. It links no web view and,
# on Linux, no GTK (MHF_NO_GTK), so it starts where WebKitGTK is missing (SteamOS on the Steam Deck). It is built whenever
# the launcher is, into the same folder, because it starts the game programs that sit next to the launcher.
add_executable(mhf_launcher_cli
    native/cli_main.cpp
    native/cli.cpp
    native/launcher.cpp
    native/json.cpp
    native/hash.cpp
    native/platform.cpp
    native/probe.cpp
    native/steamgriddb.cpp
    native/updater.cpp
    native/install/data_dir.cpp
    native/install/executable_preparation.cpp
    native/install/installer.cpp
    native/fuc_config.cpp native/fdx_config.cpp
    native/install/prx_decryptor.cpp
)
target_include_directories(mhf_launcher_cli PRIVATE native ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(mhf_launcher_cli PRIVATE mhf_core mhf_psp_tools mhf_3ds_tools mhf_prx mhf_texture_pack mhf_stb_image ${CMAKE_DL_LIBS})
target_compile_definitions(mhf_launcher_cli PRIVATE MHF_VERSION_STRING="${PROJECT_VERSION}" MHF_NO_GTK)
set_target_properties(mhf_launcher_cli PROPERTIES OUTPUT_NAME MHForever-cli)
if(WIN32)
    target_link_libraries(mhf_launcher_cli PRIVATE comdlg32 dwmapi bcrypt shell32 ole32 ws2_32)
endif()
mhf_target_warnings(mhf_launcher_cli)
add_dependencies(mhf_launcher mhf_launcher_cli)

# The launcher starts each game's program from its own folder, so building the launcher also builds every game program
# that exists (a game target exists only when its generated code is configured) and places it (with its fonts) next to the launcher.
# The copying is a target of its own that runs on every build of the launcher: a change to the game alone does not relink
# the launcher, and the folder would keep the previous game.
foreach(game IN LISTS MHF_GAMES)
    if(TARGET ${game})
        set(_place_commands
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:${game}> $<TARGET_FILE_DIR:mhf_launcher>
            COMMAND ${CMAKE_COMMAND} -E copy_directory $<TARGET_FILE_DIR:${game}>/fonts $<TARGET_FILE_DIR:mhf_launcher>/fonts)
        if(WIN32 AND MHF_FFMPEG_WINDOWS_DLL_FILES) # the game loads FFmpeg from its own folder, which is this one now
            list(APPEND _place_commands
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${MHF_FFMPEG_WINDOWS_DLL_FILES} $<TARGET_FILE_DIR:mhf_launcher>)
        endif()
        add_custom_target(mhf_place_${game} ${_place_commands}
            DEPENDS ${game}
            COMMENT "Placing ${game}, its fonts and its DLLs next to the launcher"
            VERBATIM)
        add_dependencies(mhf_launcher mhf_place_${game})
    endif()
endforeach()
# The 3DS runtime, one program for every 3DS title (each title's recompiled code is a library it loads).
if(TARGET mhf_3ds_play)
    add_custom_target(mhf_place_3ds
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:mhf_3ds_play> $<TARGET_FILE_DIR:mhf_launcher>
        DEPENDS mhf_3ds_play
        COMMENT "Placing the 3DS runtime next to the launcher"
        VERBATIM)
    add_dependencies(mhf_launcher mhf_place_3ds)
endif()

# ------------------------------------------------------------------ install (Linux)
# `cmake --install build/linux-clang --prefix ~/.local` puts the launcher, the game (when it was built), the fonts,
# the desktop entry and the icon where the desktop finds them.
if(UNIX AND NOT APPLE)
    install(TARGETS mhf_launcher mhf_launcher_starter mhf_launcher_cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    foreach(game IN LISTS MHF_GAMES)
        if(TARGET ${game})
            install(TARGETS ${game} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
            set(_installs_games ON)
        endif()
    endforeach()
    if(_installs_games)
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
    # CTest can invoke Node directly on Windows (npm.cmd is a shell script, not an executable).
    # Keep the same synthetic suites as package.json; no game data or web view is needed.
    find_program(MHF_NODE NAMES node node.exe)
    if(MHF_NODE)
        add_test(NAME launcher_achievements COMMAND ${MHF_NODE} --experimental-strip-types --test
            tools/achievements.test.ts ../../games/mhfu/tests/plaintextProgress.test.ts)
        set_tests_properties(launcher_achievements PROPERTIES WORKING_DIRECTORY ${MHF_LAUNCHER_UI_DIR})
    endif()

    add_executable(test_progress_session tests/test_progress_session.cpp native/json.cpp)
    target_include_directories(test_progress_session PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    target_link_libraries(test_progress_session PRIVATE mhf_launcher_progress)
    mhf_target_warnings(test_progress_session)
    add_test(NAME launcher_progress_session COMMAND test_progress_session)

    add_executable(test_launcher tests/test_launcher.cpp native/launcher.cpp native/json.cpp native/hash.cpp
                                 native/platform.cpp native/steamgriddb.cpp native/updater.cpp native/install/data_dir.cpp
                                 native/install/executable_preparation.cpp native/install/installer.cpp
                                 native/install/prx_decryptor.cpp native/fuc_config.cpp native/fdx_config.cpp ${_icon_cpp})
    target_include_directories(test_launcher PRIVATE native ${CMAKE_CURRENT_BINARY_DIR})
    target_link_libraries(test_launcher PRIVATE mhf_core mhf_psp_tools mhf_3ds_tools mhf_webview mhf_prx mhf_texture_pack mhf_stb_image)
    if(WIN32)
        target_link_libraries(test_launcher PRIVATE comdlg32 dwmapi bcrypt shell32 ole32) # platform.cpp, data_dir.cpp
    endif()
    target_compile_definitions(test_launcher PRIVATE MHF_VERSION_STRING="${PROJECT_VERSION}")
    add_test(NAME launcher_core COMMAND test_launcher)

    add_executable(test_steamgriddb tests/test_steamgriddb.cpp native/steamgriddb.cpp native/launcher.cpp
                                    native/json.cpp native/hash.cpp native/platform.cpp native/updater.cpp
                                    native/install/data_dir.cpp native/install/executable_preparation.cpp
                                    native/install/installer.cpp native/install/prx_decryptor.cpp
                                    native/fuc_config.cpp native/fdx_config.cpp)
    target_include_directories(test_steamgriddb PRIVATE native ${CMAKE_CURRENT_BINARY_DIR})
    target_link_libraries(test_steamgriddb PRIVATE mhf_core mhf_psp_tools mhf_3ds_tools mhf_prx mhf_texture_pack mhf_stb_image)
    if(WIN32)
        target_link_libraries(test_steamgriddb PRIVATE comdlg32 dwmapi bcrypt shell32 ole32)
    endif()
    target_compile_definitions(test_steamgriddb PRIVATE MHF_VERSION_STRING="${PROJECT_VERSION}" MHF_NO_GTK
                                                        MHF_CLI_PATH="$<TARGET_FILE:mhf_launcher_cli>")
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

    # The installer on a synthetic disc image and a fake decryptor: no game data.
    add_executable(test_install tests/test_install.cpp native/install/data_dir.cpp native/install/executable_preparation.cpp
                                native/install/installer.cpp native/install/prx_decryptor.cpp native/hash.cpp native/json.cpp)
    target_include_directories(test_install PRIVATE native)
    target_link_libraries(test_install PRIVATE mhf_psp_tools mhf_prx)
    if(WIN32)
        target_link_libraries(test_install PRIVATE shell32 ole32) # data_dir.cpp
    endif()
    mhf_target_warnings(test_install)
    add_test(NAME launcher_install COMMAND test_install)
endif()
