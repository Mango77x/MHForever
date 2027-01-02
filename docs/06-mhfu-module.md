# 06 — Freedom Unite (PSP) module

## 1. The game

- Expansion of Freedom 2. Released in Japan as **Portable 2nd G** on 2008-03-27; North America 2009-06-23; Europe 2009-06-26
  (Australia 2009-06-25).
- Local ad-hoc multiplayer for up to **4 players**. In 2009 Sony offered "adhocParty" (tunneling through a PS3) and FU was one of
  the first supported games.
- Western extras mentioned by the press: save transfer from Freedom 2 and sharing Felynes ("felyne casting"). `[VERIFY]`

## 2. Target regions

| Region | Disc ID | Title | Status |
|---|---|---|---|
| Europe | **ULES01213** | Freedom Unite | Main development (reference copy, v1.01) |
| North America | **ULUS10391** | Freedom Unite | Playable (v1.01): its own symbol map, overlay map and program (`mhfu-us`) |
| Japan | **ULJM05500** | Portable 2nd G | Playable (v1.01): its own symbol map, overlay map and program (`mhfu-jp`) |
| Japan + FUComplete | ULJM05500 (catalog id **ULJM05500-FUC**) | Portable 2nd G patched with FUComplete v1.4.0 | Playable: its own maps and program (`mhfu-fuc`), see §2.1 |
| Others | PSN, "PSP Essentials"/"The Best", Korea/Asia | — | `[VERIFY]` whether variants with other hashes exist |

Known hashes for 2nd G JP (from FUCTool): UMD MD5 `1f76ee9ccbd6d39158f06e6e5354a5bd`, PSN MD5 `cc39d070b2d2c44c9ac8187e00b75dc4`.

### 2.1 FUComplete (2026-11-08)

FUComplete is a fan patch for the Japanese release (English translation, built-in events and DLC, options such as true
raw display or a wider field of view). The player patches their own Japanese image with FUComplete's own tool; MHForever
never patches anything and never links patched images. How it fits:

- **Identification**: the patched image keeps the disc id ULJM05500. The launcher tells it apart by FUComplete's files
  (`marker_file = "/FUC/PRELOAD.BIN"` in `regions/ULJM05500-FUC/region.toml`) and checks its executable, which FUComplete
  ships plain (no decryption). The image itself varies with the Japanese edition and the patcher's options, so it has no
  accepted dump hashes.
- **Code**: FUComplete's executable keeps the Japanese layout (every function and data address of the Japanese map is
  unchanged), and its DATA.BIN is stored unscrambled (`mhfu_extract_overlays` reads both kinds). Its options are applied
  at run time by PRELOAD.BIN and MODLOAD.BIN, which rewrite instructions of the executable and the overlays. The words
  they write are listed in the map's `[guards]` table, so the functions that hold them run in the interpreter when an
  option changed them (`04` §6).
- **Options**: FUComplete reads `PSP/SAVEDATA/FUCDAT/CONFIG.BIN` at every start. The launcher writes it from the copy's
  Game settings (`launcher/native/fuc_config.cpp`); the true raw display follows "Show true weapon values", and the
  minimap size is not offered (MHForever's HUD size scales the whole quest HUD instead).
- **Credit**: FUComplete publishes no licence. MHForever ships none of its files (they come from the player's own patched
  image) and credits its team in the README's special thanks.
- Not checked yet: online play with FUComplete players, texture packs, the save region options other than North America.

**Evidence that per-region maps are required**: public CWCheat codes use different addresses per region (e.g. the same
"auto clear quest" cheat writes `0x01206628` on US and `0x012064E8` on EU). The binaries differ, so each region has its own
`symbols.toml`.

## 3. Verified facts of the reference EU dump (2026-10-16)

ISO:
- 886,702,080 bytes · SHA-1 `631e3d1651550617ed4b83351d874e6c06bd56b0` · MD5 `0449187d420ce68db2bf4d2886d3aa99`
  (not found by a web search; cross-check with Redump `[VERIFY]`).
- `PARAM.SFO`: `DISC_ID=ULES01213`, `DISC_VERSION=1.01`, `CATEGORY=UG` (UMD game), `PSP_SYSTEM_VER=5.03`, `REGION=32768`,
  `PARENTAL_LEVEL=5`.
- `EBOOT.BIN`: 1,910,384 bytes, `~PSP` header (encrypted) · SHA-1 `e7ad91caa8afe7840c61a39c90d491e3779c35c7`.
- `BOOT.BIN`: 1,910,044 bytes, **all zeros**.

Decrypted (prepared) executable. Players get it from the installer (`07-launcher-ux.md` §3b), which reads the encrypted
`EBOOT.BIN` above, checks its SHA-1 and writes the result to the per-user data folder; developers may also keep one in
`user_data/exe/`. Both are checked against these identification values:
- SHA-1 `04b60ee797bd628faa0525ebd52186fa05967963`, 1,910,384 bytes.
- ELF `EXEC`, MIPS, entry point `0x08906934`, **no relocations** (fixed-address executable).
- `.text` at `0x08804000`, size `0x109E38` (~1.04 MB, 272,270 instruction words). `.data` ~770 KB. Import stubs in `.sceStub.text`.
- Module name inside the ELF: `MonsterHunterPortable2ndG` — the EU build keeps the Japanese module name, so the codebases are
  very close (good for mhp2g-decomp's names and for cross-region symbol mapping).
- PSPRecomp analyzer: **4,028 functions**, **1,738 indirect call sites**, **272 imports in 34 libraries** (`05-runtime-hle.md` §1).
- `mhp2g-decomp` uses VRAM `0x08804000` for 2nd G's EBOOT as well, and Metrowerks (`mwccgap`) as the compiler — FU was most likely
  built with Metrowerks CodeWarrior for PSP, useful for recognizing compiler idioms.

## 4. Disc layout and code layout

- `PSP_GAME/PARAM.SFO` → `DISC_ID` identifies the region.
- `PSP_GAME/SYSDIR/EBOOT.BIN` (encrypted) and `BOOT.BIN` (zeros).
- `PSP_GAME/SYSDIR/UPDATE/` → Sony firmware updater (`EBOOT.BIN`, `DATA.BIN`, `PARAM.SFO`). **Ignored.**
- `PSP_GAME/ICON0.PNG`, `ICON1.PMF`, `PIC0.PNG`, `PIC1.PNG`, `SND0.AT3` → XMB artwork.
- `UMD_DATA.BIN` (48 bytes) at the root.
- `PSP_GAME/USRDIR/DATA.BIN` (772,732,928 bytes) → the **only** game data file: models (`.pac`), textures (`.tmh`), quests, text
  tables… **and the overlays**. No `.prx` modules on the disc.
- **298 code overlays** (12 task, 2 sub, 17 monster, 267 stage) stored in `DATA.BIN` and loaded at runtime into four contiguous
  regions. They contain ~81 % of the game's code. Extracted and validated on 2026-10-16; details in `04-recompiler.md` §4.
  Identification manifest: `games/mhfu/regions/ULES01213/overlays.toml`.
- In 2nd G many files inside `DATA.BIN` are **scrambled with the game's own cipher** (not Sony DRM); mhtools (`codestation/mhtools`,
  GPL-3) documents which indices and how. This is not our concern at runtime: the recompiled game decodes its own data with its own
  code, exactly as on the PSP. It matters only for overlay extraction on the developer machine (overlays are scrambled like every other file; verified).

## 5. Multi-region symbol map

`games/mhfu/regions/<ID>/symbols.toml`:
```toml
# canonical_name = address in this region
[functions]
mh_main             = 0x08906934   # entry point (EU)
mh_overlay_prepare  = 0x0890DD9C   # overlay-manager hook point (EU)
mh_camera_update    = 0x088xxxxx

[data]
mh_player_state     = 0x09xxxxxx
```
The EU map (`regions/ULES01213/symbols.toml`) currently holds the entry point and the overlay loader (`04-recompiler.md` §4.4),
and the data entries of "Show true weapon values" (§9): the attack multipliers, and the element formats' "0" once per
language, since the game loads the chosen language's menu text at its own place. The US map holds the same entries, each
0x120 higher; the JP map holds them for its one language (`_ja`). Host code reads
`[data]` entries through the generated `mhfu_region_data.hpp` (`04-recompiler.md` §6); a folder generated before that
header existed needs `prepare.py` run again (unchanged files are not rewritten).
All three maps also hold the data entries of the hunting horn songs (§9): the game's state and player manager, the
blademaster weapon table and the class of each weapon model, the colours of the horns' 20 note sets, the 47 songs (in
`game_task.ovl`, read only while that overlay is loaded), the resource manager with the quest messages' text ids, for
the songs' names in the language the game runs in, and the HUD's `Cockpit`, whose state says when one of the game's own
menus is open (the songs are hidden then).
All three maps also hold `mh_supply_box_update`, the supply box menu's per-frame function, hooked for "Fast supply box"
(§9); `prepare.py` passes it to `mhf_recomp` as a second `--hook`, so a folder generated before it needs `prepare.py`
run again, and the region map test checks that every map lists the hooked functions.
All three maps also hold "Smithy: browse with panels open" (§9): the per-frame functions of the smithy's create and
improve lists (hooked; `prepare.py` passes them as `--hook`), the two functions that build their Info panels (`[data]`,
called by the game program), and seven `[patches]` in `lobby_task.ovl` (`04-recompiler.md` §6). A folder generated
before them needs `prepare.py` run again. "Smithy: improved layout" adds the smithy's panel function (hooked, and in
`[data]` to be called), five layout tables of the village overlay, and two more patches.
The US map (`regions/ULUS10391/`) holds the entry point, the overlay loader and the overlay manifest; the JP map (`regions/ULJM05500/`) holds the same three files (2026-10-29).
The EU and US maps also hold `mh_language_screen_stage` (`[data]`): the boot's scene counter, which the host reads to
answer the language screen (§8). The Japanese release has a single language and no such screen, so its map does not
name it and the game program does not press there.

