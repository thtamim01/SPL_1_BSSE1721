# Phase 5.1 — Persistent version metadata

Phase 5.1 records original paths, filenames, sizes, and last-write times.
Each saved record is **metadata only, no stored bytes, non-restorable**.
Even an empty source creates a metadata record rather than a file backup.
The [version design](../docs/VERSION_MANAGEMENT_DESIGN.md) describes the
later milestones for content storage and recovery.

## How the code works

1. The CLI requires either `--new` or `--file-id`. The version handler validates
   the root on a local Windows NTFS volume and checks every source path
   component for links or reparse points. It resolves the opened file
   before deriving the root-relative long path or creating a store. A missing,
   unsafe, or write-locked source leaves a first-time store uncreated.
2. Under the exclusive store lock, the handler scans the history directories.
   A nested `std::map` holds file IDs and version numbers in numeric order.
   For a new history, an empty catalog starts at ID 1. Otherwise the next
   ID is one above the greatest reserved directory ID. Within a history,
   a new version is one above the greatest committed version number.
   `nextId` refuses to increment the maximum unsigned 64-bit value.
3. `openCaptureSource` opens the file with write and delete sharing denied.
   The shared `countBufferedBytes` loop adds the actual bytes read in each
   64 KiB block. It includes a short final read and rejects errors or
   overflow. The version handler discards those bytes, checks the total
   against the open handle's size, and rechecks size and last-write time
   after reading. The handle stays open through manifest publication.
4. The writer builds a `FOLDERFLOW_VERSION 1` record with fixed field order.
   The FNV-1a checksum covers the bytes through the newline after `END`.
   It exclusively creates a staging file, writes, flushes and closes it,
   then reads it back through the same parser used for committed records.
   A Windows rename without replacement publishes the final `.ffv`.
5. Every list or show invocation rebuilds the map from final manifests.
   The parser checks the IDs against the filename and directory, validates
   numeric fields and paths, verifies the checksum, and requires EOF.
   A malformed final manifest blocks catalog access and saves. An unfinished
   staging file is never a version.

Capturing a source takes O(B) time for B bytes and a fixed 64 KiB read
buffer. Building the catalog uses O(F + V) map nodes for F histories and V
versions, plus path storage. Identifier selection uses the largest keys in
the ordered maps, so there is no separate counter file to reconcile.
A historical path filter walks the versions and can return several file IDs
when a path was reused. The path filter never chooses a history for a save.

## Source map

