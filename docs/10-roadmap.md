# 10 — Roadmap

Each milestone has verifiable acceptance criteria. Mark `[x]` when done with date/PR.

## Phase 0 — Foundations (no game needed)

- [x] Repository skeleton: `core/`, `platforms/psp/`, `games/mhfu/` (region metadata), `tests/`, `LICENSE` (GPL-3.0-or-later), `.gitignore`,
      `.gitattributes`, `THIRD_PARTY.md`, PSPRecomp vendored in `third_party/psprecomp/` (2026-10-16).
- [x] Root CMake with presets `linux-clang`, `windows-clang`, `windows-msvc`; builds and passes tests on Linux (2026-10-16)
      and on Windows (CI and the release build, 2026-10-19).
- [x] GitHub Actions CI (content guard + build/test on Ubuntu and Windows) green on `main` since 2026-10-19.
- [x] Content guard `scripts/check_repo_content.py` (paths, the images, dumps and ROMs of every console, keys and BIOS dumps, their signatures such as `~PSP`, ISO, 3DS NCSD/NCCH, Switch, Wii/GameCube, Xbox, MIPS and Wii U ELF, size) + `.githooks/pre-commit`
      (enable with `git config core.hooksPath .githooks`) (2026-10-16).
- [x] pspdev toolchain in CI (Linux job) to build our own `homebrew/` (2026-10-16).
- [x] Evaluate PSPRecomp, ACX recomp, N64Recomp and mhp2g-decomp (2026-10-16; summary in `04-recompiler.md` §1).
**Acceptance**: CI green on both OSes building an empty executable and the homebrew.

## Phase 1 — Minimal PSP runtime (on our own homebrew)

- [x] `platforms/psp/tools`: ISO9660 reader, ELF loader (PSPRecomp), NID database `platforms/psp/hle/nids.csv` generated
      from PSPSDK by `scripts/extract_nids.py` (2026-10-16). PRX relocation still pending.
- [x] Recompiler `mhf_recomp` (function-level, `04` §5): ALU, memory, delay slots, likely branches, calls, tail calls, jump
      tables, non-local returns, FPU, VFPU (PSPRecomp semantics + additions). `cputest` 100/100 (2026-10-16).
- [x] Recompiler + runtime: overlays analyzed together with the executable, overlay-aware lookup, hooks by canonical
      name (`04` §4.4) (2026-10-16).
- [x] Runtime `mhf_psp_runtime`: guest memory, fibers + scheduler, threads, semaphores, event flags, lwmutex, SysMem,
      IoFileMgr/Stdio over host folders, sceDisplay/sceCtrl (headless), sceRtc, UtilsForUser, scePower, LoadExec.
      `hello` and `threadtest` 17/17 pass natively on Linux (2026-10-16).
- [x] `core`: SDL3 window, input and audio output (`core/host/sdl_host.cpp`, 2026-10-16).
- [x] GE software renderer covering through mode and 3D (`05` §6); `getest` checks pixels (2026-10-16).
- [x] Interpreter fallback for code the analysis did not reach (`04` §7), VFPU included; every homebrew test also runs
      fully interpreted (`MHF_INTERPRET_ONLY=1`) (2026-10-16).
**Acceptance**: hello/ctrltest run natively on Windows and Linux; cputest passes 100 %.

## Phase 2 — Freedom Unite to the main menu (ULES01213)

- [x] Dump hashes, `PARAM.SFO`, `BOOT.BIN` state (zeros) — 2026-10-16.
- [x] Decrypted executable available in `user_data/exe/` — 2026-10-16.
- [x] Import inventory: 272 functions / 34 libraries (`05` §1) — 2026-10-16.
- [ ] Local Ghidra project + MCP (local tooling in `research/`, not documented here).
- [x] `DATA.BIN` container + overlay format understood; developer-only extractor `mhfu_extract_overlays` with synthetic tests;
      298 EU overlays extracted and validated (0 undecodable instructions); manifest versioned (2026-10-16).
