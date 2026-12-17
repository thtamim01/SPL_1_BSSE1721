# Phase 5.5 — Safe chunk cleanup

`--version-cleanup <root>` previews orphan chunk IDs and their logical
payload bytes on local Windows NTFS. Add `--apply` and enter `YES` to
approve the preview shown in that invocation. Cleanup considers only
ordinary raw chunk objects with zero references in committed manifests.
The byte totals come from file lengths. Filesystem allocation and store
metadata are outside those totals. [Version management design](../docs/VERSION_MANAGEMENT_DESIGN.md)

## Planning and deletion

The catalog maps each chunk ID to a reference count. Each occurrence of an
ID counts, including repeats in one version. Cleanup checks history and
version sequences for gaps and validates every referenced payload. It
also recomputes the whole-file fingerprint of each content version in
manifest order. An ordered map records orphan IDs, lengths, filesystem
identities, last-write times and payload fingerprints for the preview.

```text
take the store lock
load the committed manifests and rebuild reference counts
reject sequence gaps and unsafe or unrecognised chunk entries
reject chunk objects with alternate data streams
find zero-reference chunk objects and record their identity and bytes
validate every live chunk and the fingerprint of each content version
release the store lock and display the plan

if --apply and the exact answer is YES:
    take the store lock again
    rebuild and compare the plan with the one shown
    if the plan differs, show the new plan and require fresh confirmation
    otherwise, for each approved orphan:
        open the exact file exclusively and recheck its identity, streams and payload
        mark that open handle for deletion and close it
        check that the chunk path is gone
        stop at the first failure
    report confirmed deletions, failures and remaining orphans
```

