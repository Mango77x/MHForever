# 07 — Launcher, user experience, controllers and Steam Deck

The desktop's launcher. Android runs the same one in its own app: `19-android.md`.

## 1. Principles

- **Gamepad-first**: the whole launcher works with a controller (the Deck has no comfortable keyboard). Mouse and keyboard too.
- Fullscreen by default on Deck; resizable window on desktop.
- No jargon: "Add my copy", "Play", "Play with friends".
- No art from the series in the launcher UI, except the small icon read from the player's own copy and pictures the player chooses for the launcher (both stored locally, never shipped).

## 2. First-run flow

1. Welcome + notice: "You need your own copy of the game. This program contains and downloads none of the game's assets."
2. **Add game** → file picker (on Deck, SDL3's dialog / desktop portal; also "scan this folder").
3. Identification of the disc and its program → shows "Freedom Unite · Europe (ULES01213 v1.01) ✓" (or North America, ULUS10391) or an explained error.
4. **Prepare**: the installer checks the image, prepares the game's executable from it and, if the player wants, keeps a copy of
   the image, with a progress bar (§3b). The player never recompiles anything (model A); only model B would add local
   recompilation and compilation.
5. Play.

## 3. Screens

Library (cards per game/region), global settings (video, audio, controllers, network, language), per-game settings (toggleable
enhancements), multiplayer (create room / join with code), diagnostics (logs, "copy report").

## 3b. Implementation (2026-10-17)

The launcher is `launcher/`: a native host plus a web UI shown in the **system web view** (WebView2 on Windows,
WebKitGTK on Linux/Deck) through the header-only `webview` library (MIT). Qt was ruled out when the repository was GPL-2.0-only (it is GPL-3.0-or-later now); Dear ImGui could not reach the target visual/motion quality.

- **UI** (`launcher/ui`): React + TypeScript + Motion (spring animations, shared-layout transitions), Sora/Manrope fonts
  (OFL) bundled. `vite build` produces one self-contained `index.html` (scripts, styles and fonts inlined) that CMake
  embeds into the executable (`launcher/embed.cmake`), so the launcher never loads anything from the network. In a plain
  browser (`npm run dev`) a simulated backend in `bridge.ts` stands in for the native side.
- **Bridge**: native functions `mhf_getState`, `mhf_setSettings`, `mhf_setPseudonym`, `mhf_addGame`, `mhf_removeGame`,
  `mhf_pickExecutable`, `mhf_selectGame`, `mhf_play`, `mhf_copyText`, `mhf_exportIdentity` (Promises of JSON); events pushed with
  `window.__mhfEvent` (`verify`, `verified`, `verifyFailed`, `launch`, `exited`, `launchFailed`, `state`).
- **Regions (2026-10-26)**: every region of a game is its own program, because the recompiled code is the release's own:
  `mhfu` for Europe, `mhfu-us` for North America and `mhfu-jp` for Japan (CMake `MHF_MHFU_PROGRAM_NAME`;
  `package_release.py --game-us`, `--game-jp`), and the same for Freedom (`mhf1`...) and Freedom 2 (`mhf2`, `mhf2-us`).
  Portable 3rd has one, `mhp3-jp`, for its original and its English copies, and another, `mhp3-hd`, for the HD Ver.'s two;
  Dos has `mhdos-en`, for the English one.
  `plan_launch` picks the program by the disc of the chosen copy and names the one that is missing. With several copies in
  the library, the Library chooses which one Home, Game settings, Play and the save import work on (`mhf_selectGame`,
  stored as `selectedDisc` in `launcher.json`); Remove takes only that copy out. A right click on a card
  (its ⋯ button, a long press on a touch screen, or Y on a controller) has Game settings, Controls and Remove from library,
  which asks first: the player's file, saves and settings stay, and only what the launcher made for that copy is deleted.
- **Settings (2026-10-26)**: Home's **Game settings** are per copy (video, audio, controls, saves, the copy's files), titled with
  the game and its region tag, e.g. "Monster Hunter Freedom Unite (NA)": the Japanese release has other controls. A **Back**
  button above the title returns to Home with the same copy selected, as B or Escape do (issue #179).
  They live in `launcher.json` under `gameSettings.<DISC_ID>` and start from what `settings` already held, so an older file
  loses nothing; control changes made in the game's own menu go to the copy that was started. The launcher's **Settings**
  keep what is shared: profile, whether to keep a copy of the disc image, and About.
- **Language (2026-10-28)**: each copy also has a language (Ask / EN / FR / DE / ES / IT) in its Game settings. *Ask* is the
  original behaviour: the game opens its own language screen at every start. Picking one sends `--language` to the game,
  which starts in it and answers that screen itself (see `06` §8), so the player never sees it. Japanese copies have no
  such setting: their disc speaks only Japanese and has no language screen, so the section is hidden and no flag is sent.
- **FUComplete (2026-11-08)**: a Japanese image the player patched with FUComplete is its own copy (ULJM05500-FUC,
  "Freedom Unite (FUComplete)", program `mhfu-fuc`, `06` §2.1). Its Game settings add a FUComplete section (saves
  region, field of view, starting camera height, Dos themes, hunting horn tweak, early Lao kill, Guildhall chest and drink).
  Before each start the launcher fills `PSP/SAVEDATA/FUCDAT` from the image when it is missing and writes those choices
  into its `CONFIG.BIN`; "Show true weapon values" switches FUComplete's own true raw display instead of
  `--true-weapon-values`, and FUComplete's minimap size stays at its default.
- **Native host** (`launcher/native`): `launcher.cpp` keeps `launcher.json` in the per-user data folder (§7):
  pseudonym, identity seed, settings, library, stats. Adding a copy reads PARAM.SFO (`platforms/psp/tools/param_sfo`)
  and compares the game's program with `games/*/regions/*/region.toml` (catalog generated at configure time; identification
  data only; *Checking a copy*, below). Launching runs `mhfu(.exe)` next to the launcher with the settings as flags (`--scale`, `--fullscreen`,
  `--texture-filter`, `--smaa`, `--pack-mipmaps`, `--anisotropy`, `--projected-shadows`, `--no-whole-map-shadows`, `--shadow-quality`, `--shadow-darkness`, `--widescreen`, `--fps`, `--fps-counter`, `--true-weapon-values`, `--fast-supply-box`, `--fast-transitions`, `--hide-helmet`, `--give-any-item`, `--quest-return`, `--send-all-to-box`, `--key-quests`, `--loadouts`, `--weapon-tree`, `--weapon-tree-all`, `--hall-chat`, `--smithy-browse`, `--smithy-layout`, `--horn-songs`, `--music-volume`, `--sfx-volume`, `--name`, `--language`), logs to `game.log`, and records that copy's play time and
  sessions. The game also needs the prepared executable: the installer produces it (below); developer builds can instead use
  `../exe/<DISC_ID>_EBOOT.BIN` (or one next to the ISO), checked against `dev_executable` in region.toml.
