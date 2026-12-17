# Version management design

Phase 5.1 design for FolderFlow Guardian at baseline
`1122d75f29f9bcc5835d2434c34648dabaea05eb`. The approved proposal was
unavailable during Phase 4.7A. This design uses the recorded project scope
and makes design choices explicit for review. [Requirements traceability](REQUIREMENTS_TRACEABILITY.md)

## Scope and implementation sequence

This document retains the reviewed design and describes later planned behavior.
See the [Phase 5.1 metadata guide](../learnings/phase5-5.1-persistent-version-metadata.md),
the [Phase 5.2 chunk storage guide](../learnings/phase5-5.2-fixed-size-chunk-storage.md),
the [Phase 5.3 reuse guide](../learnings/phase5-5.3-chunk-deduplication-and-reference-counting.md),
the [Phase 5.4 restore guide](../learnings/phase5-5.4-file-reconstruction-and-restoration.md)
and the [Phase 5.5 cleanup guide](../learnings/phase5-5.5-safe-chunk-cleanup.md).

| Milestone | Deliverable and exit condition |
| --- | --- |
| **5.1 design, this milestone** | Agree on identities, format, failure boundaries and acceptance cases. |
| **5.1 implementation** | Create and open a protected store. Save a file's metadata under a stable ID, append later versions, and list or load the records in a fresh process. These versions are labelled metadata-only. |
| **5.2 ordered chunk storage** | New captures write distinct raw chunks and an ordered manifest, including empty input and the final short chunk. A validator checks manifests and payloads. |
| **5.3 verified reuse and reference counts** | Group candidate chunks by length and fingerprint, verify bytes before reuse, and derive reference counts from live manifests. |
| **5.4 reconstruction and restore** | Reconstruct one content-bearing version, check its length and fingerprints, and publish at a free, validated output path. |
| **5.5 cleanup and version regression** | Preview and confirm reclamation of unreferenced chunks. Test the whole lifecycle and failure paths. Any version retirement operation requires an agreed policy. |
| **6.x snapshots** | Store folder entries referring to exact file versions. Coordinate snapshot pins with reclaim before enabling both together. |

Keep `main` thin. A proposed `version_store.hpp/.cpp` owns the format,
validation and operations. `runCli` will route to the same handlers from
direct commands and later menu entries. Existing saved indexes and recovery
journals keep their formats. Reuse the project's explicit buffered reads,
FNV-1a byte loop, protected-path checks, and native no-replace publication
patterns. Strengthen path validation for the version store, since the
read-only scanner's selected-root check alone does not establish that its
ancestors are unlinked. [Current architecture](architecture.md) ·
[Duplicate detector](../src/duplicate_detector.cpp) ·
[Protected paths](../src/protected_paths.cpp) ·
[Safe index publication](../src/index_management.cpp)

## Identity, paths and the user workflow

A **file ID** identifies a history within one selected root's store. It is
independent of the pathname, contents, filename, timestamps and filesystem
file IDs. A **version ID** is the pair `(file ID, version number)`. Each
successful save publishes a new immutable record, even when the observed
metadata or bytes match an earlier version. File IDs and version numbers
are positive unsigned 64-bit values, displayed as 16 lowercase hexadecimal
digits. Versions start at one per file. IDs are ordered numerically and
checked before incrementing. A failed capture need not consume a visible
version number.

The reviewed 5.2 milestone calls for new captures to write raw chunks and
uses the existing save command syntax. Phase 5.2 therefore makes content
capture the default and adds `--metadata-only` to retain the 5.1 behavior.
Unflagged saves now copy source bytes into the root's protected store and
print the chunked status. The Phase 5.1 executable rejects stores once
`chunks/` exists, even though the marker and metadata-only manifests keep
their V1 format. `show` loads one persistent record. Both `list` and
`show` display a content status. Label `METADATA_ONLY` as **metadata only,
no stored bytes**. It is a history record and is never offered as a restorable
backup. Label `CHUNKED` as captured content whose payload still needs
validation. Phase 5.4 implements restore for this content-bearing status.

