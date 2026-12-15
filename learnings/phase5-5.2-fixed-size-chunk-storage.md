# Phase 5.2 — Fixed-size chunk storage

Content saves on local Windows NTFS record 1 MiB blocks in
`.folderflow-versions/chunks`. Each block gets a fresh store-local ID,
including identical blocks within or across captures. The V1 manifest
describes their order, actual lengths, fingerprints, and the whole file's
fingerprint. A historical metadata-only record stays non-restorable and
unchanged. `--metadata-only` still records the path and observed metadata
without copying content. The approved milestone uses the existing save
syntax for new chunked captures. An unchanged Phase 5.1 script now copies
source bytes and prints the chunked status. Append `--metadata-only` to
retain the earlier behavior. The older executable rejects a store once
its `chunks/` directory exists. [Approved format](../docs/VERSION_MANAGEMENT_DESIGN.md)

## How capture works

```text
hold the store lock and open the checked source against write and delete sharing
find the greatest chunk ID in final object names and committed manifest references
remaining = observed source size
file fingerprint = FNV-1a offset
while remaining > 0:
    target = min(1 MiB, remaining)
    filled = 0
    until filled == target:
        read into buffer starting at filled
        stop on read error or early EOF
        add actual bytes read to filled
    allocate the next checked chunk ID
    hash the first filled bytes and stage exactly those bytes
    flush and close the stage, read it back and compare every byte
    rename to the final chunk name without replacement
    append the ID, length and fingerprint to the ordered vector
    advance the file fingerprint with the same bytes
    subtract filled from remaining
check EOF, size and last-write time on the same source handle
stage, read back, and parse the manifest, then publish it without replacement
```

A 1,048,579-byte input produces one 1,048,576-byte object and one
three-byte object. The second object holds only the last three bytes.
An empty content capture has zero objects and the FNV-1a offset as its
file fingerprint. FNV-1a XORs each unsigned byte into the running value
then multiplies by the prime, with unsigned wraparound. Separate chunk
hashes start at the offset. The file hash carries across all chunks.

For B source bytes and M chunk references, capture and byte verification
take O(B) time, with O(M) manifest work in addition to loading and scanning
the catalog. The source buffer and staged read-back use constant payload
memory, about 2 MiB for the data buffers. The ordered reference vector and
serialized manifest use O(M) memory, and the loaded catalog uses additional
memory proportional to its records and references. NTFS publication uses
one file per chunk. The 262,144-reference cap keeps generated chunk rows
within 12 MiB, at up to 48 bytes each. At 1 MiB per chunk this allows up to
256 GiB of content. The cap bounds one manifest's metadata and is not a
throughput benchmark or a limit on the whole store.

## Source map

