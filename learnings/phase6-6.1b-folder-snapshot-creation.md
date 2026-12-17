# Phase 6.1B — Folder snapshot creation

A snapshot is a saved directory tree plus a pointer to an exact saved
version of each file. The selected root is implicit. An empty subfolder
gets its own `DIR` line. An empty file gets a `FILE` line pointing to a
content-bearing version with zero chunks.

## Follow one capture

1. Acquire the existing `store.lock`. Load version manifests and validate
   every published snapshot and its version references under that lock.
2. Walk the selected root with a vector of pending directories. Each
   eligible path gets one row and one observed Windows file identity.
   Record byte count and last-write time for files. Skip recognized
   protected entries and stop on unsafe or unreadable entries. Validate
   the enumerated name before opening it. Win32 can trim a trailing dot
   or space and resolve the lookup to a different entry.
3. Merge-sort the rows by unsigned UTF-8 path bytes. Validate the parent
   directories and use a case-insensitive Windows path map to reject
   collisions. Check the 65,536-row and 16 MiB manifest limits.
4. Assign each file a fresh history ID and version 1. Compare current
   identity, size and time with the inventory. The Phase 5 writer reads
   1 MiB blocks and uses a map from length and fingerprint to candidate
   chunk IDs. It reuses a candidate only after checking every byte.
   Publish each version and keep its file ID, version and manifest
   checksum in the snapshot row.
5. Reopen the captured version records and check the ordered chunk bytes,
   lengths and fingerprints. Inventory the tree again and stop if an
   eligible path, kind, identity or observed file metadata changed.
6. Activate the snapshot extension if needed. Stage the checksummed
   manifest, flush it and parse its bytes back. Reserve the next snapshot
   ID directory exclusively and move the staged file to `snapshot.ffs`
   without replacement. Release the store lock.

```text
with store.lock:
    read file catalog and validate existing snapshot pins
    before = inventory_and_merge_sort(root)
    for row in before:
        if row is a file:
            version = capture_in_new_history(row)
            attach version identity and checksum to row
    verify saved versions and their byte streams
    require same observed tree on a second inventory
    stage, parse and exclusively publish the checksummed manifest
```

The stack avoids recursive calls. The sorted vector produces reproducible
rows and lets the two inventories be compared in one pass. Maps resolve
IDs and check namespace collisions without rescanning every row. The
platform calls verify actual objects, hold a cross-process lock and
publish without replacement. The traversal, merge, parsing and byte
comparison are explicit C++ loops.

For `N` eligible entries, sorting and collision checks use
`O(N log N)` path comparisons. Each comparison is bounded by the path
length. The two inventories use `O(N + P)` metadata space for `P` encoded
path bytes. Reading and verifying `B` captured bytes costs `O(B)) data
work, plus map lookups and the bytes compared against deduplication
candidates. Payload buffers are bounded by the chunk size. Catalog memory
also grows with committed versions, snapshot rows and chunk references.

## What cleanup checks

Each snapshot file row pins one existing content version through its
exact ID, path and manifest checksum. The version's ordered chunk
references already contribute to the Phase 5 counts. Adding a snapshot
creates no second count for those references. Cleanup validates both
catalogs and committed payloads while holding the same lock. After
confirmation it reacquires the lock and compares the orphan plan and
snapshot IDs and checksums. A changed plan requires a fresh run.

If a capture fails after committing some file versions, they remain
available through the Phase 5 commands. A surviving guard without
`snapshots/`, or a reserved slot without its final file, blocks cleanup.
The version store cannot detect every externally deleted record. Loss of
the newest whole snapshot slot, or simultaneous loss of both extension
entries, can remove the evidence of a prior snapshot. A completely
vanished latest unpinned version has the same Phase 5 limitation. The
checksums detect accidental corruption. File reads occur at different
times, so timestamp-preserving or reverted changes can escape the
observations. The write sequence does not provide power-loss durability
across several files. Only ordinary unnamed file bytes and directory
structure are captured. ACLs, named streams, and directory timestamps are
outside the stored format.

## Source map

| Function | Role |
| --- | --- |
| [`inventoryFolder`](../src/version_store.cpp#L1473), [`sortInventory`](../src/version_store.cpp#L1427) | Walk, record identity and merge ordered runs |
| [`captureSnapshotFile`](../src/version_store.cpp#L1541), [`ChunkPool::findOrStore`](../src/version_store.cpp#L972) | Create a fresh file version with byte-verified reuse |
| [`createSnapshot`](../src/version_store.cpp#L1656), [`verifySnapshotPayloads`](../src/version_store.cpp#L1572) | Coordinate the two inventories, file capture and verification |
| [`serializeSnapshot`](../src/snapshot_manifest.cpp#L174), [`parseSnapshot`](../src/snapshot_manifest.cpp#L193) | Share size and tree validation across writing and parsing |
| [`Store::activateSnapshots`](../src/version_store.cpp#L657), [`publishSnapshot`](../src/version_store.cpp#L1610) | Activate compatibility guard and publish without replacement |
| [`loadSnapshots`](../src/version_store.cpp#L852), [`buildCleanupPlan`](../src/version_store.cpp#L1836) | Resolve pins before planning deletion |

## Disposable Windows demonstration

Run from the repository root after building. The fixture is under the
system temporary directory. The orphan and deleted source below both
belong to this fixture.

```powershell
$root = (New-Item -ItemType Directory -Path (Join-Path $env:TEMP ("FolderFlow-61-demo-" + [guid]::NewGuid()))).FullName
$null = New-Item -ItemType Directory -Path (Join-Path $root 'empty'), (Join-Path $root 'notes')
$first = [byte[]]@(0,255,65)
$one = '0000000000000001'
$two = '0000000000000002'
[IO.File]::WriteAllBytes((Join-Path $root 'copy.bin'), $first)
[IO.File]::WriteAllBytes((Join-Path $root 'notes/data.bin'), $first)
.\build\folderflow.exe --snapshot-create $root
[IO.File]::WriteAllBytes((Join-Path $root 'notes/data.bin'), [byte[]]@(0,255,66))
.\build\folderflow.exe --snapshot-create $root
.\build\folderflow.exe --snapshot-list $root
.\build\folderflow.exe --snapshot-show $root $one
.\build\folderflow.exe --version-chunks $root

