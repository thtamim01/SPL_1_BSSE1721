# Phase 5.3 — Chunk deduplication and reference counting

Phase 5.3 shares verified chunks across versions and histories in one
version store. It keeps the V1 format and reads existing metadata-only and
content-bearing records. Earlier manifests and duplicate physical objects
remain intact. [Version management design](../docs/VERSION_MANAGEMENT_DESIGN.md)

## How reuse and counting work

The committed catalog maps a numeric chunk ID to its length, fingerprint
and count. Each ordered reference in a validated final manifest increments
that ID's count. Two occurrences in one manifest count twice. Metadata-only
and empty content records contribute zero. Staging files and orphan objects
have no committed references. The count map is rebuilt on every invocation.
The loader checks increments for overflow, and the save checks that a
pending manifest would fit before publishing it.

A second map uses `(length, fingerprint)` as its key and a vector of
chunk IDs as its value. A vector can hold several IDs with the same key.
Only committed objects and validated objects created by the current capture
enter this map. A recognised orphan can set the upper bound for the next ID,
while remaining outside the candidate map.

```text
take the store lock and validate the published catalog
for every committed manifest:
    for every ordered reference:
        check that this ID agrees with earlier length and fingerprint
        check for count overflow, then increment this ID
build buckets from the committed chunk IDs

for every incoming block:
    usedBytes = actual bytes in the 1 MiB buffer
    fingerprint = FNV-1a over usedBytes
    for each ID in buckets[(length, fingerprint)]:
        read the existing object and validate its recorded length and fingerprint
        if invalid: stop the save
        compare the actual input and stored bytes at each position
        if they match: select this ID and stop searching
    if no candidate matched:
        allocate a new ID and publish an exact verified raw object
        add it to the bucket for this capture
    append the selected ID to the manifest in input order

verify the source and projected counts, then publish the manifest last
```