```text
folderflow --version-save <root> <relative-file> --new [--metadata-only]
folderflow --version-save <root> <relative-file> --file-id <id> [--metadata-only]
folderflow --version-list <root> [--file-id <id> | --path <relative-file>]
folderflow --version-show <root> <file-id> <version-number>
folderflow --version-chunks <root>
folderflow --version-restore <root> <file-id> <version-number> [--to <relative-file>]
folderflow --version-cleanup <root> [--apply]
```

Use exit status `0` for success, including an empty history listing, `1` for
invalid input or an unavailable version or destination, and `2` for a busy
store or an operation stopped by I/O or integrity checks.

For example, save `drafts/report.txt` with `--new`. If the file moves to
`final/report.txt`, pass that path with the same ID. Old versions retain
their recorded locations. If a different file later appears at
`drafts/report.txt`, use `--new` for a separate history. Path searches
return all matching historical IDs and versions. A rename, move, or reused
path requires an explicit history choice. Cross-root moves start a new
history in the destination store. IDs from different stores can coincide.
Require exactly one of `--new` and `--file-id`. An explicit ID must already
have a committed version in the selected store. A reserved empty directory is
not a history, and a path match never selects one automatically.

Use these path rules for the first Windows implementation.

1. Resolve an existing local NTFS root. Accept relative source and output
   paths beneath it. Accept ordinary separators in user input and store
   relative paths with forward slashes. Reject empty components, traversal
   components, absolute or drive-relative file paths, alternate data
   streams, invalid Windows components and device namespaces. Reuse
   `isOrdinaryPathComponent` for compatible component rules.
2. Inspect each existing component from the volume root through the file or
   output parent. Reject links and reparse points, including junctions, and
   fail if a required check fails. Use verified handles to obtain normalized
   long names for the actual root, source and output parent. Compare complete
   components on the same volume, with exact resolved spelling for containment.
   This also detects protected locations reached through aliases. Refuse an
   unverifiable containment check rather than falling back to a string prefix.
3. Record the source file's resolved root-relative long path and exact
   filename spelling at capture. A historical `--path` filter compares
   normalized relative components using `CompareStringOrdinal` with case
   ignored and reports all matches. This is a display lookup. It neither
   assigns an identity nor authorizes a filesystem operation. Short-name
   input for an existing file can be resolved at capture. Historical path
   lookup uses stored long names, including after a file has moved.
4. For capture, open an ordinary file with a handle that denies write and
   delete sharing. Validate the source handle and its resolved path before
   creating a store, and retain the handle through manifest publication.
   Read expected size and time from that handle. The 5.1 implementation uses
   the scanner's buffered byte counter on the same handle
   and discards each block after counting. It checks the result against the
   observed size and rechecks size and time. Phase 5.2 adds persistent content
   capture from that same handle. Abort on access failure or a detected
   change. The sharing restrictions reduce races with ordinary writers.
   Attribute changes are not all subject to those restrictions. Metadata
   reflects capture. The checks do not provide a filesystem snapshot or defend
   against hostile concurrent path replacement.