- [x] Overlay loader located in the EU executable (request/finish/prepare, region table, active-slot array); hook point
      `mh_overlay_prepare` recorded in `regions/ULES01213/symbols.toml` (2026-10-16).
- [ ] Full VFPU in the recompiler + vfputest.
- [x] GE (software): T&L, vertex formats, swizzled/CLUT/DXT textures, framebuffers in VRAM (2026-10-16).
- [x] GE hardware renderer: OpenGL 3.3 behind the `gpu::Backend` interface, upscaling and render to texture
      (2026-10-17; known gaps in `05` §6).
- [ ] Vulkan backend (experimental and opt-in, OpenGL stays the default; issue #216). Done: `--renderer vulkan` with the fallback to OpenGL,
      device and swapchain through SDL3, lavapipe tests; the GE's core drawing (targets, textures and CLUT, blending,
      depth, alpha test, fog, scissor, block transfers, render to texture, read back) with the dialogs and the menu
      over it (2026-12-11); the frame pacing measurement, SMAA and the in-game menu's blurred background (2026-12-25);
      widescreen and the HUD size, and what is shown over the quest HUD (2026-12-29). Next: texture packs, frame
      interpolation, shadows (`05` §6).
- [x] Developer build of the game: `games/mhfu/tools/prepare.py` + `-DMHF_MHFU_GENERATED=...` → `mhfu` executable that
      reads the ISO directly (2026-10-16).
- [x] `sceLibFont` over a free font (Liberation Sans + stb_truetype); menu and dialog text render (2026-10-16).
- [x] Reaches the main menu, character creation (name via the keyboard stub) and the first save prompt with scripted
      input (`--input`) (2026-10-16).
- [ ] Local golden boot trace.
**Acceptance**: boots, shows logos and reaches the main menu; input works; no fallback-interpreter use on that path.

## Phase 3 — Single-player playable

- [x] Audio: SAS + ATRAC3+ (music and effects) (2026-10-17). Remaining: SAS reverb.
- [x] Pre-rendered movies (`sceMpeg`, `05` §5i, 2026-10-23): picture and sound, H.264 through FFmpeg's libavcodec and
      ATRAC3+ through `libavcodec` (cmake/ffmpeg.cmake). Verified with the intro; the gallery plays through the same calls.
      Remaining: the YCbCr decode path (`sceMpegAvcDecodeYCbCr`), which FU does not import, and seeking.
- [x] Savedata (`sceUtility`) save/load/list/delete/sizes to plain folders, `homebrew/savetest` (2026-10-16).
- [x] Our own UI for the save list, message dialog and on-screen keyboard (`05` §5h, 2026-10-18): drawn over the game,
      gamepad and physical keyboard; verified in FU's character creation (name typed, autosave toast).
- [ ] GE: stencil, color test, logic ops, CPU reads of framebuffers; Bézier/spline patches if used (gaps in `05` §6).
- [x] Overlays: stage and monster overlays dispatch correctly (2026-10-21, owner playtest).
- [x] Village, shop, Felyne kitchen, gathering and hunting quests completed (2026-10-21, owner playtest).
- [ ] Performance measured on a modest PC and on Linux.
- [x] Owner playtest (2026-10-21): single player played from start to finish on Windows. Fixed in 0.2.1: audio clicks (the
      output device was fed 0.2 % too little, `psp_frontend.cpp`) and flicker of item icons, text and textures at 60 fps and
      above (2D sprites are paired strictly, `05` §6). Fixed in 0.2.2: that pairing ignored the alternating draw buffer, so
      the 2D HUD did not interpolate and the Linux interpolation test failed.
      Known: 180 fps not sustained in the heaviest areas, saves are in the PSP format (import from a PSP or PPSSPP in Settings; usable in PPSSPP).
**Acceptance**: complete 3 quests and save/load without failures; stable framerate matching the original.

## Phase 4 — Launcher and packaging

- [x] Gamepad-first launcher (`07` §3b, 2026-10-17): React/Motion UI in the system web view, add copy with SHA-1
  verification, settings passed to the game, play time.