FNV-1a starts at the offset basis, XORs each unsigned byte into the
64-bit state and multiplies by the FNV prime modulo 2^64. Equal
fingerprints can arise for different content. A candidate whose own
fingerprint or length fails validation stops the save. A valid candidate
whose bytes differ is skipped and the search continues. The test-only
entry point maps the lookup fingerprint of every chunk to zero to make
this case deterministic. Fingerprints recorded on disk and checked against
candidate files are still the real FNV-1a values.
[Collision regression](../tests/cli_dispatcher_tests.cpp#L932)

For B source bytes, M incoming references, K lookup keys and R existing
references, hashing and chunk I/O take O(B) plus the bytes read and
compared for attempted candidates. Each block makes a map lookup in
O(log(1 + K)) time. Resolving candidates and rebuilding counts add
ordered-map lookups by ID, each at most logarithmic in the number of known
IDs. The catalog takes O(R) reference memory in addition to history
metadata. Buckets take one ID per distinct candidate, and the new
manifest takes O(M) space. The source and one candidate use bounded
payload buffers regardless of the source file size.

## Source map

These lines refer to the Phase 5.3 checkpoint. The
[restore source map](phase5-5.4-file-reconstruction-and-restoration.md#source-map)
links to the Phase 5.4 implementation.

| Function | Responsibility |
| --- | --- |
| [`Store::loadCatalog`](../src/version_store.cpp#L582) and [`Store::registerReferences`](../src/version_store.cpp#L689) | Reload and validate manifests and count every occurrence. |
| [`ChunkPool`](../src/version_store.cpp#L801) and [`findOrStore`](../src/version_store.cpp#L816) | Group candidate IDs and verify a candidate before reuse. |
| [`sameChunkBytes`](../src/version_store.cpp#L791) and [`appendFnv1a`](../src/fnv1a.hpp#L10) | Explicit byte comparison and fingerprint loops. |
| [`captureChunks`](../src/version_store.cpp#L871) | Append one selected chunk reference per input block. |
| [`referenceCountsFit`](../src/version_store.cpp#L1067) and [`saveVersion`](../src/version_store.cpp#L1080) | Guard projected count overflow and publish the validated manifest last. |
| [`inspectChunks`](../src/version_store.cpp#L622) and [`reportChunks`](../src/version_store.cpp#L1164) | Report logical references and file inventory without reading payloads. |

## Disposable Windows demonstration

Run from the repository root with the compiled Windows executable. Each
save and report starts a separate process.

```powershell
$ErrorActionPreference = 'Stop'
$root = (New-Item -ItemType Directory -Path (Join-Path $env:TEMP ("FolderFlow-53-demo-" + [guid]::NewGuid().ToString("N")))).FullName
$source = Join-Path $root 'report.txt'
$exe = '.\build\folderflow.exe'
$id = '0000000000000001'
$blockA = [string]::new([char]'A', 1MB)
$blockB = [string]::new([char]'B', 1MB)
function Show-Store([string]$label) {
    $label
    & $exe --version-chunks $root
    if ($LASTEXITCODE -ne 0) { throw 'Reference report failed.' }
}
[IO.File]::WriteAllText($source, ($blockA + 'abc'), [Text.Encoding]::ASCII)
& $exe --version-save $root report.txt --new
if ($LASTEXITCODE -ne 0) { throw 'First save failed.' }
Show-Store 'v1'
[IO.File]::WriteAllText($source, ($blockA + 'def'), [Text.Encoding]::ASCII)
& $exe --version-save $root report.txt --file-id $id
if ($LASTEXITCODE -ne 0) { throw 'Second save failed.' }
Show-Store 'v2'
[IO.File]::WriteAllText($source, ($blockB + 'def'), [Text.Encoding]::ASCII)
& $exe --version-save $root report.txt --file-id $id
if ($LASTEXITCODE -ne 0) { throw 'Third save failed.' }
Show-Store 'v3'
```

| After save | Ordered chunk IDs in this version | Total logical references | Physical chunks | Stored payload bytes | Payload bytes without reuse |
| --- | --- | ---: | ---: | ---: | ---: |
| v1 | 1, 2 | 2 | 2 | 1,048,579 | 1,048,579 |
| v2 | 1, 3 | 4 | 3 | 1,048,582 | 2,097,158 |
| v3 | 4, 3 | 6 | 4 | 2,097,158 | 3,145,737 |

The final report counted IDs 1 through 4 as **2, 1, 2, 1**. Version 2
reuses the full block of `A` bytes. Version 3 changes that full block to
`B` bytes and reuses version 2's three-byte tail. The difference at v3 is
1,048,579 payload bytes. This compares raw chunk lengths against a
counterfactual with a separate raw object per reference. It excludes
manifest bytes, the user's source files, NTFS allocation rounding, and
filesystem metadata, so it is not a measurement of disk space freed.

## Failure boundaries

Before saving, the inventory checks existing objects for presence, read
access and expected lengths. A same-length corruption is detected when an
object is considered for reuse and its actual fingerprint is checked.
The report counts manifest rows and inspects file metadata without reading
payload bytes. It labels missing files and mismatches between recorded
and current lengths, and reports referenced and orphan file lengths
separately. Unsafe or unreadable inventory metadata stops the report;
the command prints no partial totals. A save checks fingerprints of the
candidates it actually inspects. If a save fails after writing an object,
that orphan is retained and contributes no committed reference. A later
save does not reuse recognised orphans from earlier operations.
No persistent counters, reconstruction, cleanup, restore or snapshot
operations were added. The store lock coordinates cooperating processes
on local Windows NTFS. Multiple chunk and manifest renames are not a
power-loss-atomic transaction.

## Windows verification

The full C++17 build and eight regression suites with MSYS2 GCC 16.1.0
reported 145 effective passes, 0 failures and 9 skips, including 27 passing
version-store integration cases. The dispatcher collision test passed.
The production binary did not contain the collision-test entry point.
This fixture forces a shared lookup bucket and preserves real fingerprints
throughout. It does not depend on finding an actual FNV-1a collision.
Seven skips were unavailable symlink fixtures, one was a POSIX FIFO,
and one was a scanner ACL fixture that did not reproduce an access denial.
The duplicate suite's unavailable symlink is counted only as a skip.