- **Friend code**: the first 80 bits of SHA-256 of the player's Nostr public key, which is derived from a random identity
  seed made locally (`08-multiplayer.md` §4.1); the backup file carries the seed.
- **Input**: mouse, keyboard (arrows/Enter/Esc) and gamepad (Gamepad API: D-pad/stick move focus spatially, A selects,
  B goes back; menus, drawers and dialogs trap focus via `data-nav-scope`). `prefers-reduced-motion` is honoured.
- **Windows details**: dark title bar (DWM), WebView2 background colour set before creation (no white flash), message
  if the WebView2 runtime is missing; the game starts without a console window.
- Tests: `launcher_core` (hashes, JSON, PARAM.SFO, settings, identity persistence, `launcher.json` surviving a failed write;
  copies of older launchers checked again; with `MHF_TEST_ISO` it verifies a real copy, never in CI) and `launcher_install`
  (installer and the check of a copy, on synthetic images). The UI was checked with screenshots in Chromium and WebKitGTK.
- **Installer (2026-10-19)**, modelled on the first-run installer of TeamGDB/Yakumo (its issues #26/#27/#28, PR #35): adding
  a copy also *sets the game up* from the image, so a player needs nothing but the disc image. Code: `launcher/native/install/`.
  - *Per-user data* (`data_dir`): `MHF_DATA_DIR`, else `%APPDATA%/MHForever` or `$XDG_DATA_HOME/MHForever`
    (`~/.local/share/MHForever`); layout `games/<DISC_ID>/executable.elf` and, when the image is copied, `image.iso`.
    Executable lookup order: the path set in Settings, the per-user folder, then the developer layout (`../exe`, next to the ISO).
    `launcher.json` lives in that folder too (an old one next to the executable is copied once); `game.log` is written in the release's `app/` folder (next to the launcher in a development build or a folder without `app/`); saves live in `<Documents>/MHForever/saves/<DISC_ID>` (`install::user_saves_dir()`, `MHF_SAVES_DIR` overrides), imported once from the old `<launcher>/memstick`. Settings → Storage → **Saves folder** picks another folder (`savesFolder` in `launcher.json`; "Use default" goes back): every game's saves are copied there, a game that already has saves in the new folder keeps them, and nothing is moved or deleted. Only the games' own folders (named by a disc id the launcher knows) are copied, since players keep their saves in folders other programs use too (issue #151); a folder inside the current one, a folder around it and a `PSP/SAVEDATA` folder are refused.
  - *Executable preparation* (`executable_preparation`): reads `PSP_GAME/SYSDIR/EBOOT.BIN` from the image, accepts it only if
    its size and SHA-1 equal `[encrypted_executable]` in `region.toml`, then refuses any output whose SHA-1 is not
    `[dev_executable]`'s. Two more files are the same program: another print's executable, signed differently and listed in
    `[[other_prints]]` (Freedom 2's Asian print), and the plain ELF that other tools leave in an image. Both are accepted by
    size and SHA-1, and only when the ELF is `[dev_executable]`'s `elf_size` and `elf_sha1`; the signature after it is left
    blank. A file that is not listed is never decrypted. The decryption itself is a replaceable `Decryptor`; `builtin_decryptor()` (`prx_decryptor.cpp`) wraps PPSSPP's PRX
    decrypter (`third_party/ppsspp_prx`) and rebuilds the signed-ELF layout (plain ELF + `FFEEDDCC` marker + the last bytes of
    the original file). Verified on the EU disc: output is byte for byte `[dev_executable]` (SHA-1 `04b60ee7…`).
  - *Setup flow* (`installer`): checks the image (compressed CSO/ZSO, not an image, another revision, damaged), prepares the
    executable, and with the **Keep a copy of my disc image** setting checks free space and copies it under a temporary name
    with progress. Nothing partial is left behind on failure. Removing a game deletes only what the installer stored.
  - *Checking a copy* (`program_check`, 2026-12-24): a copy is judged by the program MHForever recompiled, not by the whole
    image, so another edition, a re-dump, a padded image or one without its firmware update is still **Copy verified**.
    Compared are the executable and the code overlays in `DATA.BIN`: `[code_overlays]` in `region.toml` has the files that
    hold them and one SHA-1 of their code, each overlay's header and text one after another. An overlay's data and every other
    file are not compared: the game reads them from the disc, so texts and pictures may differ. On the PS2 the executable is
    the disc's boot file and the overlays are in `DATA.BIN`'s second archive; for a 3DS cartridge its code is compared with
    the release's and the update's, and for a Wii U `.wua` the program (`.rpx`) of the game in it. It takes a second or less. The result is `verification` in `launcher.json`:
    - `verified`;
    - `different`, shown as **Unknown version**: another program, so parts of the game may not work;
    - `incomplete`, shown as **Incomplete image**: the image is cut short or its files cannot be read;
    - `unverified`: not looked at yet, or its file is not there. Nothing is shown.

    The launcher checks the library again when it starts (`recheck_copies`, on a thread of its own; `--list` does it too).
    `checked` keeps the check's version and the image's size and date, so a copy is read again only when one of them changes.
    Launchers up to 0.20.1 compared the whole image with one known dump and never looked again; their copies get their state
    here. When the check changes, raise `kCheckVersion` in `launcher.cpp`. `MHF_TRACE_COPY=1` prints the values found in an
    image, which is how a new region's are measured. `[[accepted_dumps]]` only records the images the maps were made from.
  - `MHForever --install <image.iso> [--in-place | --copy]` runs the same setup without the window (Windows borrows the
    parent console).
- **Release packaging (2026-10-19, Linux 2026-10-22)**: `scripts/package_release.py` assembles the Windows zip and the Linux
  tarball (launcher, game program, free fonts, licenses and the platform's player README) and refuses anything that looks
  like game data. Windows archives keep `dist/PLAYER_README.txt`; Linux archives use `dist/PLAYER_README_LINUX.txt` and
  keep the execute permission of the programs (launcher, `mhfu`, `mhfu-us`, `mhfu-jp`, `mhfu-fuc`, `mhf1`, `mhf1-us`, `mhf1-jp`, `mhf1-fdx`, `mhf1-fdx-us`, `mhf1-fdx-jp`, `mhf1-fdx-en`, `mhf2`, `mhf2-us`, `mhp3-jp`, `mhp3-hd`, `mhdos-en`, `mhf_3ds_play`).
  `scripts/release/release.py` runs the whole release around it: builds, packages, checks and publishes (the Android app too,
  `19-android.md` §3).
- **Linux integration**: `cmake --install build/linux-clang --prefix ~/.local` installs the launcher and the game (when it
  was built) in `bin/`, the fonts next to them, and `packaging/linux/MHForever.desktop` plus the icon in the desktop's
  folders. The launcher embeds the icon and sets its application name, so the task bar and alt-tab show MHForever even
  when the archive is run without installing it.
- **Mods (2026-12-26)**: Game settings → **Mods**, for the PSP and the 3DS games: *Add a file…* and *Add a folder…*, a switch, the order, and
  for equipment what it replaces. Achievements are paused while a mod is on. [23-mods.md](23-mods.md) has the details.
- **Texture packs (2026-10-30)**: Home's **Game settings → Texture pack** takes an HD texture pack in PPSSPP's format
  (`platforms/psp/frontend/texture_pack.hpp`) for that copy of the game, kept with its other settings
  (`gameSettings.<DISC_ID>`: `texturePack`, `texturePackEnabled`, a one-line summary). *Choose a pack…* reviews the folder
  first (`review_texture_pack`): the pack inside it (its own folder, a `MAIN` inside it, PPSSPP's `PSP/TEXTURES/<id>`), the
  ini the copy's release uses, its textures and missing images, the images' size and the pack's warnings; nothing changes
  until the player chooses **Copy into MHForever** (to `<data>/textures/<DISC_ID>`, through a hidden `.incomplete-...`
  folder so the pack in use stays until the copy is complete; the copy before is kept in `textures/.backup/<time>`; it needs
  the pack's size plus 64 MB free, shows its progress and can be cancelled) or **Use it where it is** (nothing copied; if the
  folder moves, the game is started without it). A switch turns it off and on; *Remove* forgets a pack used where it is
  and, after a confirmation, deletes MHForever's copy. The game gets `--texture-pack <folder>` and chooses the ini for its
  own release. Without the window (Steam Deck), `MHForever-cli --texture-pack <folder> | on | off [--disc <id>]` reviews
  the folder the same way and uses the pack where it is; `off` and `on` work the switch (2026-11-22). Dos takes packs in
  PCSX2's format instead, which have no ini: any folder with a pack's images (2026-12-27). With a pack chosen, two filtering choices follow it (2026-11-11): **Mipmaps** (`packMipmaps`, off by
  default: images are drawn as PPSSPP draws them, sharp far away with some shimmer; on, mip levels are made for images
  that ship none, softer far away without shimmer; passed as `--pack-mipmaps`) and **Anisotropic filtering**
  (`anisotropy`: Off, 2x, 4x, 8x or 16x, 16x by default; passed as `--anisotropy N` when not 16). Both go to the game
  with the pack only; the in-game menu's Video tab changes both while playing (mipmaps upload the pack's images
  again) and the launcher keeps what was chosen there (`option.packMipmaps`, `option.anisotropy` in the controls file).
- **Text font (2026-11-14)**: Game settings > Video > **Text font** takes a TrueType or OpenType file of the player's for
  that copy (`set_text_font`: the file is checked by its first bytes, copied to `<data>/fonts/<DISC_ID>` and kept as
  `textFont` / `textFontName` in `gameSettings.<DISC_ID>`); **Default** goes back to Liberation Sans with Kaneda's HD
  text and deletes the copy. The game gets `--font <file>` (every PSP game program), draws the
  text from that font, sharp at any resolution, and takes the characters it lacks from Liberation Sans and Noto Sans JP;
  Kaneda's glyphs, made for Liberation Sans, are left out. `MHForever-cli --font <file> | default [--disc <id>]` does
  the same without the window.
- **Projected shadows (2026-11-11)**: set in the in-game menu's Video tab (docs/05-runtime-hle.md) and kept per copy:
  `projectedShadows` (off by default, `--projected-shadows`), `wholeMapShadows` (on by default, `--no-whole-map-shadows`
  when off), `shadowQuality` (0 low by default, 1 medium, 2 high; `--shadow-quality N` when not 0) and `shadowDarkness`
  (0..100, 50 by default; `--shadow-darkness N` when not 50). The launcher reads them back from the controls file
  (`option.projectedShadows`, `option.wholeMapShadows`, `option.shadowQuality`, `option.shadowDarkness`); the last three
  travel even while the shadows are off, so turning them on in the game finds them as they were.
- **Widescreen (2026-11-11)**: **Game settings → Video → Widescreen** (`widescreen` per copy, off by default, passed as `--widescreen`): in a window or on a screen wider than the PSP's, the 3D fills it with a wider view and the 2D keeps its shape (`05-runtime-hle.md`, GL backend). The in-game menu's Video tab turns it on and off while playing (GPU renderer only) and the launcher keeps it (`option.widescreen` in the controls file).
- **HUD scale (2026-11-02)**: **Game settings → Video → HUD scale** (100% down to 50%, steps of 10; `hudSize` per copy,
  passed as `--hud-size`) shrinks the hunting HUD into its corners; the in-game menu's Video tab has the same choice for the
  session. Every PSP game has it (Portable 3rd since 2026-12-24). Only the quest HUD is sized: scaling the menus was tried and dropped (`05-runtime-hle.md`, HUD scale).
- **Hunting horn songs (2026-11-02)**: **Game settings → Enhancements → Hunting → Show hunting horn songs** (off by default; `hornSongs` per
  copy, passed as `--horn-songs`) lists the songs the hunter's horn can play over the quest HUD (`06-mhfu-module.md` §9).
  Its position (`hornSongsPlace`, `--horn-songs-place`): next to the horn's note sheet (default), top middle, under the
  name plates, bottom left, or `custom:X,Y`. The in-game menu picks the position or drags the list anywhere;
  the game writes the choice to the controls file and the launcher keeps it. The Enhancements section also holds **Skip intro**
  (`skipIntro`, `--skip-intro`, off by default: the boot goes from the memory stick check straight to the title screen,
  without the violence notice, the logos and the opening movie; issue #106), **Show true weapon
  values** (`trueWeaponValues`, `--true-weapon-values`), **Fast transitions** (`fastTransitions`, `--fast-transitions`, off by default), **Hide helmet** (`hideHelmet`, `--hide-helmet`, off by default), **Give any item** (`giveAnyItem`, `--give-any-item`, off by default; the PSP games), **Send all to Box** (`sendAllToBox`, `--send-all-to-box`, off by default), **Return from Quest** (`questReturn`, `--quest-return`, off by default), **Key quest labels** (`keyQuests`, `--key-quests`, off by default), **Item and equipment sets** (`loadouts`, `--loadouts`, off by default; SELECT in an item box's menu opens their screen, drawn with the game's windows), **Weapon tree** (`weaponTree`: 0 off, the default, 1 the weapons the hunter has discovered, `--weapon-tree`, 2 all of them, `--weapon-tree-all`; Create Weapon opens a class tree, Improve Weapon opens the equipment box before showing the selected weapon's tree), **Hall chat** (`hallChat`, `--hall-chat`, off by default; `08-multiplayer.md` §4.4b), **Fast supply box** (`fastSupplyBox`, `--fast-supply-box`,
  off by default: the supply box takes the next button 2 frames after a take-out instead of 30), **Browse
  with panels open** (`smithyBrowse`, `--smithy-browse`, off by default: the smithy's lists scroll with the materials
  or Info panel open), and under it, once that is on, **Smithy: improved layout** (`smithyLayout`, `--smithy-layout`,
  off by default: with Info open, Info on the left, the list with the materials on the right), and **Analog camera**
  (`analogCamera`, `--analog-camera`, off by default: the right stick turns the camera as fast as it is pushed and tilts
  it smoothly from the game's lowest view to its highest, and moves the aim of a bow or a bowgun in the same way; while it is on, **Analog camera turn speed** and **tilt speed**
  (`analogCameraTurnSpeed`, `analogCameraTiltSpeed`, 50% to 200% in steps of 10, passed as `--analog-camera-turn-speed`
  and `--analog-camera-tilt-speed` when not 100%) set how fast a full push goes, and **Analog aim speed** (`analogAimSpeed`,
  20% to 200% in steps of 10, `--analog-aim-speed` when not 100%) how fast it moves the aim), and **Mouse camera** (`mouseCamera`,
  `--mouse-camera`, off by default and independent of the analog camera: the mouse turns and tilts the camera, and aims a bow or a bowgun, held in the game window with its pointer
  hidden while the game has the input; the in-game menu, a system dialog or another window lets it go) with **Mouse
  sensitivity** (`mouseCameraSpeed`, 25% to 300% in steps of 25, `--mouse-camera-speed` when not 100%); both cameras, and aiming with them, are in every PSP game and in Dos. A 3DS game has the analog camera with its speeds and, on a computer, the mouse sensitivity; it needs no Mouse camera setting, as its mouse turns the camera while the right button is held), **Sharpness gauge**
  (`sharpnessGauge`, `--sharpness-gauge`), **Gathering assistance** (`gatheringAssistance`, `--gathering-indicators` and
  `--auto-gathering-tools`) and **Hold to gather** (`holdToGather`, `--hold-to-gather`), all three off by default and
  described in `06-mhfu-module.md` §9. Freedom, Freedom 2 and Portable 3rd show the section with Hold to gather, Sharpness
  gauge, Hall chat, Skip intro, Fast transitions and Fast supply box. The game's options live there, Video keeps the picture's.
- **Updates (2026-10-29)**: when the launcher starts (Settings > About > Check for updates, on by default) it asks GitHub for
  the latest release; when it is newer, Home offers "Update now". The launcher downloads the archive for its system with the
  system's `curl` (a connection that breaks or stalls is made again and goes on from where it stopped, also after "Retry
  update"), checks it against the SHA-256 GitHub computes for every release asset (nothing to publish besides the
  archives), unpacks it with the system's `tar` (both ship with Windows 10 and 11) and puts its files in place: each one it
  replaces is kept at its original relative path under `.mhforever-update-backup/files`. The next start removes that
  directory after a completed update. An install error triggers rollback. If the update is interrupted or rollback fails,
  the launcher preserves the remaining backups. On the first start with a packaged file list, legacy adjacent
  `.old` backups are removed only if the corresponding regular file is shipped and present. Other `.old` files
  are left alone; a personal backup named exactly like a shipped file's legacy backup cannot be distinguished.
  The migration is marked complete once, so later personal backups are not removed.
  `MHForever --update` does the same without the window; `MHF_UPDATE_URL` points the check at another release description
  (tests use a `file://` or `http://127.0.0.1` one). Saves and settings live outside the program folder, so they are never touched.
- **Graphics card (2026-12-28, `graphicsCard`: `auto`, `high` or `low`)**: on Windows OpenGL draws with the card the system
  gives the program, and on a PC with integrated graphics and a card of its own that was sometimes the first: a player had
  30 fps instead of 120. The games now ask the drivers of NVIDIA and AMD for the card (two exported names in
  `core/host/sdl_host.cpp`). Game settings > Video has the choice on a PC with more than one card, the same for every game.
  High performance and Power saving are written at every start to Windows' own setting for that program
  (`HKCU\Software\Microsoft\DirectX\UserGpuPreferences`, by full path, so a release in another folder gets it too);
  Automatic writes nothing, and takes back what the launcher wrote. The names come from DXGI, the faster first
  (`launcher/native/graphics_cards.cpp`). When a game ends, the launcher looks in `game.log` for the card it drew with and
  says so if it was not the faster one. `MHF_GRAPHICS_CARDS="one|other"` stands for the cards, to try it on a PC with one.
- **Show my game on Discord (2026-12-25, `discordPresence`, on by default)**: while a game runs, the player's Discord
  profile says "Playing MHForever" with the game, its edition when it has a name of its own (FUComplete, Freedom DX, HD
  Ver.), its picture and the time played (`launcher/native/discord_presence.cpp`). The launcher does it, not the games: it
  stays open until the game ends, with a window or with `--play`, so one connection serves every console. It writes to the
  Discord program on the same computer, through the named pipe `discord-ipc-0`..`9` (Windows) or the socket of that name
  in `XDG_RUNTIME_DIR` or the temporary folder (Linux; also inside the folders of Discord's Flatpak and Snap). Nothing
  goes anywhere else, and there is no token: the application id is public. Without Discord it tries again every 15
  seconds. Discord removes the activity when the connection closes. The pictures (`logo`, `freedom`, `freedom_2`,
  `freedom_unite`, `portable_3rd`, `dos`, `4_ultimate`) are uploaded to the application on Discord's developer site, and
  a new game needs one there and a line in `discord_activity`. Android's Discord offers no such connection.
- **Library scenery (2026-11-24)**: Home's hero and each Library card draw the game's own original, abstract scenery:
  Freedom a blue mountain valley, Freedom Unite a brighter green one, and any other game the same mountain range
  tinted from its own icon. No art from the series is shipped (§1), and copies of different games no longer share
  one fallback picture.
- **Game artwork (2026-11-24)**: the card shows the small `ICON0.PNG` from the player's own copy as a rounded badge;
  a copy without an icon shows no badge or frame at all, and **Show game icons** (Settings > Game artwork) hides it for
  players who want a clean picture. In **Settings > Game artwork** the player can choose a cover for the Library card
  (3:4) and a banner for Home (12:5), each in a crop/pan window. Both are written as image files in the launcher's data
  folder (`art/<discId>-cover.jpg` and `art/<discId>-banner.jpg`, at most 2 MiB each) and stay on that computer;
  `launcher.json` only keeps whether they exist and a version, so settings changes stay small and the UI fetches each
  picture once. **Use my artwork** (Settings > Game artwork, the default) shows them; off keeps the drawn scenery. The
  crop window also works with a controller: stick/D-pad moves, triggers or the right stick zoom, A saves, B cancels,
  X removes and Y picks a file; the pad hints appear only after controller input. The card edge follows the picture's
  own tone when there is one, otherwise the game's icon accent. Nothing is bundled in the repository.
- **SteamGridDB artwork (optional, BYOK)**: players who enter their own personal API key from `steamgriddb.com`
  (Preferences > API) under **Settings > Game artwork** can download the highest-rated static, SFW covers (600x900
  vertical grids) and banners (landscape heroes) automatically without bundling any artwork or shared keys. Each
  `games/<id>/game.toml` declares its numeric `steamgriddb_id`, and individual `region.toml` files can override it
  (for example FUComplete, falling back to the parent game ID when an asset is missing) while matching artwork
  language per region (`en` for Western and English-patched copies, `ja` for Japanese copies) and preserving
  SteamGridDB's popularity ranking. When **Auto-download artwork** (`autoFetchArtwork`,
  on by default once a key is saved) is enabled, adding a copy downloads any missing cover or banner in the background
  without overwriting artwork the player set manually. **Download artwork** fetches missing covers and banners across
  all installed copies, and each copy's **Download** button refreshes its cover and banner. Downloads run through the
  system's `curl` (matching the updater); the key stays in local `launcher.json`, is passed to `curl` only via a
  short-lived private `-K` config file on API requests (never on CDN image downloads, logs or `--list`), and images
  larger than 2 MiB are re-encoded to JPEG locally. Headless CLI parity: `MHForever-cli --set steamGridDbApiKey=-`
  (reads from stdin to stay out of shell history), `--set autoFetchArtwork=true|false`, and
  `--fetch-artwork [<disc id>] [--force]`. `MHF_STEAMGRIDDB_URL` overrides the API base URL for offline tests
  (`file://`).
- Still to do: signed updates, an AppImage or Flatpak, moving the per-user folder (the saves folder can already be moved,
  Settings > Storage).

## 3c. The in-game menu (decided 2026-10-22)

**Escape** (or the controller's guide button) opens a menu drawn *inside the game window*, across the whole screen,
over the paused game. The PSP games run on behind it while their ad hoc network is up, because a paused game drops out of
an online quest (from 0.6 to 0.26.0 they never paused; players asked for it in solo quests). The game is seen behind the
menu, blurred and darkened, filling the window (cropped, never stretched). Since
2026-10-29 the menu is made for the mouse first (the owner found the keyboard-first one hard to use): the sections sit in
a sidebar on the left with "Back to the game" at its foot, the selected section's rows fill a panel on the right with a ×
in its corner, and every option is on screen (chips for the resolution and the frame rate, switches, sliders with their
value, cards for the Online section's public or private halls). Its colors and letters are the launcher's (Manrope and
Sora, inside the program: `overlay/launcher_fonts.hpp`). It is not a second window and not
the launcher: the launcher stays what it is, the screen where you add games, set them up and press Play. A first attempt
that stretched the launcher's own window over the game was dropped on purpose: laying one window over another (focus,
fullscreen, resizing, closing the game while it is up) is fragile on Windows and impossible on the Steam Deck's game
mode, where no second window can be shown.

**Comparing video settings.** With a GPU renderer (OpenGL, or Vulkan with `--renderer vulkan`, whose results start with
"Vulkan"), open **Video → Measure frame pacing**. The menu closes.
Play the same stretch of a quest for ten seconds, then reopen Video. Change one setting (for example, projected
shadows), repeat the route and compare **Previous** and **Latest**. Opening the menu early ends the run at the
last recorded frame. Both results stay in the menu until the game closes. **Copy results** puts the settings
and figures on the clipboard as plain text for a performance report.

The measurement starts at the first successful gameplay buffer swap and ends on the first swap at or after ten
seconds. It includes interpolated pictures and excludes menu redraws. Average fps counts completed intervals
per elapsed second. P99 is the time within which 99% of intervals finished, and worst is the longest interval.
The interpolation count tells how many measured intervals ended with an in-between picture. These are host swap
times, so the monitor's scanout and the game's simulation rate are separate measurements. The last figures say what
holds the speed back: the CPU time of the game's thread and of the drawing thread, each as a share of one core, and how long
a swap takes on average, which grows when the GPU cannot keep up. The Vulkan renderer also says what its swap is made of
(`05-runtime-hle.md` §6).

**FPS counter** (`fpsCounter`, `--fps-counter`, Freedom Unite, off by default): the pictures put on the window per second,
in-between ones included, in the window's top right corner, worked out again every half second (`fps_counter.hpp`). The
OpenGL renderer draws it with the picture; it is hidden while the in-game menu is open.

- Sections: **Game** (back to the game, quit with a confirmation), then the launcher's game settings with the same names,
  order, words and look (`core/overlay/settings_page.cpp`, 2026-12-25), without what only applies before the game starts:
  **Video** (internal
  resolution 1x to 10x, frame rate 30 to 180 fps, fullscreen, texture filtering, anti-aliasing (SMAA), fps counter (Freedom Unite), HUD scale), **Enhancements** in the launcher's parts (Hunting, Village and hall, Smithy,
  Faster start), **Texture pack** when one is in use, **Controls**, **Audio** (music, sound effects), and **Online** when a server
  is set. Enhancements changes, while playing, the ones whose hooks read a switch every
  time (`Frontend::add_enhancement`): true weapon values (not for FUComplete, which has its own), fast supply box, the
  sharpness gauge, gathering assistance, hold to gather, the analog camera with its turn, tilt and aim speeds and the mouse camera with its sensitivity, and the hunting horn songs on or off. The controls file
  carries them back to the launcher (`option.<setting>=`, `horn-songs=`, and `hud-size=` for the Video section's HUD
  scale), which keeps only those settings. The smithy options, the language and FUComplete's own options stay in the
  launcher: the smithy's instruction patches are fixed when the game starts, and the others apply before it does.
  The keyboard and the controller still do everything: Q / E, Tab, PageUp / PageDown or the shoulder buttons
  change section; Left from a row (or before a choice's first option) goes to the sidebar, where Up/Down pick the section
  and Right goes back; arrows or the D-pad / stick move between rows and through a row's options and buttons, Enter or A
  selects, Esc or B goes back (and, at the top, closes the menu). A focus ring and the key hints show only while keys or a
  controller are used; moving the mouse hides them.
- Joining a friend's room (Online): a click in the field (or Enter on it) and the keyboard types the code (Enter joins,
  Esc stops); with a controller A pops up a small keyboard under the field, the 32 characters a room code can hold plus
  Delete and Join (B closes it; the keyboard types meanwhile too). Paste takes the code from the clipboard.
- The server (Online): chips for the servers the launcher offers (and the one typed there, if another). The change
  waits until it cuts nobody off: at once in the village, after leaving the hall or the quest otherwise
  (`14-rooms-and-friends.md` §3.4). A room code works on any server, so friends in a room pick the same one.
- `core/overlay`: `Painter` (shapes and anti-aliased text with letter spacing, in the launcher's colours, CPU,
  console-independent), `Menu` (sections and rows: button, slider, toggle, choice, binding, banner with buttons, text
  field, note; the navigation, and the mouse targets of `MenuLayout`) and `MenuRenderer`. The system dialogs
  (`DialogOverlay`) draw with the same `Painter`. The look follows the launcher: rounded panels and cards, one amber accent.
- The frontend (`platforms/psp/frontend`) owns what the menu does: while the menu is up the game gets no
  input (no button stays pressed) and waits, with its clock and its sound (`pause_behind_menu`, `Runtime::hold_time`), so
  a setting that changes the picture shows when it goes on. Online (`Runtime::adhoc_in_use`) it keeps running and changes
  apply at once. A dialog open in the game takes Escape first (it cancels the dialog).
- The GL backend, while the menu is up, draws the game's pictures as they come, and the last one again whenever the
  display refreshes with nothing new: it shrinks each picture to a small target, blurs it (three Gaussian passes, wider each time), and draws it over the whole window darkened, with the
  menu image (letterboxed to 16:9) on top. The Vulkan renderer does the same (`05-runtime-hle.md` §6). Changes from the menu reach the drawing thread through `LiveSettings`: the
  **internal resolution** redraws every render target at the new size when the next picture starts (what was on them is
  scaled, not lost) and the **frame rate** changes the number of in-between pictures from the next flip.
- `core/link` (a local link between the game and the launcher: loopback, per-launch token, lines of text) is built
  and tested but nothing uses it: friends, rooms and invites, which it was meant for, go through two files instead
  (`--friends-file`, `--friend-actions-file`; `14-rooms-and-friends.md` §4.3).
- The mouse works too: the cursor is shown while the menu is up; hovering a row selects it, a click picks a tab, presses a
  button, flips a toggle or steps a choice (left half back, right half forward), a click or drag on a slider's track sets
  its value, and the wheel changes the value under the pointer or else the tab. Positions come from
  `MenuRenderer::layout`, the same ones the menu is drawn at.
- The Online tab (when a server is set; `14-rooms-and-friends.md` section 3.4): Halls Public / Private room, the room
  code with "Copy the room code", "Use the room code you copied" (from the clipboard) and "New room code", and a line
  that says when the change applies, and the server. The room and the server the player ends with go back to the
  launcher through the same file as the bindings (`room=`, `server=`).

### Freedom Unite and Portable 3rd damage display

The launcher and the in-game menu offer the same per-copy settings for Freedom Unite (including Portable 2nd G and
FUComplete), Portable 3rd and Portable 3rd HD Ver. Each translation remembers its own settings. Turning on
**Damage numbers** reveals the other controls. The launcher reads changes on return from the game. It sends
the saved preferences on the next launch, including the style and sliders when the master switch is off.

**Damage numbers** works in solo and online quests. Each game uses its usual measurements for monsters
it controls. When another player's game controls a monster, your game may skip its usual damage update.
The display then uses the local hit calculation automatically where available. This prediction can differ
from the HP loss that the other game accepts. Older `damageCalculated` settings have no effect.

| Setting | Default | Game argument |
| --- | --- | --- |
| Damage numbers | Off | `--damage-numbers` |
| Only my damage | Off | `--damage-only-mine` |
| Number style | Classic | `--damage-style` (1 Classic, 0 Modern) |
| Number size | 100% | `--damage-size` (30–300 in steps of 5) |
| Duration | 900 ms | `--damage-duration` (400–2000 in steps of 100) |
| Spread | 80% | `--damage-spread` (0–200 in steps of 10) |

## 4. Bundled toolchain (only for model B; not needed with model A)

| Option | Approx. size | Pros | Cons |
|---|---|---|---|
| **`zig cc`** | ~41–50 MiB (Linux) | Embedded Clang, libc shipped as sources, static binary, cross-platform | Depends on Zig versions; validate with C++20 |
| Minimal LLVM/Clang + lld + headers | 100–400 MiB | Full control | Heavy; Windows needs SDK/CRT |
| Ask the user to install a compiler | 0 | Simple | Unacceptable for "anyone" and for Deck |
| Compile in the cloud | 0 client-side | Fast | We would effectively distribute the derivative: **rejected** |

## 5. Input (`core/host`)

- **SDL3 Gamepad API**, with SDL's own controller mappings. Loading `gamecontrollerdb.txt` (the community's database) for
  unusual pads is an idea, not done.
- **Steam Input**: when the player adds the launcher to Steam as a non-Steam game, Steam exposes a virtual pad (XInput-like). We
  must work well with it: do not fight `SDL_GAMECONTROLLER_IGNORE_DEVICES`, show generic glyphs if the type is unknown. Gyro through
  Steam Input has known limitations in SDL; do not depend on it.
- **Default PSP → modern controller mapping** (Xbox / PlayStation):
  - Left stick → PSP analog. D-pad → D-pad.
  - Face buttons: △/Y, ○/B, ×/A, □/X by physical position (option to swap confirm/cancel per region).
  - L/R → LB/RB (LT/RT configurable too).
  - START, SELECT → Menu/View.
  - **Right stick → D-pad** (FU's "claw" camera) with configurable deadzone and repeat. Level 1 is implemented; level 2 (analog camera) is the Analog camera setting.
- Keyboard: every button of the pad answers to a physical key, and the player changes them in the launcher
  (**Game settings → Controls → Edit controls → Buttons**), not by editing a file; **Mouse camera** lets the mouse turn the
  camera and aim.
  - A binding is a UI Events code (`KeyK`, `ArrowLeft`, `Space`...): it names the key's position, not the character
    printed on it, so WASD stays where a player expects it on AZERTY or QWERTZ.
  - The bindings live in `launcher.json` under `settings.keys` (16 actions) and the launcher passes them to the game with
    `--keymap "south=KeyK,east=KeyL,..."`; `core/host/keymap.*` turns them into SDL scancodes. An unknown code falls back
    to that button's default and is logged; an empty value is a button with no key at all.
  - Defaults: K/L/J/I face buttons, Q/E L/R, Enter Start, Backspace Select, arrows D-pad, WASD analog stick.
    In the launcher, Backspace or Delete removes a binding and a key already in use is swapped with the other button.
  - Two keys belong to the game and cannot be assigned: **Escape** (in-game menu) and **F11** (fullscreen).
  - Mouse buttons bind like keys (2026-11-11): `Mouse1` (left), `Mouse2` (right), `Mouse3` (middle), `Mouse4` and `Mouse5`
    (the side buttons), assigned by clicking while the launcher or the in-game menu waits for a key. They count while the
    mouse is over the game window.
- Controllers: every button of the pad also answers to a button of the player's controller, chosen in the same place
  (the same tab, which has a Keyboard / Controller switch).
  - A source is an SDL gamepad name (`south`, `left_shoulder`, `left_trigger`, `dpad_up`...): the position of the button on
    a standard layout, so Xbox, PlayStation and Switch pads behave alike. A binding is one source or several joined with `+`
    (any of them presses the button); the defaults keep L and R on both the shoulder button and the trigger.
  - `settings.pad` in `launcher.json` (12 buttons plus `stick`: `left`, `right` or empty) is passed with
    `--padmap "south=south,left_shoulder=left_shoulder+left_trigger,...,stick=left"`; `core/host/padmap*` resolves it.
    In the launcher the controller's own navigation pauses while a button is recorded; Backspace or Delete removes a source,
    Esc cancels, and a source already in use is swapped. The Guide button is never offered (it opens the in-game menu).
  - Per-controller profiles, deadzones and sensitivity are pending (the mouse camera is done, 0.9.4); rumble optional (the
    PSP has none).
- **Actions** (`core/host/actions.*`): in a game that lists what its hunter does (`core/host/game_actions.cpp`; every
  game has its list), keys, mouse buttons, the wheel and controller buttons are bound to that instead of to a button: "Reload"
  of the Gunlance, "Gather", "Next item". The page has a tab for each part (Hunting, Weapons, Items, Camera, Village,
  Menus), and Weapons has a list of every weapon, whichever one is equipped.
  - Each action says when it exists (weapon away, weapon out, village, menus), for which weapon, and which buttons of the
    game's own pad do it. The game's module tells where the hunter is and what weapon they have at every poll
    (`action_state.*` in `games/mhfu/host`, `games/mhp3/host`, `games/mhdos/host`, `games/mh4u` and `games/mh3u_wiiu`; `games/shared/hunter_state.*`
    for Freedom and Freedom 2), and `core/host/action_player.*` does the rest for every console. What comes out is always the pad's buttons, pressed like a player would, so the
    game's rules decide what happens; nothing in the game is changed.
  - Whatever the game's module does not know to be the hunter walking or hunting is a menu. A few screens set none of the
    game's menu flags and are told apart one by one: a quest's results in all four PSP games, its boxes in Freedom, Freedom 2 and Freedom
    Unite (`hunter_state.cpp`; `action_state.cpp` for Portable 3rd), and Freedom Unite's meal menu, which
    "Felyne meal in the hall" opens. The Start menu is a menu too, though the hunter can walk with the stick while it is open.
  - They sit on top of the Buttons tab. An input bound to an action that exists at that moment does that and nothing else
    until it is let go; every other input keeps its simple meaning, so with no binding nothing changes. The page shows the
    simple ones dashed.
  - An action takes any number of bindings. One is up to four inputs held together, and works by pressing, holding,
    double tap or on and off. The longest combination wins. A weapon's actions start from those of "All weapons" and
    come before them once changed. Two actions of the same moment can share an input: both happen, and the page says so.
  - `settings.actions` in `launcher.json` holds them by copy of the game (`{"gunlance.reload": "KeyG|ShiftLeft+KeyF@hold|pad.west"}`)
    and the launcher passes `--actions "gunlance.reload=KeyG|...,..."`. Actions the game does not have and inputs that do
    not exist are left out (`launcher/native/action_settings.*`).
  - A move from behind the shield, or a change of item or ammunition, takes two steps on the pad: R or L first, and the
    button once the game takes it (`with_ms`; the shield needs 0.45 s to be up and the item window 0.4 s to open).
  - On Android the page is about one of two things, **Touch** or **Controller**. In Touch each action has a switch: on, it
    gets a button of its own on the screen, with its name, there only while the action can be done (`19-android.md`). It is
    an input like the others (`touch.gunlance.reload`), so a weapon's follow those of "All weapons" too.
  - The "Keyboard and mouse" layout fills in every action's `preset` and turns the mouse camera on; "Original" empties them.
- The sections of the settings fold under their titles, with a line that says what they hold; the ones left open stay open
  the next time (`launcher/ui/src/Section.tsx`).
- In the game: the **Controls** section of every game's in-game menu is this same page, with its tabs, words, colors and
  letters (`core/host/action_menu.*` says what is on it, as `ControlsPage.tsx` does; `core/overlay/controls_page.*` draws
  it with the measures of the launcher's style sheet, 1280 pixels across). A change to one goes to the other. It opens on
  what the hunter is doing, and Weapons on the weapon worn. The mouse works as in the launcher; with the keyboard or a
  controller the arrows go to the nearest thing that way. The camera's options are in its Camera tab, not in Game. A
  change works at once (`ActionPlayer::bind`) and reaches the launcher as `actions=` in the controls file below.
- There too, a button of the Buttons tab waits for the new key or button and it
  applies at once; Esc cancels, Backspace unbinds, F11 stays reserved. The host reports the next key or button by
  name while the menu waits for one (`SdlHost::set_capture`). The game writes every change, and the Audio tab's volumes, to
  the file the launcher gave it (`--controls-file`, `game_controls.txt` in the data folder) and the launcher folds it into
  `launcher.json` when it starts, before a launch and when the game ends, so a change made while playing is kept.
- **Friends** (the drawer from the top bar; `14-rooms-and-friends.md` section 4.3): the friend code, "Let friends add
  me" (ten minutes), "Add by code", requests (Accept, Decline, Block), invites (Join, Not now) and the list: who is
  online and where ("Playing · private room on Socom"), with Join, Invite and Remove. The top bar's button counts
  waiting requests and invites, else friends online. While the game runs, the same friends and invites are in its
  Escape menu (Online, Friends), with Join, Invite and Not now.
- Online play (off by default): **Settings → Online** picks the PSP ad hoc server: Offline, one of a short
  built-in list of community servers from PPSSPP's published list (`launcher/ui/src/servers.ts`), or another one typed as
  "host" or "host:port" (`settings.adhocServer`, checked on write). When it is not empty the launcher passes
  `--adhoc-server` and `--adhoc-mac` (a locally administered MAC made from the identity, the same on every launch; the
  name is the one in `--name`); empty keeps the game offline and nothing is contacted. The page says the server sees the name
  and the game. Each server shows how long a TCP connection to it takes (`mhf_probeServer`, `native/probe.cpp`); the list
  is only measured once the player is online or asks for it, so an offline launcher contacts no one. Before a release that
  reads PPSSPP's list itself, PPSSPP and the operators are asked first (`08-multiplayer.md` §7).
- Several local pads: player 1 only (the PSP is single-player). Local multiplayer on one machine = several instances: out of scope v1.

## 6. Steam Deck / Linux

- Native Linux x86-64 build (do not rely on Proton): built and tested on Ubuntu in CI, and packaged for players.
- Distribution: the portable `MHForever-<version>-linux-x64.tar.gz` made by `scripts/package_release.py` is the first
  supported form; `cmake --install` adds the desktop entry and the icon. **AppImage** next; Flatpak later (check Flathub
  content policies). The launcher's window needs WebKitGTK 4.1 and GTK 3 at runtime, which most desktops have and
  **SteamOS does not** have WebKitGTK (issue #50, 0.8.2), and its system cannot be changed (what pacman adds is gone
  after the next update). So on Linux `MHForever` is a small program (`launcher/native/starter_linux.cpp`, nothing but
  libc and libstdc++) that starts the window, `MHForever-window`, and the archive carries WebKitGTK in `app/lib/webkit`
  (`scripts/bundle_webkit_linux.py`: Ubuntu 24.04's packages, the build machine's). The starter uses the system's
  WebKitGTK when it has one; otherwise it resolves the window's libraries as the dynamic loader does and links only the
  bundled ones the system lacks into `/tmp/.mhforever-webkit2gtk-4.1-helpers-1/lib`, first in `LD_LIBRARY_PATH` (on
  SteamOS 3.8: WebKitGTK, JavaScriptCore, ICU 74, libxml2.so.2 and libxslt with it, libmanette, libhyphen,
  harfbuzz-icu). Graphics drivers, GTK and the C/C++ runtimes are always the system's. WebKit starts its helper programs
  from a folder written into it at build time: the bundled copy has that same-length `/tmp` path instead, which the
  starter links to the helpers (a private folder of the user's; it refuses one owned by someone else). GIO's TLS
  module comes from the system (SteamOS has glib-networking) or else from `app/lib/webkit/gio`. The starter also drops
  Steam's runtime from `LD_LIBRARY_PATH` (non-Steam shortcuts get it), and the window hands the game the environment as
  it came (`Process::start`, `MHF_RESTORE_ENV`). CI checks the archive in the system of Valve's latest recovery image,
  as the deck user (`scripts/steamos_smoke_test.sh`, job `steamos`). In Game Mode (gamescope) the window hides while
  the game runs, and the UI takes a controller (Web Gamepad API, libmanette in WebKitGTK); the maintainers, with no Deck,
  have not tried either.
  The archive also carries **`MHForever-cli`** (`launcher/native/cli.cpp`), the launcher without a window: `--install`,
  `--list`, `--set`, `--play`, `--update`. It links no web view and, with `MHF_NO_GTK`, no GTK (the file dialogs are
  stubs), so it needs only libc and libstdc++. `--play` stays running while the game does and keeps what the player
  changes in the game's menu, as the window does. `MHForever <command>` hands these commands to it.
- Deck resolution 1280×800 (16:10); PSP 480×272 (~16:9). Integer scaling (×2 = 960×544) or fitted with a filter, crop option, and
  widescreen as an enhancement.
- Test: suspend/resume, Game Mode input, performance and battery.
- Real testing: maintainers have no Deck. Reports of the game working on a Steam Deck came from players who had installed
  WebKitGTK themselves; a Deck as it ships could not start the launcher until `MHForever-cli` (0.8.3), which a player has since
  run on a Deck (issue #57). The window on the bundled WebKitGTK is tested on SteamOS's own system, and players report
  it working on a Deck (gamescope, Steam Input and the Deck's GPU are what that test cannot cover). Friends with Decks test builds already validated on a Linux machine. They need their own copy
  to test the game; for the rest (input, launcher, scaling) use the test scene built from our own homebrew.

## 7. User data

- Windows: `%APPDATA%/MHForever/`. Linux: `$XDG_DATA_HOME/MHForever/` (`~/.local/share/MHForever`).
- Today the per-user folder holds `games/<DISC_ID>/executable.elf` (and `image.iso` when a copy is kept) and `launcher.json`
  (settings, library, identity). `game.log` is in the release's `app/` folder (§8); the saves are in
  `<Documents>/MHForever/saves/<DISC_ID>` on Windows and `$XDG_DATA_HOME/MHForever/saves/<DISC_ID>` on Linux.

## 8. The release folder

- Beside the launcher (`MHForever.exe`, `MHForever`) there is only its `README.txt`, and on Linux `MHForever-cli`
  (Steam shortcuts start it there, §6). Everything else is in `app/`: the game programs, the 3DS runtime and
  `code/`, FFmpeg's DLLs (Windows, the games load them from their own folder), `fonts/`, the licences, the launcher's
  window and `lib/webkit` (Linux), `MHForever-cli.exe` (Windows), `game.log`, and the release's file list
  (`.mhforever-release-files`, paths from the release folder). `scripts/package_release.py` places them.
- The launcher finds the games in `app/` (`Launcher::programs_dir`), or beside itself when there is no `app/` (a
  development build, `cmake --install`). A program inside `app/` takes the folder above as the release folder
  (`platform::install_dir`), so updates, the restart after one and the old `memstick/` and `launcher.json` imports
  keep using it.
- Until 0.14 everything sat beside the launcher. An update copies the new files and deletes none, so the first start
  after it (window or CLI) removes, by the file lists only, what moved into `app/` and what an earlier release
  shipped and this one does not (`legacy_update_cleanup.hpp`, `tidy_layout`): never a file no release listed. A file
  that cannot go yet (a game still running) is tried again at the next start.