The line numbers below refer to the Phase 5.2 checkpoint. See the
[current version store source map](phase5-5.3-chunk-deduplication-and-reference-counting.md#source-map)
for the updated implementation.

| Function | Responsibility |
| --- | --- |
| [`Store::inspectChunks`](../src/version_store.cpp#L591) | Check existing objects and derive the next allocation boundary from them and the catalog. |
| [`captureChunks`](../src/version_store.cpp#L737) | Fill the buffer using actual read counts, check ID capacity, hash each block, and append ordered references. |
| [`storeChunk`](../src/version_store.cpp#L730) and [`publishFile`](../src/version_store.cpp#L495) | Stage, compare, and publish each raw object without replacement. |
| [`captureVersion`](../src/version_store.cpp#L805) | Capture size and time from one handle and recheck them after reading. |
| [`serializeManifest`](../src/version_store.cpp#L314), [`parseContent`](../src/version_store.cpp#L373), and [`parseManifest`](../src/version_store.cpp#L402) | Write and validate the exact V1 record and enforce ordered chunk lengths, IDs, checksum and EOF. |
| [`saveVersion`](../src/version_store.cpp#L933) and [`Store::loadCatalog`](../src/version_store.cpp#L551) | Publish the manifest last and reconstruct persistent history on a later invocation. |
| [`appendFnv1a`](../src/fnv1a.hpp#L10) | Implement the shared explicit byte loop. |

## Disposable Windows demonstration

Run from the repository root after building. Each command starts a new
process. The fixed FILETIME makes the manifest checksum reproducible.

```powershell
$root = (New-Item -ItemType Directory -Path (Join-Path $env:TEMP ("FolderFlow-52-demo-" + [guid]::NewGuid().ToString("N")))).FullName
$notes = (New-Item -ItemType Directory -Path (Join-Path $root 'notes')).FullName
$source = Join-Path $notes 'outline.txt'
[IO.File]::WriteAllText($source, ([string]::new([char]'A', 1MB) + 'abc'), [Text.Encoding]::ASCII)
[IO.File]::SetLastWriteTimeUtc($source, [DateTime]::FromFileTimeUtc(134417772000000000))
$id = '0000000000000001'
.\build\folderflow.exe --version-save $root notes/outline.txt --new --metadata-only
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
.\build\folderflow.exe --version-save $root notes/outline.txt --file-id $id
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
.\build\folderflow.exe --version-show $root $id '0000000000000002'
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$store = Join-Path $root '.folderflow-versions'
Get-ChildItem -LiteralPath $store -Recurse | ForEach-Object {
    '{0} {1}' -f $_.FullName.Substring($store.Length + 1), $_.Length
}
Get-Content -LiteralPath (Join-Path $store "files/$id/0000000000000002.ffv")
[Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes((Join-Path $store 'chunks/0000000000000002.bin')))
```

The metadata-only save produced version 1. The content save and the
separate show invocation reported version 2 of the same history. The
relevant lines from show were:

```text
File ID: 0000000000000001
Version: 0000000000000002
Size: 1048579 bytes
Content: CHUNKED (stored bytes, payload not checked by list/show, restore unavailable)
Chunk size: 1048576 bytes
Chunks: 2
Chunk: 0000000000000001 1048576 4a843d0de7722325
Chunk: 0000000000000002 3 e71fa2190541574b
File FNV-1a: 8a348b77bbb1574b
```

The store contained:

```text
store.ffv
store.lock
chunks/
  0000000000000001.bin   1048576 bytes
  0000000000000002.bin         3 bytes
files/0000000000000001/
  0000000000000001.ffv
  0000000000000002.ffv
staging/
```

The second V1 manifest ended with `MANIFEST_FNV64 ab613300817c9b97`.
The final command printed `abc` from the second raw chunk.
[Complete golden manifest](../docs/VERSION_MANAGEMENT_DESIGN.md#store-layout-and-persistent-records)

## Failure boundaries

The source handle denies ordinary write and delete access. Some attribute
changes can still occur, and metadata can change after the last check.
This is a checked capture rather than a filesystem snapshot. The store
lock coordinates cooperating FolderFlow invocations. Flush and rename
do not make the manifest and its chunks one power-loss-durable transaction.
A failed save may leave a partial staging file or final orphan chunks.
Only a final, valid manifest creates a visible version. Existing records
and objects are never replaced by publication. No cleanup runs.

List and show validate manifest structure and checksum and display the
capture record. They do not verify current payload bytes. Before saving,
the application checks each existing object's name, data-readable access
and length without reading its payload. The stage read-back compares the
complete newly written chunk against the source buffer before the same-volume
rename. The noncryptographic
fingerprints support corruption detection but do not authenticate contents.
Chunk reuse, reference counting, reconstruction, restoration, reclamation
and snapshots remain later milestones.

## Windows verification

The complete Windows C++17 regression with MSYS2 GCC 16.1.0 recorded
**140 effective passes, 0 failures and 9 skips**, including 23 version-store
integration passes. The duplicate runner's unavailable symlink fixture
counts once as a skip. Seven skips were unavailable symlink fixtures, one
was a Windows-inapplicable POSIX FIFO, and one was an ACL fixture that did
not reproduce a scanner access denial.

The version suite verified exact binary bytes at five sizes, the approved
V1 manifest and fingerprints, fresh-process reload, separate IDs for equal
content, retained staging files, overflow, protected paths, and missing
payload behavior. The dispatcher tests verified denial at both the chunk
and manifest publication boundaries and retry behavior.

The final audit verified that an existing chunk held open exclusively blocks
appends, while list still reports the committed metadata. It also rejected
checksum-valid manifests with invalid lengths, counts, chunk sizes or
conflicting fingerprints. A separate NTFS smoke check rejected a sparse
274,877,906,945-byte input with exit status 2 before creating any chunk
directory or version manifest.
