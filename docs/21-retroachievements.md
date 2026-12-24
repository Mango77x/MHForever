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
  them in its environment (`MHF_RA_USER`, `MHF_RA_TOKEN`) and clears them once read. The token never goes on a command
  line (other users can read those), into a log or to the launcher's page.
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
| Account | `core/achievements/account.*` | For the launcher: the sign-in (`login2`, the password once or the saved token) and a copy's achievements with the player's casual unlocks (`achievementsets`, `unlocks` with `h=0`). Same User-Agent as the games. |
| Launcher | `launcher/native/launcher.cpp` (`ra_*`), `launcher/ui/src/RetroAchievements.tsx` | Settings > RetroAchievements signs in and out and turns achievements in games on or off; Home shows the chosen copy's achievements. |
| Games | `games/mhfu`, `games/mhf1`, `games/mhp3` (`host/main.cpp`) | Each calls `start_achievements` before it runs the game, with `achievement_window_notices` (`platforms/psp/frontend/achievement_notices.hpp`: cards, chime, indicator) in a window or `achievement_log_notices` headless. |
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

Checked for Freedom (EU) and Portable 3rd, 2026-12-20, the same way:

- **Freedom** (RA game 3591): 279 notes, all inside the executable's image (0x08804000-0x09AF9A80).
- **Portable 3rd** (RA game 17976): 1,796 notes. The ones marked `{PSP}` (and the disc serial at 0x08966C5C) are inside
  the executable's image (0x08804000-0x09E7DD80); the ones marked `{PS3}` (0x09F4FCAC and up) are the HD Ver.'s, which
  has 64 MB and lays memory out differently. The set reads the serial to tell them apart.

### Disc hash

MD5 of `PSP_GAME/PARAM.SFO` followed by `PSP_GAME/SYSDIR/EBOOT.BIN`, the files as they are on the disc (the encrypted
executable). `achievements_disc_hash` reads them with our ISO reader, so it works with the same images the runtime plays.

Hashes RetroAchievements links (checked 2026-12-19 with the public hash library, and against the copies on 2026-12-20):

| Game | Copy | Hash | RA game |
| --- | --- | --- | --- |
| Freedom Unite | Europe, ULES01213 | `cfc5625956c606b5d0333033d28daffb` | 3732, with the Guild Master and Multiplayer subsets |
| Freedom | Europe, ULES00318 | `992f8ff9a1ef465d55c136454a9f2085` | 3591 |
| Portable 3rd | Japan, ULJM05800, and the same disc with the English patch | `8b9e9a82fe447607cf3c07d6852e21b1` | 17976, with the Multiplayer subset |
| Portable 3rd HD Ver. | Japan, NPJB40001, and the same disc with the English patch | `f169d84a13732812d75a1d02dea3341c` | 17976, the same set |

The English patch changes only `USRDIR/DATA.BIN`, so the Japanese copy and the English one have the same hash, the one
RetroAchievements calls "TMO v5". Other copies are not linked and get "No achievements for this copy": Freedom Unite
US (PSN), Portable 2nd G and FUComplete, Freedom US and Japan and Freedom DX (its executable is patched), Freedom 2 (RA
game 3730 has no achievements), and HD Ver. images whose executable is signed the other way (`20-mhp3-module.md` §2; hash
`8246c219804beae1336a9ed9169f415c`), although the program is the same. RetroAchievements' other hashes for Freedom Unite (`e3ca28ba...`, `0818485f...`) are
European copies it uses to open each subset on its own; the European disc already brings both.

### The launcher

- **Sign in** (Settings > RetroAchievements): user name and password, sent once to RetroAchievements in the body of a
  POST. The launcher keeps `retroAchievements = {user, displayName, avatarUrl, points, enabled, token}` in
  `launcher.json`. On Windows the token is sealed for the user with DPAPI (`sealed:<base64>`), so a copy of the file on
  another account or system does not carry it; on Linux and Android it is `plain:<token>` in the user's own profile, as
  the SteamGridDB key is. Signing out removes the whole entry. The identity backup never includes it.
