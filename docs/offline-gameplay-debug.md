# Offline gameplay debug actions (draft)

This is the testable action policy for a future developer-only menu, not an
in-game cheat menu. Only the synthetic test target includes the header. There
are no game hooks or network changes in this patch.

## Cold snapshots on a development checkout

Run the following commands from the checkout. Stop the game and any other
writer to the development memory stick before taking a snapshot.

```sh
python games/mhfu/tools/offline_profile.py create
python games/mhfu/tools/offline_profile.py backup PROFILE_ID
python games/mhfu/tools/offline_profile.py restore PROFILE_ID SNAPSHOT_ID --confirm
```

`create` and `restore` print a fresh profile ID and the path to its memory
stick. `backup` prints a snapshot ID. Keep these IDs for the restore command.
All output files live under the checkout's ignored `user_data/offline-debug/`.
The tool checks the full path list, empty directories and SHA-256 file digests
before publishing a generation. Restoration creates a new memory stick and
preserves both the snapshot and the original profile. Use these commands for
local development with a stopped game. Runtime save locking and the recovery
marker still require integration with the host.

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
execution still require verification. The box insertion function is unresolved. Local FUComplete preparation has now been identified: the executable matches
its region metadata by size and SHA-1, and the game_task, lobby_task and
game_sub overlay files match their individual recorded SHA-256 hashes.
A static comparison with the independently published
[PSP memory map](https://github.com/MEKCCK/mh-psp-memory-map/blob/main/docs/en/memory-map.md)
found a unique corresponding player virtual table in this executable; its
candidate damage method accesses the expected health field, and the game-task
overlay has indirect calls through that virtual-table slot. These findings
are candidates, not an ABI or runtime validation. No symbol or hook is enabled
until the signed argument, complete damage coverage and local actor identity
are verified on the same build. The inventory APIs remain unverified.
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
