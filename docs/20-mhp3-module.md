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

The **HD Ver.** (Japan, 2011) is the same game remastered for the PlayStation 3, which runs it as a PSP program. MHForever
plays its PSP image (`.iso`):

| | HD Ver. (Japan) | With the English patch |
|---|---|---|
| Disc id | NPJB40001, version 1.00 | the same |
| Copy's id in the launcher | `NPJB40001` | `NPJB40001-EN` |
| Executable | 2,274,224 bytes encrypted | the same file |
| `DATA.BIN` | 1,208,858,624 bytes, 6,043 files | the same size and index, 386 files with other data |
| Program | `mhp3-hd` | `mhp3-hd` |

Its code is another build, with every address moved, so it has a program of its own. What sets it apart is in §7.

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

The HD Ver.'s two copies are told apart the same way, by their own text file, and share a saves folder of their own
(`NPJB40001`). The game names its save `ULJM05800`, exactly as the PSP release does, so in one folder each would
overwrite the other's. `savedata_id` in the region map tells the launcher that name: **Import saves** takes a PSP save into
the HD Ver.'s folder, or the other way round, as a copy.

Images of the HD Ver. come with the same program signed in one of two ways: the two executables decrypt to the same
code and differ only in the signature after it. The region map lists both (`[[other_prints]]`) and the launcher takes
either. RetroAchievements knows only one of them (`21-retroachievements.md`).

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

For the HD Ver.: `prepare.py --region NPJB40001`, and `-DMHF_MHP3_PROGRAM_NAME=mhp3-hd` with its own generated folder.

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
- **A weapon in an armour's place** (2026-12-26, a player's report): a set registered in Manage Equipment keeps the numbers of
  seven box slots, not the pieces. A slot can hold something else by the time the set is looked at; with a weapon in it,
  Equip Set shows the armour that has the weapon's number, and works out its defence with a table of the five kinds of
  armour, reading past its end an address outside the memory. PPSSPP ignores such a read by default; here it ended the
  game. The call patch `mh_armour_defence`, where the game has just read the piece's number, makes a piece that is not
  armour count as none. The other readers of that table check the kind, or take it from the place in the set.

## 6. Measured (2026-12-10 and 11)

On Windows, in a window, with both images:

- Original: the boot, a new game, the village, the gathering hall and its bath, a quest accepted, left and saved.
- English patch: the same save loads (English everywhere); a whole quest of the village (10 mushrooms delivered, put in
  the pouch by a test build) with its rewards and the save after it; fighting small monsters.
- 30 fps, the game's own rate, and with interpolation to 180 fps about 175 pictures a second in the village and 174 to
  180 in a quest (Ryzen 5 5500, RTX 4060), still at full speed; widescreen at 21:9 has no cost.
  The camera's culling planes (camera + 0x10F0, 0x1160 in the HD Ver.) are moved out as in Freedom (`16-mhf1-module.md`).

On Linux (WSL), both images load the save and walk through the village, and the tests pass. On Android (the x86_64
emulator), the English image is added in the app, loads the save and plays in the village and in a quest at 28 to 30 fps;
leaving the app and coming back keeps the game. Not tried yet: a real phone.
Online play: `08-multiplayer.md` §1.6.

## 7. The HD Ver.

What it needs from the platform, set by the disc's product code (`games/mhp3/host/main.cpp`):

- **64 MB of RAM** (`RuntimeOptions::ram_size`), as the PS3 gives it. Its executable's own memory ends past the PSP's 32 MB
  and its overlays load above that.
- **A second stick** (`RuntimeOptions::second_stick`): the game reads it in the two bytes after the first stick in the
  pad's data, which a PSP leaves unused, and moves the camera with it: left, right, and freely up and down. The right stick
  goes there and no longer presses the d-pad. The game itself ignores it below 60% of its travel.
- **`sceKernelSetGPO`**: on a PSP it lights test LEDs; here the game uses it to tell the PS3 how to draw in stereoscopic 3D.
  It is accepted and ignored: no 3D television mode.
- **Online play** uses the product code the game itself gives the network library, the PSP release's `ULJM05800`, so both
  releases are the same game on a server (`08-multiplayer.md` §1.6).

The advanced controls read the same things in it as in the PSP release, at its own addresses (`symbols.toml`); the kind of
weapon is 16 bytes further into the player.

It never asks for scePauth.