$orphan = Join-Path $root '.folderflow-versions/chunks/0000000000000003.bin'
[IO.File]::WriteAllBytes($orphan, [byte[]]@(1,2))
'YES' | .\build\folderflow.exe --version-cleanup $root --apply
[IO.File]::Delete((Join-Path $root 'notes/data.bin'))
.\build\folderflow.exe --version-restore $root $two $one
[BitConverter]::ToString([IO.File]::ReadAllBytes((Join-Path $root 'notes/data.bin')))
```

The last command reads file ID 2, version 1. That version refers to
`notes/data.bin` from the first snapshot. The use of `--version-restore`
here tests the existing single-file command.

The observed run listed snapshot IDs `0000000000000001` and
`0000000000000002` in fresh processes, each with two directories and two
files. Selected output from show, chunk reporting, cleanup and restore
follows.

```text
FILE "copy.bin" 0000000000000001 0000000000000001 4eca5754fe283661
DIR "empty"
DIR "notes"
FILE "notes/data.bin" 0000000000000002 0000000000000001 2d275ab22cf5e042
Logical chunk references: 4
Referenced chunk files present: 2
Referenced payload bytes (file lengths): 6
Deleted chunks: 1
Failed deletions: 0
Remaining orphan chunks: 0
Restored version 0000000000000002/0000000000000001 to notes/data.bin (3 bytes).
Restored bytes match: 00-FF-41
```

The four logical references use six stored payload bytes. These counts
exclude storage allocation and metadata overhead. A separately compiled
executable from the Phase 5.5 baseline opened the unused root and then
rejected cleanup with exit 2 after snapshot activation.

## Windows verification

The command below built the application with MSYS2 GCC 16.1.0 and ran
all eight suites on Windows in the pre-commit audit. The result was 190 effective passes,
0 failures and 9 skips.

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\scripts\test.ps1
```

| Suite | Pass | Fail | Skip |
| --- | ---: | ---: | ---: |
| Scanner | 24 | 0 | 6 |
| File index | 17 | 0 | 0 |
| Storage analysis | 10 | 0 | 0 |
| Menu | 16 | 0 | 0 |
| Dispatcher and manifest parser | 43 | 0 | 1 |
| Duplicate detector | 7 | 0 | 1 |
| Quarantine | 9 | 0 | 1 |
| Version store and snapshots | 64 | 0 | 0 |
| **Total** | **190** | **0** | **9** |

The duplicate suite prints a pass line even when its symlink fixture
skips. The table counts that case only as a skip. Other skipped cases
were Windows symlink fixtures, the POSIX FIFO case and a scanner
permission fixture this account could still read. The new snapshot
regressions exercised the row and byte boundaries, empty directories
and files, deduplication across invocations, an unreadable source,
corruption, incomplete activation and slots, dangling and substituted
pins, store locking and stale cleanup confirmation. Interruption cases
use constructed on-disk states. Abrupt power loss, a timed whole-tree
mutation, a late snapshot slot race, and cloud placeholder behavior
were outside this run. [Dispatcher/parser cases](../tests/cli_dispatcher_tests.cpp#L1122) ·
[Version and snapshot cases](../tests/version_metadata_tests.ps1#L86)

The path audit reproduced successful publication with an invalid `.git.`
directory beside `.git`. The new validation order rejects that fixture,
and the regression also covers a trailing space. Cleanup tests verify
that a junction replacing the snapshot directory or a hard-linked
snapshot manifest blocks deletion. In a separate fixture, Phase 6
activated a Phase 5.5 store and still opened the original manifest with
the same SHA-256. The Phase 5.5 executable refused a confirmed cleanup
attempt on the activated store and preserved the orphan bytes.
[Invalid path regression](../tests/cli_dispatcher_tests.cpp#L1095) ·
[Linked storage regression](../tests/version_metadata_tests.ps1#L338)
