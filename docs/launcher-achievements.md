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
