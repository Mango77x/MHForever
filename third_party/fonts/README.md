# Fonts

Free fonts used in place of the system fonts of the original hardware (which are never included, see CONTRIBUTING.md).

| Folder | Font | Version | License | Source |
|---|---|---|---|---|
| `liberation-sans/` | Liberation Sans Regular | 2.1.5 | SIL Open Font License 1.1 (`LICENSE`) | https://github.com/liberationfonts/liberation-fonts (TTF as distributed by Debian `fonts-liberation` 1:2.1.5) |
| `noto-sans-jp/` | Noto Sans JP Regular (the Japanese text sceLibFont draws where Liberation Sans has no glyph). Only the licence is stored here: the 4.5 MB font is downloaded by the build and checked against its SHA-256 (`cmake/fonts.cmake`) | 2.004 | SIL Open Font License 1.1 (`LICENSE`, copied as `LICENSE-NotoSansJP`) | https://github.com/notofonts/noto-cjk, tag `Sans2.004`, `Sans/SubsetOTF/JP/NotoSansJP-Regular.otf` |
| `manrope/`, `sora/` | Manrope Regular, SemiBold and Bold, and Sora Bold: the launcher's letters, for the in-game menu (Latin letters only) | 5.3.0 | SIL Open Font License 1.1 (`LICENSE` in each) | https://fontsource.org (`@fontsource/manrope`, `@fontsource/sora`: the `latin` WOFF files, converted to TTF) |

The build copies Liberation Sans and Noto Sans JP next to each executable, into `fonts/`. Manrope and Sora go inside the
programs (`core/CMakeLists.txt`).
