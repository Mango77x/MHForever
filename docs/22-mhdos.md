# Dos module (`games/mhdos`) and the PlayStation 2 platform

Monster Hunter 2, known as Dos (PlayStation 2, 2006; released in Japan only), as a game module on a platform of its own
(`platforms/ps2`). Status: playable, offline, in Japanese and with the English patch, on Windows, Linux and Android.

## 1. The game

| | Japan | With the English patch |
|---|---|---|
| Disc id | SLPM-66280, version 1.04 | the same |
| Copy's id in the launcher | `SLPM-66280` | `SLPM-66280-EN` |
| Program on the disc | `SLPM_662.80`, 822,368 bytes, entry `0x00100008` | the same file |
| `DATA.BIN` | text, pictures and the code overlays | other data in the same places |
| Program | `mhdos-en` | the same |

The launcher tells a PS2 disc by the `BOOT2` line of its `SYSTEM.CNF`, and the translated copy as it does Portable 3rd's
(`20-mhp3-module.md` section 2): the first bytes the translation changes in `DATA.BIN` are not the release's. MHForever
never patches anything; players patch their own image. The code was made from version 1.03 of the translation (Break Arts):
with 1.02 the game stays on a black screen (a player's report, 2026-12-28), so the launcher names the version to use when a
translated copy's program is another one. Both copies use one memory card.

One program serves both. Their code differs in 32 instructions of 8 functions (how wide a letter is, which characters
take two bytes, where a table of names is, one call the translation sends through its own code), and each of those
places looks in the console's memory at which copy is loaded: the instruction at `0x2E84FC` is a branch in the Japanese
one and nothing in the other.

## 2. The platform

`third_party/ps2recomp` is PS2Recomp's runtime (GPL-3.0) with the changes its `README.md` lists. It knows nothing of the
window: `platforms/ps2` gives it one.

- **`player.cpp`**: the program's options and its main loop: the controller, the sound (an SDL stream that asks the SPU2
  for samples as the device plays; when the console runs behind or ahead for a moment, as in a load, short pieces are
  dropped or repeated where the wave looks the same, so the pitch does not change), the menu, RetroAchievements and the file that tells the launcher what changed.
- **`screen.cpp`**: two OpenGL 3.3 (Android: OpenGL ES 3.0) contexts that share their objects. The console draws on its own thread with one; the
  window shows its newest picture with the other, 4:3 or as wide as the window with Widescreen on.
- **`play_menu.cpp`**: the in-game menu. Its rows are this platform's; how it moves, looks and captures bindings is
  `core/host/game_menu`, shared with the 3DS runtime.

The game runs from the player's image, without extracting it. The memory card is `<saves>/SLPM-66280/mc0.ps2`. Opening
the menu pauses the console. On a PC the runtime needs a processor with AVX2.

The game keeps its code in modules that it loads over each other. A shorter one leaves the end of the one before it in
memory, and the game counts on that: on the way out of the village (Quit to Main Menu, Quit to Mode Select) the menu's module
is loaded and the village's code still returns through its own. The generated dispatcher
therefore remembers which modules a region has held and how far each one reaches, instead of only the last one.

## 3. Settings

The launcher's own settings, under the same names as the other games': internal resolution, texture filtering,
frame rate (60 unless the player chooses another), fullscreen, widescreen (on unless the player turns it off), volume, the bindings, the analog
camera with its speeds and the mouse camera. Dos adds one:

- **PSP controls** (`pspControls`, `--psp-controls`): attacks on Triangle and Circle instead of the right stick, which
  turns the camera, as in the PSP games. The analog camera needs it. A tap of Triangle draws the Great Sword with a
  slash at once, and holding it charges the slash: they are two attacks in Dos, right stick up and right stick down.

All of them can be changed in the game's menu too, and the launcher keeps what was changed there.

The advanced controls (`07-launcher-ux.md`) read what the hunter is doing in `games/mhdos/host/action_state.cpp`. Their
attacks are the hunter's own right stick, so they are the same with the PSP controls and without them.

The hooks behind them are in `games/mhdos/host/controls.cpp`. They are always installed and call the game's own functions
when the settings are off.

The mouse camera works with the PSP controls and without them; Android has none, as a drag there is the right stick.
While the hunter aims, the camera has no buttons, and the mouse and the analog stick move the aim, as in Freedom Unite: the
D-pad turns the hunter (u16 at +0xE, copy at +0xA4) by 576 a frame and raises the aim (s8 at +0x821, -100 to 100) by 5. The
byte at +0x6AF is not 0 meanwhile for a bowgun. A bow (class 10) aims for as long as R1 is held with it out, and that byte is
not for it. Measured with a light bowgun and a bow.

The game takes a push of the stick of less than about 40% for none. With the analog camera on, the pad's angle and push
(0x6AE0C2, 0x6AE0C6) get the light ones back from the pad's own report (0x24BDC4) before the game hands them out.

### Frame rate

