<h1 align="center">
  <img src="assets/branding/banner.png" alt="MHForever" width="720">
</h1>

[![CI](https://github.com/Mango77x/MHForever/actions/workflows/ci.yml/badge.svg)](https://github.com/Mango77x/MHForever/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/Mango77x/MHForever)](https://github.com/Mango77x/MHForever/releases)
[![License: GPL-3.0-or-later](https://img.shields.io/github/license/Mango77x/MHForever)](LICENSE)
[![Website](https://img.shields.io/badge/website-mango77x.github.io%2FMHForever--site-f2a541)](https://mango77x.github.io/MHForever-site/)
[![Ko-fi](https://img.shields.io/badge/Ko--fi-support-ff5e5b?logo=kofi&logoColor=white)](https://ko-fi.com/R5H02CETBS)

**Classic Monster Hunter games on PC, Mac and Android: unofficial native ports through static recompilation.**

MHForever turns the PSP versions of *Monster Hunter Freedom Unite*, *Monster Hunter Freedom*, *Monster Hunter Freedom 2*
and *Monster Hunter Portable 3rd* into native programs for Windows, Linux, macOS and Android: no emulator, any
controller, and a launcher that sets everything up from your own disc image. *Monster Hunter 2* (*Dos*, PlayStation 2)
and *Monster Hunter 3 Ultimate* (3DS and Wii U) and *4 Ultimate* (3DS) play there too. Each game is a module of its own, and more games of the series are
planned.

> Not affiliated with, endorsed by or sponsored by Capcom, Sony or Nintendo. Requires your own legitimate copy of the game.
> No game assets are included or downloaded: no disc image, textures, models, audio, text or saves. "Monster Hunter" is
> a trademark of its owner and is used here only to describe which games the project works with.

Discord: **https://discord.gg/6xrxY2buDf** (bring your own copy of the game; no piracy talk)

Roadmap: **https://trello.com/b/SXqtYryY/mhforever-roadmap** (what is being worked on and what comes next)

Bugs: [issues](https://github.com/Mango77x/MHForever/issues)

## Supported games

| Game | Release | Status |
|---|---|---|
| **Monster Hunter Freedom Unite** | Europe (`ULES01213`, v1.01), North America (`ULUS10391`, v1.01) | **Playable** |
| Monster Hunter Portable 2nd G | Japan (`ULJM05500`, v1.01), also patched with FUComplete v1.4.0 | **Playable** |
| **Monster Hunter Freedom** | Europe (`ULES00318`, v1.01), North America (`ULUS10084`, v1.00) | **Playable** |
| Monster Hunter Portable | Japan (`ULJM05066`, v1.03) | **Playable** |
| Monster Hunter Freedom + Freedom DX | Europe, North America and Japan (original or English), patched with Freedom DX v1.8.6 | **Playable** |
| **Monster Hunter Freedom 2** | Europe (`ULES00851`, v1.01), North America (`ULUS10266`, v1.01) | **Playable** |
| **Monster Hunter Portable 3rd** | Japan and Asia (`ULJM05800`, v1.02), also with the English fan patch | **Playable** |
| Monster Hunter Portable 3rd HD Ver. | Japan (`NPJB40001`, v1.00), a PSP image (`.iso`), also with the English fan patch | **Playable** |
| **Monster Hunter 2 (Dos)** (PS2) | Japan (`SLPM-66280`, v1.04), also with the English fan patch | **Playable**, offline |
| **Monster Hunter 3 Ultimate** (3DS) | Europe (`CTR-P-AMHP`) and North America (`CTR-P-AMHE`), a decrypted cartridge image (`.cci`) | **Playable**, offline |
| Monster Hunter 3 Ultimate (Wii U) | Europe (`WUP-P-AHDP`) and North America (`WUP-P-AHDE`), a decrypted copy in a `.wua` file | **Playable**, offline |
| **Monster Hunter 4 Ultimate** (3DS) | Europe (`CTR-P-BFGP`) and North America (`CTR-P-BFGE`), v1.0 or with the official 1.1 update, a decrypted cartridge image (`.cci`) | **Playable**, offline |
| Monster Hunter 4G (3DS) | Japan (`CTR-P-BFGJ`, the Rev 1 cartridge), a decrypted cartridge image (`.cci`) | **Playable**, offline |
| Other Monster Hunter games | | Planned, see the [roadmap](https://trello.com/b/SXqtYryY/mhforever-roadmap) |

It is still early software: expect rough edges, and reports are welcome.

## Support MHForever

If you enjoy the project and would like to support its continued development, you can leave a voluntary contribution.

<p align="center">
  <a href="https://ko-fi.com/R5H02CETBS">
    <img src="https://ko-fi.com/img/githubbutton_sm.svg" alt="Support MHForever on Ko-fi">
  </a>
</p>

## Features

- **Frame rate**: the games' own 30 fps, or 60 to 180 fps with frame interpolation (heavy scenes may not hold the top rates).
- **Resolution** up to 10 times the console's (the Wii U game keeps its own), **widescreen** for wide windows and screens, and an optional smoother texture filter.
- **HD text** by default, or any `.ttf`/`.otf` font of your own.
- **HD texture packs** made for PPSSPP (such as KHD) and, for Dos, for PCSX2, one per copy of the game. None is included.
- **Mods** in every game but the Wii U one: a `.zip`, a `.rar` or a folder that replaces files of the game, and in
  Portable 3rd, the Japanese Portable 2nd G, Dos, 4 Ultimate and 4G mods that change its code. Each has a switch and a place in
  the order, and a PSP game's mod can have options of its own. None is included.
- **Analog, mouse and touch cameras** in every game, optional; the stick and the mouse aim bows and bowguns too.
- **HUD scale** down to 50% in the PSP and 3DS games. **Projected shadows** and optional extras in every PSP game:
  hold to gather, a sharpness gauge, a fast supply box, fast transitions and skipping the intro. Freedom Unite has
  more: gathering indicators, the hunting horn's songs, true weapon values, item and equipment sets, a weapon tree in
  the smithy.
- **Dos** with the PSP games' controls, optional.
- **RetroAchievements** in casual mode for Freedom Unite, Freedom, Portable 3rd and Dos, on the copies RetroAchievements
  lists: sign in from the launcher's Settings; the achievements unlock as you play.
- **Game wiki** (Freedom Unite, Freedom and Freedom 2 Europe, Dos, Portable 3rd HD Ver., 3 Ultimate Europe, 4 Ultimate, 4G): items, weapons, armor, monsters, drops and quests, read from your own copy. With a wishlist of items, equipment and materials; in Freedom Unite it
  follows your pouch and boxes while you play, and Y shows it in the game.
- **Online play** in every PSP game (Freedom, Freedom 2, Freedom Unite and Portable 3rd) on the PSP ad hoc servers PPSSPP
  uses, with other copies of MHForever and PPSSPP players, plus private rooms with a code, friends added by code, and a
  chat in the hall (optional, on servers that allow it).
- **Discord** shows the game you are playing on your profile (Windows and Linux; it can be turned off).
- **Controllers** work out of the box (tested with a PS5 DualSense); keyboard and mouse too. Buttons can be changed in the
  launcher or the in-game menu (Esc).
- **Advanced controls**: bind what the hunter does instead of a button, with several keys, mouse buttons or controller
  buttons per action, separately for quests, the village, the menus and each weapon. On Android an action can have a
  button of its own on the screen.
- **Windows and Linux** (64-bit), Steam Deck included: the Linux archive carries WebKitGTK, so the launcher opens on
  SteamOS with nothing to install. It is tested on SteamOS's own system in CI and players report it working; the
  maintainers have no Deck.
- **macOS**: every game but the Wii U one, on Macs with Apple silicon (M1 or newer) and macOS 13 or newer.
- **Android**: every game on 64-bit ARM phones and tablets with Android 8 or newer, with touch
  controls or a controller. It is tested on an emulator, not on a phone yet; reports are welcome.

## How to play

On Android, download the `.apk` from the [Releases](../../releases) page on your phone, open it, and allow your browser to
install apps when Android asks. Then add your own `.iso` (`.cci` for the 3DS games, `.wua` for the Wii U one) in the app. On a PC:

1. Download MHForever from the [Releases](../../releases) page and unzip it anywhere (on Linux, see
   [BUILDING.md](BUILDING.md#running-on-linux) for what the launcher needs).
2. Open `MHForever.exe` (Windows), `MHForever` (Linux) or `MHForever.app` (macOS, moved to Applications first; the first
   time, allow it in System Settings > Privacy & Security > **Open Anyway**) and add **your own** plain `.iso` of the game (for
   the 3DS games, a decrypted `.cci` of your cartridge; for the Wii U one, a decrypted `.wua` of your copy). To play 4 Ultimate with its 1.1 update, add the decrypted
   update (`.cia`) from your own 3DS in Game settings, or a copy that already includes it.
3. The launcher checks your copy and prepares everything from it on your PC. Press **Play**.

Your saves live in `Documents\MHForever\saves` on Windows and `~/.local/share/MHForever/saves` on Linux, outside the
program folder, so updating never loses them. On Android they live inside the app, and uninstalling it deletes them: **Back
up saves**, in Game settings, copies them out. They use the PSP's format: import them from a PSP or PPSSPP in Game
settings, or copy MHForever's into PPSSPP (a save only works with its own release of the game).

**Keyboard:** arrows = D-pad, WASD = analog stick, K/L/J/I = cross/circle/square/triangle, Q/E = L/R, Enter = Start,
Backspace = Select.

## What this is

MHForever is not an emulator. The game's program is **statically recompiled** into native code, and the console's
system services are re-implemented. The result is a normal program that runs the game directly, with a modern
launcher around it. That is what makes higher frame rates, any controller and online play practical.

Developed with AI assistance.

## For developers and contributors

Build instructions are in [BUILDING.md](BUILDING.md). Pull requests and bug reports are welcome; every change is reviewed
and merged by the maintainer. See [CONTRIBUTING.md](CONTRIBUTING.md).

| | |
|---|---|
| [Overview](docs/00-overview.md) | [Architecture](docs/02-architecture.md) |
| [PSP platform](docs/03-psp-platform.md) | [Recompiler](docs/04-recompiler.md) |
| [Runtime / HLE](docs/05-runtime-hle.md) | [Freedom Unite module](docs/06-mhfu-module.md) |
| [Freedom module](docs/16-mhf1-module.md) | [Launcher, controllers, Steam Deck](docs/07-launcher-ux.md) |
| [Multiplayer](docs/08-multiplayer.md) | [Private rooms and friends](docs/14-rooms-and-friends.md) |
| [Technical roadmap](docs/10-roadmap.md) | [4 Ultimate (3DS)](docs/15-mh4u-plan.md) |
| [Game wiki](docs/17-wiki.md) | [Freedom 2 module](docs/18-mhf2-module.md) |
| [Android](docs/19-android.md) | [Portable 3rd module](docs/20-mhp3-module.md) |
| [RetroAchievements](docs/21-retroachievements.md) | [Dos (PlayStation 2)](docs/22-mhdos.md) |
| [Mods](docs/23-mods.md) | [3 Ultimate module](docs/24-mh3u.md) |
| [Game wiki: 4 Ultimate data](docs/25-wiki-mh4u.md) | [Game wiki: 3 Ultimate data](docs/26-wiki-mh3u.md) |
| [Game wiki: Portable 3rd data](docs/27-wiki-mhp3.md) | [Game wiki: Freedom 2 data](docs/28-wiki-mhf2.md) |
| [Game wiki: Freedom data](docs/29-wiki-mhf1.md) | [Game wiki: Dos data](docs/30-wiki-mhdos.md) |
| [Wishlist](docs/31-wishlist.md) | [3 Ultimate for Wii U](docs/32-mh3u-wiiu.md) |
| [macOS release](docs/33-macos-release.md) | [HunterVerse](docs/34-hunterverse.md) |

## Special thanks

- **[theguyser](https://github.com/theguyser)**, author of pokke (a port of the Japanese
  release of the same game): the PSP save-data cryptography that lets MHForever read and write saves in the PSP and PPSSPP
  format comes from his project, shared with his permission, along with his time and advice.
- **[sodomon2](https://github.com/sodomon2)**, for the Linux packaging, the desktop integration and the launcher fixes that
  came with them (pull request #7), the keyboard bindings in the launcher (#9), the movies (#12) and the language choice
  (#20).
- **[ibonplix](https://github.com/ibonplix)**, for the first texture pack support (pull request #39): the PPSSPP quick hash, the
  KTX2 decoding and the launcher setting that the HD textures are built on; and for the projected shadows (#90), tuned zone
  by zone across the maps (#195).
- **[Pablo1517](https://github.com/Pablo1517)**, for the hunting horn songs card (pull request #49), the true weapon values
  (#44), keeping the volumes changed in the in-game menu (#45), the fast supply box (#59), browsing the smithy with its
  panels open (#60, with the recompiler's instruction patches) and its improved layout (#62), and the analog camera (#68,
  with the recompiler's call patches), and for the generated region data the game's host reads the region maps through.
- **[LeWonkie](https://github.com/LeWonkie)**, for dozens of pull requests that made MHForever steadier and faster: the
  online play (#196, #198, #203), saving (#197), invitations and privacy in the launcher (#181), the frame pacing
  measurement (#170, #194) and a long run of performance work.
- **[Skadi92](https://github.com/Skadi92)**, for the game wiki (pull request #220), the sharpness gauge (#222), hold to
  gather (#226), fast transitions (#258), and the item and equipment sets, the smithy's weapon tree, the hall chat and the
  other Freedom Unite options of #261.
- **[Yusepp](https://github.com/Yusepp)**, for the gathering assistance: the indicators and the automatic tools (pull
  request #126).
- **[renan-me86](https://github.com/renan-me86)**, for the texture filters and SMAA (pull request #168) and the SteamGridDB
  artwork (#217).
- **[020KIKI](https://github.com/020KIKI)**, for the launcher's scenery, covers and banners (pull requests #147, #183 and
  #190).
- **[SilverJolteon](https://github.com/SilverJolteon/FreedomDX)**, whose Freedom DX patch for Freedom (options, event quests, fixes) MHForever
  runs as its own copy of the game: the player patches their own European, North American or Japanese image with Freedom DX's xdelta and chooses its
  FDXDAT folder in Game settings. Nothing of Freedom DX is included.
- **[The FUComplete team](https://fucomplete.github.io)** ([FUComplete/Patch](https://github.com/FUComplete/Patch)), whose fan patch for the Japanese release (its English translation, events and options) MHForever
  runs as its own copy of the game: the player patches their own image with FUComplete's tool, and the launcher sets its
  options.
- **[Kaneda](https://github.com/sh0t4r0)** (creator of KHD), for the HD text MHForever ships (the game's character map at 16 times its size and every character of
  the font, accents and Japanese included, at 8 times), and for the texture pack ideas.
- **Mobilozor**, for proving HD texture packs on MHForever first (on SteamOS), and for the audit and
  test logs shared with the project.
- **[TeamGDB's Yakumo](https://github.com/TeamGDB/Yakumo)** (MIT), whose frame interpolation MHForever's is ported from, and
  whose texture packs showed how to load them without holding the game up.
- **[PSPRecomp](https://github.com/jessicanataliagta/PSPRecomp)**, the static recompiler framework this project is built on.
- **[fearkov](https://github.com/fearkov)**, for [3dsrecomp](https://github.com/fearkov/3dsrecomp) (MIT), which generates
  4 Ultimate's code, and [Zakuro](https://github.com/fearkov/zakuro) (MIT), its runtime, the reference for MHForever's own.
- **[Azahar](https://github.com/azahar-emu/azahar)** and Citra before it, whose work against the hardware the 3DS runtime
  follows for the GPU's lighting, procedural textures, the DSP's voices and the texture pack format; and
  [3dbrew](https://www.3dbrew.org), which documented the console.
- **[PPSSPP](https://github.com/hrydgard/ppsspp)**, for the executable decryption, the texture pack format, as the reference for how the PSP behaves, and for the
  ad hoc online play its players keep alive: MHForever plays on the same servers, and the launcher's list of servers comes
  from the one PPSSPP publishes.
- **[FFmpeg](https://ffmpeg.org)**, whose libavcodec decodes the movie pictures and sound and the game's music.
- **[Kethen](https://github.com/Kethen)**, for [aemu_postoffice](https://github.com/Kethen/aemu_postoffice), the client and the
  protocol that PSP ad hoc servers speak, which MHForever's online play uses (GPL-3.0, included unmodified,
  with [ENet](https://github.com/zpl-c/enet), MIT).
- **The volunteers who run the PSP ad hoc servers** for the PPSSPP community, and in particular those MHForever lists:
  Socom (socom.cc), Madness Gaming Network (psp.mgn.pub), Games Nexus (adhoc.gamesnexus.ovh), Psi-Hate (psi-hate.com)
  and Neko PSP (cat.wjg.jp).
- **[tclamb/mhp2g-decomp](https://github.com/tclamb/mhp2g-decomp)**, the matching decompilation of *Monster Hunter Portable 2nd G*,
  whose documented formats and names helped a great deal.
- Everyone who tested the releases and reported problems on GitHub, Reddit and Discord.

The full list of third-party code and its licenses is in `THIRD_PARTY.md`.

## License

GPL-3.0-or-later (see `LICENSE`). Third-party components keep their own licenses (see `THIRD_PARTY.md`).