The existing store lock serializes cleanup with capture, restore and
publication. It is released while waiting for input, so other operations
can proceed at the prompt. A changed candidate ID, identity, size,
timestamp or payload fingerprint invalidates the confirmation. The
second pass and deletions use the same held lock. Deletion by handle
targets the file that passed the checks. [Windows file disposition](https://learn.microsoft.com/en-us/windows/win32/api/winbase/ns-winbase-file_disposition_info)

Each chunk must have just its unnamed data stream. Deleting the file
would also remove any attached named streams, which are outside the chunk
format. Cleanup checks the stream layout while planning and on the
exclusive deletion handle. [Windows file stream information](https://learn.microsoft.com/en-us/windows/win32/api/winbase/ns-winbase-file_stream_info)

For V versions, R chunk references and C on-disk objects, each complete
planning pass uses ordered-map lookups and insertions in
O((V + R + C) log(1 + V + R + C)) metadata time. Payload validation takes
O(B + A) time for B logical version bytes and A orphan payload bytes.
Shared or repeated chunks contribute once per logical reference to B.
Deletion adds one more read of each attempted orphan. The catalog and
plan use O(V + R + C) metadata space and read at most one chunk into
memory at a time.

## Source map

| Function | Responsibility |
| --- | --- |
| [`Store::loadCatalog`](../src/version_store.cpp#L606) and [`cleanupHasCompleteSequences`](../src/version_store.cpp#L1280) | Rebuild reference counts and reject visible gaps. |
| [`validateCleanupPayloads`](../src/version_store.cpp#L1342) | Verify live chunk bytes and ordered version fingerprints. |
| [`buildCleanupPlan`](../src/version_store.cpp#L1373) and [`hasOnlyUnnamedDataStream`](../src/version_store.cpp#L1306) | Check the directory and stream layout and record eligible orphan objects. |
| [`deleteCleanupObject`](../src/version_store.cpp#L1446) | Recheck the exact file and confirm removal after closing its handle. |
| [`applyCleanupPlan`](../src/version_store.cpp#L1480) and [`runChunkCleanup`](../src/version_store.cpp#L1501) | Stop on a deletion failure, report the result, and reject stale confirmation. |
| [Changed-plan regression](../tests/cli_dispatcher_tests.cpp#L958) and [partial failure regression](../tests/cli_dispatcher_tests.cpp#L1003) | Exercise a recheck after confirmation and failure after an earlier success. |

## Disposable cleanup and restoration demo

The two ordinary orphan files model raw chunks left by interrupted
publication. This script creates all files under a newly created temporary
root before invoking cleanup.

```powershell
$ErrorActionPreference = 'Stop'
$root = (New-Item -ItemType Directory -Path (Join-Path $env:TEMP ('FolderFlow-55-demo-' + [guid]::NewGuid().ToString('N')))).FullName
$exe = '.\build\folderflow.exe'
$source = Join-Path $root 'report.txt'
$id = '0000000000000001'
$v1 = [Text.Encoding]::ASCII.GetBytes('first history')
$v2 = [Text.Encoding]::ASCII.GetBytes('second history')
[IO.File]::WriteAllBytes($source, $v1)
& $exe --version-save $root report.txt --new
if ($LASTEXITCODE -ne 0) { throw 'First save failed.' }
[IO.File]::WriteAllBytes($source, $v2)
& $exe --version-save $root report.txt --file-id $id
if ($LASTEXITCODE -ne 0) { throw 'Second save failed.' }

# Seed two orphan objects to model leftovers from interrupted publication.
$chunks = Join-Path $root '.folderflow-versions/chunks'
[IO.File]::WriteAllBytes((Join-Path $chunks '0000000000000010.bin'), [byte[]]@(0, 255, 7))
[IO.File]::WriteAllBytes((Join-Path $chunks '0000000000000011.bin'), [Text.Encoding]::ASCII.GetBytes('lost'))
& $exe --version-cleanup $root
if ($LASTEXITCODE -ne 0) { throw 'Preview failed.' }
'YES' | & $exe --version-cleanup $root --apply
if ($LASTEXITCODE -ne 0) { throw 'Confirmed cleanup failed.' }
[IO.File]::Delete($source)
& $exe --version-restore $root $id $id --to older.txt
if ($LASTEXITCODE -ne 0) { throw 'First restore failed.' }
& $exe --version-restore $root $id 0000000000000002 --to newer.txt
if ($LASTEXITCODE -ne 0) { throw 'Second restore failed.' }
$olderMatches = [Convert]::ToBase64String([IO.File]::ReadAllBytes((Join-Path $root 'older.txt'))) -ceq [Convert]::ToBase64String($v1)
$newerMatches = [Convert]::ToBase64String([IO.File]::ReadAllBytes((Join-Path $root 'newer.txt'))) -ceq [Convert]::ToBase64String($v2)
"Version 1 exact match: $olderMatches"
"Version 2 exact match: $newerMatches"
if (!$olderMatches -or !$newerMatches) { throw 'Restored bytes differ.' }
```

```text
Chunk cleanup preview
Orphan chunk 0000000000000010 (3 payload bytes)
Orphan chunk 0000000000000011 (4 payload bytes)
Candidate chunks: 2
Candidate payload bytes: 7
Deleted chunks: 2
Failed deletions: 0
Remaining orphan chunks: 0
Restored version 0000000000000001/0000000000000001 to older.txt (13 bytes).
Restored version 0000000000000001/0000000000000002 to newer.txt (14 bytes).
Version 1 exact match: True
Version 2 exact match: True
```

## Failure boundaries

Manifest files, staging files, and all chunks referenced in the validated
catalog stay outside the plan. A gap, malformed or unreadable manifest,
missing or corrupt live payload, or unsafe chunk entry blocks deletion.
A V1 catalog cannot detect a missing latest manifest when the remaining sequence still looks
valid, or distinguish a missing sole manifest from an empty reservation.
A chunk referenced only by a vanished manifest can look like an orphan.
The allocator reserves every ID in the present catalog and chunk directory.
Reusing a removed highest orphan ID leaves references in the validated
catalog unchanged.

Deletions are individual operations. A failure stops the plan, keeps
earlier confirmed deletions in place, and reports the remaining orphan
count when inventory succeeds. A retry rebuilds the plan and requires
confirmation again. The store lock coordinates FolderFlow processes.
It provides no transaction guarantee or protection against hostile
filesystem changes that bypass the lock. FNV-1a checks for accidental
corruption.

## Windows verification

Run `powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\scripts\test.ps1`
from the repository root. The integration cases restore both versions
byte-for-byte after reusing a deleted orphan ID, run cleanup from two
separate CLI processes, and verify that attached alternate data survives.
[Reuse and restore regression](../tests/version_metadata_tests.ps1#L114) ·
[Cross-process confirmation regression](../tests/version_metadata_tests.ps1#L231) ·
[Alternate stream regression](../tests/version_metadata_tests.ps1#L271)

A disposable audit fixture replaced an approved orphan with a separate
file containing the same bytes and last-write time. The original
confirmation returned status 1 and preserved both files. In the same
fixture a hard-linked chunk entry returned status 2 and preserved both links.

The 17 December 2026 MSYS2 GCC 16.1.0 Windows run recorded **173 effective passes,
0 failures and 9 skips** across eight suites, including 51 version-store
integration passes. Seven skips were unavailable symlink fixtures. The
other two were a POSIX FIFO fixture and a scanner ACL fixture that did not
reproduce access denial. The duplicate suite's unavailable symlink counts
once as a skip.