**US release (ULUS10391, measured 2026-10-26).** Up to the overlay manager the code sits where it does in EU; from there on
everything, code and data, is 0x120 bytes higher, and the overlay groups load 0x100 higher. The 298 overlays carry the same names
and `DATA.BIN` ids as in EU (only `demo_task` differs in size). Recompiled it gives the same 1,042 generated files and the
same 272 system imports as EU, and it runs: language menu (the disc offers the same five languages), ESRB notice, intro movie,
character creation and the village. Its save-data key is passed by the game itself, so nothing about it is stored here.

Flow:
1. Find and name the function in EU (main development) with Ghidra.
2. Find its counterpart in US/JP with Ghidra Version Tracking / BinDiff / byte signatures.
3. Add it to each map. A `requires_game_data` test checks that every name used by patches exists in all supported regions.

**Name source**: `tclamb/mhp2g-decomp` (CC0, matching decompilation of 2nd G; last commit 2026-10-08) is the best source of
function and structure names (headers for camera, player, enemies, lobby network, quests, file system, GE…). CC0 lets us reuse
names and structures. **Any reconstructed C of Capcom functions in that repo is never copied into ours** (it would be the same art.
99.b transformation). Names, types and knowledge only.

## 6. Community tools and projects (reference, not dependencies)

| Project | License | What it is | Use for us |
|---|---|---|---|
| `tclamb/mhp2g-decomp` | CC0 | Matching decompilation of 2nd G (splat + Metrowerks) | Names/structures, overlay list |
| `SiD3W4y/mhfu-re` | (no visible license) | FU RE with an instrumented PPSSPP fork and traces | Instrumentation ideas |
| `IncognitoMan/mhff` (fork of `svanheulen/mhff`) | GPL-3.0 | Python scripts for MH formats (PSP and 3DS), Blender add-ons | Understand formats (overlay extraction, mods) |
| `codestation/mhtools` | GPL-3.0 | String tables, TMH, PAK, DATA.BIN scrambling, saves | Same; note it includes save cryptography |
| FUComplete (`FUComplete/Patch`, `FUCTool`) | — | Patch for 2nd G: English translation, built-in events, `nativePSP` file replacer | Supported as the player's own patched image (§2.1): MHForever ships none of its files |
| FreedomUniteColorRandomizer | — | Recolors monsters (textures) | Mod idea |
| mfhu-hd-retexture | — | HD textures for PPSSPP | Never link (derived art) |

## 7. The game's network traffic (for `08-multiplayer.md`)

Observed by the PPSSPP community:
- Lobby/room: **UDP 10000**.
- In a quest: **UDP 20001–20004** (one port per player).
- The ad-hoc server (adhocctl) uses **TCP 27312**; the "postoffice" relay **TCP 27313**.
- Measured 2026-10-24 in the Gathering Hall (`05-runtime-hle.md` section 5i): the game creates one PDP socket on port 10000 and, once a
  quest is being set up, one on 20001; every datagram is a broadcast to the group; a hunter's position goes out every 40 vblanks
  (667 ms), the other two kinds of datagram every 16 vblanks (267 ms); it joins its group through the network configuration dialog
  (the group is named after the game, e.g. `MHP2Q000` on the servers) and does not use GameMode or Matching. Servers group the EU, US and JP
  releases of the game together (`ULES01213`, `ULUS10391`, `ULJM05500`).