The game draws 30 pictures a second and its logic depends on it, so the ones above 30 are made in between, as in the PSP
games (`05-runtime-hle.md` section 6). The way is another, because the GS gets its 3D already placed on the screen by the
VU1 and there is no matrix to blend (`gs_frame_blend.*` and `gs_gl_between.inl` in `third_party/ps2recomp`):

- **Finding each triangle in the picture before.** The VU1's packets come in the same order with the same texture
  coordinates. Packets are paired by texture, size and coordinates; those that gained or lost triangles, triangle by
  triangle. The ground is made of tiles that all show the same: among those, the one nearest to where the camera says is
  taken, or a tile that leaves the view shifts the whole row by one and what is under the ground shows through. The
  distance is measured at a triangle's three corners, not at one, because neighboring tiles that look alike share corners.
- **The camera.** Q is one over the depth, so a vertex gives its place in space. The motion that most of what was paired
  agrees with is the camera's, counted by size and with every part of the picture worth the same: a hunter is more
  triangles than the ground around, and a monster beside the picture is many large ones that agree among themselves. What
  has just come into view moves with it, and so does what was paired with something too far away to be the same.
- **No cracks.** Triangles that share a corner now shared it before. Where two say otherwise, the smaller part is looked for
  again from the side it shares with the larger, and what has no partner (a leg of a hunter who runs) goes with what it holds
  on to.
- **Blending in space**, by depth, and not across the screen, so perspective holds. Another scene or a camera that jumped is
  not blended.
- **2D is shown as drawn**, menus and HUD, but for what goes with something in the world, as a name over a character. The game
  puts those with one function, whose results `widescreen.cpp` tells the renderer: a piece of 2D moves only if it is as far
  from such a place as it was. Guessing by looks alone took a letter for the same one a row below, and the items of a list
  that slides in for the ones beside them.
- **When.** The window's thread draws each picture for the moment it is shown, between two and three vblanks behind the
  console, following the speed the console really has.
- **Where.** Finding a picture's triangles in the one before is a thread's whole job: in the village it takes 13 ms on
  average and up to 22 of the 33 a picture has. On the game's own thread that left it no room, and with the computer busy
  the village ran at half its speed: at 9x and 180 fps on a 6-core PC with every core taken, a vblank there lasted 38 to
  40 ms. Now it lasts 18.5.
- **How much.** Everything is drawn again for each picture shown, so the card is timed (`gs_between_pace.h`). When a picture
  takes more than 85% of the time it has, the resolution goes down, first to no less than the window's; then half of the
  pictures go, then more resolution. It comes back a step at a time when there is room. The time it has follows the
  screen: at 180 fps on a 60 Hz one, a sixtieth of a second.

What the game draws itself is then drawn small, only for the game to read back, so the card's work is that of the pictures
shown. A picture that cannot be drawn again, because it does not start from nothing or part of it came from memory, is shown
as it came: in Dos, only at start-up.

Halfway between two pictures two apart, against the real one between them: 0.03 of the console's pixels off for half of the
vertices, and under 0.25 for 99% in most pictures, in the village and in a quest.

What is written to the GS's memory has to be counted to the exact page (`gs_pages.h`). Dos keeps small textures of its
dialogues in the last page, and the page after it is the first: the picture on the screen. Counting one page too many made
the renderer copy the screen to memory and back in every picture, at the console's resolution, from the first dialogue on.

### Widescreen

The console's picture stays 512 pixels across and is shown as wide as the window, from 4:3 up to 32:9. To keep every shape
right, two sides work together:

- **The game** (`games/mhdos/host/widescreen.cpp`): the camera's aspect grows by the same amount, so the 3D shows more to
  the sides. Names and marks over things in the world are placed for it.
- **The renderer** (`GSGpuRenderer::SetWide`): 3D reaches the GS through the VU1 and 2D does not, so the 2D is narrowed
  back, toward the middle. What covers the whole width in one piece (fades, the pictures behind menus, the start-up logos)
  is left as wide as the screen. Movies stay 4:3.

The quest HUD's parts and the village's clock stay at their own edge: the game's code writes a mark before and after each
one into the console's list of drawing packets (`LABEL` with an empty mask, which does nothing on the console). Their text is
only queued there and drawn at the end of the frame, so its position is moved when it is queued.

### Bounces

Whether a weapon bounces, and how long a hit holds, is decided by comparing the hit's strength with 0.25, 0.45 and 1, and
some hits land exactly there. The last bit then decides, and the console's is its own: it divides to the nearest value
(the rest of our arithmetic cuts off, as its FPU mostly does), and 1 times 0.2 or 0.8 gives the value just below. The
function at `0x3C49E0` follows the console in this. The cases are those Break Arts found and published for emulators
(break-arts.com/projects/mh2dos_floats); the code is ours.

### Texture packs

A pack in PCSX2's format works as it is: a folder of PNG or DDS images, each named by the texture it replaces
(`platforms/ps2/tools/texture_names.hpp` has the format). PCSX2 keeps them in `<serial>/replacements`; any folder will do.
The launcher's Texture pack section takes them (`--texture-pack <folder>`, with `--pack-mipmaps` and `--anisotropy`), and
achievements work with one.

