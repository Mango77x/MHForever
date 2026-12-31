# Mods

Players can add mods to the PSP games (Freedom, Freedom 2, Freedom Unite and Portable 3rd, in every edition), to the 3DS
games (3 Ultimate, 4 Ultimate and 4G) and to the PS2 one (Dos). Game settings → **Mods** takes them, for each copy of a game. The game's image is never changed.

Sections 1 to 4 are the PSP games'; section 9 is the 3DS games' and section 10 the PS2 ones'. The rest is the same for both.

## 1. What works

| Kind | State |
|---|---|
| Files of the game (models, textures, sounds, text) | Works |
| Weapons and armor the player chooses the place of | Works in Freedom Unite and Portable 3rd |
| Code (`Type="Code"`, `Type="Patch"`) | Works in every PSP game, in the release it is written for: Portable 3rd, its HD Ver. and the Japanese Portable 2nd G, or the one the mod names (section 4). In the others a mod with files and code uses only its files |
| Options (`[Settings]` in `mod.ini`) | Works for mods that change the code: in the launcher, next to each mod, and in the in-game menu. See *Options* in section 4 |
| Settings as a program for the PSP (`settings.lua`) | Not read. The mod works as its author left it |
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
  replaced and keeps its place, its switch, its choice and its options.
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

### The release it is for

Code has addresses, so it only fits one release. `Version` in `[MOD INFO]` says which: `EU`, `US` or `JP`, or a disc id
(`ULES00851`), several apart by `;`. Without it, code is used in the Japanese Portable 2nd G only, as the format has it.
In Portable 3rd `Version` is `HD` or `BOTH`, or missing for the original. Freedom DX and the other patched copies only take
their whole id (`ULES00318-FDX`). `Target` is still Portable 2nd G's number for the overlay in Freedom Unite (*File numbers*).

```ini
[MOD INFO]
Name="My mod"
Type="Patch"
Version="US"
Files="patch.bin"
Target="51"
```

A mod that reads a second analog stick, as emulators give one to the game, gets the controller's right stick.

A mod that keeps data in its loader's folder (`ms0:/P3RDML`, `ms0:/P3RDHDML`) finds it next to the game's saves.

