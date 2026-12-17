# Phase 5.4 — File reconstruction and restoration

`--version-restore <root> <file-id> <version-number> [--to <relative-file>]`
restores the bytes of a committed content-bearing version on local Windows
NTFS. The default destination is the original recorded path. An explicit
destination is relative to the selected root. Its parent must already exist
and the final name must be free. The original source file can be absent.
Metadata-only versions, including records for empty files, have no payload
to restore. A content-bearing empty version creates an empty file.

## Reconstruction algorithm

```text
hold the exclusive store lock and find the requested file ID and version number
reject a metadata-only record
resolve and validate the existing destination parent and check the final name
exclusively create an owned temporary file in that parent

assembled length = 0
assembled fingerprint = FNV-1a offset
for each reference in manifest order:
    open the exact chunk ID without following links
    buffer the chunk up to its recorded length and reject any excess
    check the actual length and chunk fingerprint
    append the verified bytes to the temporary using binary writes
    update the assembled byte count and file fingerprint
require the assembled length and fingerprint to match the manifest

flush the owned temporary and rewind it
re-read it in 64 KiB blocks and independently check length and fingerprint
recheck the destination parent and publish the owned file without replacement
on failure, attempt deletion through the handle for this operation's temporary
```

The catalog's ordered maps select a particular history and version. The
manifest vector preserves byte order and repeats. For example, references
`[7, 3, 7]` restore chunk 7 twice, on either side of chunk 3. Two versions
can refer to the same raw object. Restore reads the ID named by each
version and validates it against that reference. It neither rewrites the
object nor changes its reference count.

The reconstruction and temporary read-back take O(B + M) time for B
output bytes and M ordered references, after loading the committed catalog.
The payload processing uses bounded memory. It holds at most one 1 MiB
chunk at a time and uses a separate 64 KiB buffer for the read-back.
Catalog memory depends on the number of versions and references. The
temporary uses up to B bytes of logical file space in the destination
directory while the restore is in progress.

## Source map