Use Windows filesystem APIs only for facts and operations that portable
C++17 does not supply, including resolved paths, open sharing and safe
publication. Path validation is still required around the operations.
[CreateFileW](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-createfilew) ·
[GetFinalPathNameByHandleW](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-getfinalpathnamebyhandlew) ·
[CompareStringOrdinal](https://learn.microsoft.com/en-us/windows/win32/api/stringapiset/nf-stringapiset-comparestringordinal)

## Store layout and persistent records

```text
<root>/
  notes/outline.txt
  .folderflow-versions/
    store.ffv                       # exact header FOLDERFLOW_VERSION_STORE 1
    store.lock                      # availability depends on its open handle
    files/
      0000000000000001/             # file ID
        0000000000000001.ffv        # metadata-only record from 5.1
        0000000000000002.ffv        # content-bearing record from 5.2+
    chunks/                         # introduced in 5.2
      0000000000000001.bin          # raw bytes, no padding or header
      0000000000000002.bin
    staging/                        # exclusive temporary files awaiting publication
```

Use the store's contents as the authoritative catalog. Acquire the ordinary
`store.lock` file with an exclusive open handle before any operation, including
listing, validation and reclamation. If it is already open, report that the
store is busy. The handle closes on process exit. Keeping the lock file
between runs avoids a stale-lock deletion protocol.

The first save must exclusively create the store directory and its lock.
Create required subdirectories and publish the store marker last. A recognized
existing store must have `store.ffv` containing exactly `FOLDERFLOW_VERSION_STORE 1`
followed by LF, an existing lock, and ordinary `files/` and `staging/`
directories. Phase 5.2 creates `chunks/` under the lock on the first content
capture. A 5.2 reader accepts earlier metadata-only stores without it. Any
committed `CHUNKED` manifest requires the `chunks/` directory. A missing
required entry, unsupported format, malformed entry or linked internal path
blocks mutations. If initialization stops before publishing the marker, leave
the partial directory for inspection. A list or show on a root without a
store reports that no store exists and creates nothing.

Allocate the next file ID above the largest existing file directory. An
empty reserved directory left by an interrupted capture remains invisible to
history listings and prevents that ID from being reused. Allocate the next
version number above the highest committed number in that file directory.
Allocate a new chunk ID above both the largest object filename and every
chunk ID in published manifests, including retired ones if retirement is
introduced. Increase the in-memory maximum as each new chunk is allocated.
These rules avoid a separate persistent counter and reserve all IDs in the
published manifests and existing chunk files. A deleted highest orphan ID
can become available again. It had no committed manifest reference.
If a counter reaches its maximum, refuse allocation without wrapping or
falling back to a lower ID.

**Manifest format V1.** One `.ffv` file holds the version metadata and any
ordered chunk references. Record the original path and filename at save,
logical size in bytes and last-write time as the unsigned Windows FILETIME
value in UTC units of 100 ns since 1601-01-01. The input handle supplies
these values. This avoids serializing an implementation's C++ filesystem
clock epoch. Windows times may have coarser real precision than the unit.
[Windows FILETIME format](https://learn.microsoft.com/en-us/windows/win32/api/minwinbase/ns-minwinbase-filetime)

This is a metadata-only example for a file of 1,048,579 bytes. Such a
version remains useful as a record and cannot reconstruct file bytes.

```text
FOLDERFLOW_VERSION 1
FILE 0000000000000001
VERSION 0000000000000001
PATH "notes/outline.txt"
NAME "outline.txt"
SIZE 1048579
MTIME_FILETIME 134417772000000000
CONTENT METADATA_ONLY
END
MANIFEST_FNV64 413ad055b975c3c6
```

Here is a later capture of that path containing 1 MiB of ASCII `A` followed
by `abc`. These are the two payloads in the layout above.

```text
FOLDERFLOW_VERSION 1
FILE 0000000000000001
VERSION 0000000000000002
PATH "notes/outline.txt"
NAME "outline.txt"
SIZE 1048579
MTIME_FILETIME 134417772000000000
CONTENT CHUNKED
CHUNK_SIZE 1048576
CHUNKS 2
CHUNK 0000000000000001 1048576 4a843d0de7722325
CHUNK 0000000000000002 3 e71fa2190541574b
FILE_FNV64 8a348b77bbb1574b
END
MANIFEST_FNV64 ab613300817c9b97
```

Use UTF-8 without a BOM, with LF newlines, a fixed field order and one field per line.
Open metadata streams in binary mode so Windows preserves those bytes.
Separate tokens with one ASCII space. Require unsigned decimal for lengths,
time and counts, and 16 lowercase hexadecimal digits for IDs and FNV-1a
values. Check full token consumption, overflow and positive IDs. `PATH`
and `NAME` are literal double-quoted UTF-8 strings with no escape syntax.
Only `PATH` may contain `/`, as a component separator. Reject invalid UTF-8
and apply the restricted Windows path rules on read. The name must match the
last path component exactly. The header and filename/directory IDs must
agree. Require the final checksum and EOF, reject duplicate fields and extra
rows, and impose a line bound consistent with the supported Win32 path range.
Read incrementally and avoid allocating based only on an advertised count.
Reject unknown format versions without modifying the store.
Phase 5.2 bounds a single manifest to 262,144 chunk references, equivalent
to 256 GiB of source content. A writer uses at most 48 bytes per chunk row,
so this gives at most 12 MiB for the rows plus about 132 KiB of allowance
for paths and the other fields. The capture checks the limit before writing
any payload, and the loader enforces the same limit. This is a per-version
policy for bounded parsing and metadata allocation on student machines.
Total catalog memory depends on the number and size of versions.

`MANIFEST_FNV64` covers the exact bytes from the header through the LF after
`END`. The following checksum line ends in LF and is outside its own
checksum. After `CONTENT METADATA_ONLY`, expect `END` immediately. After
`CONTENT CHUNKED`, expect `CHUNK_SIZE 1048576`, `CHUNKS`, that exact number
of ordered `CHUNK` rows with `ID length fingerprint`, then `FILE_FNV64` and
`END`. Reject other content values or chunk sizes in V1. A zero-byte file has
zero rows and the FNV-1a initial offset as its file fingerprint. For a
nonempty file require exactly `size / chunkSize + (size % chunkSize != 0)`
rows, each full except possibly the final one. Require each row length to
match its position and the checked sum of lengths to equal the saved size.
All references to one chunk ID must agree on length and fingerprint. Keep
only recognised final manifests in history. When an older implementation
encounters a content format it cannot validate, refuse writes and report the
need for a compatible reader. Creating or refreshing metadata later never
retroactively attaches bytes to an old version.

## Saving, lookup and publication

Choose **1 MiB fixed chunks** for V1. This is a design default, not a
benchmark result. It gives a bounded buffer and roughly 1,024 manifest rows
per GiB while avoiding the overhead of a very large number of tiny files.
A final partial chunk is stored at its actual length. Inserts can shift
subsequent boundaries and limit reuse. Content-defined chunking is outside
this design.

Keep ordered references in a vector. Repeated IDs are allowed and retain
their positions. Build a catalog from disk using ordered maps for file IDs
and version numbers. In 5.3, use a `std::map` from
`(byte length, FNV-1a fingerprint)` to a vector of live candidate chunk IDs.
The numeric ID is the physical object name. The fingerprint only decides
what to compare. Distinct chunks with the same fingerprint and length have
different IDs and can share a bucket. Use an explicit FNV-1a loop, XORing
each unsigned byte and multiplying modulo 2^64 using unsigned arithmetic.
Use the same loop and a byte-by-byte comparison, with buffered I/O, for
teaching and independent verification. [FNV-1a specification](https://www.rfc-editor.org/rfc/rfc9923.html)

```text
save(root, sourcePath, requestedFileId):
    validate root and source; open store and take exclusive lock
    read and validate the committed catalog
    choose an explicit existing history or reserve a new file ID
    open the checked source; capture canonical path, name, size and modification time
    allocate next version number
    if running 5.1: count bytes in transient buffers and validate the source metadata
                    construct a METADATA_ONLY manifest
    if capturing contents from 5.2 onward:
        for each chunk read to EOF, aborting on a read error or if bytes exceed saved size:
            update whole-file fingerprint
            fingerprint the exact bytes read
            from 5.3, inspect candidates with the same length and fingerprint:
                validate candidate length and fingerprint, compare every byte
                if equal: select its ID; otherwise continue
                abort on missing, malformed, unreadable or corrupt candidate
            if no equal candidate: write and publish a fresh raw object with a fresh ID
            append one reference to the manifest, including repeat references
        verify total bytes and unchanged source metadata
    write a unique staging manifest, flush, close and parse it back
    publish the manifest under its final name without replacement
    report the new version only after publication succeeds
```

For a second equal chunk in the same save, the candidate map may also
include objects already prepared by that save. Admit them after writing and
validation. A comparison mismatch with valid length and fingerprint is a
hash collision, where the search continues. Validate each candidate against
the length and fingerprint recorded for its own ID. Only a complete byte
match permits reuse. A read, length or integrity failure is a store error,
and the operation stops without publishing that version.

Create temporary objects exclusively as `staging/stage-<32 lowercase hex digits>.tmp`.
An interrupted write may leave a partial file under this reserved name. The
catalog ignores these names and can report them for confirmed cleanup while
holding the store lock. Unexpected entries remain a validation error. Check
complete writes, flush and close, and verify length and fingerprint before
finalising a raw chunk. Publish chunks first and the manifest last. Use a same-volume
Windows rename without replacement or copy fallback. The final manifest is
the version's visibility boundary. A failed rename, including an occupied
final manifest name, leaves the existing manifest untouched. On restart
validate what is actually present at final names. An incomplete final
manifest is a damaged record, not a staging file to skip. Flush and rename
do not establish a power-loss-durable transaction across the objects and
manifest. Metadata reads rebuild history from final manifests and report
content status without verifying payloads just by listing.
[MoveFileExW](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-movefileexw) ·
[FlushFileBuffers](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-flushfilebuffers)

## Reconstructing and restoring

Use the requested file/version pair and validate its manifest. A
metadata-only version returns a clear diagnostic before creating output.
The default destination is the captured relative path. An explicit
`--to` selects another validated relative path. Require an existing ordinary
parent and a free final path. Apply the same path restrictions to defaults and
explicit destinations. Reject protected or reserved names and resolved
parents inside protected data, including when the destination leaf does not
exist yet. Leave an occupied destination intact, even if it appears after the
precheck.

```text
restore(root, fileId, version, destination):
    take store lock and load the selected CHUNKED manifest
    validate destination and exclusively create an owned sibling temporary file
    for each reference in stored order:
        resolve its exact chunk ID and validate the payload path
        read bytes, check actual length and fingerprint, append to temporary output
        update the assembled byte count and whole-file fingerprint
    require assembled count and fingerprint to match the manifest
    flush and reread the temporary to verify its length and fingerprint
    recheck the output parent
    publish the temporary by its open handle without replacement or copy fallback
    close the handle after publication
    on failure: keep any existing destination and remove only this operation's temporary file
```

A sibling temporary gives the new file the destination directory's usual
creation permissions. Reserve the Windows case-insensitive filename pattern
`._folderflow_restore_<32 lowercase hex digits>.tmp` for exclusively
created restore temporaries. Shared path protection excludes these names
and aliases alongside the store directory. Phase 5.4 keeps the temporary
handle open through verification and rename, and marks only that handle
for deletion on failure. If this fails it reports the temporary name for
manual inspection. Process interruption can leave a reserved temporary.
No automatic sweep runs. This restore returns content bytes. Replaying original
timestamps, ACLs, other attributes and alternate streams remains out of
scope unless agreed separately.
[Handle-based no-replace rename](https://learn.microsoft.com/en-us/windows/win32/api/winbase/ns-winbase-file_rename_info) ·
[Handle-based failure cleanup](https://learn.microsoft.com/en-us/windows/win32/api/winbase/ns-winbase-file_disposition_info)

## Reference integrity, cleanup and interruption

Rebuild counts under the store lock from **every occurrence** of a chunk ID
in every valid, committed live manifest. For example, `[7, 7, 9]` and `[7]`
give counts `7 → 3` and `9 → 1`. Metadata-only records and staging files
contribute zero. Check count increments for overflow. The count map can be
rebuilt after a restart and needs no persistent increment/decrement file.
The read-only `--version-chunks` command exposes the count and recorded
length for each referenced ID. It inventories ordinary chunk files using
file metadata to report present and missing references, length mismatches,
and orphan objects. Its payload totals are sums of file lengths. They
exclude staging files, manifests, and filesystem allocation overhead.
It does not read or verify payload bytes. Recognised orphan IDs remain
outside the reuse index and the logical reference counts.

In 5.5, `--version-cleanup` defaults to a read-only plan. With `--apply`,
display the plan and release the store lock while waiting for `YES`.
Take the lock again and rebuild the plan before deletion. Finish enumeration
and validate all committed manifests and live payloads. An
enumeration error, unreadable, malformed, missing, corrupt or linked required
entry, or count overflow cancels the whole reclaim. Never omit a failed
manifest and continue counting. Also reject detectable history or version
sequence gaps. If the candidate set, identity or payload changed since
preview, display the new plan and require a fresh invocation and confirmation.
Remove only approved, recognised ordinary chunk objects with zero counts.
Reject objects with NTFS alternate data streams. Recheck each candidate's
path, ownership and streams on its open deletion handle. Stop on failure and recompute on
retry. Use individual deletions only and leave retention manual.

Enumeration can detect sequence gaps. It cannot establish that the latest
or sole manifest disappeared when the remaining entries still form a valid
sequence. V1 supports empty reserved history directories. A chunk referenced
only by a vanished manifest can therefore look unreferenced. An operator
who knows history is missing should recover the store before approving reclaim.

If manual version retirement is approved later in 5.5, publish an immutable
`<version>.retired` marker beside the manifest instead of deleting the
manifest. It binds the file ID, version number and manifest checksum.
Validate that the marker and manifest agree. An unreadable, malformed or
unsupported marker blocks reclaim. Only a fully published, valid marker
makes the record ineligible for restore and removes its occurrences from
the live counts. Keep retired manifests for ID allocation and label those
records as retired in history listings. Start with no automatic retention
policy. Phase 6 must pin exact
file/version IDs from live snapshot manifests under the same lock. Reject
retirement of a pinned version and refuse reclamation if the snapshot pin
set is unreadable or unsupported by the running format reader. Snapshots
should record their own paths and directory structure, so later file renames
do not change old snapshots.

| Failure | Expected behavior |
| --- | --- |
| Access failure, short read inconsistent with file size, or source changes | Abort save and report the affected path. A final manifest for this save never appears. |
| Interruption before publishing the manifest | Older versions remain visible. Final chunks from the failed save may be orphans. Staging names and unrecognised entries cannot become history. |
| Interruption after publishing the manifest | Reload the committed filename and validate it. If committed payloads or metadata are inconsistent, report the affected version and block destructive cleanup. A user may need to list history before retrying a save whose final message was lost. |
| Malformed manifest, checksum mismatch or unsupported format | Report the record and stop catalog-dependent writes and reclaim. Keep the original bytes for inspection. |
| Missing or corrupt chunk | Restore refuses to publish output. Reclamation refuses to guess which other objects are safe to delete. |
| Power loss, disk failure or external tampering | The write/publish order and checks provide detection for many inconsistent states. They do not provide a durable multi-file transaction or automatic repair. Protect the store with normal permissions and backups. |

Exclude `.folderflow-versions` at the root and at every nested level, matching
case variants on Windows and rejecting aliases into the store. Route normal
scanning, indexing, organization and quarantine through the shared protection
rules. Validate every existing component used by the version store and avoid
following linked internal paths. Only explicit version operations may access
the store. Keep generated stores and restore temporaries out of Git when
those operations are introduced. The store contains readable copies of user
data. Its filesystem permissions control access.

## Complexity and trade-offs

For `B` input bytes and `M` chunk refs in one version, chunking and hashing
take `O(B)` time, and the manifest takes `O(M)` records. Deduplication adds
a map lookup per chunk and time proportional to the candidate bytes checked.
Many colliding candidates can require many full comparisons. Restoration is
`O(B + M)` after loading the record. A 1 MiB working buffer plus verification
I/O buffers bounds streaming memory independently of file size. Manifest and
catalog metadata consume additional memory. For `V` version records,
`R` references and `C` chunk objects, rebuilding the ordered catalog and
count map takes at most `O((V + R + C) log(1 + V + R + C))` metadata
operations and `O(V + R + C)` metadata storage. Reclaim also reads bytes
of live payloads to validate them. Full scans favor simple, explainable
failure behavior over large-store throughput.

Fingerprints are noncryptographic corruption checks. Exact byte comparison
is mandatory for reuse, and restoration resolves exact object IDs. Hash
checks cannot prove authenticity or detect all same-hash substitutions. The
first product support is local Windows NTFS under cooperative access.
Network and removable-volume behavior, stronger content integrity, automatic
rename tracking, retention, exact ACL/time replay, interoperability and
limits on practical catalog size remain open.

## Proposed acceptance tests

Use a unique disposable root for each case. Restart tests use separate
processes. Introduce fault injection at the indicated helper boundary and
assert filesystem contents, public records, diagnostics and return status.
These cases describe future verification.

| Milestone | Input or setup | Expected behavior and acceptance condition |
| --- | --- | --- |
| 5.1 | Save a file, edit its metadata, save with the same file ID, then issue list and show in fresh processes | Two ordered version numbers under the original ID. Loaded path, filename, size, and timestamp match. Both outputs show metadata only and no stored bytes, including for an empty source. Reads create no store on an unused root. |
| 5.1 | Rename and move a tracked file, save by its ID, then reuse the old path with `--new` | The existing ID contains both historic paths and the replacement has a different ID. A historical path lookup reports both matching histories. Check Windows case variants, short aliases when available, traversal and linked ancestors. |
| 5.1 | Inject a write failure or process interruption before manifest publication, and interrupt a second attempt just after publication | A fresh process shows no new version before publication and one readable new version after it on the supported test filesystem. Older record bytes stay unchanged. An incomplete initial store reports its condition and is preserved. |
| 5.1 | Place a truncated manifest at a final name, then repeat with mismatched IDs or an unsupported format. Separately simulate a final-name collision during publication | Report the record and refuse a new save for an invalid catalog. A publication collision preserves the occupying bytes, leaves earlier versions intact, and reports no successful new version. |
| 5.2 | Capture an empty file, a file exactly 1 MiB long, and a file 1 MiB plus three bytes | Zero refs for empty, one full ref at the boundary, and two refs with lengths 1 MiB and three bytes in the last case. Objects hold exactly the source bytes. |
| 5.3 | Capture a two-chunk file twice, then change only three bytes within the second chunk and capture again | Three version records exist. Identical saves share both IDs. The edit reuses the first ID and adds a distinct second ID. |
| 5.3 | Force equal-length, unequal payloads into the same candidate bucket with a test-only lookup key transform | They receive distinct IDs while preserving their real on-disk fingerprints. A third equal payload reuses only its byte-equal candidate. |
| 5.3 and 5.5 | Capture a file with the same full block twice and a second version referring to that block once. Add an orphan object | Rebuilt count is three, including both positions in the first version. A preview names only the orphan. Confirmed cleanup removes only the orphan and counts persist by recomputation after restart. If retirement is enabled, retiring the first version leaves count one. A changed candidate set after preview requires new confirmation and causes no deletion on the stale plan. |
| 5.4 | Restore the two-chunk example and an empty `CHUNKED` capture to free destinations. Also request restore of an empty `METADATA_ONLY` record | The first file matches all original bytes in order. The second creates a zero-byte file. The metadata-only request fails before creating output. |
| 5.4 and 5.5 | Delete or truncate a referenced chunk in a fixture, then repeat with a one-byte same-length edit, a malformed manifest and an injected manifest read error | Restore diagnoses the offending record or object and publishes no destination. Keep an unrelated orphan in each fixture and assert it survives the failed reclaim. |
| 5.4 | Put different bytes at the proposed destination. In a second run, create it just before the final rename | Both restores fail without changing the occupant. Only the restore's own temporary file is eligible for immediate cleanup. |
| 5.2 and 5.5 | Interrupt after publishing a chunk and before publishing its manifest. Attempt another operation while the lock is held | The second operation reports a busy store. After restart the original history is readable, and the interrupted chunk appears only in the orphan plan. |
| 5.1 through 5.5 | Include a nested store, protected case variants, a supported junction or short alias and a restore temporary | Ordinary scanning and consumers exclude internal data, and version commands refuse unsafe or protected user paths. Report unavailable platform fixtures as skips. |