- [x] Installer scaffolding (`07` §3b, 2026-10-19): per-user data folder, image checks, optional image copy, `MHForever --install`,
  executable identity gate (size + SHA-1 in, SHA-1 out). Tests on a synthetic image, no game data.
- [x] Executable preparation module: the decryption step behind `builtin_decryptor()` (PPSSPP's PRX decrypter, GPL), validated
  byte for byte against `[dev_executable]` with the developer's disc (2026-10-19).
- [x] Saves (`<Documents>/MHForever/saves/<DISC_ID>`) and `launcher.json` (`%APPDATA%/MHForever`) kept outside the program folder,
      with a one-time copy from the old layout (0.2.1, 2026-10-22).
- [x] Launcher: updates from the GitHub releases, checked against the SHA-256 GitHub publishes for each archive (2026-10-29).
- [x] Launcher: language selection (2026-10-28): every copy has its own language under Game settings; picking one starts the
  game in it and answers its language screen (EU and NA, each with its region's symbol for the counter), and *Ask* keeps
  the game's own screen at every start.
- [ ] Launcher: signed updates.
- [x] Windows zip with `scripts/package_release.py`; v0.1.0 published (2026-10-19), and a release every few days since
      (v0.28.0 on 2027-01-01). What each one brought is in the GitHub Releases' notes.
- [x] Linux release (2026-10-22): portable `MHForever-<version>-linux-x64.tar.gz` from
      `scripts/package_release.py --platform linux` (programs, fonts, licenses, `dist/PLAYER_README_LINUX.txt`), embedded
      application icon, and a `cmake --install` layout with the desktop entry and the icon. CI builds and packages the layout
      on Ubuntu.
- [ ] Windows installer and AppImage (Linux). Steam Deck: the Linux archive carries WebKitGTK, so the launcher opens on SteamOS as it ships (tested on SteamOS's own system in CI); the maintainers have no Deck to test on.
- [x] Android (0.16.0, 2026-12-10): the launcher and every PSP game in one app, its APK built by `release.py`
      (`19-android.md`). Tested on an emulator; real phones and the 3DS games are pending.
**Acceptance**: a user with no development tools goes from "I have my ISO" to "I'm playing" using only the launcher.

## Phase 5 — Multiplayer

- How online play works, who plays with whom, and what is still open: `08-multiplayer.md`.
- The network layer is shared by every other console (3DS, Switch, PS2, Wii, Wii U): `core/net` offers rooms
  (packets or inputs mode), each console adds an adapter (`08-multiplayer.md` §1.1).
- [x] Harden HLE boundaries first (`08-multiplayer.md` §4.6): the Windows drive-letter path escape is fixed,
  `host0:` is closed by default, and the GE and HLE guest memory bounds were checked (2026-10-23). Fuzzing comes with the
  net HLE.
- First transport: the community's ad hoc servers (PPSSPP/aemu), decided 2026-10-23 (`08-multiplayer.md` §1.2).
- [x] Vendor the aemu_postoffice client; PSP adapter (`sceNetAdhoc*`, `sceNetAdhocctl*`, `sceNetAdhocDiscover*`) with
  tracing, tested against the reference server (2026-10-23, `05-runtime-hle.md` §5i). Two copies of the game, and the game with
  PPSSPP, see each other in the Gathering Hall (2026-10-24).
- [x] Two instances on one PC complete a quest through a local server (2026-10-27). The freeze at the start of a quest
  had two causes: the fallback interpreter treated a jump into a jump-table case that the analysis had taken for a
  function as a tail call and dropped the caller's frame, and `sceNetAdhocPtpOpen` checked the wrong arguments and
  refused the flag the game passes, so the guest could not reach the host and gave it up (`08-multiplayer.md` §6).
- [x] Quests with PPSSPP on a public server (socom.cc), with either side leading the quest (2026-10-27).
- [x] Launcher: Settings → Online picks the server (Offline, five community servers from PPSSPP's list with their ping, or
  any host), stable virtual MAC, pseudonym, and the privacy note (2026-10-27). The in-game menu no longer pauses the
  game, so opening it does not drop the player from a quest (2026-10-27). **Released in 0.6.0.**
- [ ] Before the launcher reads PPSSPP's server list itself: write to PPSSPP and the server operators (drafts kept outside
  the repository). Then the measurements still to make (`08-multiplayer.md` §7): EU with NA, three and four players,
  different networks, Linux, a real PSP; and fuzzing.
- [x] Freedom online: the game program takes the launcher's online options, with hall names shared by the three
  releases (`08-multiplayer.md` §1.4), tested in quests with two and three players, 2026-11-24.
- [x] Private rooms: room codes that rename the game's 24 halls on any public server (`14-rooms-and-friends.md` §3).
  **Released in 0.8.0** (PR #33).
- [x] Friends: friend codes, presence, invites and join over Nostr relays (`14-rooms-and-friends.md` §4). **Released in 0.8.0**
  (PR #34). Discord Rich Presence is still not done (optional).
- [ ] Ad hoc servers on a VPN, whose players link straight to each other, HunsterVerse among them
  (`34-vpn-server.md`): the server in Settings → Online and in the game's menu, the ad hoc sockets without a relay, and on
  Linux the VPN run by the game itself, without root. Tested against a network of our own and between two copies of Freedom
  (2027-01-01); not yet on a real network (HunsterVerse needs a member's certificate).
**Acceptance**: 4 players (Windows + Linux/Deck, different networks) complete a quest together.

## Phase 6 — US and JP regions

- [x] ULUS10391 (North America, 2026-10-26): `symbols.toml` (found by matching the EU functions byte for byte) and `overlays.toml`
      (298 overlays); recompiled to its own program (`mhfu-us`), checked by playing: intro with sound, controller, village
      with music, save and load.
- [x] Launcher: one program per region, a Library that chooses the copy, and video, audio and controls per copy.
- [x] ULJM05500 (Japan, 2026-10-29): `symbols.toml` and `overlays.toml` (298 overlays); recompiled to its own program
      (`mhfu-jp`); Japanese text through a second free font (Noto Sans JP). Checked headless: intro, title menu and
      character creation; then checked by playing (2026-10-29): it plays as the European release does.
- [ ] Symbol-coverage test.
**Acceptance**: all three regions meet phase 3 criteria.

## Phase 7 — Optional enhancements

Done: internal resolution (`--scale`, launcher setting), bilinear texture option, right stick as D-pad camera, fullscreen toggle.
Done too: 60 to 180 fps by frame interpolation (`--fps`, launcher setting; `05-runtime-hle.md` §6, v0.2.0).
Done too: HD texture packs in PPSSPP's format, one per copy of the game, in Game settings (0.8.2; `05-runtime-hle.md`, texture packs).
Done too: true weapon values in menus, attack and element without the display multipliers (`--true-weapon-values`,
launcher setting; `06-mhfu-module.md` §9).
Done too: a fast supply box, the box takes the next button 2 frames after a take-out instead of 30 (`--fast-supply-box`,
launcher setting; `06-mhfu-module.md` §9).
Done too: Skip intro, Fast transitions, Hold to gather, the Sharpness gauge, the Fast supply box and aiming with the mouse
in Freedom, Freedom 2 and Portable 3rd as well (0.23.0; `06-mhfu-module.md` §9).
Portable 3rd and the HD Ver. also share Freedom Unite's optional damage display (`20-mhp3-module.md` §10).
Done too: the game being played on the player's Discord profile (0.23.0; `07-launcher-ux.md`).
Done too: mods in the PSP games, those that replace files and those that change the game's code (0.24.0; `23-mods.md`), and
both in the 3DS games (0.24.1) and in Dos (0.24.2), which has HD texture packs too.
Done too: the in-between pictures drawn by a thread of their own, for steady high frame rates (0.24.0; `05-runtime-hle.md`).
Done too: 3 Ultimate on the 3DS, European and North American copies (0.25.0; `24-mh3u.md`), and the choice of the graphics card on
Windows (0.25.0; `07-launcher-ux.md`).
Done too: in the 3DS games, a HUD scale, widescreen while playing, the touch screen hidden and 30 fps as a choice; widescreen in
every Freedom and Freedom DX; and options for a PSP game's code mods, in the launcher and the in-game menu (0.26.0; `23-mods.md`).
Done too: RetroAchievements in casual mode for Freedom Unite, Freedom and Portable 3rd (0.19.0) and Dos (0.20.0), with
RetroAchievements' own sets and the launcher's sign-in (`21-retroachievements.md`).
Done too: "Return from Quest" in the Start menu, to the rewards without the wait once a solo quest is done
(`--quest-return`, launcher setting; `06-mhfu-module.md` §9).
Done too: everything on the results screen sent to the Item Box with one button in Freedom Unite (`--send-all-to-box`,
launcher setting; `06-mhfu-module.md` §9).
Done too: labels on the key quests at the quest counters (`--key-quests`, launcher setting; `06-mhfu-module.md` §9).
Done too: the hunter shown without the helmet they wear in Freedom Unite (`--hide-helmet`, launcher setting;
`06-mhfu-module.md` §9).
Done too: an fps counter in the top right corner (`--fps-counter`, launcher setting; `07-launcher-ux.md`).
Done too: a sharpness gauge, how much of the current sharpness colour is left darkened on the game's own blade, in
steps of 5 % (`--sharpness-gauge`, launcher setting; `06-mhfu-module.md` §9).
Prototype: item and equipment sets (`--loadouts`, launcher setting): SELECT in an item box's menu, 40 named item sets
that fill the pouch from the Item Box, and names and five pages of 20 for the game's own equipment sets
(`06-mhfu-module.md` §9, "Item sets and equipment set pages").
Done too: the smithy's lists scroll with the materials (R) or Info panel open, the panel following the highlighted item
(`--smithy-browse`, launcher setting; the first instruction patches, `04-recompiler.md` §6; `06-mhfu-module.md` §9).
Done too: an improved smithy layout, Info on the left with the list and its materials on the right while Info is open
(`--smithy-layout`, launcher setting; `06-mhfu-module.md` §9).
Done too: optional gathering indicators and automatic tools for EU, US, JP and FUComplete, kept by the launcher
(`gatheringAssistance`, `--gathering-indicators`, `--auto-gathering-tools`; `06-mhfu-module.md` §9).
Done too: hold to gather, Circle held in a quest (Square at Pokke Farm) gathering until the spot is used up
(`holdToGather`, `--hold-to-gather`, launcher setting; `06-mhfu-module.md` §9).
Done too: skipping the start-up screens, the boot going from the memory stick check straight to the title screen
(`skipIntro`, `--skip-intro`, launcher setting; issue #106; `06-mhfu-module.md` §9).
Done too: the hunting horn's songs over the quest HUD, from the game's own tables, with the song being played and the songs
in effect marked, named in the game's own language (`--horn-songs`, launcher setting; `06-mhfu-module.md` §9).
Done too: an analog camera, the right stick turning it as fast as it is pushed and tilting it smoothly from the game's
lowest view to its highest (turn and tilt speeds of 50-200%), inside the game's own D-pad camera code (`--analog-camera`,
launcher setting; the first call patches, `04-recompiler.md` §6; `06-mhfu-module.md` §9). Since 2026-12-24 it is in every
PSP game, with the mouse camera (`games/shared/analog_camera.cpp`).
Done too: an in-game menu on Escape (pause, blurred full-screen backdrop, tabs, mouse, controller) that changes the volumes,
internal resolution (1x to 10x), frame rate, fullscreen and texture smoothing while playing (`07-launcher-ux.md` §3c).
Done too: the keyboard bindings are chosen in the launcher (Settings → Controls; `07-launcher-ux.md` §5), and so are the
controller's buttons and stick; both can also be changed from the in-game menu (Controls tab) and are kept (2026-10-23).
Done too: advanced controls, the actions of every game bound one by one, by situation and by weapon, also as buttons on
Android's screen (0.21.0; `07-launcher-ux.md` §5).
Done too: a game wiki in the launcher (items, weapons and their trees, armor sets and skills, decorations,
combinations, shops, the Pokke Farm, monsters, drops and quests), read by the game program from the player's own copy,
nothing shipped (`--extract-wiki`; `17-wiki.md`). Every Freedom Unite release: Europe, North America, Japan and
FUComplete. 4 Ultimate too, European and North American, and the Japanese 4G (0.26.0; `25-wiki-mh4u.md`).
The European 3 Ultimate (`26-wiki-mh3u.md`) and the HD Ver. of Portable 3rd (`27-wiki-mhp3.md`) have one as well,
and so do the European Freedom 2 (`28-wiki-mhf2.md`) and Freedom (`29-wiki-mhf1.md`), and Dos (`30-wiki-mhdos.md`).
A wishlist goes with it, compared in Freedom Unite with what the hunter has (`31-wishlist.md`).
Widescreen (2026-11-11) and the mouse camera are done too. Pending: per-controller profiles, per-controller icons, vsync, and in-between
pictures made on a thread of their own:
the GE runs the game's display lists (about 10 ms per frame in heavy scenes) on the same thread, which caps 180 fps at
about 150 there (measured with `MHF_PROFILE=1`, 0.2.3). See `06-mhfu-module.md` §9.

## Phase 8 — More games

- [x] Freedom (`games/mhf1`, `16-mhf1-module.md`): the European release (0.11.0), the North American and Japanese ones and
      Freedom DX (0.12.0), with frame interpolation up to 180 fps; online play in the hall and in quests, on every
      release (0.13.1).
- [x] Freedom 2 (`games/mhf2`, `18-mhf2-module.md`): the European and North American releases, with widescreen and frame
      interpolation (0.15.0); online play in the hall and in quests (0.18.0). Pending: the Japanese release.
- [ ] 4 Ultimate and 4G (3DS, `games/mh4u`): native, on 3dsrecomp's generated code and our own 3DS runtime; the plan and
      its milestones are in `15-mh4u-plan.md`. Playable since 0.14.0, offline: the European 1.0 (0.14.0), the North
      American 1.0 (0.14.1), the Japanese 4G, Rev 1 (0.15.0), the 1.1 update of the first two (0.18.0), and
      Android (0.22.0). Pending: hunting together.
- [x] 3 Ultimate (3DS, `games/mh3u`, `24-mh3u.md`): the European and North American releases on 4 Ultimate's runtime,
      with widescreen, high resolution, the hunt's panels and the right stick, offline (0.25.0).
- [x] 3 Ultimate (Wii U, `games/mh3u_wiiu`, `32-mh3u-wiiu.md`): both releases on a Wii U runtime of our own, playable
      from the launcher on Windows, Linux and Android, offline (0.27.0).
- [ ] The shared engine library for Freedom, Freedom 2 and Freedom Unite, and Freedom Unite's enhancements in the other two.
- [x] Dos (PS2, `games/mhdos`, `22-mhdos.md`): the English-patched copy on Windows and Linux (0.20.0) and Android, and the
      original Japanese one (0.24.1), on PS2Recomp's runtime with our own window, menu and renderer, with widescreen and
      frame interpolation. Pending: online play.
- [x] Portable 3rd (PSP, `games/mhp3`, `20-mhp3-module.md`): the Japanese release, also with the English fan patch, with
      widescreen and frame interpolation; quests, rewards and saving work (0.17.0); online play in the hall and in quests
      (0.18.0); the HD Ver. as a PSP image (0.21.0).
- [ ] Later: Generations (3DS), and the PS2's Monster Hunter 1 and G.

## Backlog / ideas

- Local "download server" for event quests the player already owns (`05` §1, P3).
- Recording, voice chat.
- Clean, progressive reimplementation of modules (camera, UI, network) to depend less on translated code.
