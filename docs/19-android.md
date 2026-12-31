# Android

Android as another platform of the same code, like Windows and Linux: the same runtime, renderer, game modules and
launcher, with only what Android does differently kept apart. One app, `io.github.mango77x.mhforever`, holds the
launcher and every game.

The first Android port was contributed by a player in October 2026 against 0.7 (Freedom Unite, one region per build,
its own Java screens). Its native pieces — the AArch64 fiber switch, the OpenGL ES rewriting of the shaders, following
the window's surface after the app comes back from the background, the touch controls, the paddles and the game's menu
by touch — are the base of this one.

## 1. Design

- **Game programs are libraries.** On Android, `mhf_add_game_program()` (`cmake/game_program.cmake`) makes each game's
  program the shared library `lib<program>.so` instead of an executable. The app's SDL activity loads one of them in a
  process of its own and calls `SDL_main` (`platforms/android/sdl_main.c`), which calls the program's ordinary `main()`.
  A new game or region needs nothing Android-specific.
- **The launcher is the desktop's.** The same React interface runs in a WebView (`MainActivity`) and calls the same
  handlers (`launcher/native/app.cpp`) through a JNI bridge (`launcher/native/android_bridge.cpp`, in
  `libmhforever.so`) instead of the desktop window's bindings. The installer — the only place that decrypts the
  player's executable (CONTRIBUTING.md) — runs there as on the desktop.
- **One process per game.** The launcher starts a game as on the desktop (`platform::Process`); on Android that starts
  `GameActivity` in the process `:game` (the wiki extraction: `ToolService` in `:tool`), which ends with the game. The
  exit code comes back in a file next to the game's log.
- **Files.** The data and saves folders are in the app's external files folder (`Android/data/<app>/files`), which
  the player can reach over USB. The app cannot open what the system's picker returns by path, so a picked file is
  copied into `data/incoming/` and a disc image is moved on from there into its game's folder: on Android the launcher
  always keeps the image. Uninstalling the app deletes that folder, so Game settings > Saves has **Back up saves**, which
  copies a game's saves to a folder the player chooses; **Import saves** brings them back.
  The last game's log is in the app's internal folder, which no other app can open: Settings > About > **Game log** hands a
  copy of it, with the device's model, Android version and memory on top, to the app the player chooses (`LogProvider`).
- **Input.** The on-screen controls (`TouchControls.java`) are one more SDL gamepad (`platforms/android/touch_pad.cpp`),
  so the bindings and the menu treat them as a controller; they step aside when a real controller is used or the
  game's menu or one of the PSP's dialogs (the keyboard, a save question) is open: those take the finger as the mouse,
  and a click on a PC. Back opens the game's menu. The back buttons of handhelds such as the AYN Odin are the paddles.
  The stick centres where the thumb lands, and a drag on the right half of the screen is the mouse of the game's mouse
  camera, so the camera options call it "Touch camera" there; widescreen and that camera are on from the first start.
  **Edit touch controls**, in the game's menu, moves and resizes each control (`TouchEditor.java`), with their opacity and
  vibration; `TouchLayout.java` keeps them in the app's preferences as fractions of the screen. The D-pad and the action
  buttons can be separated into four controls each, and the player can add up to eight buttons that press any of the
  game's at once. **Press** says what a touch on one of these, L, R, Select or Start does: hold it (Normal), leave it held
  after a tap or a double tap until the next one (locked, with its outline in orange), or press it again and again (Rapid).
  Opening the game's menu or using a controller lets go of the locked ones.
  The actions the player put on the screen (Settings, Controls, Touch; `07-launcher-ux.md`) are round buttons with their
  names. The game says what each does at the moment (`core/host/touch_buttons.*`), and one that does nothing is not shown:
  "Reload" is there only with a gunlance or a bowgun out. Each takes a free place around the action buttons and keeps
  it, until the player moves it; the editor shows the ones of the moment it was opened in.
- **Few buffer uploads.** The renderer gathers a frame's batches and uploads their vertices together
  (`GlBackend::submit()`), only splitting where a texture or a target they use is about to change: one upload per batch
  took most of the time of a frame on Android. The desktop draws the same way.
- **A still page.** The launcher's moving background and blurred panels redraw the whole page all the time, which costs a
  phone its battery: `.android` in `styles.css` turns them off.
- **Updates.** Android only lets the system install apps, so instead of the desktop's updater the page asks GitHub for
  the latest release (`launcher/ui/src/androidUpdate.ts`) and offers its APK, which the browser downloads.
- **OpenGL ES 3.0.** The renderer's shaders stay written for desktop GLSL 3.30 (`platforms/psp/frontend/gl_shaders.hpp`);
  under `MHF_GLES` each stage is compiled through `gles_shader()`, which swaps the first line for OpenGL ES's and adds
  default precisions. Depth clamping, which OpenGL ES lacks, is left off.
- **Adding a disc** copies it into the app first, with its progress on the screen; without room for it, the launcher says
  how much it needs.
- **Dos.** The PlayStation 2 runtime on ARM and OpenGL ES, and its touch controls: `22-mhdos.md`, section 3.
- **4 Ultimate.** The 3DS runtime (`libmhf_3ds_play.so`, one for every 3DS game) with each game's recompiled code as a
  compressed asset, `assets/code/<abi>/<title id>.so`: 350 MB unpacked, so the launcher takes out the one of a cartridge
  when it is added, and again when a new version of the app brings another. What the renderer does differently on
  OpenGL ES, and what was done for its speed, is in `15-mh4u-plan.md`, section 8. On the screen: the 3DS's buttons, the
  lower screen by touch wherever the player has it, and Kick and Target as buttons of their own; a drag on the right
  half turns the camera as in the PSP games.