The line numbers below refer to the Phase 5.1 checkpoint. See the
[current version store source map](phase5-5.3-chunk-deduplication-and-reference-counting.md#source-map)
for the updated implementation.

| Area | Function or entry point |
| --- | --- |
| [CLI routing](../src/cli_dispatcher.cpp#L47) | `runCommand` dispatches the three version commands. |
| [ID validation](../src/version_store.cpp#L250) and [sequencing](../src/version_store.cpp#L270) | `parseId` accepts positive 16-digit lowercase hex IDs. `nextId` checks overflow. `saveVersion` selects maxima at lines 707–708. |
| [Path validation](../src/version_store.cpp#L152) | `resolveRoot` checks the local NTFS root. `capturedPath` at line 214 verifies containment using the opened source's normalized volume path. |
| [Opening the source](../src/version_store.cpp#L561), [metadata capture](../src/version_store.cpp#L588) and [buffered counting](../src/scanner.cpp#L19) | `openCaptureSource` validates and opens the file. `captureMetadata` reads Windows FILETIME and reuses `countBufferedBytes`. |
| [Format writer](../src/version_store.cpp#L291) and [parser](../src/version_store.cpp#L338) | `serializeManifest` and `parseManifest` write and check the exact metadata format. |
| [Staging](../src/version_store.cpp#L392) and [publication](../src/version_store.cpp#L421) | `writeStagingFile` and `publishFile` write and publish without replacement. |
| [Locking](../src/version_store.cpp#L431) and [reload](../src/version_store.cpp#L477) | `Store::open` acquires the lock. `Store::loadCatalog` rebuilds ordered histories. |
| [Protected names](../src/protected_paths.cpp#L47) | `isProtectedName` includes the version directory for ordinary workflows. |

## Disposable Windows demonstration

Run from the repository root after `.\scripts\build.ps1`. Each invocation
below starts a fresh process. The fixed timestamps make the manifest example
reproducible.

```powershell
$versionDemo = (New-Item -ItemType Directory -Path (Join-Path $env:TEMP ("FolderFlow-51-demo-" + [guid]::NewGuid().ToString("N")))).FullName
$first = Join-Path $versionDemo 'report.txt'
$id = '0000000000000001'
[IO.File]::WriteAllText($first, 'abc')
[IO.File]::SetLastWriteTimeUtc($first, [DateTime]::FromFileTimeUtc(134417772000000000))
.\build\folderflow.exe --version-save $versionDemo report.txt --new --metadata-only
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Move-Item -LiteralPath $first -Destination (Join-Path $versionDemo 'renamed.txt')
$renamed = Join-Path $versionDemo 'renamed.txt'
[IO.File]::WriteAllText($renamed, 'edited')
[IO.File]::SetLastWriteTimeUtc($renamed, [DateTime]::FromFileTimeUtc(134417772100000000))
.\build\folderflow.exe --version-save $versionDemo renamed.txt --file-id $id --metadata-only
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
[IO.File]::WriteAllText($first, 'another')
[IO.File]::SetLastWriteTimeUtc($first, [DateTime]::FromFileTimeUtc(134417772200000000))
.\build\folderflow.exe --version-save $versionDemo report.txt --new --metadata-only
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
.\build\folderflow.exe --version-list $versionDemo --path REPORT.TXT
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
.\build\folderflow.exe --version-show $versionDemo $id '0000000000000002'
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Get-Content -LiteralPath (Join-Path $versionDemo ".folderflow-versions/files/$id/0000000000000002.ffv")
```

The three saves exited successfully. These were the observed IDs, paths,
and sizes. Each entry also printed
`Content: METADATA_ONLY (metadata only, no stored bytes, non-restorable)`.

| Invocation | File ID | Version | Path | Size |
| --- | --- | --- | --- | --- |
| Save with `--new` | `0000000000000001` | `0000000000000001` | `report.txt` | 3 bytes |
| Save after rename with `--file-id` | `0000000000000001` | `0000000000000002` | `renamed.txt` | 6 bytes |
| Save a different `report.txt` with `--new` | `0000000000000002` | `0000000000000001` | `report.txt` | 7 bytes |

The `REPORT.TXT` query returned the two original-path records under different
IDs. `--version-show` returned the renamed 6-byte observation. The final
`Get-Content` printed the following record.

```text
FOLDERFLOW_VERSION 1
FILE 0000000000000001
VERSION 0000000000000002
PATH "renamed.txt"
NAME "renamed.txt"
SIZE 6
MTIME_FILETIME 134417772100000000
CONTENT METADATA_ONLY
END
MANIFEST_FNV64 ef4b4fa5308c164a
```

## Failure boundaries

An incomplete initial store needs inspection and is never silently reused.
A failed publish leaves earlier records intact and may leave an owned staging
file. No cleanup command is provided. The lock serializes cooperating
FolderFlow processes. The write and rename steps do not provide a power-loss
transaction, and the noncryptographic checksum detects many accidental
changes without authenticating the catalog. Local Windows NTFS is the tested
platform. The CLI uses the application's existing Windows argument encoding.

Version metadata describes the observation during capture. The open handle
blocks ordinary write and delete access for the operation. Sharing flags
do not block all attribute changes. The before-and-after checks detect a
size or last-write time change observed during the read. They do not prove
that every attribute stayed unchanged until publication or provide a
filesystem snapshot. [Windows file sharing](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-createfilew)

## Windows verification

`powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\scripts\test.ps1`
built the application and completed all eight suites with MSYS2 GCC 16.1.0.

| Suite | Effective passes | Failures | Skips |
| --- | ---: | ---: | ---: |
| Scanner | 24 | 0 | 6 |
| Index | 17 | 0 | 0 |
| Storage analysis | 10 | 0 | 0 |
| Menu | 15 | 0 | 0 |
| CLI dispatcher | 34 | 0 | 1 |
| Duplicate detector | 7 | 0 | 1 |
| Quarantine | 9 | 0 | 1 |
| Version metadata integration | 13 | 0 | 0 |
| **Total** | **129** | **0** | **9** |

The duplicate runner reports its unavailable symlink fixture as both a skip
and a pass. The table counts it only as a skip. The remaining skips were
unavailable Windows symlinks, a POSIX FIFO fixture and a scanner ACL fixture
that did not produce a real denial. The version storage 8.3 alias, junction
ancestor and denied publication fixtures passed.

The focused audit added tests for a missing source and for a source held
open for writing. An unsuccessful first save leaves no store, and a blocked
append preserves the old manifest and leaves the next version number
available. The malformed-manifest test also checks an otherwise valid
record with a stale checksum and a record missing its final newline.
