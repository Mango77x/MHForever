# Building MHForever from source

Requirements: CMake ≥ 3.20, Ninja, Clang (Linux) or Visual Studio 2022 with clang-cl (Windows), Python 3 for repository checks.
The launcher also needs Node.js/npm to build its UI (pass `-DMHF_BUILD_LAUNCHER=OFF` to skip the launcher). On Linux it needs the
WebKitGTK 4.1 and GTK 3 development packages, and SDL3 looks for the audio, OpenGL and input ones. The CI installs:
`ninja-build clang pkg-config libwebkit2gtk-4.1-dev libgtk-3-dev libasound2-dev libgl1-mesa-dev libxkbcommon-dev libwayland-dev`,
and `mesa-vulkan-drivers` for the Vulkan tests (lavapipe draws them without a GPU; without Vulkan they are skipped).

```sh
cmake --preset linux-clang        # or windows-clang / windows-msvc
cmake --build --preset linux-clang
ctest --preset linux-clang
```

The PSP test programs in `homebrew/` are built and run as tests when the [pspdev](https://github.com/pspdev/pspdev)
toolchain is installed (`PSPDEV` environment variable or `/opt/pspdev`). The SDL3 window/input/audio host is fetched and
built automatically (`-DMHF_WITH_SDL=OFF` to skip it). Our libraries precompile the standard headers; a file still includes
everything it uses, which `-DMHF_PRECOMPILED_HEADERS=OFF` checks (the CI jobs with a compiler cache build that way).

The Vulkan renderer (opt-in, `--renderer vulkan`, docs/05-runtime-hle.md §6) needs no Vulkan SDK: its headers come with
SDL3 and its shaders are checked in as SPIR-V (`platforms/psp/frontend/vk_shaders.inc`). After changing a shader in
`platforms/psp/frontend/vk_shaders/`, run `python3 platforms/psp/frontend/vk_shaders/generate.py` with `glslangValidator`
(the Vulkan SDK, or `glslang-tools`) on the PATH; the test `psp_vk_shaders` checks that the file matches the sources.

FFmpeg is mandatory (it decodes the movies and the game's music). On Linux the build uses the FFmpeg the system already
has, through pkg-config: install its development files first (`libavcodec-dev` and `libavutil-dev` on Debian/Ubuntu,
`ffmpeg` on Arch). `-DMHF_FFMPEG=bundled` downloads a pinned release, checks its SHA-256 and builds it once, linked
statically, which is what a self-contained release archive does; Windows defaults to it. There is no option without
FFmpeg.

On Linux, `-DMHF_BUNDLED_OPENVPN=ON` also builds OpenVPN for HunterVerse (`docs/34-hunterverse.md`); it needs the
development files of OpenSSL, LZO, LZ4 and libcap-ng (`libssl-dev liblzo2-dev liblz4-dev libcap-ng-dev` on Debian/Ubuntu).
Without it, the game uses the `openvpn` installed on the computer.

## Running on macOS (Apple Silicon)

Use the Xcode command-line tools, CMake, Ninja, Python 3 and Node.js/npm. The launcher uses the system's WKWebView and
AppKit. If `launcher/ui/dist/index.html` has already been built from this checkout, CMake can embed it without npm.
The `macos-arm64` preset uses OpenGL and targets ARM64.

```sh
cmake --preset macos-arm64 -DMHF_FFMPEG=bundled \
  -DMHF_MHFU_GENERATED="$PWD/user_data/generated/ULES01213"
cmake --build --preset macos-arm64 --target mhf_launcher
cmake --install build/macos-arm64 --prefix "$HOME/Applications"
open "$HOME/Applications/MHForever.app"
```

Omit `MHF_MHFU_GENERATED` for a launcher build without the local Freedom Unite program. The launcher lists all supported
titles. Each PSP program needs the generated sources for the matching disc. Use the same build command with
`MHF_MHF1_GENERATED`, `MHF_MHF2_GENERATED`, `MHF_MHFU_GENERATED` or `MHF_MHP3_GENERATED`. For additional editions
of a PSP title, build the matching `MHF_<GAME>_PROGRAM_NAME` in a separate build directory and add the resulting
program to the local app's `Contents/MacOS`.

The 3DS runtime is included. For a 3DS title, select the ARM64 `.dylib` with **Locate** in the game's settings. The
`scripts/build_3ds_code_linux.sh` helper also builds that library on macOS when given existing generated C.

The default launcher data folder is `~/Library/Application Support/MHForever`. `MHF_DATA_DIR` and `MHF_SAVES_DIR`
can select a separate profile. These steps build a local application.

The launcher updates itself from a release asset named `MHForever-<version>-macos-arm64.zip` that holds the signed
`MHForever.app` (made with `ditto -c -k --keepParent MHForever.app MHForever-<version>-macos-arm64.zip`). It checks the
archive's SHA-256, unpacks it beside the installed application, refuses it unless `codesign --verify --deep --strict`
accepts it, swaps the two applications in one step and starts the new one; the replaced one is deleted at the next start.
docs/33-macos-release.md explains how the official application is made.

## Running on Linux

The release tarball is a portable folder: extract it and run `./MHForever` (beside it are only `MHForever-cli` and the
README; the rest is in `app/`, docs/07-launcher-ux.md section 8). That small program
(`launcher/native/starter_linux.cpp`) starts the launcher's window, `MHForever-window`, which needs GTK 3 and WebKitGTK 4.1.
It uses the system's WebKitGTK when there is one; otherwise the copy the archive carries in `app/lib/webkit` (SteamOS on the
Steam Deck has none), and of that copy's libraries only those the system lacks. `MHF_WEBKIT=bundled` or
`MHF_WEBKIT=system` forces either. A typical Debian/Ubuntu system needs:

```sh
sudo apt install libwebkit2gtk-4.1-0 libgtk-3-0 libasound2t64 libgl1
```

On Fedora use `webkit2gtk4.1 gtk3 alsa-lib mesa-libGL`, and on Arch `webkit2gtk-4.1 gtk3 alsa-lib mesa`. X11 and Wayland
are both supported; the game needs a driver with OpenGL 3.3. SDL3 itself is linked into the programs.

To install a local build for the current user (launcher, game when it was built, fonts, desktop entry and icon):

```sh
cmake --install build/linux-clang --prefix ~/.local
```

## Developer build of Freedom Unite (local only)

This uses your own copy of the game and never produces anything that may be committed or shared
(see `CONTRIBUTING.md`).

1. Keep your ISO at hand. Players get the game's executable prepared by the launcher's installer (`MHForever --install <your.iso>`,
   see `docs/07-launcher-ux.md` §3b); developers can instead point the tools at a prepared executable (`docs/06-mhfu-module.md` §3).
2. Build the tools (`cmake --build --preset <preset>`), then generate the code:
   ```sh
   python games/mhfu/tools/prepare.py --iso <your.iso> --exe <decrypted EBOOT> --tools build/<preset>
   ```
   Output goes to `user_data/generated/<DISC_ID>/` (git-ignored).
3. Configure a separate build with the generated folder and build the `mhfu` target (large: about 1.4 million recompiled
   instructions; use all cores):
   ```sh
   cmake --preset <preset> -B build/game -DMHF_MHFU_GENERATED=user_data/generated/ULES01213 -DMHF_BUILD_TESTS=OFF
   cmake --build build/game --target mhfu
   ```
   Every region has its own program, because the recompiled code is the release's own. The European one is `mhfu`; for
   North America generate from `ULUS10391` and configure with `-DMHF_MHFU_PROGRAM_NAME=mhfu-us`, for Japan from
   `ULJM05500` with `-DMHF_MHFU_PROGRAM_NAME=mhfu-jp`, and for FUComplete from `ULJM05500-FUC` with `mhfu-fuc`, so the
   launcher finds it (it starts the program of the copy chosen in the library).

   With `-DMHF_GENERATED_DIR=user_data/generated` (a whole path) one build folder makes the program of every copy and game
   whose code is in that folder, named as the launcher looks for them, and puts them beside the launcher
   (`cmake/game_editions.cmake`). What they share is compiled once, so this is also the quick way to try a change to the
   runtime in every game.

   On Windows use the `windows-clang` preset: clang-cl compiles the recompiled code many times faster than MSVC. MSVC
   (`windows-msvc`) works too.
4. Run it: `build/game/games/mhfu/mhfu --iso <your.iso> --exe <decrypted EBOOT> --window`
   (`--dump-frames <dir>` saves PNGs of the screen, `--trace` logs every system call, `--seconds N` stops after N s).

Freedom, Freedom 2 and Portable 3rd are built the same way: `docs/16-mhf1-module.md` section 3, `docs/18-mhf2-module.md`
section 3 and `docs/20-mhp3-module.md` section 4. For Dos see `docs/22-mhdos.md` section 5, for 4 Ultimate `docs/15-mh4u-plan.md`, and for the Android app `docs/19-android.md` section 3.

Keyboard: arrows = D-pad, WASD = analog stick, K/L/J/I = cross/circle/square/triangle, Q/E = L/R, Enter = Start,
Backspace = Select. The launcher's Game settings → Controls changes them, and `--keymap "south=KeyK,east=KeyL,..."` does the
same from the command line (`--padmap` for the controller's buttons). Any controller SDL recognizes works (Xbox layout: A = cross, B = circle, X = square, Y = triangle).

### Trying online play (developers)

Online play talks to a PSP ad hoc server (PPSSPP's and aemu's protocol, `docs/08-multiplayer.md` section 1.2). It is off unless a server
is set, and nothing is contacted before the game first uses the ad hoc libraries:

- `mhfu ... --adhoc-server host[:port] [--adhoc-nick <name>] [--adhoc-mac AA:BB:CC:DD:EE:FF]`, or the environment variable
  `MHF_ADHOC_SERVER`; the launcher passes them from Settings → Online.
- `--adhoc-room CODE` (8 characters of Crockford base32, e.g. `K7QF-29XM`) plays in a private room: the game's halls are renamed so
  only players with the same code meet (`docs/14-rooms-and-friends.md` section 3).
- `MHF_TRACE_ADHOC=1` logs the ad hoc calls and, once a second, the datagrams read and sent; `=2` also dumps the start of every datagram.
- `--adhoc-server hunterverse [--hunterverse-vpn <file.ovpn>] [--hunterverse-host <address[:port]>]` plays on a VPN whose
  ad hoc server has no relay (`docs/34-hunterverse.md`); `platforms/psp/tests/hunterverse_server/run.sh` starts a stand-in for it.
- A local server to test against: build aemu_postoffice's reference server (commit in `third_party/aemu_postoffice/NOTICE.md`, directory
  `server_cpp`, C++20, clang or g++ on Linux or WSL) and run it. Its adhocctl port is 27312, the relay 27313, and `http://127.0.0.1:8888/data.json`
  shows who is connected (its log file is buffered; read the status page instead). In WSL2 build it with `steady_clock` in place of
  `high_resolution_clock`, or it drops every client when the clock is stepped (`docs/05-runtime-hle.md` section 5i).
- `MHF_ADHOC_TEST_SERVER=<host>` makes the test `psp_adhocctl_server` run two players against that server (datagrams, a stream, optionally
  `MHF_ADHOC_TEST_KEEPALIVE=1` and `MHF_ADHOC_TEST_JITTER=1`); without it the test is skipped.
- A second copy of the game on the same machine: run `mhfu.exe` again with another `--memstick` (a copy of the saves folder), `--name`,
  `--adhoc-nick` and `--adhoc-mac`, both pointing at the same server and entering the same room.
- PPSSPP as the other end: network on, the server's address set, and its "Try to use the packet relay of the server" setting forced on,
  changed with no game loaded (for a server that is not in PPSSPP's published list).

Enable the content guard once per clone:

```sh
git config core.hooksPath .githooks
```

See [CONTRIBUTING.md](CONTRIBUTING.md) for the rules every change must follow.

## Making a release

The archives are assembled from programs built elsewhere; game data never goes into them.

### All of it at once: `scripts/release/release.py`

On the maintainer's Windows PC (with WSL for Linux), `scripts/release/release.py` runs the steps below in order, and
stops at the first one that fails. It needs Python 3.11 or newer, `gh` signed in, every game's generated code in
`user_data/generated`, and the machine's paths in `user_data/release/release.toml` (copy
`scripts/release/release.example.toml`).

| Step | What it does |
| --- | --- |
| `prepare <version>` | Makes branch `release/<version>` from `origin/main` and bumps the version everywhere it is written (`CMakeLists.txt`, the UI's `package.json`, `package-lock.json` and `bridge.ts`, the dates in docs/00 and docs/10). It lists the pull requests merged since the last release (`PRS.md`), writes the templates for the notes, title and Discord text, and commits "Bump version to <version>". |
| `build` | Builds every program for Windows in one build folder and runs the test suite. It then syncs the commit's sources and the generated code to the WSL tree and does the same for Linux. It writes both archives with their `.sha256`, and, with an `[android]` section in `release.toml`, the Android APK (`docs/19-android.md`). After each system it checks that C: still has room. |
| `smoke` | Checks both archives against their `.sha256`. Every program must start, the CLI must report the version, and 4 Ultimate must boot hidden to its menu (it uses the runtime's own dump, on a virtual display on Linux). Then the latest published release updates itself to these archives through a `file://` release, with scratch settings and saves. The APK must have this version, every game and the release key. |
| `pr` | Pushes the branch and opens "Bump version to <version>". It refuses if the archives were built from another commit or if smoke has not passed. |
| `publish` | Run after that pull request is merged. It checks that `main` has exactly the tree the archives were built from, then tags `v<version>` on it and publishes the release with `RELEASE_NOTES.md`, both archives and the APK, not their `.sha256` files (GitHub shows each file's checksum itself). It compares GitHub's checksums with its own, then updates the previous release through GitHub for real. |
| `status` | Shows what is done. |

Everything a release makes goes into `user_data/release/<version>/`: logs, archives, notes, the 4 Ultimate menu dumps,
and `build-info.json`. The notes, title and Discord text are still written by hand, from `PRS.md`.

### Windows

1. Build the launcher on Windows (`cmake --preset windows-clang`, then `cmake --build --preset windows-clang`). The C/C++
   runtime is linked statically, so the launcher runs on a clean Windows install.
2. Build `mhfu.exe` from the generated code (see above) in a Release configuration.
3. Package them with the free fonts and the licenses:
   ```sh
   python scripts/package_release.py --launcher <MHForever.exe> --game <mhfu.exe> --fonts <the fonts folder next to mhfu.exe> \
       --ffmpeg-dlls <build folder>/bin
   ```
   This writes `MHForever-<version>-windows-x64.zip` and its `.sha256`. The text shown to players is `dist/PLAYER_README.txt`.
   `--ffmpeg-dlls` is the folder CMake copies FFmpeg's DLLs to (`<build folder>/bin`); they go next to `mhfu.exe`, because
   the game loads them from its own folder and a clean Windows install has none. The script refuses to build the
   archive without them. The FFmpeg licence and source note (`third_party/ffmpeg/`) go into the archive as they are.
   `--game-us <mhfu-us.exe>` and `--game-jp <mhfu-jp.exe>` add the North America and Japan programs to the same archive.
   `--runtime-3ds <mhf_3ds_play.exe> --code-3ds <0004000000126100.dll>` add 4 Ultimate: the 3DS runtime (built with the
   launcher, it is self-contained) and the title's recompiled code, the library 3dsrecomp builds (docs/15-mh4u-plan.md,
   M1), which goes to `app/code/`. The script checks the library's name against the catalog. The code is large (about
   350 MB, 115 MB compressed), and every player downloads it with each update.
   `--runtime-wiiu <mhf_wiiu_play.exe> --code-wiiu <0005000010117200.dll>` add 3 Ultimate for Wii U the same way
   (`docs/32-mh3u-wiiu.md`).
   `--version` is optional: it defaults to `project(MHForever VERSION ...)` in `CMakeLists.txt`, where the programs
   read the version from, so the archive, the launcher and `mhf --version` always agree. Bump it there (and only there)
   when preparing a release; pass `--version` only for a one-off archive.

### Linux

1. Build the launcher (`cmake --preset linux-clang`, then `cmake --build --preset linux-clang`): `MHForever`,
   `MHForever-window` and `MHForever-cli`.
2. Bundle WebKitGTK for systems without it, from the build machine's own packages (Ubuntu 24.04 with
   `libwebkit2gtk-4.1-0` and `glib-networking`): `python3 scripts/bundle_webkit_linux.py --out <dir>`. It writes
   `<dir>/lib/webkit` (WebKitGTK with its helper programs moved to the path the starter prepares, and the libraries it
   needs beyond GTK's) and `<dir>/licenses/webkitgtk` (each package's copyright file and version).
3. Build `mhfu` from the generated code (see above) in a Release configuration, with `-DMHF_FFMPEG=bundled` so FFmpeg is
   built from the pinned release and linked statically: the archive then needs nothing from the player's distribution.
4. Package the programs, the free fonts and the licenses:
   ```sh
   python scripts/package_release.py --platform linux \
       --launcher <MHForever> --launcher-window <MHForever-window> --launcher-cli <MHForever-cli> --webkit-bundle <dir> \
       --game <mhfu> --game-us <mhfu-us> --game-jp <mhfu-jp> --fonts <the fonts folder next to mhfu>
   ```
   `--runtime-3ds <mhf_3ds_play> --code-3ds <0004000000126100.so>` add 4 Ultimate, as on Windows. The library is built
   from the same C 3dsrecomp generated for the Windows one: `scripts/build_3ds_code_linux.sh <that folder>
   0004000000126100` compiles it with 3dsrecomp's flags into `~/3ds-code/0004000000126100/` (about 50 minutes on 8 jobs;
   it needs only libc).
   This writes `MHForever-<version>-linux-x64.tar.gz` and its `.sha256`; the execute permission of the programs is
   kept. FFmpeg is inside the programs (static), so the archive carries only its licence and source note
   (`third_party/ffmpeg/`). The text shown to players is `dist/PLAYER_README_LINUX.txt`. As on Windows, the version comes from
   `CMakeLists.txt`.
5. Optionally, check the archive on SteamOS without a Steam Deck (as CI does): `sudo scripts/steamos_smoke_test.sh rootfs
   <dir>` takes the system of Valve's latest recovery image, and `sudo scripts/steamos_smoke_test.sh run <dir> <unpacked
   archive> <screen.png>` starts the launcher in it as the deck user, on a virtual display.

Release archives are always built by the maintainer on their own machine (for Linux: on a Linux install, a virtual
machine or WSL), never by CI and never by a third party, because they are programs people will run. CI only builds and
tests, and checks that the Linux archive layout still packages (it uses the core program as a stand-in for the game).
