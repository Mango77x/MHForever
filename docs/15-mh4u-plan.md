# 15 — Monster Hunter 4 Ultimate: the plan for a native PC version of 1.0 (2026-11-03)

Goal: Monster Hunter 4 Ultimate 1.0, statically recompiled and running natively on PC, the way Freedom Unite runs: our
own runtime, no emulator core, the player's own copy. This document is the plan; it replaces `10-roadmap.md` phase 8 for
the 3DS. Facts that come from the game itself (sizes, hashes, the service list) are in the local
`research/mh4u-2026-11-03.md`.

Tags: **[verified]** checked on this date; **[to check]** expected but not yet seen.

## 1. Scope

- **Versions**: 1.0 of Europe (CTR-P-BFGP, 0004000000126100) first, then USA (CTR-P-BFGE, 0004000000126300). Both are
  what a cartridge holds. The Japanese Monster Hunter 4G (CTR-P-BFGJ, 000400000011D700) followed, from its Rev 1
  cartridge (§8). The 1.1 update is a separate title; supporting it, as an option the player adds, comes after
  1.0 is complete (§8).
- **Input**: a decrypted cartridge image (`.cci`/`.3ds`, NCSD), as Citra, Azahar and the other 3DS ports ask. The
  installer refuses encrypted images; we never ship or ask for keys.
- **Out of scope for 1.0**: the 1.1 update, internet services (Nintendo Network closed in 2024), DLC,
  StreetPass, amiibo, camera, microphone, Download Play.

## 2. What we learned from the cartridges [verified]

- One executable, no CRO modules: about 12.9 MB of code (text 0xcec0ec bytes at 0x100000), compressed in the ExeFS.
  Freedom Unite had overlays; MH4U has none.
- Europe and USA have the same layout (text differs by 0x28 bytes): the second region should be mostly mechanical.
- Assets: 11.4k files, 2.5 GiB, mostly Capcom `.arc` archives the game reads itself; `.mca` audio; 15 Mobiclip
  (`.moflex`) videos.