Measured (2026-12-24): on Windows, both copies from a new character to a village quest cleared with its rewards, saved and
loaded again; saves of the PSP release load in it and its saves load in the PSP release. On Linux (WSL), both copies load a
save and reach the village, and one entered a quest. On the Android emulator it loads a save, reaches the village and
follows the touch actions, at its own 30 fps. Not run on a real phone yet.

## 8. The analog and mouse cameras

`--analog-camera` and `--mouse-camera` (`games/shared/analog_camera.cpp`), as in Freedom Unite (`06-mhfu-module.md` §9). The
camera is the same structure, with more views: levels 1 and 3 have closer presets of Portable 3rd's own, some places use
lower ones (`mh_camera_low_views`), and one state of the hunter has a wider set of five. `tilt_views` in
`games/mhp3/host/main.cpp` says which presets the five levels stand for; the curve goes through those. Left and Right use
the turn in two places, so it has two call patches.

The mouse aims bows and bowguns (since 2026-12-26), and so does the analog stick (2026-12-30). A heavy bowgun and a bow aim over the shoulder here, without the state
the other games keep, so the game's own aiming function in `game_task.ovl`, which runs once a frame while a hunter aims, has
a call patch (`mh_player_aims`). The hunter's facing is at +0x188 in the Player (copy at +0x74), the aim's height at +0xC12
(+0xC22 in the HD Ver.). Measured with a light and a heavy bowgun and a bow, also while it charges.

The HD Ver. has a camera on its second stick already (section 7), at one speed and from 60% of the stick's travel. With the
setting on, that input is cleared (`mh_camera_second_stick`) and the stick moves the camera as in the other games.

## 9. The enhancements shared with Freedom Unite

Since 2026-12-25 (the Fast supply box: 2026-12-26), in both releases (`06-mhfu-module.md` §9 describes what each one does); in the launcher and, except Skip
intro, in the in-game menu. The addresses are in the region maps, the HD Ver.'s found by the code that reads each one.

- **Skip intro** (`--skip-intro`): each start-up screen names the next one in its code, not in a record. The first loads the
  sounds' lists, the second looks at the memory stick (from which the menu puts its cursor on Continue), then come the logos
  and the movie. The call patch `mh_intro_next_screen`, where the second names the logos, names the title screen instead,
  and the title screen takes the steps that load the sound effects and banks (`mh_intro_sound_sets`,
  `mh_intro_sound_banks`), as in Freedom Unite.
- **Fast transitions** (`--fast-transitions`): the same frame clock; the fade's fields are 4 bytes lower than in Freedom
  Unite and its covered state is 4 (`TransitionLayout`). A change of zone went from about 2 s to 0.3 s, a quest's start
  0.63 s covered (Windows).
- **Fast supply box** (`--fast-supply-box`): the game waits 20 frames after a take-out (`mh_player_supply_wait`); 2 with the
  setting. Five items in 1.4 s.
- **Hold to gather** (`--hold-to-gather`, `games/mhp3/host/enhancements.cpp`): everything is Circle here, with the tool only
  carried. The game keeps a structure per spot, a carcass being one too, and points the player at the one a press chooses
  (`mh_player_gather_spot`). While Circle stays held, the game gets a new press each time the action ends, if that spot has
  uses left and is still in reach by the game's own test. Checked in quests with plants, mining, bugs and a carcass.
- **Give any item** (`--give-any-item`, `games/shared/give_any_item.hpp`): hunters give each other items in the same steps
  as in Freedom Unite (`06-mhfu-module.md` §9), with the same limit to rarity 3 in the giver's menu and in the receiver's
  game. Both need the option.
- **Sharpness gauge** (`--sharpness-gauge`): the bar comes from the weapon's record, which the game's own function finds
  (`mh_weapon_record`), called at `mh_pad_updated`. The blade is a white sprite as in Freedom Unite, at (66,22)-(117,32),
  drawn before the clock; the handle covers what is left of x 77 (`sharpness_blade.hpp`).

## 10. Damage numbers

Enable **Damage numbers** in **Enhancements → Hunting** with OpenGL. Classic is first and selected initially.
The same six controls as Freedom Unite are saved per copy (see [launcher settings](07-launcher-ux.md)).
The Japanese and English copies use one program per edition. ULJM05800 runs with 32 MiB and NPJB40001 with
64 MiB. Each uses its own addresses. Only the rendering and menu settings are shared with Freedom Unite.

### Online hunts

**Damage numbers** selects the source automatically for each monster. Solo and on monsters controlled by
this client, the display uses measured damage. When another client runs a monster and the game skips the
normal damage update, the display can use the game's calculated hunter hit instead. Ownership can change
during a hunt and the player who posted the quest need not control the monster. **Only my damage** filters
this screen using the local player's quest slot, including slots 1 through 3.

