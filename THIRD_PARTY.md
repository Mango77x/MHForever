# Third-party components

Every dependency included in `third_party/` is listed here with its license, version/commit and origin.
Read `docs/02-architecture.md` §9 before adding anything.

| Component | Path | License | Version | Origin |
|---|---|---|---|---|
| PSPRecomp framework | `third_party/psprecomp/` | MIT | `f6e7d41` (2026-08-13) | https://github.com/jessicanataliagta/PSPRecomp |
| PSPRecomp instruction emitter (derived) | `platforms/psp/recomp/instruction_emitter.cpp`, branch conditions in `emitter.cpp` | MIT | `f6e7d41` | moved out of PSPRecomp's `tools/codegen_main.cpp`, notice kept in the file |
| Frame interpolation matching (derived) | `platforms/psp/frontend/frame_matching.*` | MIT | Yakumo `b61852a`, pokke `3eaa497` (2026-10-30) | ported from Yakumo's `profiles/mhp3rd/host/gpu/frame_interpolation.*` (https://github.com/TeamGDB/Yakumo, Copyright (c) 2026 PSPRecomp contributors and Yakumo contributors), with the camera vote of theguyser's pokke `profiles/mhp2g/host/gpu/frame_interpolation.cpp`; notice kept in the files |
| stb_truetype | `third_party/stb/` | MIT or public domain | v1.26 | https://github.com/nothings/stb |
| stb_image, stb_image_write | `third_party/stb/` | MIT or public domain | v2.30 and v1.16 (`003501f`), unmodified | https://github.com/nothings/stb. Texture packs: PNG images (PNG only) and texture dumps |
| Basis Universal transcoder, with the zstd it uses | `third_party/basisu/` | Apache-2.0 (Basis Universal), BSD-3-Clause (zstd, of its BSD/GPL-2.0 choice) | `073eb6a`, `transcoder/` and the zstd files it includes, unmodified | https://github.com/BinomialLLC/basis_universal. Texture packs: the KTX2 images (UASTC, ETC1S, zstd) of PPSSPP-format packs. Brought in by ibonplix |
| xxHash | `third_party/xxhash/` | BSD-2-Clause | v0.8.3, `xxhash.h` unmodified | https://github.com/Cyan4973/xxHash. Texture packs: xxh32 and xxh64 keys and the palette hash |
| SMAA (Subpixel Morphological Antialiasing) | `third_party/smaa/` | MIT | `71c806a` (`SMAA.hlsl`, `AreaTex.h`, `SearchTex.h`, `LICENSE.txt` unmodified) | https://github.com/iryoku/smaa (by Jorge Jimenez et al.). Optional 3-pass OpenGL 3.3 Core SMAA 1x anti-aliasing |
| Texture pack format (PPSSPP's `textures.ini`) | `platforms/psp/frontend/texture_pack.*` | facts of a format; the quick hash is ported | PPSSPP master (2026-10-30) | The format's rules (key layout, hashes and the bytes they cover, wildcard order, sections) follow PPSSPP's documentation and `GPU/Common/TextureReplacer.cpp` / `TextureDecoder.cpp` (https://github.com/hrydgard/ppsspp, GPL-2.0-or-later, compatible with this project's GPL-3.0-or-later); the quick hash was ported from `QuickTexHashNonSSE` by ibonplix. The loading design (images decoded off the game's thread, a memory budget, reviewing a pack before it is installed) follows Yakumo's texture packs (`profiles/mhp3rd/host/gpu/texture_pack*.cpp`, https://github.com/TeamGDB/Yakumo, MIT); no Yakumo code was copied |
| PRX decrypter (PPSSPP `Core/ELF/PrxDecrypter`, trimmed) + libkirk | `third_party/ppsspp_prx/` | GPL-2.0-or-later (PrxDecrypter), GPL-3.0-or-later (`kirk_engine`), GPL-2.0-or-later or GPL-3.0-or-later (`bn.c`, `ec.c`), public domain (`AES.c`), permissive (`SHA1.c`) | PPSSPP master, 2026-10-19 (`ext/libkirk`, `Core/ELF/PrxDecrypter.*`) | https://github.com/hrydgard/ppsspp. See `third_party/ppsspp_prx/NOTICE.md`. Used only by the launcher's executable preparation |
| PSP save-data cryptography (AES-128, AES-CMAC, the `sceChnnlsv` scheme) | `third_party/pokke_save_crypto/` | MIT | pokke `profiles/mhp2g/host/save_crypto/` (2026-10-20 handoff), unmodified | theguyser's pokke project, which is not public (used with its author's permission). See `third_party/pokke_save_crypto/NOTICE.md`. Used only to read and write the data of saves |
| aemu_postoffice client (adhocctl and postoffice relay clients for PSP ad hoc servers) | `third_party/aemu_postoffice/` | GPL-3.0 (binaries that include it are distributed under GPL-3.0) | `51e8409` (2026-10-22), desktop files with nonblocking TCP writes | https://github.com/Kethen/aemu_postoffice (by Kethen). See `third_party/aemu_postoffice/NOTICE.md`. Online play (`docs/08-multiplayer.md` §1.2) |
| ENet, single-header variant (bundled with aemu_postoffice) | `third_party/aemu_postoffice/ext/enet/` | MIT | zpl-c/enet v2.7.0 | https://github.com/zpl-c/enet |
| Liberation Sans Regular (font) | `third_party/fonts/liberation-sans/` | SIL OFL 1.1 | 2.1.5 | https://github.com/liberationfonts/liberation-fonts (TTF as packaged by Debian `fonts-liberation` 1:2.1.5) |
| HD text (the game's character map at 16 times its size, and glyph sheets of every character at 8 times) | `assets/hd-text/` | made for MHForever by Kaneda, from Liberation Sans and Noto Sans JP (SIL OFL 1.1) | 2026-11-13 | The Latin character map the game builds at boot from MHForever's font, drawn again at 4096x4096; shipped in `fonts/hd-text/` and drawn as a built-in texture pack |

Fetched at build time (not stored in the repository):

| Component | Used by | License | Version | Origin |
|---|---|---|---|---|
| libdatachannel | reliable WebRTC data channels in private halls | MPL-2.0 | 0.24.2 (`4e4f489`) | https://github.com/paullouisageneau/libdatachannel |
| libjuice | ICE transport for libdatachannel (picohash callbacks use matching function types; patch in `third_party/peer_transport/`) | MPL-2.0 | `5948a41` | https://github.com/paullouisageneau/libjuice |
| usrsctp | ordered SCTP streams for libdatachannel | BSD-3-Clause | `fec583d` | https://github.com/paullouisageneau/usrsctp |
| plog | libdatachannel logging | MIT | `94899e0` | https://github.com/SergiusTheBest/plog |
| Mbed TLS | DTLS backend for libdatachannel | Apache-2.0 OR GPL-2.0-or-later | 3.6.8 (`82e6999`) | https://github.com/Mbed-TLS/mbedtls |
| FFmpeg licence and source note | `third_party/ffmpeg/` | LGPL-2.1-or-later (Linux, built here); LGPL-3.0-or-later (the Windows DLLs, a prebuilt `--enable-version3` build) | 7.1.5 (`FFmpeg-SOURCE.txt`) | `FFmpeg-LICENSE.txt` is FFmpeg's own `COPYING.LGPLv2.1` and `FFmpeg-LICENSE-LGPLv3.txt` is the `LICENSE.txt` of the Windows build; the source note records, per platform, the version, where the source or the archive is, its SHA-256 and the configure flags. Only these files are stored here, never a binary of the library |
| FFmpeg (libavcodec, libavutil) | `platforms/psp/runtime/src/media/` (`avc_decoder.cpp`: H.264 pictures of the movies; `atrac_decoder.cpp`: their ATRAC3+ sound) and `platforms/psp/runtime/src/hle_atrac.cpp` (the music of the game) | LGPL-2.1-or-later, never GPL and never non-free | On Linux, the system's build (pkg-config, `MHF_FFMPEG=system`, the default there); release archives and Windows pin 7.1.5 (SHA-256 in `cmake/ffmpeg.cmake`) | https://ffmpeg.org. The pinned build is configured LGPL-only by `cmake/ffmpeg.cmake`, and the configuration is checked after configure (`License: LGPL version 2.1 or later`, `CONFIG_GPL 0`, `CONFIG_NONFREE 0`) so a GPL or non-free build fails the build instead of shipping: `--enable-static --disable-shared --disable-programs --disable-doc --disable-avdevice --disable-avformat --disable-avfilter --disable-swscale --disable-swresample --disable-network --disable-autodetect --disable-everything --enable-decoder=h264 --enable-decoder=atrac3 --enable-decoder=atrac3p --disable-x86asm --disable-debug`. Replaced the `at3_standalone` extract (removed 2026-10-24) with the same upstream decoders |
| Noto Sans JP Regular (font) | sceLibFont, the Japanese text (`platforms/psp/runtime/src/hle_font.cpp`); its licence is in `third_party/fonts/noto-sans-jp/` | SIL OFL 1.1 | 2.004 (SHA-256 pinned in `cmake/fonts.cmake`) | https://github.com/notofonts/noto-cjk (tag `Sans2.004`, `Sans/SubsetOTF/JP/NotoSansJP-Regular.otf`) |
| webview | `launcher/` (system web view host) | MIT | 0.12.0 (`3ab4b5d`, `cmake/webview.cmake`) | https://github.com/webview/webview |
| WebKitGTK 4.1 and the libraries it needs beyond GTK (ICU, libsoup, GStreamer, libxml2...) | Linux release archive only, `lib/webkit`, for systems without WebKitGTK (`scripts/bundle_webkit_linux.py`); loaded at run time, never linked into our programs | WebKitGTK: LGPL-2.1-or-later and BSD-2-Clause; each library its own (the archive's `licenses/webkitgtk` holds every package's copyright file) | Ubuntu 24.04's packages at release time (versions in `licenses/webkitgtk/README.txt`) | Ubuntu's binary packages, unmodified except the path to WebKit's helper programs in `libwebkit2gtk-4.1.so.0`; source: https://launchpad.net/ubuntu/+source |
| WebView2 SDK headers | `launcher/` on Windows (headers only; the runtime is part of Windows) | BSD-3-Clause | 1.0.1150.38 | NuGet `Microsoft.Web.WebView2` |
| React, React DOM | launcher UI, bundled into the launcher executable | MIT | 19.3.1 (`launcher/ui/package-lock.json`) | https://react.dev |
| Motion | launcher UI animations, bundled | MIT | 14.3.0 | https://motion.dev |
| Sora, Manrope (fonts via Fontsource) | launcher UI, bundled | SIL OFL 1.1 | 5.3.0 | https://fontsource.org |
| Vite, vite-plugin-singlefile, TypeScript | build tools for the launcher UI (not shipped) | MIT / Apache-2.0 | see `package.json` | npm |
| SDL3 | `core/host` (window, input, audio) | zlib | 3.2.24 (SHA-256 pinned in `cmake/sdl3.cmake`) | https://github.com/libsdl-org/SDL |
| pspdev toolchain + PSPSDK | builds our own `homebrew/` tests only | GPL/BSD (tools), BSD (SDK) | latest release | https://github.com/pspdev/pspdev |

Generated data: `platforms/psp/hle/nids.csv` (library, NID, function name) is extracted by `scripts/extract_nids.py` from the
PSPSDK stub libraries (pspdev, BSD-licensed). It contains identifiers only, no SDK code.

Knowledge sources (no code copied): `tclamb/mhp2g-decomp` (CC0) documented the DATA.BIN header layout, the scrambling scheme and
the `MWo3` overlay header used by `games/mhfu/tools/`. The game's substitution table itself is never included.

Known-how sources for the movie player (no code copied): PPSSPP's `sceMpeg` and `MediaEngine` (GPL-2.0-or-later) established
the PSMF/MPEG-PS layout, the ring buffer fields, the access unit structure and the pixel layout `sceMpegAvcDecode` produces;
the MHP3rd profile of the Yakumo project (private, used with its author's permission) showed the same flow end to end.
`platforms/psp/runtime/src/hle_mpeg.cpp` and `src/media/psmf_demuxer.cpp` are our own implementation, written against
the player's own files and those references, and say so in their headers.

Never include: Sony PGF fonts, firmware, game assets. The executable preparation module (`launcher/native/install/`) is ours; its decryption comes from
`third_party/ppsspp_prx/`. The installer decrypts the player's own disc at install time, so no decrypted game code is stored here.
