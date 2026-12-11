# Launcher achievements (initial stage)

The Achievements screen separates native game awards from launcher milestones. The latter are derived from the existing
launcher-wide `stats.sessions` and `stats.secondsPlayed` counters; they are not character-level achievements and do not
measure quest completions, ranks or monsters hunted. The native launcher records a session after a run of at least five
seconds and emits updated state after exit. Existing totals count immediately; no new state file, remote service, game
data or unlock timestamps are required. Invalid counters are shown as unavailable, not locked.

## Follow-up: native awards

Native awards need game-specific research. The PSP save-data HLE uses a key supplied by the running game. Do not copy
keys, saves, game text or game art into the repository. Prefer game-specific adapters under `games/<id>/` that use
validated symbols or a verified save layout for the exact release and emit only normalized, non-sensitive progress.
Do not apply one region's offsets to another or assume a patched edition shares the same format. Distinguish no save,
unsupported format, unreadable data and real locked awards. Keep the launcher read-only with respect to game saves;
do not infer an unlock date from a file modification time. Native progress must be scoped to the correct character
and copy, including patched editions with configurable save regions. Verify each supported layout locally before
enabling native award display, and use only synthetic data in automated tests.

## Validation

From `launcher/ui`, run `npm run test:achievements` (Node 22.6 or newer), then the usual `npm run build`.
Check keyboard and controller navigation, filters and progress refresh after a game exits. Native game awards are
intentionally unavailable in this stage. No runtime, save-data or multiplayer changes are included.

## Experimental plaintext research (Western MHFU only)

