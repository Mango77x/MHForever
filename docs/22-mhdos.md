# Dos module (`games/mhdos`) and the PlayStation 2 platform

Monster Hunter 2, known as Dos (PlayStation 2, 2006; released in Japan only), as a game module on a platform of its own
(`platforms/ps2`). Status: in development.

## 1. The game

| | Japan | With the English patch |
|---|---|---|
| Disc id | SLPM-66280, version 1.04 | the same |
| Copy's id in the launcher | `SLPM-66280` | `SLPM-66280-EN` |
| Program on the disc | `SLPM_662.80`, 822,368 bytes, entry `0x00100008` | the same file |
| `DATA.BIN` | text, pictures and the code overlays | other data in the same places |
| Program | to be made | `mhdos-en` |

The launcher tells a PS2 disc by the `BOOT2` line of its `SYSTEM.CNF`, and the translated copy as it does Portable 3rd's
(`20-mhp3-module.md` section 2): the first bytes the translation changes in `DATA.BIN` are not the release's. MHForever
never patches anything; players patch their own image. Both copies use one memory card.

## 2. The platform

`third_party/ps2recomp` is PS2Recomp's runtime (GPL-3.0) with the changes its `README.md` lists. It knows nothing of the
window: `platforms/ps2` gives it one.

- **`player.cpp`**: the program's options and its main loop: the controller, the sound (an SDL stream that asks the SPU2
  for samples as the device plays), the menu, RetroAchievements and the file that tells the launcher what changed.
- **`screen.cpp`**: two OpenGL 3.3 contexts that share their objects. The console draws on its own thread with one; the
  window shows its newest picture with the other, 4:3 or as wide as the window with Widescreen on.
- **`play_menu.cpp`**: the in-game menu. Its rows are this platform's; how it moves, looks and captures bindings is
  `core/host/game_menu`, shared with the 3DS runtime.

The game runs from the player's image, without extracting it. The memory card is `<saves>/SLPM-66280/mc0.ps2`. Opening
the menu pauses the console. The runtime needs a processor with AVX2.

## 3. Settings

The launcher's own settings, under the same names as the other games': internal resolution, texture filtering,
fullscreen, widescreen (on unless the player turns it off), volume, the bindings, the analog camera and its two speeds. Dos adds one:

- **PSP controls** (`pspControls`, `--psp-controls`): attacks on Triangle and Circle instead of the right stick, which
  turns the camera, as in the PSP games. The analog camera needs it.

All of them can be changed in the game's menu too, and the launcher keeps what was changed there.

The hooks behind them are in `games/mhdos/host/controls.cpp`. They are always installed and call the game's own functions
when the settings are off.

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

### Online play

Not available. Three choices would leave the game waiting forever, and show a notice instead
(`games/mhdos/host/online.cpp`):

- **City**, in the mode select, looks for servers that no longer exist.
- **Connect**, in the game menu, waits for a PSP on the console's USB port.
- **Add/Edit Connection Settings**, in the network options, starts another program of the disc's.

## 4. RetroAchievements

Console 21. The hash is MD5 of the boot file's name (`SLPM_662.80`) followed by that file; the patch does not change it,
so both copies have the same one. Memory is the console's 32 MB from address 0, then the 16 KB scratchpad.

## 5. Developer build

Configure with `-DMHF_GAMES=mhdos -DMHF_MHDOS_GENERATED=<folder with PS2Recomp's output>
-DMHF_MHDOS_PROGRAM_NAME=mhdos-en` and build the `mhdos` target. The generated code is made from your own disc and never
committed.

For checks without anyone at the window: `--hidden`, `--seconds <n>`, and the `MHF_MENU_SHOT` and `MHF_WINDOW_DUMP`
variables described at the top of `player.cpp`.
