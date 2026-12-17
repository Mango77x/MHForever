# Portable 3rd module (`games/mhp3`)

Monster Hunter Portable 3rd (PSP, 2010; released in Japan and Asia only) as a game module of its own on the PSP
platform, laid out as Freedom 2's (`18-mhf2-module.md`). Status: playable.

## 1. The game

| | Japan and Asia | With the English patch |
|---|---|---|
| Disc id | ULJM05800, version 1.02 | the same |
| Copy's id in the launcher | `ULJM05800` | `ULJM05800-EN` |
| Executable | 2,247,664 bytes encrypted, entry `0x088214C8` | the same file |
| `DATA.BIN` | 1,092,495,360 bytes, 5,955 files | the same size and index, 399 files with other data |
| Code overlays | 355 in `DATA.BIN` | the same |
| Program | `mhp3-jp` | `mhp3-jp` |

The disc has Freedom Unite's layout: one `DATA.BIN` holding the data and the code overlays, no PRX modules, and the
same cipher, so Freedom Unite's overlay extractor reads it unchanged.

Most players outside Japan play the English fan translation, which they patch into their own image; MHForever never
patches anything. The two images have the same executable, the same overlays and the same file list, and differ only in
text and pictures inside `DATA.BIN` (and the cover picture), so one program plays both.

## 2. Telling the two copies apart

The launcher knows the translated copy by the release's own text not being there: its region map
(`regions/ULJM05800-EN/region.toml`) gives the first 2,048 bytes of a text file inside `DATA.BIN` as the Japanese
release stores it (`[release_bytes]`: offset, size and SHA-1), and an image with other bytes there is the translated
copy. No version of the patch is listed by its own hash, so a newer one is taken the same way.

`program_id` in that map makes the copy run the Japanese release's program, and `saves_disc_id` makes both copies share
one saves folder, as they do on a PSP. Each copy keeps its own settings.

## 3. Overlays

Portable 3rd loads its overlays at fixed addresses like the other games, but they overlap without sharing a start: the
hall's overlay reaches into the memory where a quest's monsters go. The runtime therefore keeps every loaded overlay
and drops those whose code overlaps the one just loaded (`Runtime::activate_overlay`).

## 4. Developer pipeline

1. Prepare the executable from your own disc image (the launcher's installer, or the developer's decrypter).
2. `python games/mhp3/tools/prepare.py --iso <image.iso> --exe <prepared executable> --tools <build dir>` extracts the
   overlays and recompiles everything to `user_data/generated/mhp3/ULJM05800/` (git-ignored).
3. Configure a build with `-DMHF_GAMES=mhp3 -DMHF_MHP3_GENERATED=<that folder>` and build the `mhp3` target.
4. `mhp3-jp --iso <image.iso> --exe <prepared executable> --window`, with either image.

Code the recompiler did not find runs in the interpreter, which names each function the first time
(`[interp] interpreting ...`): a handful in the village and in a quest, with no cost that can be measured.

## 5. What the game needed from the platform

- **Recompiler** (`04-recompiler.md`): the game calls virtual functions with a jump at the end of a function, and keeps
  tables of functions that look like a switch's jump table; taking them for jumps inside the function made functions of
  hundreds of thousands of lines.
- **System library**: mutexes, memory blocks, more of ATRAC, MPEG, the network and the power library, and scePauth: the
  game reads 294,912 protected bytes from its disc at boot and has the system open them, with a key it passes; without
  it the game stops there.
- **Interpreter**: code interpreted halfway through a function goes on from there (`resume.hpp`).
- **Drawing**: the villages draw one texture with several palettes many times in a picture. The OpenGL backend keeps a
  copy of a texture for each of its palettes (up to 16) instead of decoding it again at every change.

## 6. Measured (2026-12-10 and 11)

On Windows, in a window, with both images:

- Original: the boot, a new game, the village, the gathering hall and its bath, a quest accepted, left and saved.
- English patch: the same save loads (English everywhere); a whole quest of the village (10 mushrooms delivered, put in
  the pouch by a test build) with its rewards and the save after it; fighting small monsters.
- 30 fps, the game's own rate, and with interpolation to 180 fps about 175 pictures a second in the village and 174 to
  180 in a quest (Ryzen 5 5500, RTX 4060), still at full speed; widescreen at 21:9 has no cost.

On Linux (WSL), both images load the save and walk through the village, and the tests pass. On Android (the x86_64
emulator), the English image is added in the app, loads the save and plays in the village and in a quest at 28 to 30 fps;
leaving the app and coming back keeps the game. Not tried yet: a real phone and large monsters.
Online play: `08-multiplayer.md` §1.6.
