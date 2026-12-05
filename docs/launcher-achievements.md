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