Public technical evidence, pinned to revision 8a1b6bf3ad25c7e273e21c6b03ab1e64529f43e0 of vallode/mhfu-blacksmith:
- [save worker layout and quest flag map](https://github.com/vallode/mhfu-blacksmith/blob/8a1b6bf3ad25c7e273e21c6b03ab1e64529f43e0/apps/blacksmith/public/javascript/save-worker.js)
- [their parser tests](https://github.com/vallode/mhfu-blacksmith/blob/8a1b6bf3ad25c7e273e21c6b03ab1e64529f43e0/apps/blacksmith/test/save-parse.test.ts)
- [award research](https://github.com/vallode/mhfu-blacksmith/blob/8a1b6bf3ad25c7e273e21c6b03ab1e64529f43e0/packages/mhfu-extract/docs/awards.md)
- [IncognitoMan's independent layout notes](https://github.com/IncognitoMan/mhp2g-patterns/blob/23797c7bdb81196861b16c36b77281d1dc462a33/patterns/mhp2g/savedata.hexpat)

The reader is an independent implementation of documented numeric layout facts, not imported code, strings, keys or game assets.
It accepts only a fully plaintext 0x16a0e8-byte export supplied explicitly by the player. The native HLE removes the PSP
encryption layer using the runtime's key; the game's own encoding is a separate layer. This PR adds neither decryption
nor access to the normal save directory. A size/header check cannot authenticate a plaintext file or prove the region.

| Field | Relative to character block | Interpretation |
| --- | --- | --- |
| Awards | 0x67400 | 48 meaningful bits, numeric IDs 0–47 |
| Quest flags | 0x3f88 | 64-byte bitmap, reserved ID positions retained |
| HR | derived | Highest cleared urgent in the documented eight-quest sequence |
| Play time | 0x3fc8 | u32 little endian seconds |
| Captures / largest / smallest / kills | 0x402c / 0x40e0 / 0x4194 / 0x4248 | 90 u16 entries each, ID 0 excluded |

Three character blocks start at 0x1000, 0x6c100 and 0xd7200. Native labels, crown thresholds, automatic collection,
Freedom and JP/FUComplete/Freedom DX remain unverified in MHForever and are not enabled. The importer is gated on
verified Western 1.01 copies only. Even these layouts still require real local comparison with the game's Guild Card.
Neither raw game data nor extracted names are committed. The UI keeps only numeric results in memory until leaving
the page or clearing the import.

Validation protocol: create a disposable local character in each supported release, compare all displayed fields with
the in-game card, complete a known quest, save again, compare both snapshots, repeat a quest to distinguish distinct
flags from completion counts, test a capture and both size extremes, check empty slots and the third slot, and compare
before/after award flags. Do not upload saves or memory dumps. For automatic collection, locate a verified symbol
for the plaintext character block on each executable, read it at a safe point after save completion, then send only
normalized numeric results through a bounded local channel. Never add keys or a second crypto implementation.

Synthetic tests: from launcher/ui run `node --experimental-strip-types --test ../../games/mhfu/tests/plaintextProgress.test.ts`.
A full launcher build and real game validation are still required.

## Runtime collection preparation

The public [live-memory research](https://github.com/vallode/mhfu-blacksmith/blob/8a1b6bf3ad25c7e273e21c6b03ab1e64529f43e0/apps/blacksmith/src/lib/ppsspp-link.ts)
reports a candidate EU character block at guest address 0x0999a100 and a JP candidate at 0x09995e40.
The EU address was inferred by matching a save against RAM; the JP address was found by scanning.
Neither has been validated against MHForever's exact recompiled executable and lifecycle. Do not copy these
addresses into host code, assume that a nonzero header proves liveness, or scan guest RAM in production.

The C++ reader in `games/mhfu/host/hunter_progress.*` is an isolated preparation step, not an active runtime
hook. It requires an explicitly selected candidate layout and stable-loaded-character boundary, receives a
read-only span of exactly 0x6b100 bytes, and outputs numeric records only. Its synthetic CTest checks parity
with the TypeScript fixture, rejects unknown layout/boundary, empty or malformed headers and truncated blocks,
ignores reserved flag bits and monster ID zero, and checks that the bytes remain unchanged.

Before enabling collection:
1. Use the player's own verified EU 1.01 executable matching region.toml. Establish the block symbol and
   the load-complete/save-success hooks through local analysis; validate exact boundaries for returning to
   the title, loading another character, failed save and cancellation. A header may remain valid after unload.
2. Use the active region map, check the entire guest range, and capture only on the owning runtime thread
   after the validated boundary. Do not add a periodic raw-memory scan or a second crypto layer.
3. Associate snapshots with the correct launch, disc and character slot; do not infer a slot from the name.
   Mark unsaved snapshots separately from committed ones. Invalidate previous live state on unload/failure.
4. Send only bounded, versioned numeric snapshots over the existing local link or a dedicated per-launch
   channel; reject stale, mismatched and malformed messages. No raw bytes, character names or credentials.
   Keep transport I/O off the game thread. No automatic snapshot channel or hook is enabled by this commit.
5. Compare saved and live results on a local game, then enable only the tested region. Run
   `ctest --test-dir <build> -R mhfu_hunter_progress --output-on-failure` in a test-enabled build.

## Prepared local message format

The game-specific `hunter_progress_wire.*` module prepares the data contract for the existing authenticated
loopback link (`core/link`). It has no socket or runtime dependencies and is not wired to the launcher or
the guest runtime yet. Each authenticated launch gets a fresh Receiver instance. The owner must close
it at disconnect/exit or when the disc changes. The selected character slot and saved/unsaved flag
must be supplied by a verified game lifecycle hook, never inferred from memory content.

Version 1 uses a bounded (8192 byte maximum) single-line ASCII message:
- `mhfu-progress 1 <sequence> clear`: invalidate current live progress.
- `mhfu-progress 1 <sequence> snapshot <slot> <saved:0|1> <HR> <seconds> <award count> <award IDs...> <quest count> <quest IDs...> <monster count> <id kills captures min max...>`.

Sequence numbers are nonzero and strictly increasing within a connection; reconnecting or starting a new
launch requires a fresh authenticated context. Parsing rejects unknown versions, duplicate/out-of-order
IDs, reserved quests, inconsistent HR, truncated/oversized payloads, and out-of-range values. A stale
snapshot cannot replace a newer snapshot or revive a cleared one. No arbitrary strings, paths or raw
memory are transmitted. No persistent progress is implied by an unsaved update.
Synthetic CTest `mhfu_hunter_progress_wire` covers round trips, the fully populated record, malformed
messages, explicit invalidation and replay/connection isolation. The existing `npm run test:achievements`
also includes both the launcher milestones and plaintext reader tests.

## Authenticated loopback receiver and WebView event

`launcher/native/progress_session.*` now adapts an already authenticated `core/link` connection into
the launcher's JSON event format. It is intentionally not called by the normal launch path until
the game-side producer, executable validation and per-launch environment handoff are implemented.
The adapter accepts only the EU candidate, drains at most 16 complete messages per poll, rejects
replay via the existing Receiver, coalesces updates and returns a clear event on disconnect.
The caller must run it on a worker and forward returned events in order via App::emit; it must
explicitly close the session before exit or disc changes. It never writes saves or persistent state.

The UI recognizes `hunterProgress` events, displays live data only for the matching verified EU
copy, distinguishes saved from unsaved snapshots, and clears live state at launch checking,
exit and failure. Manual imports remain separate and may be shown again after live state clears.
The production launcher still starts no progress listener and the game sends no snapshots.
A new synthetic CTest `launcher_progress_session` exercises the real authenticated loopback
connection, JSON conversion, slot switching, replay rejection, clear, disconnect and disc gating.

## Opt-in launch wiring

Set `MHF_EXPERIMENTAL_PROGRESS=1` in the GUI launcher's environment to exercise connection plumbing
on a library copy marked verified EU 1.01. The launcher creates an ephemeral authenticated loopback
listener and passes its address through the child-only `MHF_PROGRESS_LINK` environment entry, never
via command-line arguments. Without the opt-in the game launch removes any inherited progress address.
The launcher worker accepts at most one authenticated connection and forwards validated JSON events.
It clears on disconnect or process exit. The CLI is unchanged. The game host currently connects before
entering the game and sends only a clear; it does not read guest memory or emit actual hunter snapshots.
The Publisher API is single-owner and may block, so real snapshot publishing still requires a bounded
I/O worker and validated lifecycle hooks. Catalog verification is not proof of the exact loaded
executable hash or live character identity; those must be established before enabling collection.
New CTests cover synthetic publisher sequencing and child-only environment set/remove on both platforms.

## Hash gate and bounded asynchronous sender

The GUI requests progress only when explicitly opted in. The launch plan now checks the
candidate EU executable's exact size and SHA-1 against the catalog's prepared executable
identity before opening the channel. The ordinary launch remains available on mismatch.
This is a check of the selected file before launch, not of bytes later loaded by the
runtime: it does not eliminate a file-replacement race or establish generated-code
identity or a valid character lifecycle boundary. Those checks remain prerequisites
for real memory collection.

The runtime's initial clear is now queued to AsyncPublisher. It holds a maximum of
one pending state plus one in flight; later updates supersede earlier unsent state.
There is no persistent save history, so a saved notification may be coalesced with
a newer unsaved state. The I/O thread exclusively owns the connection, and the
mailbox lock is never held across network I/O. A 250 ms per-send socket timeout is
required before the worker starts; this is not a strict end-to-end message deadline.
Shutdown drops pending state and joins the sender; disconnect invalidates the
launcher display. Socket connection/authentication still happens before gameplay.
Synthetic tests cover async sequencing, latest-state coalescing, invalid input,
clear, stop and peer disconnect, plus rejection of a same-sized wrong executable.
No native snapshot collection is enabled.

## Reverse-engineering anchors and local identification

Public JP research at [tclamb/mhp2g-decomp, 05bb6df](https://github.com/tclamb/mhp2g-decomp/blob/05bb6defdbe5aedca0cc6e78a799db67bf5bbaed/config/eboot.symbol_addrs.txt)
identifies the following **JP-only** symbols; these are not EU addresses or verified lifecycle hooks.

| Symbol | JP address | Meaning / limitation |
| --- | --- | --- |
| sceUtilitySavedataInitStart | 0x0890C160 | PSP import stub, not game load completion |
| sceUtilitySavedataGetStatus | 0x0890C178 | PSP import stub |
| sceUtilitySavedataShutdownStart | 0x0890C190 | PSP import stub |
| sceUtilitySavedataUpdate | 0x0890C1A8 | PSP import stub |
| MemoryStick constructor | 0x0889B1D4 | Game class construction, not savedata success |
| MemoryStick singleton pointer | 0x09A4099C | Object pointer slot |
| GuildCard singleton pointer | 0x09A4E178 | Object pointer slot, not the loaded hunter block |

The JP [MemoryStick declaration](https://github.com/tclamb/mhp2g-decomp/blob/05bb6defdbe5aedca0cc6e78a799db67bf5bbaed/include/memory_stick.hpp)
also identifies a routine at 0x088C28C0 taking MemoryStick* and char*. Its purpose is not established.
No decompiled source is copied into MHForever. Existing EU and US symbol maps contain no verified
character load, save success, unload or award-validation functions. Do not extrapolate by subtracting
a regional address delta.

Build and run the local static metadata scanner (use one's own matching plain executable and locally
extracted overlays; verify SHA-1 against the active region.toml and overlay hashes against its manifest first):

```sh
cmake --build --preset linux-clang --target mhfu_progress_xrefs
# Use the actual tool path under the build directory.
mhfu_progress_xrefs <plain-EU-executable> --overlays user_data/overlays/ULES01213 \
  --address 0x0999a100 --address 0x0999e088 --address 0x09a01500
```

The three EU address candidates are the externally reported hunter block, that block plus quest
bitmap offset, and that block plus award bitmap offset. They remain unverified. The tool discovers
savedata import stubs by NID, then reports candidate direct J/JAL cross-references and adjacent
LUI+ADDIU/ORI address pairs. Overlay matches use `module=<exact .ovl filename>` (the same
name as the regional manifest and `prepare.py --award-call-site MODULE ADDRESS`) and a separate
`overlay_id=<header ID>` field, not the DATA.BIN file ID. Renamed or unsafe module names are rejected.
It scans executable ELF sections and the full overlay payload as the recompiler does, so overlay
data can produce false positives. Indirect calls, nonadjacent pairs, GP-relative access, and address
calculations through pointers are not detected. It does not infer a function entry. Keep results local.

For dynamic research on a generated build set `MHF_TRACE_SAVEDATA_CALLS=1` before starting the game.
The optional HLE trace emits init, finished and shutdown metadata, including guest RA, candidate RA-8,
mode, status, data length and result when available. It records no key or buffer contents; ordinary
existing HLE logs may contain other data and should not be shared. Never enable MHF_SAVEDATA_LOG,
which logs key material. A successful PSP request does not prove that the game's own decoding or
character selection is complete. Confirm the call instruction and enclosing game function locally.
Do not treat RA-8 as a function entry (tail calls and indirect calls need separate analysis).

For the EU award candidate, the existing `PSPRECOMP_WATCH_WRITE=0x09a01500` and
`PSPRECOMP_WATCH_WRITE_SIZE=6` can help find writer dispatch PCs in a watch-enabled build.
For the quest bitmap use 0x0999e088 and size 64. Use disposable characters, offline only.
The existing watch logs contain old/new values and thread names: keep those logs under local
research/; share only the relevant numeric code addresses and verified symbol names.
The reported PC is the runtime's dispatch PC, not necessarily the exact store instruction.
AOT builds compiled with PSPRECOMP_AOT_ASSUME_NO_WRITE_WATCH cannot be relied on for this test.
Use the existing overlay activation log to distinguish overlapping modules; do not identify
functions by address alone.

Validation sequence: capture boot and load, cancel a load, change slots, complete a known quest
that unlocks a previously locked award, save successfully, cancel a save, and return to title.
Correlate the savedata trace and write-watch candidate PCs with local disassembly and confirm
the actual load-complete, save-success, unload and award writer function boundaries. Only after
that add region-scoped symbols and hook registration. This commit does not claim that these four
game functions have been located or enable automatic collection.

## EU award-function research (external static evidence)

The [Blacksmith award notes, pinned revision](https://github.com/vallode/mhfu-blacksmith/blob/8a1b6bf3ad25c7e273e21c6b03ab1e64529f43e0/packages/mhfu-extract/docs/awards.md)
describe EU executable and overlay functions. These are independently documented static candidates,
not functions confirmed in a running MHForever build. The notes explicitly describe the limits of
their fixture and dynamic testing. No game code, instruction words, award strings, or assets are copied.

| Candidate (EU 1.01 only) | Module | Address |
| --- | --- | --- |
| award bit writer | executable | 0x088551F0 |
| award bit test | executable | 0x08855278 |
| general award condition sweep | executable | 0x0887BB48 |
| title-related checks | executable | 0x088FD170 |
| additional routine called after granting (semantics unconfirmed) | executable | 0x08858840 |
| hunter rank (returns zero-based rank per external research) | executable | 0x0884FCB0 |
| quest cleared test | executable | 0x0884FE80 |
| capture counter | executable | 0x0884FF38 |
| hunt counter including captures | executable | 0x0884FF4C |
| group largest-size getter | executable | 0x0885028C |
| group smallest nonzero-size getter | executable | 0x08850338 |
| group hunt counter | executable | 0x08850520 |
| award population count | game_sub | 0x09C27E38 |

The [rank notes](https://github.com/vallode/mhfu-blacksmith/blob/8a1b6bf3ad25c7e273e21c6b03ab1e64529f43e0/apps/blacksmith/src/lib/hunter-rank.ts)
also give JP rank candidate 0x0884FBF4. No US equivalent is established. Do not copy a regional delta.

Crucially, the EU pointer slot 0x089CC438 cited by the award research matches the existing
`mh_game_sys` symbol in MHForever's EU map. External savestate research reports an object at
0x09999C60 and a persistent hunter block at object +0x4A0 (= 0x0999A100 in that sample).
This is a better pointer-based lead than a fixed RAM block, but does not prove that the
object exists, that the character is loaded or which save slot is active. The US and JP maps
also have their own GameSys pointer symbols; their layout and lifecycle must be checked independently.

The extended scanner accepts explicit `--call-target` parameters for direct J/JAL references
to game routines. For `--address`, it additionally recognizes adjacent LUI plus integer
load/store with signed displacement, to find direct accesses to pointer slots.
Example, after verifying the local executable and overlays against the repository manifests:

```sh
mhfu_progress_xrefs <plain-EU-executable> --overlays user_data/overlays/ULES01213 \
  --address 0x089CC438 --address 0x09A01500 \
  --call-target 0x088551F0 --call-target 0x08855278 \
  --call-target 0x0887BB48 --call-target 0x08858840 \
  --call-target 0x088FD170 --call-target 0x0884FCB0 \
  --call-target 0x0884FE80 --call-target 0x09C27E38
```

Overlay call targets can be ambiguous because code addresses are reused. The report identifies the
caller image; it does not prove the target overlay is active. The tool does not trace register
dataflow, dereference pointers, determine callers reached via JALR, or establish function entry
boundaries. In particular, do not interpret the award writer as a hook for save success: awarding
and committing a save are distinct events. Verify the setter's arguments, return convention and
call sites locally before choosing an observation point after its original code executes. No new
region symbols or game hooks are registered by this research step.

## AOT-only post-call award observer

Existing entry hooks and pre-instruction call patches cannot distinguish a completed
call from an entry or a branch into its continuation. The new region patch kind
`after-call <expected-target>` is deliberately limited to direct JAL instructions.
The recompiler verifies the exact target and rejects malformed/unaligned addresses,
conflicting patches, delay slots and guarded caller bodies. The emitted observer runs after the original delay slot, original callee
and return-link check, before continuing the caller. It is not entered in the
interpreter's pre-instruction hook table. Host observers must leave guest state
unchanged. This feature has no effect on maps without an after-call patch.

For local research only, `prepare.py --award-call-site MODULE ADDRESS` accepts a
single locally identified EU 1.01 JAL to the externally documented award setter
candidate 0x088551F0. The optional path requires Python 3.11+, verifies the prepared
ELF length and SHA-1 against region.toml and, for overlay callers, the selected
overlay length and SHA-256 against the regional manifest. It generates a local
copy of the symbol maps under user_data/progress_research and writes to a separate
generated folder. No production region map is changed. Select the caller only
after inspecting actual xrefs and verifying module identity. Example (replace
MODULE and CALL_SITE with locally confirmed values):

```sh
python3 games/mhfu/tools/prepare.py --iso <own-iso> --exe <own-plain-elf> \
  --tools <tools-build> --region ULES01213 --award-call-site MODULE CALL_SITE
```

Build the generated research program, then set `MHF_TRACE_AWARD_RETURN=1` for
a local offline test. The host observer emits only the guest return address; it
does not read character memory, report the award ID, modify guest registers, or
send progress to the launcher. Trace only a disposable local character. The
return address establishes a normal return of the chosen direct call, not that
the award flag changed, or that a save was committed. Argument registers can be
clobbered by the callee; do not read them as original arguments after return.
The exact caller, argument convention, character identity, before/after award
bit comparison and save/unload lifecycle still require local verification.
Synthetic emitter tests verify parsing, destination checks, call/check/observer/
continuation ordering and exclusion from the interpreter call table; no
game-specific code is included.