The original game computes a scaled value when it records a hunter hit, even on a machine that skips the
later part counter write. The observations check that the same remote player still owns the monster
when the game takes the early return in that collision. They leave the game's registers, memory,
control flow and network messages alone. The number is a
local prediction, capped at the last known HP. A special damage bonus or a hit the owner never accepts can
make it differ from the actual loss. Only hunter attacks use this collision path.

Guests can also see the poison amount the game computes for a remote monster.
The guest's poison clock can start late. A tick is a prediction and does not confirm the owner's HP loss.
Both screens hide poison with **Only my damage** because the status does not identify an individual hunter.

### Observations

Regenerate each program with the normal command in section 4, adding `--region NPJB40001` for the HD Ver.
The preparation step verifies the original call and part counter in `game_task`, the corresponding caller in
`game_sub`, its stack frame, the calculation operands and the parent that supplies the collision point. If any
check fails it warns and builds without the observations. The temporary map includes the sibling program so
the recompiler still emits optional symbols for features such as the HD camera.

For the additional online observations, preparation looks for a unique owner test, a call using the same
scaling helper as the part counter, and the check that skips the write. Look for
`Verified online damage observations for <region>.` An unexpected layout or unreachable online observation
disables the additional path independently. A separate check follows the poison interval branch to the
amount store, immediately before the age advances. Look for `Verified poison observation for <region>.`
If that check fails the hunter observations remain usable. Regenerate both programs before using these changes.

- The two read-only task observations prefer the HP decrease, then the increase in the struck part's counter
  when HP has yet to change. Both are capped at remaining HP. A standalone notification can show an
  unclassified amount. A stale or mismatched contact cannot supply the next hit's grade.
- **Only my damage** requires agreement between the collision owner and the game's local player slot.
  Unconfirmed sources, companions, other hunters and poison ticks are hidden. A valid point is independent
  of ownership. A point that cannot be checked falls back to actor placement.
- The physical hit zone must reach 45 for a weak-point colour. Check the cutting and impact products or the
  bowgun calculation separately. Ambiguous hits keep the neutral colour. Critical indicators use the observed
  affinity multiplier when available. Some hammer hits arrive with a penalty already applied.
  The fallback checks exact input powers and the corresponding impact calculation. Beyond the
  original 31.5 and 11.25 cases it requires a matching local action and a known hit zone. For
  example, a spin finisher can carry 67.5 instead of 90 regardless of the preceding spin hits.
  This is an inference for observed moves. Other negative criticals may go unmarked.
  Bow and unusual ammunition paths have no dedicated classification.
- On the monster owner, poison uses the change in HP across a poison counter boundary, subtracting damage
  already observed directly. Coincident unobserved damage can still affect this measurement.
  A guest with a verified poison observation reads the game's stored amount and checks the monster,
  owner, active status, interval, age and profile. A repeated final store while awaiting synchronization
  produces no extra number. The guest ignores synchronized HP changes for that monster. The purple number
  pulses and follows the target in either case.

### Checking a change

With tests enabled, run `ctest --test-dir <build> -R '^mhp3_' --output-on-failure` after building. The suites
exercise both region maps, memory bounds, contact placement, grading, filtering, settings and poison using
synthetic data. The launcher tests cover all four disc IDs. A successful synthetic test cannot establish
that an edition's original quest code matches the expected operations.

Online, take turns attacking a small monster and a large monster. Toggle **Only my damage** on one
screen. Check for missing or duplicate numbers and any change to the other screen. Repeat with the
other player entering the area first. With `MHF_P3_COUNTS=1`, `online_layout` and `poison_layout` indicate
which observations were mapped. `scaled` counts hunter results sampled for monsters run by other players.
`remote` counts verified early returns, `remote_mine` the
local hunter's share and `remote_hidden` those excluded by the filter. For poison, compare
`poison_measured` and `poison_predicted` before filtering with `poison_hidden` and `poison_painted`.
The last counts labels projected at least once. Keep the target visible in both windows for this comparison.

For each program, verify the preparation message, start with the display off, enable it in a quest, change
styles and check both settings of the filter with a companion. Compare melee and bowgun placement. After
inflicting poison, stop attacking and watch the periodic losses. Check that changing areas clears the display.
`MHF_P3_COUNTS=1` prints aggregate counts on normal exit for local diagnosis. Keep game data and logs private.
