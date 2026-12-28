# 02 — Architecture

## 1. Overview

```
┌──────────────────────────────── Launcher (launcher/) ───────────────────────────────┐
│ Library · Import copy · Validate hash · Index data · Settings · Multiplayer lobby    │
└───────────────────────────────────────┬──────────────────────────────────────────────┘
                                        │ launches
                                        ▼
                   ┌──────────────────────────────────────────────────┐
                   │ Game executable (release binary, no assets)       │
                   │  recompiled code (main EBOOT + overlays)          │
                   │  + platforms/psp/runtime (HLE)                    │
                   │  + platforms/psp/gpu (GE→OpenGL), audio           │
                   │  + games/mhfu (profile, patches, enhancements)    │
                   │  + core (input, audio out, net, UI)               │
                   └───────────────────────┬──────────────────────────┘
                                           │ reads all data at runtime
                                           ▼
                                 player's ISO (DATA.BIN, etc.)

A 3DS game takes platforms/3ds instead of platforms/psp. On Android the launcher and the games are libraries of one app
(19-android.md).

Developer machine only (never CI):
  decrypted EBOOT + overlays extracted from own ISO
     → platforms/psp/tools (analyzer → recompiler) → user_data/generated/*.cpp → release binary
```

Layers, bottom-up:

1. **core/** — console-independent: the SDL3 host (window, input, audio output), base utilities, the rooms every console
   adapter uses (`net/`), the local link between the game and the launcher (`link/`) and the in-game menu and overlays
   (`overlay/`).
2. **platforms/psp/** — knows the PSP but no specific game:
   - `tools/`: ISO9660 and PARAM.SFO readers.
   - `recomp/`: function analyzer and Allegrex→C++ emitter (`mhf_recomp`); the ELF loader and MIPS decoder come from
     `third_party/psprecomp`.
   - `runtime/`: memory, CPU context, kernel (fibers, threads, semaphores...), HLE of system libraries (by NID), SAS and
     ATRAC3+ audio, overlay manager, fallback interpreter, ad hoc play over the community servers (aemu_postoffice).
   - `gpu/`: GE list processing, vertex decoding, T&L and the software renderer, behind a backend interface.
   - `frontend/`: glue to the SDL3 host, the OpenGL 3.3 backend (frame interpolation, texture packs, projected shadows,
     widescreen) and the system dialogs drawn over the game.
   - `hle/`: the NID database (system function names, no Sony code).
   **platforms/3ds/** — the same role for the Nintendo 3DS (`15-mh4u-plan.md`); **platforms/android/** — the Android app
   around the launcher and the games (`19-android.md`).
3. **games/<game>/** — one module per game, `mhfu` (Freedom Unite), `mhf1` (Freedom), `mhf2` (Freedom 2), `mhp3` (Portable 3rd),
   `mh4u` (4 Ultimate and 4G), `mh3u` (3 Ultimate) and `mhdos` (Dos): regions (hashes, symbol maps),
   overlay table, the game program, game-specific enhancements, tests. A game module never includes another's code.

Dependency rule: `games → platforms → core`. Never the other way. `core` and `platforms` contain no game addresses.

## 2. Repository layout

```
/
├─ CONTRIBUTING.md  README.md  BUILDING.md  THIRD_PARTY.md  LICENSE (GPL-3.0-or-later)
├─ CMakeLists.txt            root; option -DMHF_GAMES="mhfu;mhf1;mhf2;mhp3;mhdos"
├─ CMakePresets.json
├─ cmake/                    SDL3 and webview helpers
├─ core/                     app/, base/, host/ (SDL3 window, input, audio), net/ (rooms), link/ (game ↔ launcher),
│                            overlay/ (in-game menu)
├─ platforms/psp/
│  ├─ tools/                 ISO9660 and PARAM.SFO readers
│  ├─ recomp/                analyzer and Allegrex→C++ emitter (mhf_recomp)
│  ├─ runtime/               src/ (kernel, HLE libraries, interpreter, fibers), include/mhf/psp/, host/
│  ├─ gpu/                   GE processing, software renderer, backend interface
│  ├─ frontend/              SDL3 glue, OpenGL 3.3 backend, system dialogs
│  ├─ hle/                   NID database (system function names, no Sony code)
│  └─ tests/
├─ platforms/3ds/            Nintendo 3DS (15-mh4u-plan.md): tools/ (NCSD/NCCH/ExeFS/RomFS reader, mhf_3ds_info),
│                            runtime/ (kernel, services, audio, interpreter), gpu/ (PICA200), tests/
├─ platforms/android/        the Android app (19-android.md): Gradle project, touch controls, stage.py
├─ games/mhfu/
│  ├─ game.toml              module metadata
│  ├─ regions/ULES01213/     region.toml, symbols.toml, overlays.toml (ULUS10391, ULJM05500, ULJM05500-FUC: the same)
│  ├─ host/                  game-specific host (command line, overlay hook, integration)
│  ├─ tools/                 overlay extractor, prepare.py (the DATA.BIN reader is in platforms/psp/tools)
│  └─ tests/
├─ games/mhf1/               the same shape for Freedom (regions ULES00318, ULUS10084, ULJM05066 and the -FDX copies)
├─ games/mhf2/               the same shape for Freedom 2 (regions ULES00851, ULUS10266)
├─ games/mhp3/               the same shape for Portable 3rd (regions ULJM05800 and its English copy, ULJM05800-EN)
├─ games/mhdos/              Dos, on platforms/ps2 (22-mhdos.md)
├─ games/mh3u/               3 Ultimate (24-mh3u.md): game.toml, regions (CTR-P-AMHP, CTR-P-AMHE), addresses
├─ games/mh4u/               4 Ultimate and 4G: game.toml, regions (CTR-P-BFGP, CTR-P-BFGE, CTR-P-BFGJ) and enhancements;
│                            not in MHF_GAMES, the launcher's build adds it to the catalog
├─ launcher/                 native/ (+ install/), ui/ (React), tests/
├─ homebrew/                 our own PSP programs (pspdev) used by tests
├─ tests/                    repository-level tests; support/check.hpp
├─ scripts/                  content guard, NID extraction, release packaging; release/ (release.py, the whole release)
├─ dist/                     text shipped with the release
├─ third_party/              psprecomp, ppsspp_prx, pokke_save_crypto, aemu_postoffice, ffmpeg, basisu, xxhash, stb, fonts
├─ docs/
├─ research/                 git-ignored except README.md
└─ user_data/                ALWAYS git-ignored: isos/, exe/, overlays/, generated/, build-game/, saves/
```

Enhancements and patches live in each module's `host/` and in the region maps (instruction and call patches, guards:
`04-recompiler.md` §6); there are no separate `enhancements/` or `patches/` folders.

## 3. Player pipeline

1. **Import**: the player picks their ISO (or, for the 3DS, their decrypted cartridge image).
2. **Identify**: the image's disc id → known region in `games/*/regions/*/region.toml`, then its program (executable and code
   overlays) against that region's SHA-1s (`07-launcher-ux.md` §3b, *Checking a copy*). Unknown disc: clear message, stop.
3. **Prepare**: the launcher's installer reads the game's executable from the image, checks it against the region's
   identification values and prepares it in the per-user data folder (`07-launcher-ux.md` §3b). The image can optionally be
   copied there too.
4. **Play**: the launcher starts the release binary pointing at the ISO and the prepared executable. The runtime serves file
   reads from the ISO (including raw-sector reads, since PSP games sometimes read by sector).

The executable's initial `.data`/`.rodata` contents come from that prepared executable; this repository never contains it.

## 4. Developer pipeline (release preparation, local only)

1. Prepare the input executable from your own copy (outside the repo) → `user_data/exe/`.
2. Extract overlays from `DATA.BIN` using the game's own loading logic knowledge → `user_data/overlays/` (`04-recompiler.md` §4).
3. Analyze + recompile with the region's `symbols.toml` and the extracted `overlays.toml` → `user_data/generated/`
   (`games/mhfu/tools/prepare.py` runs steps 2 and 3).
4. Build with symbols and debug overlay for development, or as a release binary.

Alternatively (model B), steps 1–3 move to the player's machine (requires a bundled toolchain, `07-launcher-ux.md` §4).

## 5. Technology choices

| Area | Choice | Rationale / alternative |
|---|---|---|
| Language | C++20 (runtime/tools); generated output in C++ | Same stack as N64Recomp/PSPRecomp |
| Build | CMake ≥ 3.20 + Ninja, presets | Standard; PSPRecomp and N64Recomp use it |
| Compiler | Clang on both OSes (clang-cl or MSVC on Windows acceptable) | Uniform behavior |
| Window/input/audio | SDL3 | Controllers, Steam Input, Deck |
| Rendering | OpenGL 3.3 (default); Vulkan 1.1 (opt-in, being built, `05-runtime-hle.md` §6) | Same code on Windows, Linux and Deck; Vulkan behind the same backend interface |
| In-game UI | Our own (`core/overlay`), drawn with the game | Dear ImGui was considered and is not used |
| Config | TOML, read by a small in-house parser (`mini_toml.hpp`) | N64Recomp uses TOML |
| Network | aemu_postoffice client (GPL-3.0) to the community's ad hoc servers; friends over public Nostr relays | `08-multiplayer.md` §1.2, `14-rooms-and-friends.md` |
| MIPS decoding | PSPRecomp decoder (MIT): covers all but 55 words of FU's main `.text` | Measured, `04-recompiler.md` §1 |
| Tests | In-house `tests/support/check.hpp` + ctest | Dependency-free |
| CI | GitHub Actions: Windows + Ubuntu, no game data | |

## 6. Module configuration

`games/mhfu/game.toml`
```toml
id = "mhfu"
platform = "psp"
display_name = "Freedom Unite (PSP)"   # descriptive only, never the product name
regions = ["ULES01213", "ULUS10391", "ULJM05500"]
```

`games/mhfu/regions/ULES01213/region.toml`
```toml
disc_id = "ULES01213"
disc_version = "1.01"
market = "EU"
languages = ["en", "fr", "de", "es", "it"]   # [VERIFY]

[[accepted_dumps]]                           # the image the maps were made from; not compared
kind = "iso"
size = 886702080
sha1 = "631e3d1651550617ed4b83351d874e6c06bd56b0"

[dev_executable]                             # developer-only input, never shipped
sha1 = "04b60ee797bd628faa0525ebd52186fa05967963"

[code_overlays]                              # the files of DATA.BIN with code, and the SHA-1 of that code
files = "..."
sha1 = "..."
```

`symbols.toml`: canonical names → addresses in this region (`06-mhfu-module.md` §5).

## 7. Multi-region

- Every patch, hook or fast path targets a **canonical name** (`mh_camera_update`), never an address.
- Each region has its own `symbols.toml`. When a function is found in EU, its counterpart in US/JP is located (byte signatures,
  referenced strings, Ghidra Version Tracking/BinDiff) and added to the map.
- If a symbol is missing in a region, patches using it are disabled there and a warning is logged.

## 8. Performance

A literal instruction-by-instruction translation compiled with -O2 should be more than enough on any modern PC and on the Deck
for a 222/333 MHz game, but **measure, don't assume**. Typical wins: inlining direct calls, `switch` for jump tables, native fast
paths for hot functions (memcpy, VFPU math).

## 9. Licenses (GPL-3.0-or-later)

| Candidate component | License | Compatible with MIT repo | Compatible with GPL-3.0+ repo |
|---|---|---|---|
| PSPRecomp | MIT | yes | yes |
| N64Recomp | MIT | yes | yes |
| Ace Combat X Recompilation | GPL-2.0 (no "or later" in sources → GPL-2.0-only `[VERIFY]`) | no (if code is copied) | yes (GPL-2.0-only code cannot be combined: reference only unless it says "or later") |
| PPSSPP | GPL-2.0-or-later (libkirk: GPL-3.0-or-later) | no | yes |
| SDL3 | zlib | yes | yes |
| Dear ImGui | MIT | yes | yes |
| libjuice | MPL-2.0 | yes (file-level) | yes |
| mhff / mhtools (MH formats) | GPL-3.0 | no | yes |
| pspdev/vfpu-docs | GPL-3.0 (docs and tests) | reference only | reference only |
| FFmpeg (libavcodec, libavutil) | LGPL-2.1-or-later | On Linux, the system's build through pkg-config (the distribution keeps it patched; no binary is stored here); for release archives and on Windows, built by the project (`MHF_FFMPEG`, `cmake/ffmpeg.cmake`) with a pinned archive; re-licensable to GPL-3 the way LGPL-2.1 §4 allows |

**Decision (2026-10-19)**: the repository is **GPL-3.0-or-later**, changed from GPL-2.0-only before anything was published (single copyright holder, no external contributions). Reason: PPSSPP's PRX decrypter needs libkirk's `kirk_engine`, which is GPL-3.0-or-later, and the installer needs it to decrypt the player's own executable. Code from PPSSPP (GPL-2.0-or-later, used under GPL-3), GPL-3 projects (mhff, mhtools, vfpu-docs) and MIT/zlib/MPL/LGPL/Apache projects can be reused with their notices. **GPL-2.0-only** code (the ACX recomp, if its sources carry no "or later") cannot be copied; it stays a behavioral reference.

For the pictures of the pre-rendered movies (H.264 inside Sony's PSMF) and for the ATRAC3/ATRAC3+ sound of the movies
and of the game's music, the project links **FFmpeg's libavcodec and libavutil** (LGPL-2.1-or-later), with only the H.264,
ATRAC3 and ATRAC3+ decoders and no GPL or non-free parts. On Linux the build takes the system's FFmpeg through
pkg-config (`MHF_FFMPEG=system`, the default there), so the distribution keeps it patched and the repository stores no
binary of it; the release archives pin a release and build it themselves (`MHF_FFMPEG=bundled`, also the default on
Windows), and the licence and source note go next to the executable.
`third_party/at3_standalone` (FFmpeg's decoders as extracted by PPSSPP, used 2026-10-17) is gone: the same libavcodec
build covers both formats, so the tree carries no private copy of them. See `THIRD_PARTY.md`.
