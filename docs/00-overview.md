# 00 — Overview and scope

## 1. What MHForever is

A **single platform** (one launcher) from which players run classic games of the series **natively on PC and Android**, with any
controller and with friends over the internet — in the spirit of PokeMMO: the program ships no game assets and every player
provides their own copy.

- **Native** means the game's code is translated *ahead of time* (static recompilation) to C++ and compiled for x86-64/ARM64.
  There is no MIPS interpreter or JIT on the hot path.
- **Legal by design**: the source repository only contains our own code. Players provide their own ISO; all game data is read
  from it. See `CONTRIBUTING.md`.
- **Modular**: each game is an independent module built on a per-console runtime (the PSP, the PS2 and the 3DS; later others) and a
  shared core (launcher, input, network, rendering).

**Modules today:** Freedom Unite (PSP, `games/mhfu`: EU, US, JP/2nd G and FUComplete), the first, and Freedom (PSP,
`games/mhf1`: EU, US, JP/Portable and Freedom DX), playable since 0.11.0 (`16-mhf1-module.md`). Freedom 2 (PSP,
`games/mhf2`: EU, US) is playable since 0.15.0, with widescreen and frame interpolation (`18-mhf2-module.md`). Portable
3rd (PSP, `games/mhp3`: Japan and Asia and the HD Ver., also with the English patch) is playable (`20-mhp3-module.md`). Dos (PS2,
`games/mhdos`: Japan, also with the English patch) is playable on Windows, Linux and Android (`22-mhdos.md`). 4 Ultimate
(3DS, `games/mh4u`: EU, US, and 4G in Japan) and 3 Ultimate (3DS, `games/mh3u`: EU and US; Wii U, `games/mh3u_wiiu`: EU and US, since 0.27.0) are playable, offline
(`15-mh4u-plan.md`, `24-mh3u.md`, `32-mh3u-wiiu.md`).

**Where it runs:** Windows and Linux (Steam Deck included), Android since 0.16.0 (`19-android.md`), and Macs with Apple silicon
since 0.27.0, with every game but the Wii U one (`33-macos-release.md`).

## 2. What it is not

- Not a general emulator (it does not load arbitrary ISOs; only titles with a module).
- Not a remake or clean-room reimplementation (a possible long-term evolution, see §5).
- It does not include or download game assets.

## 3. Why static recompilation (and not manual decompilation)

| Approach | Example | Cost | Result |
|---|---|---|---|
| Matching decompilation | Ship of Harkinian (Ocarina of Time), SM64 | Years per game | Readable source, best for mods |
| **Static recompilation** | Zelda64Recomp (N64Recomp), Ace Combat X (PSP), GTA VCS (PSPRecomp) | Weeks-months per game | Native executable; code is a literal translation |
| Emulation | PPSSPP | Already exists | Not what we want |

Recompilation is the only approach that scales to "several games". The existing 2nd G decompilation (`tclamb/mhp2g-decomp`)
is used as a **knowledge source** (names, structures), not as the base of the port.

## 4. Glossary

- **Allegrex**: the PSP's MIPS32 CPU. **VFPU**: its vector coprocessor (COP2).
- **GE**: Graphics Engine, the PSP GPU (32-bit command lists).
- **HLE**: High-Level Emulation; reimplementing OS functions (sceKernel*, sceIo*…) on the host instead of emulating hardware.
- **NID**: 32-bit identifier of each function imported from a PSP system library.
- **EBOOT.BIN / BOOT.BIN**: main executable in `PSP_GAME/SYSDIR/`. EBOOT is usually encrypted; BOOT.BIN is an unencrypted copy
  in some early games and zero-filled in later ones (zero-filled in FU EU).
- **Overlay**: a block of code+data loaded at runtime into a fixed address region, replacing another overlay. FU uses ~300.
- **Profile / game module**: everything title-specific (`games/<id>/`).
- **Region**: a market variant of the game with its own disc ID (ULES01213, ULUS10391, ULJM05500…).
- **Ad-hoc**: the PSP's local wireless multiplayer, which we tunnel over the internet.

## 5. Phased vision (summary; details in `10-roadmap.md`)

Phases 0 to 7 are done for Freedom Unite (as of 0.27.0, 2026-12-31); the roadmap keeps what is still open in each.

0. Foundations: repo, CI, legal, name, test homebrew. Done.
1. Minimal PSP runtime on our own homebrew (window, controller, audio, GE→OpenGL 3.3; Vulkan optional later). Done.
2. Freedom Unite boots to the main menu (EU first). Done.
3. Village and quests playable, saving works. Done: single player from start to finish (2026-10-21).
4. Launcher and packaging. Done: Windows and Linux archives, self-updating launcher, the Android app (0.16) and the
   macOS application (0.27).
5. Multiplayer (ad-hoc over the internet). Done in 0.6 (community servers), private rooms and friends in 0.8.
6. US and JP regions. Done (0.5 and 0.7).
7. Optional enhancements (widescreen, high resolution, 60 to 180 fps, analog camera and more). Done, more to come.
8. More games: Freedom (0.11 and 0.12), Freedom 2 (0.15) and Portable 3rd are playable, as are 4 Ultimate and 4G (3DS, 0.14 and
   0.15). Dos (PS2, on PS2Recomp's runtime) is playable since 0.20. Next: hunting together in 4 Ultimate and
   a shared engine library. Long term: progressive reimplementation of modules.
