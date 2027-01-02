# Freedom module (`games/mhf1`)

Monster Hunter Freedom (PSP, 2005/2006; Monster Hunter Portable in Japan) as a game module of its own on the PSP
platform. Status: playable; European, North American and Japanese releases, and Freedom DX on each.

## 1. Where it sits

MHForever is layered so that every Monster Hunter game on the PSP gets the same treatment without depending on another
game:

| Layer | What goes there | Freedom uses |
|---|---|---|
| PSP platform (`platforms/psp`) | Runtime, system calls, recompiler, drawing (HD text, frame interpolation, texture packs, projected shadows, widescreen picture), audio, input, ad hoc play, launcher | All of it |
| Engine family | Code two or more games of one engine share | Nothing yet (see §4) |
| Game module (`games/<game>`) | Region maps, the game program, game-specific enhancements, tests | `games/mhf1` |

A game module never includes another game module's code.

## 2. The game

| | Europe |
|---|---|
| Disc id | ULES00318, version 1.01 |
| Languages | English, French, German, Spanish, Italian |
| Executable | 1,193,776 bytes encrypted, entry `0x0889AF1C`, loaded at `0x08804000` |
| `DATA.BIN` | 704,284,672 bytes, 5,874 files |
| Code overlays | 105 in `DATA.BIN` (13 tasks and subs, 92 stages); the monsters' code is in the executable |

The disc has the layout Freedom Unite's has: one `DATA.BIN` holding the data and the code overlays, no PRX modules.

### 2.1 North America and Japan

| | North America | Japan (Monster Hunter Portable) |
|---|---|---|
| Disc id | ULUS10084, version 1.00 | ULJM05066, version 1.03 |
| Executable | 1,190,464 bytes encrypted, entry `0x0889A2E8` | 1,188,384 bytes encrypted, entry `0x08899C2C` |
| Program | `mhf1-us` | `mhf1-jp` |

Their maps (`regions/ULUS10084`, `regions/ULJM05066`) were found by matching the European one: each address's
instructions, jump targets and address immediates masked, occur once, and `mh_main` is each ELF's entry. Coverage is the
European release's (95.0 % of the executable, 82.8 % of the overlays). Measured headless: both reach the title and the
North American one character creation. The Japanese release confirms with Circle, as Japanese games do.

## 3. Developer pipeline

1. Prepare the executable from your own disc image (the launcher's installer, or the developer's decrypter).
2. `python games/mhf1/tools/prepare.py --iso <image.iso> --exe <prepared executable> --tools <build dir>` extracts the
   overlays and recompiles everything to `user_data/generated/mhf1/<region>/` (git-ignored).
3. Configure a build with `-DMHF_GAMES=mhf1 -DMHF_MHF1_GENERATED=<that folder>` and build the `mhf1` target.
4. `mhf1 --iso <image.iso> --exe <prepared executable> --window`.

Measured on the European release: the recompiler covers 95.0 % of the executable's code and 82.8 % of the overlays'.

## 3.1 Freedom DX

