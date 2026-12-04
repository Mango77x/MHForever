# Offline gameplay debug actions (draft)

## FUComplete developer cheat

In the FUComplete developer executable, open the in-game menu and select
**Game → Invincibility (local hunter)**. The switch starts off. Turning it
on changes negative signed HP deltas to zero at the original player health
function. The function continues to handle healing and clamping. The hook
compares the actor with the current local hunter on every call. Damage paths
that bypass the function still need quest testing.

Use **Game → Incoming damage (local hunter)** to scale negative HP deltas
from 25% to 200% in steps of 25%. The default is 100%. For example, a
10 HP hit costs 5 HP at 50%. Fractional damage rounds to the nearest HP,
with a minimum of 1 HP per hit. Invincibility overrides the slider until
switched off. Healing and other actors retain their original deltas.

Prepare from your own files with Python 3.11 or later. From the repository root:

```sh
python games/mhfu/tools/prepare.py --region ULJM05500-FUC --offline-cheats --exe <prepared-elf> --iso <disc-image> --tools <tools-build-dir>
cmake -S . -B <developer-build-dir> -DMHF_MHFU_GENERATED=<printed-folder> -DMHF_MHFU_PROGRAM_NAME=mhfu-fuc -DMHF_MHFU_OFFLINE_CHEATS=ON -DMHF_MHFU_TEST_EBOOT=<prepared-elf>
cmake --build <developer-build-dir>
ctest --test-dir <developer-build-dir> -R mhfu_native_health --output-on-failure
```

Run `mhfu-fuc-offline-dev --window --iso <disc-image> --exe <prepared-elf>`.
Preparation checks the region ELF and overlay identities. The developer host
checks the ELF again at launch, creates a fresh temporary memory stick, prints
its location, and rejects guest network calls. Each launch starts a new session.
Clear `MHF_ADHOC_SERVER` before launch. The production preparation and host
exclude the cheat hook and switch.

## Cold snapshots on a development checkout

Run the following commands from the checkout. Stop the game and any other
writer to the development memory stick before importing or taking a snapshot.
To keep the progress from a finished offline session, copy the temporary
memory stick path printed by the developer host and run:

```sh
python games/mhfu/tools/offline_profile.py import-session "<printed-memory-stick-path>"
```

The command verifies the copy and prints a fresh profile ID. Use that ID with
`backup` below. The session directory stays intact. For an empty profile use
`create` instead.

To play from an imported or restored profile, close any writer to that profile and run:

```sh
python games/mhfu/tools/offline_profile.py resume PROFILE_ID --host <path-to-mhfu-fuc-offline-dev> --iso <disc-image> --exe <prepared-elf>
```

The host creates a new temporary memory stick and waits while the tool copies
and verifies the profile. Gameplay writes to the copy. After quitting, use
`import-session` with the newly printed path to keep this session's progress.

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

Bag and box insertion still require verified native mutation and capacity APIs.
The existing inventory-slot accessor is read-only. Complete the isolated
save adapter and validate persistence before exposing those actions. Other
regions require independent function and actor identity verification.

## Tests

`mhfu_offline_cheats` uses only synthetic data and a fake port. It tests the
damage policy, isolation gates, request validation, single-use confirmation,
stale state, backup failure, partial writes, failed persistence and recovery,
including marker failures and reconstruction of the controller with existing
recovery state.
It does not prove that the real adapter, backup files or game calls work.