- The game tolerates latency well; PPSSPP relays cite it as a title that works.
- Known original-game behavior: **small monsters are not synchronized** between players (not our bug).

## 8. Languages

The EU and North American versions are multilingual (EN/FR/DE/ES/IT). They read the PSP's system language with
`sceUtilityGetSystemParamInt(8)` and then show their own language screen before the title, on every start. The Japanese
release has a single language and no such screen, so there is nothing to answer there.

**Why the port answers that screen.** The screen is not a setting the game remembers: it does not save the answer, and
the game reads the system language only once, at start-up, to preselect a row. So a player who already told MHForever
which language they want (the launcher's *Language*, `--language`) would be asked the same question again at every
launch, with no way to say "don't ask". Answering the screen is how the port honours that choice. The clean
alternatives were tried or ruled out first (below): the screen is drawn by the start-up state machinery, not by a
function of its own, so there is no call to skip or hook; making `sceUtilityGetSystemParamInt(8)` fail does not remove
it. Answering it is therefore a deliberate, contained shortcut, not a guess at the game's flow.

**What is asked of that shortcut.** It must only act when a language was chosen (`--language`, else the boot behaves
exactly like the original), it must not change the language the game ends up with (it confirms the row the runtime's
answer already focused), and it must fail safe: the trigger is a read of a scene counter, so if a future exec has other
values or the read misses, no press is sent and the player sees the original screen. The counter is a data symbol of the
region, named in its `symbols.toml` and generated for the host; nothing like it is hardcoded in the runtime or in the
host.

**What the runtime does today.** `RuntimeOptions::system_language` (`0`, `1`, `2`, `3`, `4`, `5` for JP, EN, FR, ES, DE, IT;
English by default) is what `sceUtilityGetSystemParamInt(8)` answers, and `games/mhfu --language en|fr|de|es|it|jp` sets it.
The game reads it and opens its language screen with that language already focused, which saves the player from going
through the list. It still waits for a confirmation.

**What the game does with the language.** It reads the system language exactly once, at start-up, and keeps it only to
preselect a row of the screen: the answer is not saved and the game never asks the system again. Internally it uses its
own numbering, so the five PSP values are mapped on the way in (for example, French becomes the game's third language).

**The screen is not driven by that call.** It is drawn by the start-up state machinery: it has no timer and waits for
input indefinitely, no function of its own runs for it, and none of the overlay routines is involved. Hooking the
routines that decorate the start-up, and the demo overlay tasks, was tried and none of them fired while the screen is up.
The idea that a failing `sceUtilityGetSystemParamInt(8)` would skip the screen was disproved by experiment: the game
still shows it, simply with English focused.

**How the port skips it.** The screen does not consult the system and its state blocks never surfaced to afford a hook,
so the port answers it instead of editing the flow. When `--language` is given, the game focuses that very language, and
`games/mhfu` presses the game's own confirm as soon as the screen is up. The press is tied to the screen through the
boot's scene counter, a data symbol named in the region's `symbols.toml` and generated into `mhfu_region_data.hpp`
(`04-recompiler.md` §6), which the host includes: the counter steps through the start-up screens and holds one value
while the language screen waits, so the press follows a slow or fast boot instead of a fixed delay. A region whose
symbol map does not name that counter only preselects the language and presses nothing: the same address means
something else in another build, so a map without it is respected instead of guessing.

The cross is pulsed, press and release for ~150 ms each, while the counter stays at that value and for at most 6 s: the
counter moves with the screen's fade-in, which ignores input, and the screen reads a fresh press, so a cross merely held
from the start never counts. The pad state is refreshed on every poll of the sequence, including the released half;
leaving it untouched keeps the cross latched and the screen never sees a new press (this was the first failing attempt).
The refresh stops as soon as the screen is answered: the frontend sets the player's own input on the same poll just
before `games/mhfu`'s callback runs, so writing the pad afterwards would keep clearing it and the controls would stop
working (this was the second one). The screen is on display only until it starts listening, roughly a second and a half,
and is never shown to the player as a choice. Without `--language` the boot behaves exactly like the original. Verified
end to end on both the European and the North American program with `--language es` and `it` (title screen and later boot
screens come out in the picked language) and without it (the screen appears as always). The launcher exposes the same
choice per copy of the game (*Ask* keeps the original screen, see `07-launcher-ux.md` §3b).

**Ruled out**, so nobody repeats the work: forcing a language variable that the game already writes before the screen,
the `demo_task`/`demo_sub` overlays, a saved game (`MHP2NDG.BIN`), `PARAM.SFO`, and a timer that advances the screen.
The measurements behind all of this — addresses, traces and the candidates tried — stay out of the repository, in the
local `research/` notes (`research/README.md`).

## 9. Enhancements (phase 7)

Skip intro, Fast transitions, the Fast supply box, Hold to gather, the Sharpness gauge and aiming with the mouse are in
Freedom, Freedom 2 and Portable 3rd as well: their code is in `games/shared`, and each game's region map says where it finds
what they read (`16-mhf1-module.md` §3.4, `18-mhf2-module.md` §4, `20-mhp3-module.md` §9).

| Enhancement | Estimated difficulty | Notes |
|---|---|---|
| Internal resolution ×N | Low | Renderer. Done: `--scale`, launcher setting |
| Texture filtering / Anti-aliasing | Low | Renderer. Auto / Linear / Nearest done (`--texture-filter`, legacy `--smooth-textures`); SMAA 1x done (`--smaa`, launcher setting, in-game Video tab) |
| Widescreen | Done (EU, US, JP, FUComplete) | `--widescreen` (launcher setting, in-game Video tab; 2026-11-11). The game's 3D camera keeps its aspect ratio at camera + 8 and the projection reads it for every picture; the two functions that set a camera up build the PSP's 480:272 (0x3FE1E1E2) with lui/ori into v0 and store it there (the place PPSSPP's ultrawide cheat for Portable 2nd G patches). Two call patches before that store (`mh_camera_aspect_made`, `mh_camera_aspect_reset`; EU and US 0x08812ACC and 0x08812BC4, JP and FUComplete 0x0881388C and 0x08813984) put the window's shape in v0, and the host poll writes it into every camera set up so far that holds 480:272 or a shape put there before, when the window or the setting changes. The camera's update builds its projection again only when camera + 12 differs from the copy it keeps at camera + 16, so that copy is changed too and the change applies at the next picture (without it, a change while playing showed the old projection on some pictures). The game has one such camera (EU 0x09998D30, JP 0x09994A70), set up again whenever a screen or a zone loads. A third load of 480:272 (EU 0x0888994C), which works out a position on screen, is left alone. The GL backend stretches 3D pictures to the window and keeps 2D in shape (`05-runtime-hle.md`); no overlay loads the value itself |
| True weapon values | Done (EU, US, JP) | Menus show attack and element without the display multipliers (`--true-weapon-values`, launcher setting). Data writes on every host poll, the element ones only where the loaded language's format is (checked in every language of the three releases, 2026-11-02); damage is untouched |
| Skip intro | Done (EU, US, JP, FUComplete) | `--skip-intro` (launcher setting, off by default; issue #106). The `demo_task` overlay runs the start-up screens one after another: memory stick check, violence notice (EU and US), company logo, audio logo, opening movie, title screen. Each screen, when it ends, names the next by a record {0, -1, screen, 0} in the overlay's data, and the game has its own shortcut from the memory stick check to the title screen. The region map names two of those words (`mh_intro_first_scene`, the screen after the memory stick check; `mh_intro_title_scene`, the shortcut's title screen; EU 0x09A61BB8 and 0x09A61BA8). When `demo_task` loads (`mh_overlay_prepare`), the host copies the second into the first, only if both hold such records of that overlay. The language screen, the memory stick check and the title screen stay; left alone at the title, the game still plays the logos and the movie as its attract loop, as the original does. The skipped screens also load the game's sounds: the first screen after the memory stick check loads the sound effects, one set a frame, and the company logo the sound banks, one a frame, each through a step function of `demo_sub.ovl` that reports when it is done (`mh_intro_sound_sets`, `mh_intro_sound_banks`, both taking the object at `mh_intro_sub`). Without them the title and the menus were silent (0.13.0, reported on Discord). The title screen (`mh_intro_title_screen`, hooked) now takes those steps itself while skip intro is on, in the same order, until both are done; it takes about a second. The opening movie's horn tune at the title stays skipped with the movie, as when the movie is skipped with Start |
| Hunting horn songs | Done | The songs the hunter's horn can play, over the quest HUD (`--horn-songs`, launcher setting): the game's own tables give the horn's notes and the songs (`horn_songs.cpp`), the notes just played light up the song under way and the next note, and a song whose effect is on turns green (the player's effect timers). Hidden while one of the game's own menus is open (its `Cockpit_menu_chk` test). Placed next to the horn's note sheet by default, at three other places, or dragged anywhere from the in-game menu's Enhancements section (`--horn-songs-place`). The names are the game's own messages for the songs' effects, from the quest text in the language the game runs in (UTF-8 in all six languages of the three releases, checked in their quest text files; English names when that text cannot be read) |
| Sharpness gauge | Done (EU, US, JP, FUComplete) | How much of the current sharpness colour is left, shown on the blade of the game's own gauge: the part worn away is darkened from the tip, in steps of 5 % (`--sharpness-gauge`, launcher setting, in-game menu). Logic in `games/shared/sharpness_logic.cpp` (tested without game data), reading in `games/shared/sharpness_gauge.cpp`; the other PSP games have it too. The OpenGL renderer draws it on the game's own blade (`platforms/psp/frontend/sharpness_blade.hpp`): the game draws the blade as a white sprite tinted with the colour, at (60,32)-(104,40) in the quest HUD's layer, then its outline over it; right after that sprite the renderer draws it again, cut to the worn part and darkened, with a light edge where what is left ends. The blade's columns are read from the texture actually drawn, so a texture pack whose blade is smaller (KHD) is followed, and the pieces are placed with the sprite (HUD size, widescreen). Not with the software renderer. Mapped in every release (`mh_sharpness_bars`); the sprite's place was measured with `MHF_HUD_LOG` |
| Fast transitions | Prototype (EU, US, JP, FUComplete) | Going between the village, the house, the farm, the kitchen, the offline hall and the Training School, and between a solo quest's zones, takes the game tens of frames behind a black or "Now Loading" screen, one step of the loading a frame, at 30 frames a second; the files are read at once. `--fast-transitions` (launcher setting and in-game menu, off by default) runs those frames without waiting: while the fade is held black (`mh_fade_task`) or the loading screen is on (`mh_file_system`), and every thread waits, the vblank handler is run as the second vblank of the frame, and the pad read's own vblank wait ends at once. Some loadings (kitchen, farm, hall) first wait about half a second for the music to stop on the sound threads' clock: outside quests the hurried frames keep 3 ms apart after the first 40 (at most 600), so that wait does not use up the allowance; in a quest at most 150 frames, back to back. The fades to and from black in the village (16 frames each, all of "Select destination"'s wait from a door) are shortened instead, the fade's step moving on by 4 a frame, since the hunter already answers the stick behind them. Measured 2026-12-17 (Windows, no drawing): kitchen 2.01 to 0.68 s, offline hall 1.41 to 0.60 s, farm 1.64 to 0.61 s, Training School 1.65 to 0.11 s, house door 1.13 to 0.01 s; in quests (player log) zone changes about 0.1 s. `MHF_TRANSITION_TRACE` logs the fade's state; game.log gets a `[transition]` line for each covered screen. Only with the village, Training School or quest overlay in memory, never in an online hall |
| Send all to Box | Prototype (EU; US, JP and FUComplete mapped, not run) | `--send-all-to-box` (launcher setting and in-game menu, off by default): on the results screen (a quest's rewards, the Felynes', the Pokke Farm's harvest: one screen, `0x08823E18`, and one list, 32 stacks at `GameSys` + 0x390), SELECT sends every stack to the Item Box. The game's own "Send to Box" does it one stack at a time with `mh_box_add`, which fills the stacks of the item up to 99, then the free slots of the open pages, and answers how many did not fit; the hook calls it for each stack and leaves what did not fit on the screen (`send_all.cpp`, `send_all_logic.hpp`). Nothing is sold: the game's question before leaving still guards what is left. A line under the menu names the button while there is something to send. |
| Return from Quest | Prototype (EU, US, JP, FUComplete) | Once a solo quest's objective is met the game waits a minute before the rewards (20 seconds after a Paw Pass Ticket), time to carve. With `--quest-return` (launcher setting and in-game menu, off by default) the blank last entry of the quest's Start menu reads "Return from Quest" during that countdown; confirming it closes the menu and leaves one frame on the countdown, so the game itself ends the quest, with its rewards and its progress. The countdown (state 1, step 2 of the quest object, frames left at `mh_quest_return_timer_offset`) is seen through `mh_quest_return_countdown`. A quest has its own Start menu, two pages of six entries (cursor at Cockpit +0x57D), not the village's two pages of seven: `mh_quest_return_menu_draw` changes the entry's label and colour as it is drawn, `mh_quest_return_menu_input` takes the button after the cursor moved. Never in an online hall nor with another hunter in the quest (`quest_return.cpp`) |
| Key quests | Prototype (EU, US, JP, FUComplete) | `--key-quests` (launcher setting and in-game menu, off by default): the Village Chief, Nekoht and the Guild counters mark required quests on their quest details cards in the game's language. The counter's title hook reads bit 26 of the selected quest's header. Urgent quests keep the game's own label. |
| Hide helmet | Prototype (EU; US, JP and FUComplete mapped, not run) | `--hide-helmet` (launcher setting and in-game menu, off by default): the player's own hunter is shown bareheaded, the helmet staying equipped with its defense, slots and skills. A hunter's model is six pieces (legs, hair, head, chest, arms, waist); with no helmet, or one without a model, the game loads the hunter's face as the head. Ten call patches (`mh_head_*`) give the game that answer where it asks for the head's model number and for whether its armor has one, to load, change or draw the hunter (`hide_helmet.cpp`). The equipment is not written, so the statistics, the save and what the others are sent stay the same: online, they see the helmet, and theirs show here. The smithy still shows the helmets it makes. Changed in the in-game menu, it is seen the next time the model is loaded: a quest, the return from it, or a change of equipment (going from the village to the house or the hall loads nothing). Until then the game keeps the answer that goes with the loaded model. |
| Give any item | Prototype (EU, US, JP, FUComplete; Freedom, Freedom 2 and Portable 3rd too) | `--give-any-item` (launcher setting and in-game menu, off by default): online, a hunter can give another items of any rarity; the game allows rarity 1 to 3. The rarity (0 to 9) is compared twice: in the giver's menu (`mh_give_rarity_giver`, executable) and, when a hunter close by offers something, in the receiver's game (`mh_give_rarity_receiver`, `game_task.ovl`). Call patches there take the item for one of rarity 1 when the option is on (`games/shared/give_any_item.hpp`). Both need the option. With only one of them having it nothing is lost: the giver's game takes the item out of the pouch only once the receiver's has asked for it. The game's other rules stay: room in the pouch, the distance, and items without a carry limit are refused. |
| Hall chat | Prototype | `--hall-chat` (launcher setting, off by default): the players of an online hall write to each other, T key or the Online tab, over the ad hoc server's own chat; the game takes no part in it (`08-multiplayer.md` §4.4b) |
| Hall: change equipment | Prototype (EU, US, JP, FUComplete) | `--hall-change-equipment` (launcher setting, off by default): the Gathering Hall's Small Item Box offers Change Equipment. The swap loads the new pieces into model slot 4, which gets memory of its own, instead of slot 1, another hunter's. The hunter's own row of the peer table follows, an improved piece's level and jewels included: a quest takes the equipment from it. The game's own message, the one it sends when a hunter sits down, then gives the row to the others, and to whoever comes later; a message of the game program's (`Runtime::send_adhoc_message`) does the same for older versions. A player who has the option sees the new pieces at once: a hunter whose row no longer has the pieces its model was made from is loaded again. |
| Hall: smithy | Prototype (EU, US, JP, FUComplete) | `--hall-smithy` (launcher setting, off by default): the Gathering Hall's Felyne that waits for its master (character 0x14, in the hall only; not the one with the yellow helmet, which gives quests) opens the village's smithy after its own words and a page of ours, in the game's six languages; once a hunter has heard them to the end, only our page is left (one empty file per hunter in the saves' `MHForever/hall-smithy`). The hall runs the same menus as the village: its talk (mode 5) becomes the smithy's (0xB), which starts with the same talk, whose pages are a copy with one more. The smithy's own end is not used: its goodbye is a page the Felyne does not have, and it takes the camera off the speaker, where it is not in the hall (the game then crashed). The piece shown (SELECT) loads into model slot 1, another hunter in an online hall: it goes to slot 4 as the change of equipment does (`mh_hall_preview_*`), which also covers the item box's. Drawing that piece ends with the depth writes off, which the town never shows; the hall's hunters were then drawn inside out (`mh_hall_preview_depth_writes`). The smithy also empties the lobby's queue of models to load each time it shows another piece: here only the pieces to show go, not the other hunters' arrivals (`mh_lobby_queue_clear`). |
| Hall: Felyne meal | Prototype (EU, US, JP, FUComplete) | `--hall-felyne-meal` (launcher setting, off by default): seated at a hall table, Triangle opens the Felyne Kitchen's own meal menu, at the same price and with the same effects, without the eating scene. |
| Item and equipment sets | Prototype (EU, US, JP, FUComplete) | `--loadouts` (launcher setting, off by default): SELECT in an item box's top menu (home, kitchen, hall; a third guide line drawn with the game's own frame, font and SELECT sprite) opens a screen drawn with the game's own windows, font and icons, L and R between its two lists. Item sets: 40 named copies of the pouch; loading one puts the pouch away in the Item Box and takes the set out of it, as many as the box has, in the set's own slots (see "Item sets and equipment set pages" below). Equipment sets: the game already has 20 (Change Equipment > Equipment Set, with stats and skills, equipped with X; EditEquipmentSet and Reg Curr Equip make them); the screen names them and gives them five pages of 20, the game showing one page at a time. |
| Smithy: weapon tree | Prototype (EU, US, JP, FUComplete) | `--weapon-tree` or `--weapon-tree-all` (launcher and in-game setting: off, the default; discovered only; show all). Create Weapon opens a class's tree. Improve Weapon opens the equipment box, where you can select a weapon to see its tree. X makes one through the smithy's own question. Ported from Whetstone (vallode, GPL-3.0-or-later). |
| Fast supply box | Done (EU, US, JP) | Taking an item out of the supply box sets a 30-frame cooldown in the Player (+0x55E), and the box ignores every button until it runs out (found 2026-11-05 with PPSSPP's debugger). `--fast-supply-box` (launcher setting, in-game menu; `games/shared/fast_start.cpp`) hooks `mh_supply_box_update` and cuts what is left of it to 2 frames before the game counts it down. Online, a take-out also waits for the box's answer behind its own flag, which the hook leaves alone. The item box at home was not checked |
| Smithy: browse with panels open | Done (EU, US, JP) | The smithy's lists (create weapon or armor, improve, decorations) ignore the d-pad while the R panel (materials) or Info is open (found 2026-11-05 with PPSSPP's debugger). `--smithy-browse` (launcher setting) switches on seven instruction patches that take those tests away, and rebuilds the Info panel with the game's own function when the cursor moves under it (the R panel follows by itself) |
| Smithy: improved layout | Done (EU, US, JP; needs browsing) | With Info open, Info moves to the left column (over the weapon model, which is drawn into an empty rectangle, its box, the question box and the help bar, moved off screen), the list stays visible (a patch) with the materials panel under it without its item header (the panel function, which draws the materials or Info, is called once more with the materials flag set), the d-pad's left/right pages the list (a patch) and the left stick turns Info's pages. `--smithy-layout` (launcher setting under browsing) changes the village overlay's layout tables when Info opens and puts them back when it closes |
| Right-stick camera | Done (EU, US, JP, FUComplete) | Level 1: the stick works as the D-pad (`07`). Level 2, `--analog-camera` (launcher setting): the game turns its camera with the D-pad by a fixed amount per frame and tilts it in five steps, each picking one of five presets (where the eye sits, what it looks at). Call patches in that D-pad code (found 2026-11-08 with PPSSPP's debugger) scale the turn by how far the right stick is pushed and move the tilt smoothly: the camera goes to a preset on a curve through the views of levels 0, 2, 3 and 4 (level 1 is a close-up, left out so tilting does not zoom in and out), keeping the default view's distance and field of view above it, and the level follows to the nearest one so the D-pad steps on from there. The stick acts only when the camera got the whole pad that frame (another patch, where the camera copies its buttons): lock-on, cut scenes and menus stay the game's. The right stick still presses the D-pad (menus read it), but the camera's button copy keeps only the D-pad's own presses, so a quick push does not step the tilt level. The game's camera setting still reverses the turn and the tilt; `--analog-camera-turn-speed` and `--analog-camera-tilt-speed` (50-200%) scale a full push. FUComplete (2026-11-10): its executable keeps the Japanese addresses, so its map has the same call patches; FUComplete rewrites a word of that camera function (its own camera options), so there the function runs in the interpreter, which runs call patches too (`04-recompiler.md` §6). Mouse camera (2026-11-10, `--mouse-camera`, with or without the analog camera since 2026-12-30): the frontend holds the mouse in the window (relative mode) while the game has the input and hands its added-up motion to the hooks (`ControllerState::mouse_x`/`mouse_y`); each camera frame takes the difference, dropped when the camera does not have the pad, and 24 pointer units in a frame count as a full push (`--mouse-camera-speed` 25-300%, up to 8 pushes a frame) for the same turn and tilt; a turn too small for a whole step carries its rest to the next frame. The stick wins when both move. Aiming a bow or a bowgun (2026-11-11) does not move the camera: the d-pad turns the hunter's aim (Player u16 at +0x1F4, copy at +0x320) by 576 a frame and raises it (s8 at +0x67E, -100 to 100) by 5 a frame, and the camera follows. While the camera lacks the pad and the hunter looks through a scope (the byte at +0x564: each step sets it to 5 or 10 and it counts down) or holds R with a bow drawn, the mouse turns and raises the aim directly, a frame's 24 units counting as a frame of the d-pad (measured on EU with a bow and a bowgun). With the analog camera the right stick does the same (2026-12-30): its push past the dead zone, squared so that a light one makes a fine correction, times `--analog-aim-speed` (20-200%); meanwhile it does not press the d-pad (`psp::set_stick_presses_dpad`), which would aim too, at full speed |
| 60 fps | Done (0.2.0) | Renderer-side frame interpolation, 60 to 180 fps (`--fps`, launcher setting, `05` §6). Game logic stays at 30 fps, so timing and multiplayer sync are untouched; a real 60 fps logic would still need a timer study |
| Button icons per controller | Medium | Replace button textures at runtime with our own art |
| Own system menu | Done | The in-game menu (`07-launcher-ux.md` §3c) |
| Cloud-synced saves | Low | Configurable folder |

### Gathering assistance

The optional **Gathering assistance** switch enables nearby gathering, mining, bug-catching and monster/tail carving
indicators together with automatic pickaxe/bug-net selection on Circle. It is off by default; the launcher and the
in-game menu keep the same setting for the next launch. EU, US, JP and FUComplete are supported through their region maps.
Exhausted spots and missing tools show a red X; nothing appears away from targets, with the weapon out, or while the
hunter cannot gather (thrown by a monster, lying down, getting up, already gathering). Starting the action directly
skips the game's own conditions, so `gathering_allowed` lists the actions whose handlers reach its gathering call. Tool consumption stays with the game,
and the previous item is restored after the action unless the selection changed. The independent native flags remain
`--gathering-indicators` and `--auto-gathering-tools`.

The separate **Hold to gather** switch (`--hold-to-gather`, launcher setting, in-game menu; off by default) makes
holding Circle keep gathering, carving, mining or catching bugs until the spot is used up, as in later games. The first
press is the player's own; while Circle stays held, the game gets a new press each time the action that press started
has ended, so every gather keeps the game's own animation (`GatheringRepeat` in `games/shared/gathering_logic.cpp`, tested without
game data). The press is added to the game's pressed buttons (`mh_pad_pressed`) at the `mh_pad_updated` call patch,
right after the game reads the pad. It only repeats with the weapon sheathed (the game's own test before Circle uses a
spot) and while the target can still be used, and gives up if the game does not take it within two seconds. A message
on screen ("... obtained"), an action not yet over or a target the probe does not see for a moment pauses the hold
instead of ending it, since the hunter passes through them between two carves or two strikes of the pickaxe. With
automatic tools, the pickaxe or bug net is chosen for each repeat as for a press. Mapped in every release; checked
in a quest in EU, US and FUComplete.
At Pokke Farm the same switch works with Square, the farm's gathering button (`Gathering::farm_press`, at the same call
patch, so the press goes into the frame it is decided in). The village overlay sets the spot the hunter stands at
(Player+0x554, a 24-byte record: type u16 at +2, id u16 at +0x16); the farm's state in GameSys (+0x6A238) holds how many
spots of each kind are open and the items each one still has, which `farm_spot_available` reads as the game does before
it gathers (types 15, 16, 17, 18 and 20; exits, ladders, fishing and the Felyne are left alone). A press is only given
while the village control state (`mh_farm_control`) is free, as the game requires. A gathering sets the hunter's action
group (u8 at +0x298, 8) and step (u8 at +0x299: 0 mining, 1 bugs, 2 and 3 the level-based spots, 8 the field); mining's
step is 0 like standing still, so the hold follows both bytes (`farm_action`). Found in EU (2026-12-07, a
three-item field emptied in one hold in PPSSPP), mapped in every release since 2026-12-19.