| Function | Responsibility |
| --- | --- |
| [`Store::loadCatalog`](../src/version_store.cpp#L606) | Load and validate committed histories. |
| [`openRestoreParent`](../src/version_store.cpp#L1561) | Verify the directory chain and normalized volume path and hold the checked parent open. |
| [`RestoreTemporary`](../src/version_store.cpp#L1592) and [`publish`](../src/version_store.cpp#L1630) | Exclusively own a sibling file, clean up using its handle, and publish without replacing an occupant. |
| [`reconstructVersion`](../src/version_store.cpp#L1659) | Replay ordered chunk IDs, validate length and FNV-1a, and write each verified block. |
| [`verifyRestoreOutput`](../src/version_store.cpp#L1689) | Flush, rewind, and check the actual temporary file. |
| [`restoreVersion`](../src/version_store.cpp#L1708) | Apply the selected version, destination, and publication checks. |
| [`isRestoreTemporaryName`](../src/protected_paths.cpp#L53) | Exclude the reserved temporary name pattern from ordinary workflows. |
| [Late-conflict regression](../tests/cli_dispatcher_tests.cpp#L1029) | Occupy the final path after reconstruction and verify no replacement or unrelated cleanup. |

## Disposable demonstration

Run from the project root with the compiled Windows executable. The first
and second captures share a 1 MiB chunk and have different three-byte tails.

```powershell
$ErrorActionPreference = 'Stop'
$root = (New-Item -ItemType Directory -Path (Join-Path $env:TEMP ('FolderFlow-54-demo-' + [guid]::NewGuid().ToString('N')))).FullName
$exe = '.\build\folderflow.exe'
$source = Join-Path $root 'report.bin'
$id1 = '0000000000000001'
$original = [byte[]]::new(1MB + 3)
$original[0] = 65
$original[1MB - 1] = 255
$original[1MB] = 97
$original[1MB + 2] = 98
[IO.File]::WriteAllBytes($source, $original)
& $exe --version-save $root report.bin --new
if ($LASTEXITCODE -ne 0) { throw 'First save failed.' }
$edited = [byte[]]$original.Clone()
$edited[1MB + 2] = 99
[IO.File]::WriteAllBytes($source, $edited)
& $exe --version-save $root report.bin --file-id $id1
if ($LASTEXITCODE -ne 0) { throw 'Second save failed.' }
[IO.File]::Delete($source)
"Source present before restore: $(Test-Path -LiteralPath $source)"
& $exe --version-restore $root $id1 $id1 --to recovered.bin
if ($LASTEXITCODE -ne 0) { throw 'Restore failed.' }
$bytes = [IO.File]::ReadAllBytes((Join-Path $root 'recovered.bin'))
$equal = [Convert]::ToBase64String($bytes) -ceq [Convert]::ToBase64String($original)
"Byte-for-byte match with version 1: $equal"
if (!$equal) { throw 'Restored bytes differ from version 1.' }
```

The observed end of the run was:

```text
Source present before restore: False
Restored version 0000000000000001/0000000000000001 to recovered.bin (1048579 bytes).
Byte-for-byte match with version 1: True
```

Continue in the same disposable root to exercise an occupied destination
and an empty content-bearing version. The second restore to `recovered.bin`
must preserve the existing bytes. The empty restore uses its recorded path.

```powershell
try {
    $ErrorActionPreference = 'Continue'
    & $exe --version-restore $root $id1 $id1 --to recovered.bin 2>&1 | ForEach-Object { $_.ToString() }
    $conflictStatus = $LASTEXITCODE
} finally {
    $ErrorActionPreference = 'Stop'
}
$preserved = [Convert]::ToBase64String([IO.File]::ReadAllBytes((Join-Path $root 'recovered.bin'))) -ceq [Convert]::ToBase64String($original)
"Conflict exit: $conflictStatus"
"Destination still matches version 1: $preserved"
if ($conflictStatus -ne 1 -or !$preserved) { throw 'The occupied destination was not preserved.' }

$empty = Join-Path $root 'empty.bin'
[IO.File]::WriteAllBytes($empty, [byte[]]::new(0))
& $exe --version-save $root empty.bin --new
if ($LASTEXITCODE -ne 0) { throw 'Empty content save failed.' }
[IO.File]::Delete($empty)
& $exe --version-restore $root 0000000000000002 $id1
if ($LASTEXITCODE -ne 0) { throw 'Empty content restore failed.' }
$emptyLength = (Get-Item -LiteralPath $empty).Length
"Restored empty file length: $emptyLength"
if ($emptyLength -ne 0) { throw 'Restored empty file is not empty.' }
```

The observed output included these lines.

```text
Restore destination already exists or cannot be verified as free.
Conflict exit: 1
Destination still matches version 1: True
Restored version 0000000000000002/0000000000000001 to empty.bin (0 bytes).
Restored empty file length: 0
```

## Failure boundaries

Restore uses the existing catalog validation under the store lock. A
malformed catalog entry can stop the operation before a temporary file
is created. A referenced object with missing, unreadable, or inconsistent
bytes stops reconstruction before any final output appears. Metadata-only
or unavailable versions and occupied or invalid destinations return 1.
Store contention, integrity errors, or restore I/O failures return 2.

The temporary stays open through a Windows handle-based rename to the
rechecked canonical destination. The same handle identifies the file to
remove on failure. This keeps the temporary owned until publication, so
the handle is closed after rename. The native operation refuses to
replace an existing destination. If cleanup fails, the application reports
the temporary's location. Abrupt interruption can leave a reserved
temporary, which ordinary workflows exclude. The application never sweeps
unrelated temporary files. Old manifests with names that now match the
reserved pattern remain readable and require an ordinary alternate path
for restore. [Windows rename semantics](https://learn.microsoft.com/en-us/windows/win32/api/winbase/ns-winbase-file_rename_info)

FNV-1a checks for accidental corruption and provides no cryptographic
integrity guarantee. The checks and sharing rules cover cooperating
processes on local Windows NTFS without providing a filesystem snapshot,
protection from hostile concurrent changes to the filesystem, or
guaranteed power-loss durability. The destination receives the recovered
bytes with the new file's usual permissions. Original timestamps, ACLs
and alternate streams are outside this phase.

## Windows verification

From the repository root, run the complete Windows suite with
`powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\scripts\test.ps1`.
Its dispatcher test fixture creates the competing destination after
successful reconstruction and read-back. The test hook is compiled only
in the dispatcher test build.

The integration fixtures compare both historical outputs byte-for-byte,
including repeated references, zero bytes and the short final chunk.
Separate failure fixtures damage the final chunk after a valid first chunk.
They cover missing, unreadable, truncated and same-length corrupt payloads
and check that no final output or owned temporary remains. The history
fixture also compares the store's file hashes and reference report before
and after restore. [Version-store integration cases](../tests/version_metadata_tests.ps1#L328) ·
[Damaged-chunk cases](../tests/version_metadata_tests.ps1#L388)

The 17 December 2026 audit rerun under MSYS2 GCC 16.1.0 recorded **156 effective passes,
0 failures and 9 skips**, including 37 version-store integration passes.
The late-conflict test passed, and the production binary had no
restore-hook entry point. Seven skips were unavailable Windows symlink
fixtures. The other two were a POSIX FIFO fixture and a scanner ACL
fixture that did not reproduce an access denial. The duplicate suite's
unavailable symlink counts once as a skip.
