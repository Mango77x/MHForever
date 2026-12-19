# RetroAchievements (casual mode)

MHForever can unlock the player's RetroAchievements with the existing achievement sets of the original games. It follows
RetroAchievements' guidelines for recompilations ("Recomps & Decomps" in their documentation, December 2026), which allow
casual mode with no approval. RetroAchievements does not endorse MHForever; never say it does.

## Rules we keep

- **Casual mode only.** rcheevos' client starts in hardcore. `core/achievements` switches hardcore off right after
  `rc_client_create` and never switches it on, so no hardcore unlock and no leaderboard entry (leaderboards are
  hardcore only) is ever sent. `test_achievements` checks that no request carries `h=1` or a leaderboard submission.
- **Existing sets as they are.** The game is found by the RetroAchievements hash of the player's own copy, never by a
  game id written in our code.
- **User-Agent** `MHForever/<version> (<OS>)` followed by rcheevos' clause (`rcheevos/12.5`), the same on every request.
  Until RetroAchievements registers the client name, its server shows an "Unknown Emulator" notice; the owner asks
  RAdmin by on-site message when the feature ships.
- **No password is stored.** The launcher signs in once and keeps the user name and the login token; the game gets
  them in its environment (`MHF_RA_USER`, `MHF_RA_TOKEN`) and clears them once read.
- **Conditions are evaluated by rcheevos** against the game's memory. Nothing is unlocked by our own code.
- **Bugs of ours go to our tracker**, never to RetroAchievements tickets.

## How it works

| Piece | Where | What |
| --- | --- | --- |
| rcheevos v12.5.0 | `third_party/rcheevos` | The client (`rc_client`), the condition runtime and the server API. One local fix (see `THIRD_PARTY.md`). |
| Session | `core/achievements/achievements.*` | Console-independent: signs in with the token, loads the set by hash, raises the notices, fetches badges (64x64 PNG, decoded with stb_image). |
| HTTPS | `core/achievements/http.cpp` | The system's stack: WinHTTP (Windows), the system's `curl` (Linux, post data through a pipe), `java.net.HttpURLConnection` through JNI (Android). One thread per request. |
| PSP glue | `platforms/psp/runtime/src/achievements.cpp` | The disc hash and the memory view; installs the runtime's frame hook. |
| Frame | `sceDisplaySetFrameBuf` (`hle_display.cpp`) | `Runtime::run_frame_hook()` calls `rc_client_do_frame` once per presented frame, as PPSSPP does at each flip, so frame counts in the sets mean what their authors tested. |
| Notices | `Frontend::post_notice`, `Frontend::set_indicator` | The top right corner, while the game has the input (OpenGL renderer only, as the friends' notices): cards with the badge, queued, and a small progress indicator under them. |

### What the player sees

| When | Shown |
| --- | --- |
| The game starts | A card: the game, "N of M achievements unlocked · A of B points", 6 s. Or "No achievements for this copy", or why it could not sign in. |
| An achievement unlocks | A card: "Achievement unlocked · N points", its badge, title and description, 5 s, and a chime. |
| An achievement moves closer (a measured one) | The indicator: its badge, rcheevos' "3/10" (or "45%") and its name, while rcheevos shows it (about 2 s after the last change). Drawn at most ten times a second. |
| A challenge starts | A card: "Challenge under way", 4 s. PPSSPP keeps a small icon up until it ends; a lasting icon would hide the hunting horn's songs, so not for now. |
| Every achievement is unlocked | A card: "Completed · N achievements, P points", 10 s, and a longer chime. |
| The connection drops or comes back | "Offline" (unlocks wait and are sent later) and "Back online". |

The session pings the server while the game runs (rcheevos: 30 s after it starts, then every two minutes, with the set's rich presence when it has
one), so the player's profile shows what they are playing.

A chime plays with an unlock (two bell notes) and with the completed set (four), mixed over the game's own sound at the
"Sound effects" volume (`Frontend::play_sound`). Both are made in code (`core/achievements/sounds.cpp`), no recorded
samples.

### Memory

RetroAchievements numbers PSP memory from 0x08000000: 0x000000-0x7FFFFF is kernel RAM, 0x800000-0x1FFFFFF user RAM
(rcheevos `consoleinfo.c`). The runtime's guest memory has the same layout, so address `a` is read at `0x08000000 + a`;
anything past the RAM reads as nothing.

Checked for Freedom Unite (EU), 2026-12-19: the set's 545 public code notes (RA game 3732) use fixed addresses only, all
inside the executable's image (0x08804000-0x09D65480, mostly `.bss`) or the fixed overlay areas (0x09A5F200,
0x09C19000, 0x09D1A180, 0x09D63000). None depends on where the HLE allocator puts heap blocks.

### Disc hash

MD5 of `PSP_GAME/PARAM.SFO` followed by `PSP_GAME/SYSDIR/EBOOT.BIN`, the files as they are on the disc (the encrypted
executable). `achievements_disc_hash` reads them with our ISO reader, so it works with the same images the runtime plays.

Hashes RetroAchievements links (checked 2026-12-19 with the public hash library): Freedom Unite only the European disc
(`cfc5625956c606b5d0333033d28daffb`, ULES01213); Freedom only the European disc
(`992f8ff9a1ef465d55c136454a9f2085`, ULES00318). The US Freedom Unite (PSN), Portable 2nd G and FUComplete are not
linked: those copies get "No achievements for this copy".

## Checking without an account

`MHF_RA_HOST=http://127.0.0.1:<port>` points the session at another server (rcheevos' `rc_client_set_host`). A small
local server that answers `login2`, `achievementsets`, `startsession` and `awardachievement` with a test achievement is
enough to see the whole path in the real game, frame dumps included (`MHF_GL_DUMP`). Never use it with a real token.

## Not done yet

- The launcher: signing in (user name and password sent once, the token kept), the setting, the achievements list.
- Freedom (EU) uses the same code; it needs its host to call `start_achievements` and a run on each platform.
- Notices under the Vulkan and software renderers.
