# Offline gameplay debug actions (draft)

This is the testable action policy for a future developer-only menu, not an
in-game cheat menu. Only the synthetic test target includes the header. There
are no game hooks, addresses, save-file writes, or network changes in this patch.

## Proposed actions

- Invincibility: filter negative damage deltas for the verified local player only.
  Preserve healing, zero deltas and all other actors.
- Add an item to the bag or box: validate the item and capacity, preview the exact
  request, consume explicit confirmation, take a complete verified snapshot,
  revalidate the request, invoke the native inventory and normal save path, and
  verify the resulting quantity. Block further mutations after a partial or failed
  operation until confirmed recovery.
- Restore: explicit separate consent, isolated offline profile, unloaded save.

The adapter must bind an immutable isolated profile and guarantee that networking
cannot become active. A currently empty server or room is not sufficient. Its
access epoch must change on session, character or capability changes. The adapter
must implement durable recovery across process restarts. The policy now queries
the adapter for a verified backup and recovery state (unknown fails closed).
The adapter must atomically publish a complete snapshot, persist a recovery
marker before mutation or cold restore, and clear it only after verification.
Every destructive adapter call receives the expected access epoch. No real
filesystem adapter is implemented yet.

## Integration gates

Before wiring any action into the host, verify the function signatures, actor
identity and supported inventory entries on locally prepared game executables
for each region. The existing inventory-slot accessor is read-only. External
research identifies candidate ItemManager bag addition/capacity functions and
a player damage function; their binary identity, return semantics and native
execution still require verification. The box insertion function is unresolved. A locally installed FUComplete
executable matches the region metadata by size and SHA-1, but this alone
does not establish any of the required native function signatures.
Do not use arbitrary memory writes or interpreter fallback.

A future build must exclude the actual developer menu and its hooks from
production, use an isolated save root, prevent online entry, and demonstrate
backup/restore with actual files. Test the native call path and offline gameplay
on the developer's own copy, without committing game data. No multiplayer
transport or protocol changes are proposed.

## Tests

`mhfu_offline_cheats` uses only synthetic data and a fake port. It tests the
damage policy, isolation gates, request validation, single-use confirmation,
stale state, backup failure, partial writes, failed persistence and recovery,
including marker failures and reconstruction of the controller with existing
recovery state.
It does not prove that the real adapter, backup files or game calls work.
