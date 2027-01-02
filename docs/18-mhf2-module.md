# Freedom 2 module (`games/mhf2`)

Monster Hunter Freedom 2 (PSP, 2007; Monster Hunter Portable 2nd in Japan) as a game module of its own on the PSP
platform, laid out as Freedom's (`16-mhf1-module.md`). Status: playable; European and North American releases, with
widescreen and frame interpolation.

## 1. The game

| | Europe | North America |
|---|---|---|
| Disc id | ULES00851, version 1.01 | ULUS10266, version 1.01 |
| Languages | English, French, German, Spanish, Italian | English |
| Executable | 1,424,368 bytes encrypted, entry `0x088AB8A0` | 1,419,664 bytes encrypted, entry `0x088AAF28` |
| `DATA.BIN` | 800,002,048 bytes, 10,673 files | 10,625 files |
| Code overlays | 223 in `DATA.BIN` | 223 |
| Program | `mhf2` | `mhf2-us` |

The disc has Freedom Unite's layout: one `DATA.BIN` holding the data and the code overlays, no PRX modules, and the
same cipher, so Freedom Unite's overlay extractor reads it unchanged.

An Asian print of the North American release (same disc id and version) has the same game code: its decrypted
executable differs from the North American one only in the signing trailer after the ELF. Its encrypted executable
differs, so the region lists it in `[[other_prints]]` and the installer takes it as the same release.

## 2. Region maps

The addresses in `regions/ULES00851/symbols.toml` were found by matching Freedom Unite's and Freedom's mapped code
(the instructions around each address, jump targets and address immediates masked, occur once); both games give the
same addresses. The North American map was found the same way from the European one. Mapped: the entry, the overlay
hook (`mh_overlay_prepare`), the static initializers, the draw wait with its flag and the widescreen setting's two
call patches (section 4).

Coverage of the recompiler: 96.0 % of the executable's code and 79.9 % of the overlays' (Europe); 96.4 % and 80.3 %
(North America).

## 3. Developer pipeline

1. Prepare the executable from your own disc image (the launcher's installer, or the developer's decrypter).
2. `python games/mhf2/tools/prepare.py --iso <image.iso> --exe <prepared executable> --tools <build dir>
   [--region ULUS10266]` extracts the overlays and recompiles everything to `user_data/generated/mhf2/<region>/`
   (git-ignored).
3. Configure a build with `-DMHF_GAMES=mhf2 -DMHF_MHF2_GENERATED=<that folder>` and build the `mhf2` target (for North
   America, `-DMHF_MHF2_PROGRAM_NAME=mhf2-us`).
4. `mhf2 --iso <image.iso> --exe <prepared executable> --window`.

MSVC 14.50 stops with an internal error (C1001) optimizing one generated file of the European release (bytes of a
monster's overlay decoded as code); `MHF_MHF2_UNOPTIMIZED` lists the files compiled unoptimized.

## 4. Enhancements

- Frame interpolation (30 to 180 fps) is the frontend's and works unchanged: measured at 60 fps in the village, every
  draw matched between frames with the camera moving, no cuts.
- Widescreen (`--widescreen`), as in Freedom Unite: the two functions that set up a camera store the PSP's 480:272 at
  camera + 8, built with lui/ori into v0, and the call patches `mh_camera_aspect_made` and `mh_camera_aspect_reset` put
  the window's shape there instead (`06-mhfu-module.md`). The camera's culling planes (camera + 0xBD0) are moved out as in Freedom
  (`mh_camera_aspect_culling`, `16-mhf1-module.md`). The launcher offers the setting for Freedom 2 copies.
- HUD scale (`05-runtime-hle.md`) and the advanced controls (`07-launcher-ux.md` §5) work as in the other PSP games.
- The analog and mouse cameras (`games/shared/analog_camera.cpp`): the camera's d-pad code is Freedom Unite's, with the same
  registers, so the same four call patches work (`06-mhfu-module.md` §9). The mouse aims bows and bowguns (since 2026-12-26)
  and so does the analog stick (2026-12-30): the aim's height is at +0x65D in the Player, and the scope's byte, not 0 while
  aiming, at +0x560. A bow has no scope: it aims while it is drawn and R is held. The records of a gunner's weapons are 24
  bytes long.
- Give any item (`--give-any-item`, `games/shared/give_any_item.hpp`): the same two comparisons as in Freedom Unite
  (`06-mhfu-module.md` §9), at each release's own addresses.
- Skip intro, Fast transitions, Hold to gather and the Sharpness gauge (since 2026-12-25; `--skip-intro`,
  `--fast-transitions`, `--hold-to-gather`, `--sharpness-gauge`) and the Fast supply box (since 2026-12-26,
  `--fast-supply-box`; the cooldown is at +0x55A in the Player): Freedom Unite's own code, in `games/shared`, with this
  game's addresses (`06-mhfu-module.md` §9). The structures are the same with some fields elsewhere; Pokke Farm numbers its
  kinds of spot one lower and keeps shorter lists of them (`kFreedom2Farm`), and a sharpness bar has six colours, without purple. As in Freedom Unite, a mining or bug spot in a quest is used with
  Square and the tool selected, and holding Square repeats it.
- Not available: Freedom Unite's other enhancements.

## 5. Measured (2026-12-08)

Both releases, in a window at 30 fps: the boot (the European one's language screen), the title, a new game's
character creation (the name from the on-screen keyboard; the game also looks for a Freedom save to transfer), the
first save, and the village, where the hunter moves; a saved game loads. The launcher adds both copies (the installer
prepares their executables) and starts the game. The maintainer has played it since, with
nothing to report. Online play: `08-multiplayer.md` §1.5.