`platforms/ps2/texture_pack.cpp` makes PCSX2's name for each texture the renderer reads from the console's memory: XXH3 of its
blocks (of its texels, when it is smaller than a block, only a part of it is used or its format leaves bits of the block to
others), XXH3 of its palette, and its registers. A texture with mip levels has two names, with them and without, since PCSX2
takes one or the other by how far it is drawn. Images are loaded off the game's thread and the game's own texture is drawn
until they are ready. Mip level files (`-mip1`) are not read: *Mipmaps* makes them.

`--dump-textures <folder>` writes every texture the game draws with, once, under those names, to make a pack from.

### Online play

Not available. Three choices would leave the game waiting forever, and show a notice instead
(`games/mhdos/host/online.cpp`):

- **City**, in the mode select, looks for servers that no longer exist.
- **Connect**, in the game menu, waits for a PSP on the console's USB port.
- **Add/Edit Connection Settings**, in the network options, starts another program of the disc's.

### On Android

The same program, settings and pictures as on a PC (`19-android.md`). What is different underneath:

- **The processor.** The generated code and the runtime work on the EE's 128-bit registers with SSE operations. On ARM they
  go through `third_party/sse2neon`, with the exact forms of minimum and maximum; the x86-64 build for the emulator uses
  SSE4.2, without AVX2. `platforms/ps2/tests/test_cpu_ops.cpp` runs every one of these operations on thousands of values
  and compares the bits with what a PC gives; CI runs it on an ARM machine as well.
- **OpenGL ES 3.0.** The renderer blends with two outputs of the shader. A GPU without `GL_EXT_blend_func_extended` draws
  those batches twice instead: the alpha first, then the color with its factor in the alpha. `PS2X_GS_ONE_OUTPUT=1` does
  the same on a PC, to compare. Android has a single window, so the console's context is made with EGL on a surface of one
  pixel.
- **The controls.** The touch controls of the PSP games, with L2, R2, L3 and R3 besides. A new copy starts with the PSP
  controls and the analog camera on: a drag on the right half of the screen turns the camera.
- **In the background** the console stops, as with the menu open, and goes on when the player comes back.

Played so far in the x86-64 emulator, from adding the disc to a quest: 60 pictures per second at 3x. How fast it goes on
real phones is not known yet.

## 4. RetroAchievements

Console 21. The hash is MD5 of the boot file's name (`SLPM_662.80`) followed by that file; the patch does not change it,
so both copies have the same one. Memory is the console's 32 MB from address 0, then the 16 KB scratchpad.

## 5. Developer build

The game's code is made from your own disc and never committed. You need your image of the Japanese release, a copy of it
with version 1.03 of the English patch, and Python 3.11 or later.

1. Build the recompiler from [PS2Recomp](https://github.com/ran-j/PS2Recomp), at the commit in
   [third_party/ps2recomp/README.md](../third_party/ps2recomp/README.md) and without changes. Its CMake downloads the
   libraries it uses.

   ```
   git clone https://github.com/ran-j/PS2Recomp
   git -C PS2Recomp checkout a25c97a4284aab547cbf6f50758238c8cf4ac827
   cmake -S PS2Recomp -B PS2Recomp/build -DCMAKE_BUILD_TYPE=Release -DPS2X_BUILD_RUNTIME=OFF \
     -DPS2X_BUILD_ANALYZER=OFF -DPS2X_BUILD_TEST=OFF -DPS2X_BUILD_STUDIO=OFF
   cmake --build PS2Recomp/build --config Release --target ps2_recomp
   ```

2. Generate the code. One program serves both copies.

   ```
   python games/mhdos/tools/prepare.py --english <patched.iso> --japanese <original.iso> --recompiler <path of ps2_recomp>
   ```

3. Configure with the options it prints (`-DMHF_GAMES=mhdos -DMHF_MHDOS_GENERATED=<folder> -DMHF_MHDOS_PROGRAM_NAME=mhdos-en`)
   and build the `mhdos` target.

What is in `games/mhdos/tools`:

| File | What it does |
|---|---|
| `prepare.py` | Runs everything below; `--reuse` skips the recompiler and keeps what it wrote the last time |
| `modules.toml` | Where each function starts, in the program and its 11 code modules. Addresses and library names only |
| `dos_disc.py` | Reads the image, and makes an ELF of each module for the recompiler |
| `merge.py` | Puts the program and the modules together; modules share addresses, and the one the game has loaded answers |
| `both_copies.py` | The 32 instructions in which the copies differ, and bounces as on the console |
| `code_prints.py` | What each function was made from, for code mods ([docs/23-mods.md](23-mods.md), section 10) |
| `vu1_programs.py`, `vu1rt.h` | The vector unit's programs as C++ |

For checks without anyone at the window: `--hidden`, `--seconds <n>`, and the `MHF_MENU_SHOT` and `MHF_WINDOW_DUMP`
variables described at the top of `player.cpp`. `PS2X_SPEED=<times>[,<vblank>]` runs the console faster, up to that vblank,
to get somewhere sooner; `PS2X_GS_STATS=1` prints what the renderer and the pictures in between are doing.