- **The page never sees the token**: `state()` gives `signedIn`, the names, the avatar, the points and `enabled`.
- **Launch**: when signed in and on, the launch plan adds `MHF_RA_USER` and `MHF_RA_TOKEN` to the program's
  environment (`LaunchPlan::env`): an environment block on Windows, the `envp` of the spawn on Linux, an Intent extra
  that `GameRun.prepare` sets with `Os.setenv` on Android. Off, the game plays without signing in.
- **Home**: an Achievements card for the games that support them (Freedom, Freedom Unite, Portable 3rd and Dos, any copy;
  the card says when RetroAchievements has no set for it): unlocked of total, points, a bar, and the badges
  (unlocked first, the locked ones in RetroAchievements' grey version). It is loaded again when a game session ends,
  with a token check that brings the account's points up to date. The disc hash is computed once per copy and kept as
  `raHash` in its record.
- **Android**: the launcher has no SDL, so it gives the HTTPS code its own JNI environment
  (`achievements::set_android_jni`); the games keep using SDL's, found at run time.

### Subsets

RetroAchievements has two subsets for Freedom Unite, each a game of its own with its own hash in the hash library:
**Guild Master** (game 44728) and **Multiplayer** (45079). The copy's own hash asks `achievementsets` for its sets: the
core set and the bonus subsets RetroAchievements attaches to it come together, and rcheevos runs them all (a specialty
or exclusive subset would need its own hash, which no player's copy has). So:

- **In the game**: the game card counts the core set and names the subsets in its eyebrow ("casual mode · 2 subsets";
  each subset's counts go to the log). An unlock card names its subset ("Achievement unlocked · Guild Master ·
  25 points"). Finishing a subset gives a "Subset completed" card with that subset's counts and picture.
- **In the launcher**: the Home card shows the core set at the top and a row per subset (unlocked of total, points, a
  bar); "Show all" shows every set's badges. A subset's unlocks are asked for with its own game id (`unlocks&g=44728`).

Checked with a real account (2026-12-20): for the European copy RetroAchievements sends all three, the core set (242
achievements, 5,020 points), Multiplayer (128, 1,345 points) and Guild Master (41, 1,000 points), both subsets as
bonus sets. The core set also carries RetroAchievements' "Warning: Unknown Emulator" (id 101000001, 0 points, shown
unlocked) until MHForever is registered: rcheevos leaves it out of its counts, and so does the launcher's list.

### Badges

A badge on the Home card grows a little under the mouse (or keyboard focus) and, clicked, opens that achievement's page
on retroachievements.org (`/achievement/<id>`) in the system's browser: `mhf_raOpenAchievement` takes only the number,
so the page cannot open any other address. Windows asks the shell (`ShellExecuteW`); Linux and the Deck run `xdg-open`
with the system's environment (the bundled WebKitGTK's libraries do not reach the browser); on Android the page follows
the link and the app hands it to the browser (MainActivity).

### The RA mark

The Settings section and the Home card show RetroAchievements' "RA" mark next to their titles, to name the service
they are about. It is loaded from RetroAchievements' own server (`static.retroachievements.org`), as the badges are, and
is not shipped with MHForever; without a connection it is simply left out. It says nothing about RetroAchievements
endorsing MHForever, and nothing near it may.

## Checking without an account

`MHF_RA_HOST=http://127.0.0.1:<port>` points the session at another server (rcheevos' `rc_client_set_host`). A small
local server that answers `login2`, `achievementsets`, `startsession` and `awardachievement` with a test achievement is
enough to see the whole path in the real game, frame dumps included (`MHF_GL_DUMP`). Never use it with a real token.
The launcher honours the same variable (and the game it starts inherits it); with `unlocks` answered too, the sign-in,
the Home card and a launch can be checked in the real window.

## Not done yet

- The launcher's list is a card of badges with their names on hover; a full page with descriptions and rarity is not
  done.
- Freedom and Portable 3rd: checked headless on Windows against the local server (each set's own copy hash, a test
  achievement on the disc serial), and Portable 3rd's English patch played with a real account on Windows (an unlock and
  its casual points, 2026-12-20). Not played on Linux and Android.
- Notices under the Vulkan and software renderers.
- Cards during a video: in a window run of Portable 3rd (2026-12-20) the opening video showed black and an unlock
  raised during it was never seen; past the video, in the menus, the cards show. Not looked into yet.