What we give the game (a mod's code and options, and our own tables) goes to memory of the system's part, below
`0x08400000`. The 4 MB above it are the ones a game can borrow with `sceKernelVolatileMemLock`, and are kept for that.

### Options

A mod that changes the code can let the player choose values, without the player touching its files. The idea and the marker
are Rhubarb's. The options are in `mod.ini`, and show in the launcher (Game settings → Mods → *Options*) and in the
in-game menu (*Mods*):

```ini
[Settings]
Items="enabled;speed;side"

[Setting enabled]
Type="Switch"
Label="Turn with the camera"
Default="1"

[Setting speed]
Type="Number"
Label="Turn speed"
Detail="How fast the hunter turns."
Format="F32"
Min="0.05"
Max="0.8"
Step="0.05"
Default="0.25"
ShownWith="enabled"

[Setting side]
Type="Choice"
Options="Left;Right"
```

| Key | Meaning |
|---|---|
| `Items` | The options, in the order the mod reads them: up to 32, of letters, digits, `_` and `-` |
| `Type` | `Switch` (0 or 1), `Number`, or `Choice` (the place in `Options`, from 0) |
| `Label`, `Detail` | What the player reads: 40 and 160 letters. Without a label, the option's name |
| `Default` | The author's value; without it `Min`, or 0 |
| `Min`, `Max`, `Step` | Of a `Number`. `Step` is 1 without it |
| `Format` | Of a `Number`: `S32` (a whole number, also without the key) or `F32` (a float, with up to 4 decimals) |
| `Unit` | Shown after a `Number` |
| `Options` | Of a `Choice`: 2 to 16 |
| `ShownWith` | A `Switch` before this one: this one shows only while it is on |
| `Live` | `0`: the mod reads it only at the start, so a change while playing waits for the next one |

The mod's code finds the values through a marker in one of its own blocks (types 1 and 3), on a multiple of 4 bytes from the
block's start:

```asm
.ascii "MHFOPT01"
.word 0   ; becomes the address of the first value; still 0 when the options cannot be used
.word 0   ; becomes how many values there are
```

Each value is 4 bytes, in the order of `Items`. The word before the first one goes up by one at each change, so a mod can do
its work only when it has to. A change in the in-game menu is written at once, while the game's own code is not running.

A mistake in an option, or code without the marker, leaves out that mod's options and the launcher says why. The mod still
works, with its author's values, which its code should have for a marker that is still 0.

`platforms/psp/tools/mod_options.hpp` reads all of this. The launcher keeps only what the player changed, and gives the game
program the options with their values, in the list, before the mod's files: `options=<mod>` with its name, a line `option=` for
each, and `options=` after the files. What changes in the game comes back as `mod-option.<name>=<value>` with the mod's name.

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
    MHForever-cli --mods set <mod> <option> <value>            one of its options (`--mods` lists them)
    MHForever-cli --mods defaults <mod>                        its author's values again

## 8. Tests

`psp_modded_archive` (the archive with replaced files), `psp_code_mods` (changes to code, and options), `ctr_image` (the 3DS games' files,
executables and patches), `ctr_runtime` (the interpreter, over random instructions), `ps2_modded_disc` (a disc with replaced files), `ps2_pnach` (patches), `ps2_changed_code` (what runs from memory), `launcher_mods` (reading and importing)
and the launcher's own test (order, settings, launch and achievements) use made-up files.

## 9. The 3DS games

Nothing here knows any game: a new 3DS game has mods from its first day.

### What works

A mod is what its author publishes for the console or for an emulator: a folder with any of these parts, by itself, in
`luma/titles/<title id>/`, in `load/mods/<title id>/` or in an archive, and the parts of the executable also in `exefs/`.

| Part | What it does |
|---|---|
| `romfs/` | Files that take the place of the game's own, by their path, or join them |
| `code.ips`, `code.bps` | A patch to the game's executable (IPS32 too) |
| `code.bin`, with `exheader.bin` when its size is another | A whole executable |

Plugins for the console (`.3gx`) are not supported. A texture pack is not a mod and has its own section.

A `mod.ini` is optional: without one, the mod is called as its folder or its archive. A mod in a folder of another title id, or
whose `exheader.bin` is of another title, is refused: a game's release in another region is another title.

### How it reaches the game

`platforms/3ds/tools/title_mods.hpp`, for the launcher and the runtime. The launcher gives the game program `--mods <list>`,
a line for each part (`romfs=`, `code=`, `exheader=`, `patch=`); a later one goes over the earlier ones.

- **Files**: `romfs_layer.hpp` works out the file system the game would have with the mods in it. The game reads the image's
  bytes and the mods' files where each belongs. The files of the game's update are replaced too, and none is added to them.
- **Executable**: one whole executable at most, that of the mod on top, and every IPS patch. An IPS patch is written for the
  game's own executable: over a mod's one, its changes go to the same place of the same segment.
- **Which version**: an executable or a patch is for the game with its update or without it. The launcher compares it with the
  copy, says so when it is the other one, and looks again when the update is added or removed.

### Changed code

The recompiled code knows the bytes each function was made from (`CodeLibrary`). A function whose bytes are others runs in the
interpreter, and so does code that is new; everything else runs compiled. A mod for another version of the game would change
nearly all of it, so the game does not start when more than a quarter of its functions are others.

A large mod runs hundreds of thousands of its instructions for each picture, so `Interpreter::run` keeps what it worked out of
each one, with the instruction it was, and works it out again when the memory has another one there.

## 10. The PS2 games

### What works

A mod replaces files of the disc, changes the game's code, or both. A file goes by its path there and, inside an archive, by its number, the way the tools that
take these discs apart name them:

```
My mod/
  mod.ini                    optional: the mod's name, author and description
  disc/README.TXT            a file of the disc
  disc/DATA.BIN/0/123.bin    file 123 of the archive that is file 0 of DATA.BIN (any extension)
  disc/DATA.BIN/0/6586/12    file 12 of the archive that is file 6586 of that one
  patches/anything.pnach     changes to the game's code and data in memory
```

Files named only by their number (`123.bin`) are taken as those of the archive with most of the game's files, `DATA.BIN/0` in
Dos. A file may have any size.

The game's program and its code modules are files too (`SLPM_662.80` and `DATA.BIN/1/<number>` in Dos), so a mod may bring its
own version of them, made with any tool.

`.pnach` is the format of PCSX2, which most changes to the console's games are published in
([its documentation](https://pcsx2.net/docs/advanced/writing-patches)). Everything it says for the EE works: `patch=` with every
type and every `extended` code, and `dpatch=`. A `.pnach` added by itself becomes a mod for each of its groups
(`[Group\Name]`), to turn on one by one. When its name has the CRC of another program (`SLPM-66280_<CRC>.pnach`) it is refused.
Lines for the IOP and PCSX2's own settings (`gsaspectratio=`) are left out.

### How it reaches the game

`platforms/ps2/tools/modded_disc.hpp`, for the launcher and the runtime. The launcher gives the game program `--mods <list>`,
a line for each file (`file <path on the disc>=<the mod's file>`), and the runtime answers reads of the disc as if it had been
made again with them:

- **Archives** (AFS, by CRI) are laid out again in order: the game's library keeps only the files' sizes and adds them up to
  find each one, so a file of another size moves all that follow.
- **Files of the disc itself** stay in their place, or go after the disc's end when they no longer fit.
- The mods' files are opened when the game reads them, not at the start: with an antivirus, opening thousands takes minutes.

Patches are lines of the same list (`patch=<file>`). `platforms/ps2/tools/pnach.hpp` reads them; those of the mod on top are
applied last.

### Changed code

`platforms/ps2/changed_code.hpp`. The game's program has a print of the instructions each recompiled function was made from, in
the Japanese copy and in the translated one. With a mod on, each function is compared the first time it is called after its
module is loaded, and again when a patch writes on it:

- One that is the same runs recompiled, at full speed.
- One that is not runs from the console's memory, in an interpreter (`interpreter.hpp`), and so does code where the game had
  none. What they call runs recompiled again. It makes no difference who changed it: a patch, a module or the program itself.
- The functions of ours that stand in front of the game's (widescreen, controls) stay there, and call the changed ones.
- The console's own libraries for its disc, sound, controllers and threads are the runtime's, and a mod cannot change them.

`MHF_FROM_MEMORY=<first>-<last>` runs that part of the game's code in the interpreter, to compare the two.
