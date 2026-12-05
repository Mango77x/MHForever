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