- **3 Ultimate for Wii U.** `libmhf_wiiu_play.so` on OpenGL ES 3.2, with the game's code as an asset too: `32-mh3u-wiiu.md`,
  section 5.
- **Fibers.** Android's libc has no `ucontext`; `fiber.cpp` switches stacks by hand on arm64-v8a (phones) and x86_64
  (the Android emulator on a PC).
- **FFmpeg** is built from the pinned source with the NDK's compiler, as the Linux bundled build (`cmake/ffmpeg.cmake`).

Not on Android yet: fetching artwork from SteamGridDB (it uses curl).

## 2. What keeps it working

| Check | Where |
|---|---|
| Everything that builds without game data, for arm64-v8a and x86_64, and the launcher library | CI job `android` |
| The shape of a game library: `SDL_main` and SDL's Java entry points exported, no text relocations, 16 KB pages | CI job `android` |
| Every shader of the renderer compiled and linked as OpenGL ES 3.00 and as GLSL 3.30 | `psp_gl_shaders_glslang`, `ctr_gl_shaders_glslang` (glslangValidator) |
| The 3DS's vertex shaders four at a time, over the vectors ARM uses, against one at a time | `ctr_shader_portable` |
| The fibers with the hand-written switch, on Linux x86_64 | `psp_test_fiber_asm` |
| Every shader in a real context: OpenGL on the desktop; on Android the program `test_gl_shaders_gl`, started like a game | `psp_gl_shaders_gl` |

## 3. Building

The NDK r27d (`ANDROID_NDK_HOME`), on Linux or WSL, with the launcher's interface built (`npm run build` in
`launcher/ui`):

```
cmake --preset android-arm64 -DMHF_MHFU_GENERATED=...      # phones; the games need their generated code
cmake --build --preset android-arm64
cmake --preset android-x86_64 -DMHF_MHFU_GENERATED=...     # the emulator
cmake --build --preset android-x86_64
```

Each region of a game is a program of its own, named as on the desktop: the European one keeps the game's name and the
others add theirs (`-DMHF_MHFU_PROGRAM_NAME=mhfu-us`, BUILDING.md). `-DMHF_GENERATED_DIR=<folder>` builds them all in
one build folder.

Then the app, with JDK 17 and the Android SDK (platform 35):

```
python3 platforms/android/stage.py --build build/android-arm64 --build build/android-x86_64 \
    --ui launcher/ui/dist/index.html --out platforms/android/build/stage
cd platforms/android && ./gradlew assembleRelease
```

The 3DS games need their recompiled code for each ABI: `scripts/build_3ds_code_linux.sh` with the NDK's compiler, from
the same C as the desktop's libraries (docs/15-mh4u-plan.md, M1). An update's code (`0004000E...`) goes in beside its
game's and into the app as a patch, which `mhf_code_patch` (a desktop build of `platforms/3ds`) makes:

```
MHF_3DS_CODE_DIR=~/3ds-code-arm64 \
    CC="$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin/clang --target=aarch64-linux-android26" \
    LDFLAGS="-Wl,-z,max-page-size=16384" \
    scripts/build_3ds_code_linux.sh <generated C folder> 0004000000126100
python3 platforms/android/stage.py ... --code arm64-v8a=~/3ds-code-arm64 --patch-tool <mhf_code_patch>
```

`stage.py` gathers the libraries, the fonts, SDL's Java classes, the icons and the licences. A release is signed with
`-PmhfKeystore=<file>` and the passwords in `MHF_KEYSTORE_PASSWORD` and `MHF_KEY_PASSWORD`; without it the APK is
signed with the debug key, for testing. The version comes from the top-level `CMakeLists.txt`.

### The release's APK

With an `[android]` section in `user_data/release/release.toml` (`scripts/release/release.example.toml`), `release.py build`
also builds every game for arm64-v8a in WSL (`build_android.sh`), and the APK on Windows, signed with the release key;
`smoke` checks its version, games and signature, and `publish` adds it to the release. `--android-only` runs just that
part of `build` and `smoke`.

Android updates an installed app only with an APK signed with the same key, so the key is made once and kept forever,
with a copy somewhere safe. It stays outside the repository; `release.toml` names where:

```
keytool -genkeypair -alias mhforever -keyalg RSA -keysize 4096 -validity 10000 -dname CN=MHForever -keystore android.keystore
```

`keytool` (it comes with the JDK) asks for a password; a text file beside it holds it, for `release.py`.

## 4. Phases

| Phase | What | State |
|---|---|---|
| 0 | Shared base: game programs as libraries, OpenGL ES, fibers, FFmpeg, CI | done |
| 1 | The app: Gradle project, SDL activity per game, touch controls, paddles, Back as the game's menu | done |
| 2 | The launcher in a WebView: the handlers out of `launcher/native/main.cpp`, a JNI bridge | done |
| 3 | Releases: `release.py` builds and signs the APK, published with the other archives; the update notice | done |
| 4 | 4 Ultimate: the 3DS renderer on OpenGL ES 3.0, its touch controls, its code in the app | done on the emulator; no phone yet |
| later | SteamGridDB | |

Without an Android device, phases are checked on the Android emulator (x86_64 images run the x86_64 build natively),
with the renderer's own picture dumps. Speed and GPU drivers can only be judged on real devices, by players. The
emulator's own OpenGL driver makes a trip to the host for every buffer written, which no phone does; with ANGLE over
Vulkan instead (`settings put global angle_gl_driver_selection_pkgs <app>` and `angle_gl_driver_selection_values angle`)
its figures say something about our own code.