A European image patched with Freedom DX v1.8.6 (SilverJolteon's patch, an xdelta) is its own copy, `ULES00318-FDX`
(program `mhf1-fdx`, `regions/ULES00318-FDX`). The image keeps the European disc id and adds no file, so the launcher
tells it by its executable: Freedom DX ships it plain (1193440 bytes), the release encrypted (1193776); the region's
marker is the executable, and identify() also checks its size. Freedom DX patches the executable in place (22 places,
its own code at 0x088C2140..0x088C338C) and leaves the mapped addresses unchanged, so the symbols are the release's.
Its hand-written code uses `addi`, which the decoder now runs as `addiu` (the overflow trap is not modelled). Coverage:
95.0 % of the executable, 82.8 % of the overlays.

Freedom DX's North American and Japanese patches (the Japanese one in its original Japanese or translated to English)
are copies of their own too: `ULUS10084-FDX` (`mhf1-fdx-us`), `ULJM05066-FDX` (`mhf1-fdx-jp`) and `ULJM05066-FDX-EN`
(`mhf1-fdx-en`). They leave the mapped addresses unchanged as well, so their maps are their release's. Both Japanese
patches make executables of the same size, so identify() also compares the executable's SHA-1.

The game reads its options and event quests from `PSP/SAVEDATA/FDXDAT` (CONFIG.BIN, EVENT.BIN), which comes with the
player's download, not on the disc: Game settings > Freedom DX copies the folder the player chooses into the copy's
saves. Its saves are the European release's (`ULES00318...` folders), which the save import looks for. Measured: the
title (Freedom DX v1.8.6), a save loaded and the village, at 30 fps.

Most of those options take effect by Freedom DX's code storing into the game's code at run time (`source/<release>/
Init.asm`, `main.asm`, `DosBonuses.asm`, `EventLoader.asm`): at every start, the field of view (five instructions), the
starting camera height, the supply box delay, the minimap and the Dos bonuses' hook in the executable; at each quest,
hold to gather, Lao-Shan Lung's early kill and the Sword and Shield change in `game_task.ovl`; and the event quests' page
count and offline treasure quests in `lobby_task.ovl`. Recompiled code never reads those words again, so until 0.12.1
only the options kept in data (true raw, the drink buff, the Felyne skills) worked (issue #121). Each Freedom DX map
lists the words in `[guards]` (docs/04-recompiler.md section 6): a function holding one runs in the interpreter once
the word has changed. Measured with the field of view and camera changed: the camera's two functions switch to the
interpreter at the title, in all four copies.

## 3.2 Online play

The program takes the launcher's online options (`--adhoc-server`, `--adhoc-nick`, `--adhoc-mac`, `--adhoc-room`,
`--friends-file`, `--friend-actions-file`), as Freedom Unite's does. Its network code is Freedom Unite's earlier version and
uses the same calls, which the platform serves; only the hall prefix (`MHPSP0`) is Freedom's own. What was measured is in
`08-multiplayer.md` §1.4 and §6.

## 3.3 The analog and mouse cameras

`--analog-camera` and `--mouse-camera` (`games/shared/analog_camera.cpp`), as in Freedom Unite (`06-mhfu-module.md` §9) and at
every release's addresses. Two things differ in Freedom's d-pad code: the turn test has the buttons in v0, and nothing says
at the end of the button copy whether the camera took the whole pad, so a fifth call patch (`mh_camera_takes_pad`) is where
it does. In some of the hunter's moves the game keeps Left and Right from the camera; the stick and the mouse then do not
turn it either. Freedom DX rewrites a word of the camera's function (its field of view option), so there it runs in the
interpreter, which runs call patches too; the curve takes the field of view the game sets.

The mouse and the analog stick aim through a bowgun's scope as in Freedom Unite (since 2026-12-26; Freedom has no bows): the hunter's facing is at
+0x224 in the Player (copy at +0x350), the aim's height at +0x66C and its state, not 0 while the scope is up, at +0x544.
Measured on EU with a light bowgun.

### Widescreen

`--widescreen` (Game settings > Video, and the in-game menu while playing), as in Freedom Unite (`06-mhfu-module.md` §9). The
camera keeps its aspect at +8 and the copy its projection was built with at +16. Two functions store 480:272 there, at the
same two addresses in every release and every Freedom DX: 0x088161E8 (camera in s0) and 0x088162FC (camera in a0). The call
patches `mh_camera_aspect_made` and `mh_camera_aspect_reset` put the window's shape in v0 right before each store, and
`games/shared/widescreen.hpp` keeps it when the window changes. Measured on EU and its Freedom DX, in the village and a
quest at 21:9, and in the village at 32:9: nobody goes missing at the sides. Far away and high in the picture they did
(reported 2026-12-30 at 21:9): the game draws a character only inside four planes it makes at 0x08818538 (camera + 0xBB0),
the top one from the sides divided by the shape. The call patch `mh_camera_aspect_culling` (0x088186D4, camera in s0) moves
out the planes that fall inside the picture; the same function also has them wrong with another field of view, as Freedom
DX's options set, so the patch is not tied to the widescreen setting. The house has nothing built past about 21:9,
so black shows there at 32:9.

Freedom DX draws the quest HUD's clock two pixels higher than the releases do, which the renderer has to know to find the
HUD (`hud_is_clock`): it goes to the window's edges and takes the HUD size there too.

## 3.4 The enhancements shared with Freedom Unite

Since 2026-12-26, in every release and Freedom DX (`06-mhfu-module.md` §9 describes what each one does); in the launcher and,
except Skip intro, in the in-game menu. The code is in `games/shared`, with Freedom's offsets in `games/mhf1/host/main.cpp`:

- **Skip intro** and **Fast transitions**: Freedom Unite's records and frame clock.
- **Hold to gather**: the item pouch is in the Player, and the hunter's state is elsewhere in it. The farm has its own lists
  (`kFreedomFarm`): its kinds of spot are numbered two lower, and some open in another way (`FarmList::Open`).
- **Sharpness gauge**: seven weapon classes and six colours, without purple.
- **Give any item** (`--give-any-item`, `games/shared/give_any_item.hpp`): the same two comparisons as in Freedom Unite
  (`06-mhfu-module.md` §9), at each release's own addresses.
- **Fast supply box**: the cooldown is at +0x53E in the Player. Four items in 1.1 s, where one took a second.

The European release was played with them, the farm and quests included. The other editions have the addresses found by
matching its code; Freedom DX was started in all four with everything on, up to the village.

## 4. Freedom and Freedom Unite

Freedom runs an earlier version of Freedom Unite's engine: 39 % of its functions are the same, instruction for
instruction (addresses aside), and `DATA.BIN` uses the same cipher, so Freedom Unite's overlay extractor reads it
unchanged. The addresses in `regions/ULES00318/symbols.toml` were found by matching Freedom Unite's mapped code.

Freedom runs now (0.11.0 onwards), so what both games share can move into an engine-family library, with Freedom Unite
behaving exactly as before; that has not been done yet. Until then `prepare.py` calls the build's `mhfu_extract_overlays`
and the game program repeats the few lines of overlay and draw-wait handling it needs.