Icons load when assistance is first enabled, directly from the selected texture pack with per-atlas fallback to the
player's original ISO. No extraction or distributed artwork is needed. Text fallback supports Japanese, English, French,
Spanish, German and Italian, following the configured language; stock JP defaults to Japanese, FUComplete to English,
and “Ask” keeps the host default. Inspired by Lunng's [Gathering Nodes mod](https://www.nexusmods.com/monsterhunterfreedomunite/mods/26)
and [source](https://github.com/pggkun/mhfu_gathering_nodes).

### The other releases

The symbols of the sharpness gauge, fast transitions, sets, weapon tree, hold to gather, hall equipment change, smithy and Felyne meal were found in US, JP and
FUComplete on 2026-12-19 by matching EU's code around each use. Three values differ by more than their address, and are in each map:
`mh_confirm_button` (Cross in EU and US, Circle in JP and FUComplete: the weapon tree's buttons and help icons follow it),
`mh_loading_screen_on` (the "Now Loading" flag's offset) and `mh_task_overlay_code` (where the overlays' code starts). US and
FUComplete were played; JP has FUComplete's layout and the same map
entries; with these features it was neither built nor run.

### Weapon tree

`--weapon-tree`, `--weapon-tree-all` (every release; host code in `games/mhfu/host/weapon_tree.cpp`, the logic without the game in
`weapon_tree_logic.cpp`, `test_mhfu_weapon_tree`). Ported 2026-12-18 from Whetstone's weapon tree (vallode,
https://github.com/vallode/mhfu-blacksmith, `packages/whetstone`, GPL-3.0-or-later; `THIRD_PARTY.md`), which injects it
in the PSP's game; its signatures found the routines named `mh_weapon_tree_*` in the region map.

- **In the game.** Create Weapon shows a whole class, and L and R change it. Improve Weapon opens the equipment box. Select
  an eligible weapon with X to see the weapons it comes from and what it improves into. The selected weapon appears in yellow.
  Circle returns to the same box page and slot to choose another weapon. After an improvement, the tree follows the
  improved weapon. Up and down move, left and
  right fold and unfold, Square shows the game's info window with what the weapon takes by name, Triangle goes to another way to make it (create, improve, other materials, a bowgun's upgrades),
  Circle goes back. Green is in the box, white can be made now, grey cannot.
- **What is shown.** With `--weapon-tree-all` ("Show all"), every weapon, in both menus; what can be made does not change. With
  `--weapon-tree` ("Discovered only"), only what the smithy has listed for the hunter or what a weapon of theirs improves into, so the tree
  tells nothing the game has not; what a weapon of the box came from is always shown. Whetstone keeps that in its own save data; here it is a file per hunter on the memory
  stick (`MHForever/weapon-tree`), and the save is not touched. Its marks for new weapons are not ported.
- **Taking the smithy's place.** No game function is replaced. The town calls the smithy's task with the smithy in a0
  (`mh_weapon_tree_smithy`, a call patch before that call): while the tree is shown the hook gives it an idle smithy
  instead, a block of the kernel partition whose state (+0x20) is none of the task's, so it does nothing. The steps' two
  drawing functions get the same block on the frame the steps go back to their list (step 0 and +0x29 = 4: they draw
  nothing), so that list never flashes under the tree.
- **Making a weapon.** X fills the smithy's fields as its menus would (class, list, cursor), calls its own functions for X
  on the list, and leaves it on its step 8, "make this?": the game takes the zenny and the materials, gives the weapon and
  asks whether to equip it. The fields are put back after.
- **The tables.** Each create entry is at `mh_wiki_recipes_blade` + 2 + 26 x entry (u8 kind, u8 listing, u16 id, four u16
  material and amount, four u8 keys); the gunner's follow, and the smithy's lists count both as one table. Ids from 1501
  are the Ancient and Rusted shards', whose weapon the game draws when it makes it.

### Item sets and equipment set pages

Found 2026-12-18 in the European release (disassembly, the decompilation's `UserData` and `ItemManager`, and the game run
with the user's save); host code in `games/mhfu/host/loadouts.cpp`, the logic without the game in `loadout_logic.cpp`
(`test_mhfu_loadouts`).

- **The save** (`GameSys` + 0x4A0 is the decompilation's `UserData`): the equipment box at +0x548 (1000 entries of 12 bytes:
  u8 present, u8 kind, u16 id, u16 upgrades, u16 decorations[3] as item ids; kinds 0 legs, 1 head, 2 chest, 3 arms,
  4 waist, 5 blademaster, 6 gunner), the Item Box at +0x3428 (1000 `{u16 item, s16 count}`, of which
  `mh_item_box_size` says how many are open: 100 per page), the pouch at +0x43C8 (24 entries) and the 20 equipment sets
  at +0x47D4 (32 bytes: u16 weapon index, u16 armor indices by kind, 0xFFFF for none, then u32 colours[5]).
- **Two pouches.** The game works with a second copy of the pouch at +0x6AEA6 (`mh_inventory_slot`; the item box's
  menus and quests use it) and copies it to the save's at times (0x088D8900, and back at 0x088D893C). Writing only the
  save's copy changes nothing on screen: the sets read the working copy and write both.
- **The game's rules**, from its item code: a pouch slot holds up to the item's stack size (`mh_wiki_items` + 3), a box
  slot up to 99, an item may take several box slots, and items whose stack size is 255 (Normal S Lv1, No Coating) never
  go into the box. Loading a set puts the pouch into the box (on the item's stacks first), then takes each set item out
  of the box's last slots as the game does; what the box cannot take stays in the pouch, and nothing is lost.
- **The item box's top menu** (lobby_task): `mh_box_menu_buttons` runs each frame after the cursor moved (s0 the
  buttons pressed); its guide (0x09AE6698, `mh_box_guide_frame` / `mh_box_guide_lines`) draws "Rotate" and "Menu OFF"
  in a frame of `mh_box_guide_frames`, made 48 high for the third line. The hall's Small Item Box draws no guide: after
  its top menu is drawn (`mh_box_menu_drawn`, s0 the box, `+0x34` isHall) the SELECT line gets a frame of its own, in
  the place and colour of the home box's guide.
- **The screen** is drawn by calling the game's routines (`game_ui.cpp`, shared with the weapon tree). The box's task reads
  the buttons once a frame (`mh_box_buttons`, v0) and draws last (`mh_box_draw`, a0 the box): while the sets are shown the
  first hook takes the buttons and leaves the box none, and the second draws the sets and hands the box's drawing a block
  of the kernel partition that reads as a box with nothing open. Sounds are the menus' own (`mh_ui_sound`). Left and right
  only look at a page of equipment sets; the confirm button gives it to the game. Names are written on a grid of
  characters. The field starts empty for both item and equipment sets. The saved name changes when you confirm.
- **Pages of equipment sets** swap the 20 registrations. A page put away keeps the box entry each part named, and finds
  the piece again when it comes back (the box may have been sorted or the piece sold: then the part is left empty).
  The file keeps a copy of every page, the shown one as it came up: when the game was not saved after the page
  changed, its sets are still another page's copy, and the file goes back to that page (`unsaved_page`).
- The sets live in `<memory stick>/MHForever/loadouts/hunter-<name in hex>.txt` (format in `loadout_logic.hpp`); the
  save holds only the game's own 20 sets of the page shown.
- Not done: the sets' names in the game's own Equipment Set screen (it shows "Set N"), the kitchen's box
  untested in the game (the home's and the hall's were).
- Mapped in every release (2026-12-19). The screen was checked in the game on EU, US and FUComplete: an item
  set saved, named and loaded, and the pages changed there and back; on US and FUComplete with a registered equipment set.

### Damage numbers

The **Damage numbers** switch (Enhancements → Hunting) is off by default. Enabling it selects the source
automatically for each hit. In solo hunts and on monsters your game controls online, the number shows
actual HP lost. A lethal hit is capped at the HP remaining. When another player controls the monster,
your game can show its own calculation for a hit it would otherwise skip.
**Only my damage** keeps damage attributed entirely to the local hunter.
It can hide a real player hit when several attackers contributed or the source is unknown.

All four releases use the same implementation in `games/mhfu/host/damage/`. Each map supplies the camera,
the return address of the relevant call in `game_sub.ovl` and two call patches in `game_task.ovl`.
Run the module's prepare step for the correct release after
adding them, even if a generated game already exists. `mh_damage_contact` samples the hit zone, affinity flags,
attacker and part totals only for the mapped return site in the active `game_sub` overlay. `mh_damage_write` observes
the health store before it executes. Neither callback writes game state. The host matches contacts to the same
target and starting HP within 250 ms, checking part totals and quest scaling before accepting the attribution.
Without a match it can still show a plain HP loss when the filter is off. Mixed critical signs or hit zones lose
their respective marker. A hit zone of at least 0.45 selects the weak-point colour independently of the critical roll.
The damage amount alone never sets either indicator.

Online, one player's game runs each large monster (`+0x6DB` is nonzero there). Ownership can change during
the hunt. The HUD checks the game's decision for each monster on each hit. Normal contacts that share an HP
write still give one measured loss. The old `--damage-calculated` argument is accepted and ignored.

A guest normally drops the hunter's hit before computing damage, so neither observation above runs.
For that hit, `mh_damage_online_open` changes the result of the owner test to let the game calculate the
damage. Then `mh_damage_online_take` reads it and routes the game through the blocked-hit exit before
damage or status can be applied. This preserves the attack record and stun mark the game normally leaves
for a dropped hit. The number includes quest scaling and ranges from 1 to the last known HP. It means
the hit landed on this screen. The game controlling the monster decides whether it counts.
Monster attacks and species 0x1D are excluded. The latter receives a bonus later in the function.
`tools/online_damage_map.py` finds both sites in the local `game_sub.ovl` during preparation, checks
that nothing is written or called between them, and warns if an edition differs. Measured numbers
remain available if these checks fail.

Classic is the default style. It draws low-resolution digits with yellow weak points and lines for criticals.
Modern uses orange for weak points and stars for criticals. Both styles place positive markers above and negative markers below,
share a motion curve and use the existing quest HUD. `mhfu_damage_<disc>` tests synthetic contacts, ownership, visibility,
animation and rendering with the bundled font. `mhfu_region_maps` checks that the call patches and
return sites are inside the expected overlays on all four discs.

The US hook sites use Pokee's contact observation and the HP write identified by pggkun. EU uses the same
relative locations within its two quest overlays. The Japanese and FUComplete maps use their shared layout.
The camera locations follow the main camera in the widescreen implementation and the per-release game data
layout. To verify a release on hardware, check that hits follow the camera, coloured indicators and ownership
are preserved on scaled quests and a change of area clears pending hits. Synthetic tests cannot confirm these
addresses in a running quest.

Research references include [Pokee](https://github.com/LocalBBQ/Pokee-MHFU_Recomp) for attacker attribution,
[tclamb's 2nd G research](https://github.com/tclamb/mhp2g-decomp) for overlay and player locations and
[pggkun's PSP display](https://github.com/pggkun/mhfu_damage_numbers) for critical flags. See
[the visual references](../THIRD_PARTY.md#damage-display-references) for timing and size progression.

#### Poison damage

With **Damage numbers** on and **Only my damage** off, each poison tick displays the HP lost in purple.
The number follows the monster and pulses twice in either style. The pulses are visual and represent a
single loss. A tick has no reliable attacker, so filtering hides it even if the local hunter applied poison.
Weapon hits on a poisoned monster keep their own colours and critical markers.

Online, a guest can observe the poison HP write even when another player runs the monster.
Both players use the same direct measurement for poison. The number can appear
when the monster's body comes into view on that screen. If the number expires off camera, it
never appears in the fallback list or replays later.

Regenerate the selected program with [prepare.py](../games/mhfu/tools/prepare.py). For EU, US, Portable 2nd G and
FUComplete the preparation step checks the quest overlay against that release's manifest. It looks for one HP
store in the poison countdown routine and adds two observations to a temporary symbol map. A mismatch, ambiguous
site or unreachable observation disables poison numbers with a warning. The regular hit observers remain available.

The first observation records the poisoned actor's current HP. The second consumes that sample once, on the
same thread and stack, after the store. The actor must still be in the current area's monster list with the
same species and maximum HP. An unchanged or increased HP value produces nothing. The host never estimates
poison from elapsed time, buildup or a difference between frames. Missing observations can therefore omit a tick.

The [Pokee status notes](https://github.com/LocalBBQ/Pokee-MHFU_Recomp/blob/7dfffcd2d99e5fa5710673ab63d3457e2de96329/profiles/mhfu/host/game/damage_numbers.hpp#L6-L17)
describe the poison flag and timers. See also the [PSP memory map](https://github.com/MEKCCK/mh-psp-memory-map/blob/main/docs/en/memory-map.md)
for monster tables. The preparation and HUD implementations here use no game data in the source tree.

Run the synthetic checks with `ctest --test-dir <build> -R "mhfu_(damage_|region_maps|poison_map|online_damage_map)"`.
For a live check in each edition, inflict poison and stop attacking. Compare both styles, toggle the
filter during poison, then leave the area and check that the old numbers disappear. Online, keep the
monster in view on both screens for a full application. Turn **Only my damage** on for one player
and check that subsequent poison numbers remain visible only on the other screen.

## 10. Specific risks

- System fonts: FU imports `sceLibFont` → free replacement fonts with compatible metrics (no PGF).
- PSMF intro videos (a real HLE of `sceMpeg`, implemented above in `05`).
- Imprecise SAS reverb (known in PPSSPP for FU).
- Cross-region multiplayer: the servers group the European and North American releases into one game (PPSSPP's server
  and aemu's `game_db.json` list the pair), so they meet in the same halls; the Japanese release names its halls in
  Japanese and does not meet them (`08-multiplayer.md` §3).
- Overlays: extraction and runtime routing are mandatory before any gameplay works.
