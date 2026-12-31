# The macOS release

MHForever for Macs with Apple silicon (M1 or newer), macOS 13 or newer: one application, `MHForever.app`, in
`MHForever-<version>-macos-arm64.zip`. BUILDING.md explains how to build it on a Mac; this is how a release is made
without one.

## 1. Two halves

A program for macOS can only be linked on a Mac, and the games' recompiled code cannot be in the repository
(CONTRIBUTING.md). So the work is split:

1. **On the maintainer's PC**, `scripts/release/mac_code.py` compiles the games' code for `aarch64-macos.13.0` with Zig's
   C and C++ compiler. A PSP or PS2 copy becomes `generated/<copy>/code.a`; a 3DS title, a whole library,
   `code/<title id>.dylib`. Only what changed is compiled again.
2. **On GitHub's Mac**, `.github/workflows/macos.yml` compiles everything else from the release's commit, links each
   game's program with its `code.a` (`mhf_add_psp_code` in `cmake/game_editions.cmake` takes it in place of the
   sources), runs the tests and packs the application.

`release.py build` does both: it packs the compiled code, leaves it in a **draft** release, which only people who can
write in the repository see, starts the workflow and waits. The finished application comes back through the same draft,
and the draft is deleted. Nothing with a game's code is ever a workflow artifact, which anyone could download.

The generated code only includes the runtimes' stable headers, and both compilers follow Apple's ABI, so the halves fit.
Every program is started in `smoke_macos.sh`, and a missing or changed function stops the link before that.

## 2. The application

| Folder in `Contents` | What it has |
|---|---|
| `MacOS` | the launcher, `MHForever-cli`, a program per PSP and PS2 copy and the 3DS runtime |
| `Frameworks` | the 3DS games' code, `<title id>.dylib` |
| `Resources` | fonts, icon, licenses, and `code/<update id>.patch`: the code of a game's update as its difference from the game's |

`scripts/release/package_macos.py` puts it together. It signs every library first and makes the updates' patches from
the signed ones, so the library the launcher rebuilds carries a valid signature: Apple silicon refuses to load any other.

The signature is ad hoc: there is no Apple developer account behind it, and the application is not notarised. macOS
stops it the first time, and the player allows it in **System Settings > Privacy & Security > Open Anyway**. The launcher's
updates do not ask again.

## 3. What it does not have

- **3 Ultimate for Wii U**: its renderer needs OpenGL 4.5 and macOS stops at 4.1. The 3DS version is there.
- **Vulkan**: the preset leaves it out.
- Intel Macs.

## 4. Tests

The `macos` job of `ci.yml` builds, tests, packs and opens the application in every pull request, without any game.
`smoke_macos.sh` checks the signature, that every program starts, that the 3DS games' code loads and that the launcher's
updater installs the archive. A runner has no games, so playing them is tested by people with a Mac.
