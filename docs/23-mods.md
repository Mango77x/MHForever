# Mods

Players can add mods to the PSP games: Freedom, Freedom 2, Freedom Unite and Portable 3rd, in every edition. Game settings →
**Mods** takes them, for each copy of a game. The disc image is never changed.

## 1. What works

| Kind | State |
|---|---|
| Files of the game (models, textures, sounds, text) | Works |
| Weapons and armor the player chooses the place of | Works in Freedom Unite and Portable 3rd |
| Code (`Type="Code"`, `Type="Patch"`) | Works in Portable 3rd, its HD Ver. and the Japanese Portable 2nd G, the releases it is written for. In the others a mod with files and code uses only its files |
| A mod's own settings (`settings.lua`) | Not read: they are a program for the PSP. The mod works as its author left it |
| Custom weapon animations | Ignored. The weapon works without them |
| PSP plugins (`.prx`) | Not supported |

An HD texture pack is not a mod: it has its own section, and achievements work with it.

## 2. How a mod is read

`launcher/native/mods.hpp`. A mod is a folder with a `mod.ini`, the format of
[P3rd ML Mod Manager](https://github.com/Kurogami2134/p3rdml_modman), or files named by their number in `DATA.BIN`
(hexadecimal in Portable 3rd, `14F3`; decimal in the others). Freedom's mods in `NATIVEPSP/<disc id>/<number>` use the folder
of the copy's release.

- **Archives**: `.zip` and `.rar` are read (`launcher/native/archive.hpp`; `.rar` with dmc_unrar). A `.7z`, one with a password
  or one in several parts has to be extracted first, then *Add a folder*.
- An archive or folder may hold several mods. Each becomes a folder in `<data>/mods/<DISC_ID>/`. One of the same name is
  replaced and keeps its place, its switch and its choice.
- Paths that leave the mod's folder are refused, and so is an archive with a damaged file.

### File numbers

The same file has another number in some releases. Mods are written for one of them:

| Release | Mods written for | Difference |
|---|---|---|
| Portable 3rd HD Ver. | the original | equipment +23, Felyne equipment +88; other files need `TargetHD` |
| Freedom Unite EU and US | Portable 2nd G | +0, +8, +16, +20, +36 or +52 by range; files outside the ranges are refused |
| Freedom Unite JP, FUComplete | Portable 2nd G | none |
| Freedom, Freedom 2 | that release | none |

`assets/mods/equipment.txt` has the name and files of each weapon and armor piece.

## 3. How the game reads them

`platforms/psp/tools/modded_archive.hpp`. The launcher writes the list of replaced files (`<number>=<path>`) and gives it to the
game program as `--mods <list>`. The runtime answers the game's reads of `DATA.BIN` with the disc's bytes, except where a
replaced file is:

- A file that fits in the blocks of the original stays in its place, and the header gives its new size.
- A longer one goes after the end of the disc, and the header points there. A file without a size of its own in the header
  ends where the next one starts, so its neighbours go with it.
- Files are scrambled as the game expects them. The few that the archive stores plain stay plain.
- A code overlay is only replaced by another version of itself (the same id and address), and then its changed functions run as
  section 4 says.
- An installed copy of the game data (the games' *data install*) is hidden while a mod is on: it has the original files.

A model much larger than the game's own can end the game, which sets aside a fixed amount of memory. The launcher says so when
a piece is larger than every one of its kind.

## 4. Changes to the game's code

The game program is compiled ahead of time, so a changed instruction in memory would do nothing by itself.
`platforms/psp/runtime/src/code_mods.hpp` makes it count:

- Every recompiled function asks on entry whether mods changed it. Without code mods the question is one test of a pointer.
- A changed function runs in the interpreter, from the game's memory. What it calls runs compiled again.
- A function is changed when a patch or a hook falls on its instructions, also on those it shares with another function
  (`Program::reach`, written by the recompiler), and when a mod writes over them while the game runs.
- A mod's own code goes to memory the game does not use, and also runs in the interpreter.
- Changes to an overlay are applied each time the game loads it.

`platforms/psp/tools/code_mod.hpp` reads the format: patches, the mod's code, hooks to it, and code to run once at the start.
The list for the game program has a line for each file: `code=<path>` for the executable, `patch <number>=<path>` for the
overlay in that file of `DATA.BIN`. Mods of a lower `Priority` go first.

A mod that reads a second analog stick, as emulators give one to the game, gets the controller's right stick.

A mod that keeps data in its loader's folder (`ms0:/P3RDML`, `ms0:/P3RDHDML`) finds it next to the game's saves.

## 5. Order and conflicts

The list's order decides: when two mods replace the same file, the higher one is used and the launcher names it in the other.

## 6. Achievements

RetroAchievements is for the game as it is. While a mod is on, the launcher does not sign the game in and the game program does
not start achievements. Home says that they are paused. They come back when every mod is off.

## 7. Without the window

    MHForever-cli --mods [--disc <id>]                         the copy's mods
    MHForever-cli --mods add <file or folder>
    MHForever-cli --mods on|off|up|down|remove <mod>
    MHForever-cli --mods replace <mod> <name>                  what an equipment mod replaces

## 8. Tests

`psp_modded_archive` (the archive with replaced files), `psp_code_mods` (changes to code), `launcher_mods` (reading and importing) and the launcher's own test
(order, settings, launch and achievements) use made-up files.