- Services the game may call (the ExHeader's list): `fs`, `gsp::Gpu`, `hid`, `ir:USER` (Circle Pad Pro / C-stick),
  `dsp::DSP`, `y2r` (video colour conversion), `APT`, `cfg`, `ptm`, `ndm`, `nwm::UDS` (local wireless), `soc`, `http`,
  `ssl`, `ac`, `act`, `frd`, `boss`, `cecd`, `news`, `nfc`, `cam`, `mic`, `dlp`, `am`, `nim`, `ldr:ro`.

## 3. Existing work and how we use it

| Project | What it is | License | Use |
|---|---|---|---|
| fearkov/3dsrecomp | Generic ARM/Thumb/VFP → C recompiler (Rust) | MIT in `Cargo.toml`, no LICENSE file | Candidate recompiler (gate G1). Ask the author to add the LICENSE file before vendoring. |
| fearkov/zakuro | HLE runtime for 3dsrecomp (Rust) | MIT | Reference for kernel and services. |
| Azahar (Citra) | Full 3DS emulator | GPL-2.0-or-later | Main reference for services, PICA200 and DSP HLE; code may be reused with notices. |
| mhvuze/mh4u-decomp | Matching decompilation, EU 1.1 | none | Reading only: function names from its public report, matched onto 1.0. No code copied. |
| TriAevum, clockwork | Native ports (OoT3D, Yo-kai Watch) | GPL-3.0 / none | Proof that native works; TriAevum may be reused, clockwork read only. |

Rules: no game data, dumps or keys from anyone but the player; no code from projects without a license.

## 4. Architecture

The same layering as the PSP (`02-architecture.md`): `games → platforms → core`.

```
platforms/3ds/
  tools/      NCSD/NCCH/ExHeader/ExeFS/RomFS readers, .code decompression (backward LZSS)
  recomp/     ARMv6K/Thumb/VFPv2 → C/C++ (ours, or 3dsrecomp behind our ABI; gate G1), fallback interpreter
  runtime/    memory map, kernel (SVCs, threads, sync, memory, timers), service manager and the HLE services
  gpu/        PICA200 command lists, vertex shader translation, fragment combiners (TEV)
  frontend/   OpenGL 3.3 backend, the two screens' layouts, touch, dialogs
games/mh4u/   regions (CTR-P-BFGP, CTR-P-BFGE, CTR-P-BFGJ), symbols, hooks, enhancements, tests
```

From `core/` unchanged: the SDL3 host, key and pad bindings, the overlay menu, rooms (`core/net/room.hpp`), the
version. From the PSP side, as patterns rather than code: `prepare.py`, the region catalog, frame interpolation by draw
matching, the texture pack loader (3DS packs use Azahar's format).

## 5. Gates (decisions with criteria, before code depends on them)

- **G1 — Recompiler. Decided 2026-11-03: 3dsrecomp**, pinned to a commit, run by developers to generate the C (as
  `prepare.py` generates Freedom Unite's code); our runtime implements its `recomp.h`. Porting the generator to C++ stays
  possible later and is not needed. The evidence: Run 3dsrecomp on the EU `.code` (locally, in `research/`). Take it if: the license is settled;
  it finds the functions (target: over 99% of executed instructions recompiled, as its author measures on other games);
  its output can be fitted to our runtime's ABI (CPU context, memory access, hooks per function); it is deterministic.
  Otherwise write our own emitter in C++ (`platforms/3ds/recomp`), with 3dsrecomp and Azahar as references. Rust would be
  needed only to generate code, never to build a release.
  Read on 2026-11-03 [verified]: 3dsrecomp is about 8k lines of Rust (decoder, discovery from entry points, calls and
  pointers in data, ARM/Thumb/VFP emitters, a differential check against Zakuro's interpreter). It reads `.3ds`, `.cia`
  and `.cxi` and decompresses `.code` itself. Its output targets a small C interface (`abi/recomp.h`: a `Context`, page
  tables for memory, host callbacks for slow memory, `svc`, indirect jumps and the rare instructions it leaves to an
  interpreter, per-function hashes to detect changed code, overrides by address). The host needs an ARM interpreter for
  those instructions. The generated C uses GCC/Clang extensions (statement expressions, `__builtin_*`), so on Windows it
  must be compiled with clang-cl, not MSVC. Zakuro's compatibility list has MH4U USA "Playable" with this recompiler.
  The same path as the PSP would be: our runtime implements `recomp.h`; the generator either runs pinned as an external
  tool or is ported to C++ into `platforms/3ds/recomp` (as PSPRecomp's emitter was), once the author adds a LICENSE file.
  Spike on 2026-11-03 [verified], 3dsrecomp `73b8f9c`, Clang 23.1.4, Windows: `analyze` on EU 1.0 finds 45,132
  functions (8,103 Thumb), 3.25 million instructions, 94.5% of the executable as code, 4.6% literals, 0.9% unreached, in
  1 s (USA 1.0: 45,298 functions, 101 of them from Zakuro's hints). `build` writes 591 C files (696 MiB) and compiles
  them with Clang without a warning into a 352 MiB library in 25 minutes. Measured in Zakuro `781b4a8` (used only as a
  measuring tool), with no input, from boot through the intro and the title screen: after 1,800 and after 10,800 frames,
  0.07% of the executed instructions went to the interpreter. 10,800 frames ran in 27 s (1,790 MIPS); interpreting
  everything, 1,800 frames took 22 s (362 MIPS). Gameplay (village, quests) is not measured yet: it needs someone
  playing.
- **G2 — Renderer.** PICA200 on OpenGL 3.3 (what we have, works on the Deck and modest PCs) unless a measured need
  appears. Decided in M3 by measuring: fragments go to one shader that follows the software path (`gpu/pica_gl.cpp`),
  vertex shaders stay on the processor, the draws of a command list shaded together over all its cores. That reaches
  full speed at twice the 3DS's size on the owner's PC; translating vertex shaders to GLSL waits for a slower PC to ask.
- **G3 — Online compatibility.** Whether our local-wireless rooms can talk to Azahar's network rooms, as our PSP rooms
  talk to PPSSPP's servers. Decided after reading Azahar's room protocol; not needed before M8.

## 6. Milestones

Each one ends with something that runs and an acceptance test.

**M0 — Groundwork (no game code in the repo).** The `platforms/3ds/tools` readers (NCSD, NCCH, ExHeader, ExeFS, RomFS)
and `.code` decompression, with tests on images we build ourselves; `games/mh4u` with the two regions' identification
(sizes and hashes only), outside `MHF_GAMES` so neither the launcher nor Freedom Unite's build sees it until M7.
*Accept*: the tools identify both cartridges, decompress `.code` to the size the ExHeader gives, and the bytes at known
addresses match what an independent implementation reads; every existing test passes unchanged.
*Done 2026-11-03* on Windows: both 1.0 cartridges identified; `.code` decompresses to 16,261,120 bytes (3,970 pages,
the ExHeader's text, ro and data); five addresses read the same bytes as Zakuro; 25 of 25 tests pass.

**M1 — Recompiled code that links.** 3dsrecomp's C for the EU `.code` generated into `user_data/generated` and built
as a static library with Clang (clang-cl on Windows: the generated C uses GCC/Clang extensions), only when the
executable or the pinned 3dsrecomp change, since a full build takes 25 minutes. Our side of `recomp.h`: memory page
tables, `svc`, lookups for indirect jumps, and an ARM/Thumb/VFP interpreter for the 0.07% the code hands back. A 3DS
homebrew test set (devkitARM/libctru), like `homebrew/` for the PSP, starts here.
*Accept*: the program links; the entry point runs until the first service call; what goes to the interpreter is counted.
*Done 2026-11-03* on Windows, with two changes to the order: the runtime loads the library 3dsrecomp builds at run
time (`mhf_3ds_run <image> --code <library>`), and linking the generated code into the program moves to M7, where a
release needs it; the interpreter waits until the game first hands an instruction over (none so far). On the European
1.0: all 43,706 functions match the executable as our loader lays it out; 636,691 instructions run as recompiled code,
none interpreted; the svcs on the way are CreateAddressArbiter, GetProcessInfo (the linear heap's offset) and
ConnectToPort("srv:"); the run stops at the first service request, `srv:` command 0x0001 (RegisterClient).

**M2 — First picture.** Kernel (threads, events, mutexes, shared memory, timers), `srv`, `APT`, `fs` (RomFS, save
archive), `hid`, `cfg`, `ptm`, `gsp::Gpu` (command lists, framebuffers, interrupts), PICA200 basics.
*Accept*: the Capcom logo on the top screen.

*Done 2026-11-04* on Windows: the Capcom logo on the top screen, drawn by our own runtime from the recompiled code of
the European 1.0, with no emulator. On the way: threads and the scheduler, virtual time, service requests, srv:, APT,
fs:USER, hid, cfg, ptm, ndm, nim, frd, gsp::Gpu (GX commands, display transfers, 59.83 Hz vertical blanks), dsp::DSP
(firmware high level, audio frames counted but not played), an ARM/Thumb/VFP interpreter for what 3dsrecomp's analysis
missed (1,894 instructions in 12 billion), and the PICA200 in software (`platforms/3ds/gpu`): command lists, vertex and
geometry shaders, textures, the procedural texture, combiners, tests and blending. With the A button pressed by
`mhf_3ds_run --press-a`, the game shows its opening picture, answers "Create extra data on the SD card?", writes that
data, shows the Capcom logo and the Felynes' loading picture, and stops at `y2r`, for its first video.
Not drawn yet: fragment lighting, fog and mipmaps. The software GPU is far too slow to play: pictures are dumped to
files, there is no window yet.

**M3 — Title screen.** A window with both screens and input, the GPU fast enough to watch (OpenGL, as G2 says), the rest
of the PICA200 (fragment lighting, fog, mipmaps), `dsp` audio played, and `y2r` for the videos: the game decodes its
Mobiclip video itself and asks `y2r` to convert the colors.
*Accept*: the intro video and the title screen with music, at full speed.

**M4 — Into the village.** Saves (create, save, load; import from Checkpoint/JKSM backups) and the SD card's extra data
(the game checks for an SD card), touch on the bottom screen
with the mouse, `ir:USER` (Circle Pad Pro / C-stick: the right stick moves the camera), the game's keyboard and system
dialogs.
*Accept*: create a character, walk the village, save, quit, load.

**M5 — Single player playable.** Quests, monsters, every weapon; performance on a modest PC.
*Accept*: a full low-rank and high-rank quest; a playthrough by the owner with no blockers; 30 fps steady.

**M6 — USA region.** Symbols matched from EU; the USA executable recompiled.
*Accept*: M5's tests on the USA copy.
*In the releases since 0.14.1*, and 4G since 0.15.0 (§8).

**M7 — Launcher and first release.** The launcher refactor (§7), the CCI installer, packaging, the first public alpha.
*Accept*: a player adds a `.cci` in the launcher and plays; Freedom Unite unchanged.
*Started 2026-12-04* (developer builds): the launcher lists 4 Ultimate (`launcher/CMakeLists.txt` adds the 3DS games to
the catalog, with `platform` and `program_id`); "Add my copy" takes a `.cci`/`.3ds`, told by its NCSD header's title id
and checked against the known dump, and used where it is; Play starts `mhf_3ds_play` (placed next to the launcher) with
the cartridge, the title's code library (`<program id>.dll`, next to the launcher, or located in Settings) and
`<saves>/CTR-P-BFGP` as its data folder. Game settings show the 3DS options (window size, 60/120 fps, screens, small
screen size, fullscreen, widescreen) and hide the PSP ones. The runtime now draws at the display's resolution (6x on a
1440p screen: 148 fps on average headless against 164 at 3x), and the corner screen and quest panels are a third smaller.
*2026-12-05*: the in-game menu (Esc or the guide button: volume, screens, fullscreen, controls, quit), no fast-forward,
60 fps only; the launcher's bindings and volume reach the game and the menu's changes go back to it. Packaging:
`package_release.py --runtime-3ds <mhf_3ds_play.exe> --code-3ds <0004000000126100.dll>` puts the runtime next to the
launcher and the code library in `code/`, where the launcher looks for it (with 3dsrecomp's MIT notice); the library
adds about 115 MB to the archive (198.5 MB with Freedom Unite EU alone, tested: installed and booted from the unpacked
archive). The Linux library is the same generated C built with clang 18 (`scripts/build_3ds_code_linux.sh`, 50 minutes
on 8 jobs in WSL, 344 MB, needs only libc); with the Linux `mhf_3ds_play` it reaches character creation on a virtual
display, and the Linux archive with it and Freedom Unite EU is 159.8 MB. Released in 0.14.0.

**M8 — Hunting together.** `nwm::UDS` (local wireless) over `core/net` rooms; private rooms and friends reused; gate G3.
*Accept*: four players on different networks hunt together in the Gathering Hall.

**M9 — Enhancements.** Internal resolution, screen layouts (side by side, single screen with a swap key), 60 fps
(game hook) and interpolation, widescreen, HUD, Azahar-format texture packs.

*Measured 2026-11-29* [verified], European 1.0, headless at twice the size on the owner's PC (RTX 4060, 12 threads),
walking on the sandship's deck:
- **Frame rate**: the title already shows a new picture at every refresh, 60 a second. Its engine steps by the time
  each frame took (`sMain`'s limiter counts refreshes, and gameplay scales with them), and
  our virtual processor leaves its threads waiting 84% of the time, where the console's could not finish a frame in one
  refresh. So 60 fps needs no hook and no interpolation, only a PC that keeps up; interpolation is for later, above 60.
- **Speed**: 68 refreshes a second at the start of the day, 104 after reusing draw jobs, letting the main thread
  shade, vector shaders and specialised fragment shaders (`f0f5fb7`). Vertices shaded four at a time, through ifs the
  four disagree on too (`e212cf6`, `8dc9f04`), took the heaviest scene seen so far, the Dah'ren Mohran's arrival, from
  81 to 105 on average and from 54 to 80 at its slowest. The pictures stayed the same to the pixel throughout. The
  sound cuts the owner heard came from the game running under real time in heavy moments; paced, it now makes 100% of
  real time and the sound never runs dry, windowed or not.
- **Sound of a late game (2026-12-25)**: when the game loses time (a loading, a device too slow for it) the device gets
  less sound than it plays. Playing it up to 20 % slower paid for that, and was heard: the music went flat, then sharp.
  `core/host/audio_stretch.hpp` now plays a few hundredths of a second twice, or leaves them out, where the wave matches,
  so the pitch stays; the speed only moves within 0.6 %, for the two clocks. On one processor core (75-80 % of real
  time) the sound ran dry 33 times in 20 seconds before and never after.
- **Screens**: `mhf_3ds_play --layout` (`screen_layout.hpp`) shows them stacked, side by side, one filling the window
  with the other in a corner (F10 picks the corner), or the top screen alone; F9 changes layout while playing, and the
  mouse touches the bottom screen wherever it is. Every feature of the touch screen stays reachable in one window.
  *Hidden* shows the top screen alone at all times, without a quest's panels or menus and with F9 and F10 off, for mods such as
  Heavenfall that move everything to it.
  Integer scaling (`--integer-scale`, launcher and in-game menu) puts each screen at a whole multiple of its size on
  whole window pixels, and draws at the main screen's multiple on the display. At 1080p the top screen is then 1600 x 960 and
  shown pixel for pixel. Without it, the picture is drawn at 5 times and fitted at 4.5, which softens it.
  `--screen-filter sharp` samples the screens with the nearest pixel instead of linearly; at 1x drawing that gives
  square pixels. Asked for on Discord (2026-12-07); checked in window dumps: the box is exact, and at 1x 96% of 4x4
  blocks are one colour sharp against 3% smooth.
  What is drawn follows the display by default, whatever the window's size: 5 times the 3DS's at 1080p, which integrated
  graphics may not keep up with. Internal resolution (`--render`, launcher and in-game menu, 1x to 8x or Auto) sets it.
  The menu changes it at once: every picture kept on the graphics card is fitted to the new size (`PicaGl::set_scale`).
  Next: the quest HUD's touch panels (map, target camera) beside the top screen, which needs the panel hooks.
- **OpenGL on its own thread** (`a7cc00c`, `653c43b`): the backend records its calls into batches that a second
  thread, which owns the context, runs and swaps (`work_thread.hpp`); the title, the PICA and every read or write of
  guest memory stay on the main thread, so the title's timing and the pictures do not change. With the swap gone from
  the main thread the graphics card showed up as the limit, at 85-93% busy: the fragment shader's TEV and light loops
  were not unrolled, and their indices went through local memory for every pixel. One call per stage and per light
  fixed it portably: 4x went from 53 to 109 fps. Headless at 2x: deck 104 -> 136 fps, the Dah'ren's arrival 111 -> 127
  on average and 79 -> 85 at its slowest. Shader variants now compile in the background (the general shader draws
  meanwhile): with a cold driver cache the longest refresh there went from 780 ms to 43 ms. The main thread is the
  limit again (the title, shading, texture hashes: five lists a frame, 5.9 MB hashed). Tools: `MHF_GL_DRAW_TIMES=<n>`
  times one frame's draws on the card, `MHF_SHADERS_WAIT=1` and `MHF_SHADER_SALT` for compile tests, and the sampler
  names the caller of library code.
- **Less for the main thread** (`a978ba1`): the shading threads write vertices straight into a ring the OpenGL thread
  uploads from (no copy on the main thread, which had been a tenth of its time), and start on a draw as soon as it is
  read instead of when its list ends. Deck 143 fps; the Dah'ren's arrival 139 on average, 98 at its slowest. Tried and
  dropped: Windows' write watching instead of texture hashes (asking costs as much as hashing), smaller shading pieces
  and sending draws during the list (no gain). Measured: the title runs 1.7M instructions a refresh, about 6 host cycles
  each, and some 150k after each list before it waits; running it beside the PICA could save up to about 12% of the
  main thread, but would change the title's timing and every pixel reference, so it waits.
- **Played headless** with `--script` from the owner's save: character select, the sandship's deck, the caravaneer's
  tutorial, the Remobras and the Dah'ren Mohran's arrival, the cannon, running up its arm, the rope and the bilge, with
  no stop and nothing drawn wrong that the dumps show. Not reached yet: Val Habar, a quest, a monster fight.
- **The second video** (2026-12-04): the owner played the tutorial to its end, and the video after it stopped the game
  on a fatal error (err:f) behind a black screen. Each time the game starts `y2r` it asks for its transfer-end event,
  closes the handle it had from the last time, then clears the new one; we gave back the same handle, so closing the
  old one destroyed the event. A handle now names a shared kernel object: a service's event goes to the title as a new
  handle each time, and DuplicateHandle names the same object instead of a copy. Reproduced headless by leaving the
  title screen until the attract video plays again (frame 2360); after the fix the video plays and the whole sandship
  script runs as before. When the game stops anyway, the window says so in a message box and err:f's result and address
  are printed. `MHF_TRACE=1` prints every trace line as it comes.

*2026-11-30, the PC version's own features* [verified headless unless noted]. What they need to know of the game is
read in its own executable ("How the game's objects are found", below). Two ways in, neither changing the recompiled code: a few bytes of memory read or written once a frame, and
`CodeLibrary::replace` for virtual functions, which the title reaches through our lookup.
- **No second eye, no dither grid** (`9f53c6a`): the renderer's settings word has a stereo bit that drew the top screen
  twice even with nothing to show the second picture on, and dither bits that a larger picture shows as a grid; both
  are cleared every frame (`--stereo`, `--dither` keep them). The whole sandship script at 2x: 125 -> 193 fps
  on average, 83 -> 149 at its slowest (the Dah'ren's arrival).
- **The quest HUD on one screen** (`ceff3d0`): the HUD's panel types per slot and its state are read every frame. While
  hunting, the `top` and `top-corner` layouts show the map panel and the target camera panel alone in a corner of the
  top screen (the mouse touches them as it would the touch screen); the quest menu and the big panels bring the whole
  touch screen back. The kick (F, left stick click) and the target camera (T, right stick click) are on keys, by the
  same bits the panels set. Checked on the sandship: the target camera panel and the kick. The map is one of the panels
  the player can choose, not among the first ones; checked in the Ancestral Steppe by putting its kind in a slot.
  Players' reports (December 2026): the HUD switched to the whole touch screen by itself, and nobody found the kick.
  The panels stop updating while someone talks, and the HUD took 5 s of that for the end of the quest; now it keeps
  them while the game's mode (`sGameControl+0x2b`, `[0x00fb6b7c]`) is 1, a quest. A cutscene, where the touch screen
  is black, shows the top screen alone: it is told by the top viewport's camera (`[0x01057294]+0x1c`) not being the
  hunt's (`+0xe0c`). Both checked on the sandship (talks keep the panels, the Dah'ren's cutscene shows the top
  alone). The end of a quest (HUD states 9-12, the kick button reading *Skip*) shows the whole touch screen, so that
  the mouse can tap *Skip*: not seen yet. A notice names the kick's and the target camera's keys the first time a run
  shows the panels.
- **Shadow maps**: the fragment stage's shadow mode (`0x100 & 3 == 3`) keeps the nearest depth of each pixel, and a
  texture unit 0 of the Shadow2D type compares it with the light's distance (texcoord 0's w, less the bias in `0x08B`).
  The renderer drew the casters as ordinary colors and read the map as a texture, so whatever read it came out dark:
  the players' report of darker Aptonoths, and the Dah'ren's back on the sandship. Now a surface drawn in that mode
  keeps its depths in a depth texture beside the color one, ordinary draws over it (the title clears its 128x128 map
  each frame with a quad, not a memory fill) write the depth their color says, and receivers read it through a
  comparing sampler with a linear filter, the hardware's four-texel mix. Only the shader variants for draws over a
  map write the depth, so the others keep the early depth test. Checked on the sandship: the Dah'ren's back lit as it
  should be, the village unchanged; the whole script at 2x within the noise of the old renderer (about 1% slower on
  average over six runs each, while one build varies 4% between runs). Jhen Mohran's shadow over the sand while it
  swims below is not checked yet: it needs a save at that quest.
- **Draws through mapped buffers** (players' report of speed drops): Val Habar draws some 700 times a frame and ran at
  51 fps headless at 2x on an RTX 4060, the card idle in gaps between draws while the driver's thread worked. Each draw
  wrote its values, vertices and triangles with `BufferSubData` into buffers the card was still reading, which makes
  the driver stage and order every write (55 -> 90 fps without the vertices' writes alone). With buffer storage
  (OpenGL 4.4, or `GL_ARB_buffer_storage`) the three buffers are mapped once and written in place, a quarter at a time
  behind fences; without it, or with `MHF_GL_NO_STORAGE=1`, the old way. State calls that change nothing are no
  longer sent (some 25000 a village frame, most the same as the draw before). Val Habar 51 -> 94 fps (100 or more over
  longer runs), the sandship script 91 -> 137, frames identical to the pixel.
- **Widescreen** (`09613e6`, `5f1ce74`): `--widescreen 16:9` (or 21:9, 32:9) widens the three cameras' projections
  through their virtual `getProjMatrix` and stretches the top screen; the layouts (HUD, menus, dialogs) are drawn
  narrower by the same factor in the copy of their vertex shader's uniforms (`Pica::set_vertex_patch`), so they keep
  their proportions, centred. Not done: moving the HUD's sides to the edges.
  The in-game menu turns it on and off (`Widescreen::set`, between two runs of the title); the launcher keeps the choice.
- **HUD scale** (2026-12-28; 3 Ultimate too): `--hud-size 50..100`, in the launcher and the in-game menu. In a quest each
  piece of the HUD is shrunk toward its corner of the top screen, its shaded vertices moved before it is drawn
  (`Pica::set_layout_mover`, `games/mh4u/hud_size.hpp`). A name over someone's head keeps its size and place: 4 Ultimate
  draws those with another projection, 3 Ultimate at another depth (its HUD is at z/w -0.906, the bars with w 170). 3 Ultimate
  draws the clock, the bars and the name at once, so each four vertices have their own corner. The
  quest menu and the supply box stand where the HUD does, so while one is open (`QuestHud::Show::Whole`) all keeps its size.
- **Screen filters** (`193fc97`): `--filters-off bloom,dof,motion_blur,radial_blur,haze`.
- **Above 60 fps** (`50ebe72`): `--fps 120` refreshes the screens as often and raises the engine's cap; the game keeps
  its speed (frame 7200 at 120 Hz shows what frame 3600 shows at 60). A quest starts and plays at 120 too (2026-12-17).
- **Mouse camera** (`dd6372a`): right button held, the mouse turns the camera.
- **The right stick after a quest** (2026-12-30, `games/mh4u/circle_pad_pro.hpp`): the game keeps the Circle Pad Pro in two
  places, the answer given at the title (sUserData +0x54: 0 not asked, 1 no, 2 yes) and an option of each hunter
  (sGameControl +0x7D), off for a new one. The title connects it by the first, and the way back to the village connects or
  disconnects it by the second, so a hunter with the option off lost the stick after the first quest until the title
  connected it again. The runtime always has the stick, so both stay at yes and the question does not come up, as in
  3 Ultimate. The option waits until sMhPad's +0x308 says it is connected: with the option on and nothing connected, the
  game reports a lost connection and turns the option off.
- **Analog camera and aim** (2026-12-30, `games/mh4u/analog_camera.hpp`): the C-stick is all or nothing for the game, so with
  `--analog-camera` the runtime moves the camera and the aim itself, before the title runs, by how far the stick is pushed and
  for as long as the title has run since the last time, and hands the game a centred stick. The mouse always does the same, with
  the setting or without it. `--analog-camera-turn-speed`, `--analog-camera-tilt-speed` (50-200%), `--analog-aim-speed`
  (20-200%) and `--mouse-camera-speed` (25-300%) scale them; at 100% a full push is as fast as the game's own. The game's
  options for inverted axes still count. The camera (`[0x0105729C]`) has a mode at +0xE30: 1 the camera is free, 2 quick aim (a
  bow while it is drawn back too), 4 through the scope; in any other (the village's fixed cameras, the target camera, a
  cutscene) the stick and the mouse reach the game as before. Its turn is at +0xE8C and its tilt at +0xE88, each with a
  smoothed copy that is moved with it so that the picture answers at once; the hunter's aim is at +0xA350 (turn) and +0xA37C
  (height). Measured on the European release with update 1.1: the camera, a heavy bowgun's quick aim and scope, and a bow.
- **Fast forward and pause** (`e05609f`): Tab held, P. Not tried with real keys yet.
- **Texture packs in Azahar's format** (`7232579`, `266c4bc`, `d55d135`): `--textures <folder>`, or
  `<data>/textures/<title id>` (for MH4U, either region's id). A texture is found by Azahar's name for it, CityHash64
  of its bytes (`use_new_hash`) or of its decoded pixels (the old hashes), with CityHash taken from Azahar unchanged;
  images load on threads of their own, at their own size, within 2 GB of the graphics card, and what each area needs is
  learnt and sent to the GPU while it loads (docs/05-runtime-hle.md, "Before they are drawn"). `--dump-textures` writes the
  title's textures under the same names. Checked with packs made from our own dumps, both hashes; the community's
  MH4U HD pack (mhondeck and the MH classic HD Project, 12 GB, USA build) is not tried yet. DDS images (RGBA8, BC1,
  BC3, BC5, BC7: their first level, unflipped, as Azahar) too; not read yet: KTX, separate mip levels.

*2026-12-17, how the game's objects are found* [verified on the five releases]. `scripts/mh4u_addresses.py
<executable>` finds everything `games/mh4u/addresses.hpp` holds, from the decompressed code of a copy
(`mhf_3ds_info <image> --code-out <file>`), and gives the file's numbers for the European and North American 1.0 and 1.1
and for 4G's Rev 1. All of it comes from the executable, which says more about itself than a stripped one would:

- *Classes*. The engine (MT Framework) registers each class with its name, its parent and its size: `sCamera::Viewport`
  is 0x1a8 bytes, `sCamera` 0xe10. The function that returns that registration is number 5, from 0, of the class's
  table of virtual functions, so a name leads to its table. `--classes camera` lists those with that text.
- *Functions*. A filter's `render` is function 12 of its table (`uBloomFilter`, `uDOFFilter`, `uBokehFilter`,
  `uMultiBlurFilter`, `uMotionBlurFilter`, `uRadialBlurFilter`, `uHazeFilter`); a camera's `getProjMatrix`, 19
  (`uMhCamera` while playing, `uFreeCamera`, `uMotionCamera` in cutscenes).
- *Single objects*. `sMhMain`, `sGameControl`, `sMhCamera`, `sLtRender` and `sMhPad` store their own address in a global
  as they are constructed, some in their parent's constructor. The tool follows the object through both.
- *Properties*. The engine registers the settings it can edit with their names: `mMaxFps` at `sMain+0x30` is the frame
  limiter's cap; `mULCDEnableEdit`, `mDitherDisplay0` and `mDitherDisplay1` are bits 0x40, 0x100000 and 0x200000 of
  `sLtRender+0x6ba8`, as the functions that set them show.
- *The quest HUD* (static data). The function at `0x00b9d990` in the European 1.0 runs its thirteen states
  (`hud+0x2a8`): 2 the panels, 3 and 4 the quest menu, 9 to 12 the two ways a quest ends. `0x00b9b3e8` runs the panels'
  own (`hud+0x2a9`): 1 the small ones, 2 one opened to the whole screen, 3 back to the small ones. `0x00b927d4` goes
  through the six slots (`panels+0x7a`, 16 bits each) by kind, of eighteen: 6 the map, 13 the target camera, 14 the kick
  (`sMhPad+0x3f0`, bit 0). The table at `0x00ed2440` gives each kind's shape, and `0x00b99db8` lays the slots out with
  it. `panels+0x58` counts the panels' updates, and `hud+0x27e` asks the target camera to change.
- *Cutscenes*. `0x00c0596c` puts the hunt's camera (`sMhCamera+0xe0c`) in the top screen's viewport (`+0x18`, whose
  camera is at `+0x04`); while a cutscene plays, another camera is there.

## 7. The launcher, without breaking Freedom Unite

Done at M7, when there is a program to launch, and in this order:

1. Characterization tests first: the exact arguments `plan_launch` builds today and the default settings, for EU, US
   and JP Freedom Unite, compared byte for byte.
2. The game id passed everywhere instead of the fixed `mhfu` (`cli.cpp`, `main.cpp`, `chosen_copy`).
3. Common arguments (scale, fps, volumes, keys, pad, online identity) built once; each game adds its own.
4. Settings marked per game; the UI hides what a game does not have (true weapon values, horn songs, PSP HUD size).
5. A CCI installer next to the ISO one; the catalog accepts `kind = "cci"`; saves handled per platform.
6. The characterization tests and the full suite pass unchanged before merging.

## 8. After 1.0

**The 1.1 update** (Europe `0004000E00126100`, v1.1.0 on the eShop; North America `0004000E00126300`, v1.3.0 there; both
call themselves 1.1). It is a title of its own, a `.cia` of about 50 MB that the player dumps from their console,
decrypted. Read on 2026-12-16 [verified]: its first content holds a whole executable, as large in memory as the 1.0's
(16,261,120 bytes, 1,688 bytes more of code in the European one), and a RomFS of 20 files, four per language
(`core_common`, `core_dlc`, `core_lobby`, `core_title`), all of which replace one of the cartridge's. The second content
is not needed. What it adds is the "Gift Area" of the downloads, which needs Nintendo's servers.

- *Runtime*: `CtrImage` reads `.cia` too. `mhf_3ds_play <image> --update <file>` maps the update's executable instead of
  the cartridge's, under the game's own title id, so the saves are the same ones. The RomFS files need no layering of
  ours: the updated game opens both RomFS itself (type 0, its own, and type 5, its update's) and looks in the update's
  first. It stops if there is no type 5, so a copy with the update already in it gets its own RomFS for that too.
- *Code*: a library of its own for each region, named by the update's title id (`code/0004000E00126100.dll`). The
  recompiler refuses an update's `.cia` ("not a game"): give it the first content as a `.cxi` with the program and
  partition ids (0x118, 0x108) set to the game's, then name the library by the update's id.
- *In a release*: each of those libraries would add 115 MB to the download and 370 MB to the disk of everybody, also of
  those without the update. It travels instead as its difference from the game's own library
  (`code/0004000E00126100.patch`, 54 MB in Europe and 56 MB in North America on Windows), which `package_release.py`
  makes with `mhf_code_patch` (`platforms/3ds/tools/code_patch.hpp` has the format) and checks by rebuilding it. The
  launcher rebuilds the library, byte for byte, when the player adds the update or a copy that carries it: a second or
  two. It goes to `games/<disc id>/code/<id of the patch>.dll`, so another release's patch is told from the one in use
  and its library made before the game starts; it goes away with the update. Every block is checked by its hash (XXH3)
  and the file gets its name only when it is whole. Developer builds still use a whole library if they find one.
- *Enhancements*: `games/mh4u/addresses.hpp` has the addresses of both updates, told by the size of the code in the
  ExHeader and found by `scripts/mh4u_addresses.py`.
- *Launcher*: `[update]` in `region.toml` identifies it by its executable. Two ways to have it, for the same entry of the
  Library: Game settings > Game update keeps a copy of the player's `.cia` in the data folder (`games/<disc id>/`), next
  to a cartridge image that is never changed, and can take it away again, backing up the saves each time; or the copy
  added already carries the update (a `.cci`, `.3ds`, `.cxi` or `.cia` whose executable is the 1.1's). A `.cia` of the
  update given to "Add another copy" goes to the copy it is for.

**On Android** (since 2026-12-24; `19-android.md` has the app's side). The same runtime and renderer:

- *OpenGL ES 3.0*: `gl_shaders::stage()` rewrites the shaders' first lines. The depth goes through the position instead of
  being written in the fragment shader, so a phone keeps its early depth test; only the shadow maps and the W buffer
  write it.
- *Clears stay on the graphics card*: the title clears its buffers by filling memory. `Backend::fill` tells the renderer,
  which clears the target when it next draws there, instead of reading the memory back, decoding and uploading it.
- *Vertices*: the vertex shaders run on the CPU four vertices at a time; `gpu/vector4.hpp` gives ARM the same operations
  as SSE. `ctr_shader` checks both, bit for bit, against the ones run one at a time.
- *Shaders*: a variant is compiled in a second context on a thread of its own (`gpu/shader_builder.*`), and the general
  shader draws until it is ready.
- *Buffers*: written through a persistent mapping where the driver has `GL_EXT_buffer_storage`, and otherwise mapped
  without synchronisation.
- It starts at 3x the 3DS's size (1200x720) unless the player picks another.

In the emulator (x86_64, ANGLE over Vulkan): 60 a second in the village and in a quest, with the game's thread busy about
half of the time. The first time each effect appears the driver prepares it, with short stops; it keeps them. Not run on
an ARM device yet.

4G's update (`0004000E0011D700`, its 1.2) is not supported yet. Whether 1.0 and 1.1 can play together is [to check]; if
not, rooms are kept apart by version. Then Generations.

**Monster Hunter 4G** (Japan, CTR-P-BFGJ, title 000400000011D700) *plays since 2026-12-07* (in the release archives since 0.15.0), from
the second print of the cartridge (Rev 1: ExHeader remaster version 1; its executable is 16,072,704 bytes, 4 Ultimate's
16,261,120). 3dsrecomp made its library as for the other two (42,659 functions, 0 differing from the executable; 19
minutes with Clang). On a Japanese cartridge the runtime answers as a Japanese console (cfg's region, language and
country, frd's region), and the game shows its Japanese keyboard at character creation. games/mh4u's enhancements
need 4G's own addresses (`addresses.hpp`): its functions were found by class and slot in its tables of virtual
functions (each class's record in the executable holds its name; getDTI is slot 5) and match the European ones
instruction for instruction; its data through the virtual functions that load it, then checked in memory at run time
against the European instances (`MHF_MEMDUMP`). 4G has fewer singletons than 4 Ultimate, so its pointers sit closer
together, and the first guess that kept the European distances between them was wrong for three of them: the memory
check is what settles them. Checked headless: character creation, widescreen (the 2D layouts keep their shape), the top
screen drawn once (render settings word as in the European run; 131 -> 187 fps there). Not checked: the quest HUD
(needs a quest), 120 fps, the filters in play. The release archives carry its library (about 115 MB more, as for the
USA).

## 9. Risks

- **Licenses**: 3dsrecomp's LICENSE file; the decomp has none (reading only).
- **PICA200 accuracy**: the hardest part of every 3DS emulator; Azahar is the reference.
- **DSP audio**: HLE is enough for most games; MH4U's needs [to check].
- **Build time**: 696 MiB of generated C takes 25 minutes with Clang on one machine; CI and releases need it cached.
- **The console model**: MH4U runs on an original 3DS; we emulate that one (the C-stick reaches the game as a Circle Pad
  Pro, through `ir:USER`). In Zakuro the New 3DS mode crashed at boot.
- **Size of the work**: about seven times Freedom Unite's executable (12.9 MB of code against its whole 1.9 MB executable).
- **Legal**: everything stays "bring your own copy"; no downloaded dumps or updates are used in development.
