# 3 Ultimate for Wii U (`games/mh3u_wiiu`, `platforms/wiiu`)

Monster Hunter 3 Ultimate for the Wii U (2013), from the player's own decrypted copy in a `.wua` file, on a runtime of
our own. Status: playable, offline, on Windows, Linux and Android (0.27.0). Not on macOS, whose OpenGL stops at 4.1.

## 1. The game

| | Europe | North America |
|---|---|---|
| Copy's name in MHForever | WUP-P-AHDP | WUP-P-AHDE |
| Title id | `0005000010117200` | `0005000010118300` |
| Languages | English, French, German, Spanish, Italian | the same |

The program (`code/*.rpx`) is translated to C++ ahead of time (`platforms/wiiu/recomp`) and compiled to one library for
each copy, `<title id>.dll` or `.so`, which the launcher looks for in `code/`, as it does for the 3DS games.

## 2. The copy

A `.wua` is a compressed archive that can hold several titles, each in a folder that can have any name. MHForever tells
the game by the title id in the folder's `meta/meta.xml`, and checks the copy by the size and SHA-1 of its program
(`07-launcher-ux.md`). The archive is read in place (`platforms/wiiu/runtime/wua_archive.cpp`): nothing is unpacked.

## 3. The runtime (`mhf_wiiu_play`)

- The game's threads take turns on one thread of the PC. Another one shows each picture at the time the game gave it.
  The threads are the PSP runtime's fibers (`fiber.cpp`), on Linux with the hand-written switch.
- Pictures are drawn with OpenGL 4.5, with the game's shaders translated as they are first used. macOS stops at
  OpenGL 4.1, so the runtime is not built there.
- The window, the bindings and the in-game menu are every console's (`core/host`); `play_host.cpp` joins them to the
  runtime. While the menu is open the console's clock stands still, and with it the game and its sound.
- The console's keyboard, for the hunter's name, is a card over the game: type, Enter accepts, Esc cancels.

## 4. The player's options

The launcher's Game settings and the in-game menu have the same ones: where the GamePad's screen goes (`--layout`:
`top-corner`, `hidden`, `stacked`, `side`, `bottom-corner`) and its size in the corner (`--corner-size`), fullscreen, the
volume, the speed of the camera with the mouse, and the controls (`--keymap`, `--padmap`, `--actions`). What the menu changes goes back
to the launcher through `--controls-file`.

**HUD scale** (`--hud-size 50..100`) is the 3DS games' option on the television's picture. While the hunter is the player's
in a hunt, each piece of the HUD is drawn through a smaller viewport that keeps the corner it hangs from
(`games/mh3u_wiiu/hud_size.hpp`, `gl_draw.cpp`). The HUD comes after the world without the depth test: pictures and letters
at depth -0.906 or -0.84, a point each, and the bars and frames in strips 170 units before the camera, many in a draw, each
with its own corner. What hangs over a head has that head's depth and keeps its size. So does everything while a menu is open.

**Frame rate** (`--fps 30..180`). The game makes 60 pictures a second, but it comes from a 3DS game of 30, and some of its
animations and effects count pictures: they run at twice their speed. So it makes 30 here, each staying for two refreshes of
the console, and MHForever makes the others between them, up to the rate asked for; 60 is the default. **Native 60 fps**
(`--native-rate`) gives the game its own rate back.

- Nothing is drawn as the game asks for it. `gl_draw.cpp` keeps the picture's orders until it is whole, and carries them out
  once for each picture between it and the one before, and once more as they are. What an order points at stays as it is
  until then: the console's graphics chip works behind the game too.
- Every draw gives its shader the same block of numbers, with the camera, the object and its bones apart
  (`platforms/wiiu/runtime/between.hpp`). Each draw is found in the picture before, and its block goes out part of the way
  between the two: the camera turns and moves, the rest goes straight. The sun's view for the shadows goes the same way.
- The HUD and the menus stay as they are; a name goes with the head it is over. What the processor makes anew for each
  picture (smoke, fire, sparks) goes with the camera and changes 30 times a second.
- With another view, or under half of the draws in the picture before, there is nothing between the two. A picture whose
  time has passed is not made, so a slow machine loses these first.

The game copies each picture into one of three buffers and shows the oldest. MHForever shows the newest, two pictures
sooner at either rate.

ZL and ZR are the controller's triggers, or Z and C; the sticks' clicks, F and T. The mouse touches the GamePad, and with
its right button held, or while the hunter has an action on one of its two buttons, it is the right stick.

The advanced controls (`07-launcher-ux.md`) have the 3DS version's actions, pressed on the GamePad's buttons
(`mh3u_wiiu` in `core/host/game_actions.cpp`): + kicks, and in the village it changes who the hunter would talk to; ZR with L
is the target camera; − is the menu. What the hunter is doing is read in `games/mh3u_wiiu/action_state.hpp`, whose
structures stand at the same addresses in both copies. `--hidden` with `MHF_INPUT_SCRIPT` plays them without a window.

## 5. Android

The same runtime, built with OpenGL ES 3.2 in place of OpenGL 4.5 (`gl_es.hpp`):

- Shaders. The constants are uniform blocks, and vertices are attributes, their buffers bound by the draw. The clip space
  is turned in the shader. No outputs in blocks: Android 15's own driver falls over them when one is `precise`.
- Textures. The console's compressed ones go as they are where the graphics chip reads them, and unpacked where it does
  not (`texture_blocks.hpp`). Programs are made on a thread of their own (`side_context.cpp`).
- `MHF_GL_PLAIN=1` leaves out everything a phone may lack, so that path can be tried on any device. The ES build also runs
  on a PC, with `MHF_GLES` defined.
- Threads. The game's run on stacks of their own, where Java cannot be called: what needs it goes through `on_host_stack`.
- The screen. The touch controls are the GamePad's; its screen is at the top right and is touched there. In the
  background the game stands still, and goes on with the window it finds on its return.
- Speed. A draw sends only the vertices it uses: the game keeps them in areas of a megabyte that change with each
  picture, 74 MB a picture in the village when sent whole.

Its code is a library for each ABI, made with the NDK's compiler from the same C, and goes into the app with
`platforms/android/stage.py`. Tried on the emulator only: no phone yet.

## 6. In a release

`package_release.py --runtime-wiiu <mhf_wiiu_play> --code-wiiu <title id>.dll|.so` puts the runtime in `app/` and each copy's
code in `app/code/`; `release.py` passes them from `code_wiiu` in `release.toml`, for each system, and with `smoke.wiiu_image`
boots each copy hidden from the finished archive and checks that it draws.

## 7. Not there yet

Online play; mods, texture packs, the wiki and achievements; other internal resolutions; the reverb of some places.
