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
  always keeps the image.
- **Input.** The on-screen controls (`TouchControls.java`) are one more SDL gamepad (`platforms/android/touch_pad.cpp`),
  so the bindings and the menu treat them as a controller; they step aside when a real controller is used or the
  game's menu is open, which takes the finger as the mouse. Back opens the game's menu. The back buttons of handhelds
  such as the AYN Odin are the paddles.
- **OpenGL ES 3.0.** The renderer's shaders stay written for desktop GLSL 3.30 (`platforms/psp/frontend/gl_shaders.hpp`);
  under `MHF_GLES` each stage is compiled through `gles_shader()`, which swaps the first line for OpenGL ES's and adds
  default precisions. Depth clamping, which OpenGL ES lacks, is left off.
- **Fibers.** Android's libc has no `ucontext`; `fiber.cpp` switches stacks by hand on arm64-v8a (phones) and x86_64
  (the Android emulator on a PC).
- **FFmpeg** is built from the pinned source with the NDK's compiler, as the Linux bundled build (`cmake/ffmpeg.cmake`).

Not on Android yet: the 3DS games, the updater and fetching artwork from SteamGridDB (they use curl).

## 2. What keeps it working

| Check | Where |
|---|---|
| Everything that builds without game data, for arm64-v8a and x86_64, and the launcher library | CI job `android` |
| The shape of a game library: `SDL_main` and SDL's Java entry points exported, no text relocations, 16 KB pages | CI job `android` |
| Every shader of the renderer compiled and linked as OpenGL ES 3.00 and as GLSL 3.30 | `psp_gl_shaders_glslang` (glslangValidator) |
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

Then the app, with JDK 17 and the Android SDK (platform 35):

```
python3 platforms/android/stage.py --build build/android-arm64 --build build/android-x86_64 \
    --ui launcher/ui/dist/index.html --out platforms/android/build/stage
cd platforms/android && ./gradlew assembleRelease
```

`stage.py` gathers the libraries, the fonts, SDL's Java classes and the icons. A release is signed with
`-PmhfKeystore=<file>` and the passwords in `MHF_KEYSTORE_PASSWORD` and `MHF_KEY_PASSWORD`; without it the APK is
signed with the debug key, for testing. The version comes from the top-level `CMakeLists.txt`.

## 4. Phases

| Phase | What | State |
|---|---|---|
| 0 | Shared base: game programs as libraries, OpenGL ES, fibers, FFmpeg, CI | done |
| 1 | The app: Gradle project, SDL activity per game, touch controls, paddles, Back as the game's menu | done |
| 2 | The launcher in a WebView: the handlers out of `launcher/native/main.cpp`, a JNI bridge | done |
| 3 | Releases: `release.py` builds and signs the APK, published with the other archives | next |
| later | Monster Hunter 4 Ultimate (its renderer needs OpenGL ES 3.2 work), the updater, SteamGridDB | |

Without an Android device, phases are checked on the Android emulator (x86_64 images run the x86_64 build natively),
with the renderer's own picture dumps. Speed and GPU drivers can only be judged on real devices, by players.
