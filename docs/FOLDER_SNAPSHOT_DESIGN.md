# Phase 6.1A — Folder snapshot architecture

Design draft for review on 18 December 2026. The published Phase 5.5
baseline is `4b5a220b9ac86847592738a8a7099b7bf7f4e8d6`. Phase 6.1 will
capture and reopen a folder tree through its existing local Windows NTFS
version store. Requirements F1 and the creation-time safeguards in F4
guide this design. F2, F3 and F5 remain later implementation work. The
traceability matrix records a historical audit and provisional requirement
IDs. The original proposal remains unavailable there.
[Roadmap](DEVELOPMENT_ROADMAP.md#phase-6---snapshots-and-system-reliability) ·
[Requirements F1–F5](REQUIREMENTS_TRACEABILITY.md#versioning-chunks-and-snapshots)

## Data flow

A snapshot records where each file and directory belongs. Every file row
points to one exact content-bearing version in the same store. The file
version already lists its chunks in byte order. If two files contain the
same block, Phase 5 compares those bytes before sharing the chunk. Empty
directories get their own rows, so their existence does not depend on any
file. Publishing the snapshot manifest makes the tree visible as a unit.

```mermaid
flowchart LR
    R[Selected folder] --> I[Inventory paths and directories]
    I --> S[Snapshot rows]
    I --> V[Save content-bearing file versions]
    V --> C[Validate and reuse chunks]
    V --> S
    S --> P[Verify and publish snapshot manifest]
    P --> K[Pin exact file versions]
    K --> G[Validate pins before chunk cleanup]
```

| Area | Baseline behavior and proposed boundary |
| --- | --- |
| Folder traversal | `FileScanner::scan` already uses an explicit directory stack and emits directory entries. It reports skipped links and can return partial results. Use that traversal pattern and shared exclusions in a strict snapshot inventory. An inventory-only pass avoids the scanner's extra file-size read. [Scanner](../src/scanner.cpp#L142) · [Entry kinds](../src/file_metadata.hpp) |
| Paths and the store | Keep the same root-specific `.folderflow-versions` directory and `store.lock`. Reuse `resolveRoot`, `relativePath` and `openCaptureSource` for handle-backed Windows checks. [Version store](../src/version_store.cpp#L173) · [Protected paths](../src/protected_paths.cpp) |
| Content capture | Ordinary saves and snapshots share the chunk writer, bytewise comparison, manifest parser and publication rules. The snapshot operation owns one store lock. Calling the public save command once per file would try to acquire it again. [Chunk pool](../src/version_store.cpp#L972) · [Version publication](../src/version_store.cpp#L1264) |
| Manifest and routing | `snapshot_manifest.hpp/.cpp` owns snapshot row types, parsing and serialization. The inventory and stability checks stay beside the Windows root, path and handle helpers in `version_store.cpp` so that capture uses the same checks as Phase 5. The existing dispatcher routes the CLI and menu. [CLI dispatcher](../src/cli_dispatcher.cpp) |
| Pin validation | Build a snapshot catalog beside the existing file version catalog. Keep pin information in memory and use it in the cleanup plan builder under `store.lock`. [Snapshot catalog loader](../src/version_store.cpp#L852) · [Cleanup plan](../src/version_store.cpp#L1836) |

The Phase 5.5 baseline records 173 effective Windows passes, 0 failures
and 9 skips. Existing tests cover chunk reuse, repeated references,
restoration, lock contention and stale cleanup confirmation. The snapshot
acceptance cases below include proposed later fault-injection coverage.
[Phase 6.1B implementation and evidence](../learnings/phase6-6.1b-folder-snapshot-creation.md) ·
[Phase 5.5 verification](../learnings/phase5-5.5-safe-chunk-cleanup.md#windows-verification) ·
[Integration fixtures](../tests/version_metadata_tests.ps1#L86)

## Scope, paths and observed changes

Use the selected folder as both capture scope and version-store root. Store
canonical long paths relative to that root, with forward slashes and exact
spelling. The root is implicit. Record every included descendant directory,
including a directory with no included children. An empty root has zero
rows. An empty regular file has a `FILE` row pointing to a `CHUNKED` version
with zero chunks. No filename or directory metadata is inferred from a
chunk.

Use the Phase 5 component checks for traversal, device names, alternate
stream path syntax, and lexical and resolved containment. Recheck the
actual directory and file with handles. Validate the enumerated spelling
before opening a path because Win32 can trim a trailing dot or space.
Reject case-equivalent path
collisions using Windows ordinal ignore-case comparison, even if the host
permits both names. A short-name alias is resolved to its long path. An
alias into protected data is excluded if verified as protected, and any
unverifiable location aborts capture. Exclude recognized internal data at
every depth, including nested stores and reserved restore temporaries.
Report the number of excluded entries. For other entries, an unreadable
path, invalid name, linked ancestor, reparse point, special file, or
multiply linked source makes the snapshot incomplete and aborts it.
Protected-directory exclusion is intentional even when the excluded
directory contains files.

Record an initial inventory in a vector using an explicit stack. For each
path record its kind and observed filesystem identity from the verified
handle. For regular files record size and last-write time too. Immediately
before capturing each file, check those observations against the new
handle. Keep the source handle through file version publication as in
Phase 5. After capture, re-enumerate the eligible tree, sort it and compare
paths, kinds, identities and observed file metadata against the first pass.
An observed change or traversal error aborts the snapshot. This is a
user-space folder capture. File content is read at different times, and a
change reverted between observations or invisible to identity, size and
timestamp checks can escape detection. The store lock serializes store
operations while ordinary edits to the source tree can still occur.

## Store layout and identity

Preserve the existing V1 files, chunks, lock and store header. Activate
snapshot support lazily under `store.lock` before the first snapshot
publication. Create an ordinary `snapshots/` directory and publish an
ordinary `snapshot.guard` file containing the exact bytes
`FOLDERFLOW_SNAPSHOT_STORE 1\n`, where `\n` is one LF. Use the existing
staging directory and a no-replace rename for the guard.

```text
<root>/.folderflow-versions/
  store.ffv
  store.lock
  files/<file-id>/<version>.ffv
  chunks/<chunk-id>.bin
  staging/stage-<token>.tmp
  snapshot.guard
  snapshots/<snapshot-id>/snapshot.ffs
```

- With neither extension entry present, a Phase 6 reader opens a Phase 5
  store normally and lists zero snapshots. Listing creates neither entry.
- With both present and valid, a Phase 6 reader validates the snapshot
  slots and references. Either entry missing, a wrong guard, or a linked
  extension entry blocks snapshot operations and cleanup. This rule also
  catches a missing snapshot directory when the guard survives. Incomplete
  activation requires inspection.
- Phase 5.5 checks an allowlist of top-level entries. Either extension
  entry makes an older executable refuse the active store, including
  cleanup. The Phase 6 reader still reads earlier Phase 5 manifests and
  raw chunks. [Current layout validation](../src/version_store.cpp#L771)

A snapshot ID is a positive unsigned 64-bit integer scoped to one store.
Use exactly 16 lowercase hexadecimal digits. While locked, verify that the
existing slot IDs form a dense sequence from one, compute the next ID
above the highest occupied slot, and reject exhaustion. Snapshot slots
are immutable under normal application operations. Create the next slot
exclusively after the new manifest is staged and verified. A slot without
a verified final file reserves its ID and is an integrity error. An
unexpected member or a missing interior slot also blocks cleanup. Avoid
automatic repair of an ambiguous slot.

A proposed first capture gives each file a new Phase 5 file ID and version
number one. It leaves existing user histories available and shares chunk
objects across all captures of identical bytes. A later capture of the same
path gets a fresh file version, avoiding an inferred identity across renames
or unrelated files at a reused path. The added manifests consume metadata
space even when every payload chunk is reused.

## Snapshot manifest V1

Use UTF-8 without BOM, LF endings, one ASCII space between tokens, and
the literal quoted path form from file manifests. Paths with a double quote,
control character, backslash, or invalid Windows component are invalid
inside a record. Relative paths are bounded to 32,767 UTF-16 code units,
with up to 255 units per component. Counts and FILETIME are canonical unsigned decimal with
no leading zero except zero. IDs and fingerprints use 16 lowercase hex
digits. The timestamp is the UTC FILETIME observed just before staging
the completed manifest. It makes no claim about when all contents existed
together.

```text
FOLDERFLOW_SNAPSHOT 1
SNAPSHOT 0000000000000001
CREATED_FILETIME 134417772000000000
DIRECTORIES 2
FILES 1
DIR "empty"
DIR "notes"
FILE "notes/outline.txt" 0000000000000001 0000000000000001 741db00625721f2c
END
MANIFEST_FNV64 40106b409a8ece5a
```

Here `empty` is an empty directory. The file row carries path, file ID,
version number, and the validated checksum from the exact
`files/0000000000000001/0000000000000001.ffv` record. This example uses
the Phase 5 V1 content record below. Binding the checksum catches a
different record accidentally substituted at the same ID.

```text
FOLDERFLOW_VERSION 1
FILE 0000000000000001
VERSION 0000000000000001
PATH "notes/outline.txt"
NAME "outline.txt"
SIZE 3
MTIME_FILETIME 134417772000000000
CONTENT CHUNKED
CHUNK_SIZE 1048576
CHUNKS 1
CHUNK 0000000000000001 3 e71fa2190541574b
FILE_FNV64 e71fa2190541574b
END
MANIFEST_FNV64 741db00625721f2c
```

Write one globally sorted sequence of `DIR` and `FILE` rows by
unsigned UTF-8 path byte order. Require the reader to verify the order,
exact counts and unique canonical paths, including Windows case
collisions. Every non-root parent must have its own earlier `DIR` row.
A regular file cannot be an ancestor of another entry. The directory slot
ID must agree with the header ID. Resolve every file row in this root's
catalog, require a `CHUNKED` record with matching path and checksum, and
reject dangling, metadata-only or substituted records. A malformed record
never contributes a partial snapshot.

Use the existing FNV-1a byte loop over the exact bytes from the first
header through the LF after `END`. Require one checksum line terminated
by LF and then EOF. Check every numeric conversion and total for overflow.
Read rows incrementally and refuse extra, unknown or malformed data. The
V1 bounds are 65,536 total rows and 16 MiB of encoded manifest
bytes, including the footer, with the existing Windows path rules on each
row. Enforce limits during capture and parsing. Derive rows from bytes read
rather than allocating memory from declared counts. Keep the existing
Phase 5 per-file chunk limits. These checks detect accidental corruption
and do not authenticate data.

## Capture and publication

```text
resolve the root and acquire the existing store lock
validate the store, its version catalog, and any snapshot slots and pins
inventory and sort the eligible tree and check capture bounds
determine the next snapshot ID without reserving its final slot yet
start one locked content-capture session
for each regular file in order:
    open the checked source and confirm its initial observation
    capture through the existing Phase 5 chunk routines
    publish its immutable CHUNKED version and record the exact ID and checksum
    update the session's catalog and reference counts for that committed version
verify the selected version manifests and ordered payload bytes
repeat the inventory and reject observable changes
activate the snapshot extension if it is still absent
serialize the snapshot into an exclusively owned staging file
flush, close and re-read it with the snapshot parser and reference checks
create the next ID slot exclusively and publish snapshot.ffs without replacement
release the store lock
```

Prepare the chunk candidate map once for this locked session. A size and
fingerprint bucket yields possible chunk IDs. Check the stored data and
compare bytes before reusing an ID. Update the in-memory catalog only
after publishing a file version so subsequent captures see its references.
Continue using checked allocation above existing chunk and file IDs.
For the final payload verification, read the referenced versions' chunks
in their saved order and check each length and fingerprint and the
assembled file size and fingerprint. Use the same chunk reader and
per-chunk verifier as restore and cleanup. Stage names and final paths must stay on the verified store
volume. Use the existing exclusive staging and no-replacement publication
pattern, with snapshot-size limits on the read-back. [Capture payload validation](../src/version_store.cpp#L1572) ·
[Staging and publish helpers](../src/version_store.cpp#L506)

| Failure | Observable result |
| --- | --- |
| Unreadable source, invalid path, unsupported entry, observed change or bound exceeded | Return the path and reason. No successful folder snapshot is published. |
| Capture stops after some file version publications | Those versions remain visible through Phase 5 commands. Their committed references protect their chunks. Unreferenced raw chunks from a failed file save remain under the existing cleanup rules. |
| Interruption before a final snapshot slot is created | A staging file may remain and is excluded from the snapshot catalog. |
| Interruption after reserving the slot and before final rename | No snapshot is listed for the slot. Report its ambiguous state and refuse cleanup until inspected or recovered. |
| Interruption after final snapshot publication | A later process can find the snapshot by ID if all persisted records validate. Corruption and missing references block cleanup. |
| Final name already occupied or destination cannot be confirmed | Preserve existing records. Return an error without claiming a successful publication. |

The visible commit point is the final `snapshot.ffs` name, after file
version publication. A failed folder capture can leave valid Phase 5
versions, so a retry can create additional file manifests even when it
reuses their chunks. No command in this checkpoint design retires those
versions. Flush and rename give a checked publication sequence with no
power-loss guarantee across these separate files.

## Snapshot pins and chunk cleanup

Resolve exact `(file ID, version number)` pins by reading all final
snapshot manifests while holding the existing store lock. Bind each pin
to its validated version checksum. Store reference counts still come from
every chunk occurrence in every committed version, including repeated
chunks. Pins validate and reserve their target versions. They do not add
a second copy of the chunk counts. Phase 6.1 has no version retirement.
Any later retirement design must check the pin set under the same lock
before retiring a version.

In a snapshot-enabled store, ordinary version saves must resolve existing
pins under the lock before allocating IDs. A dangling pin blocks the save,
so a missing highest history cannot be replaced by allocating its ID.
A valid Phase 5 file version can still be read through the ordinary
inspection path if the store layout and version catalog validate.

Cleanup loads both catalogs and validates the guard, slots, snapshot
checksums, versions and live payloads before planning deletion. If any
snapshot target is missing or unreadable, refuse deletion even when the
version catalog alone would look complete. Retain Phase 5.5 checks for
object identity, streams and no references. The preview releases the lock
while waiting for `YES`. Apply reacquires it and revalidates both catalogs
and all orphan candidates. Compare the observed snapshot IDs and checksums
as well as candidate IDs and identities between the two passes. A changed
snapshot catalog or candidate plan requires a fresh preview and
confirmation. Hold the lock until deletion and reporting finish.

The guard can detect loss of the entire snapshot directory, and reserved
slots can reveal a missing manifest when the slot survives. An externally
deleted newest slot can resemble a shorter valid catalog. Simultaneous
loss of the guard and directory can resemble a Phase 5 store. The Phase 5
limitation also remains for a completely vanished latest or sole version
manifest that has no surviving snapshot pin. Keep claims limited to
detectable failures under cooperating store operations. Backups are needed
for external loss or damage that removes the evidence itself.
[Phase 5.5 failure boundaries](VERSION_MANAGEMENT_DESIGN.md#reference-integrity-cleanup-and-interruption)

## CLI

```text
folderflow --snapshot-create <root>
folderflow --snapshot-list <root>
folderflow --snapshot-show <root> <snapshot-id>
```

Create reports the committed ID and entry counts. List returns IDs,
creation times and counts in numeric order. Show returns the ordered
tree and exact version references. Both read commands validate manifest
and version records and report integrity failures. They do not read
all chunk payloads. Empty history returns 0. Invalid input or an unknown
snapshot returns 1. Busy store, incomplete capture, I/O and integrity
failure return 2, matching the version commands. Snapshot comparison
and tree restoration remain Phase 6.2 and 6.3 work.

## Data structures and cost

Use a vector of rows and an explicit merge sort to produce deterministic
output, following the scanner's merge-and-scratch-buffer pattern. A
second sorted vector for the closing inventory supports a two-index
comparison. Use an ordered map with Windows path comparison to detect
namespace collisions. Existing ordered maps index file versions and
chunk candidates. The snapshot catalog uses a map keyed by snapshot ID.
Pin checks resolve each file/version pair through the existing version
maps without searching every row of the tree.

For N entries and P encoded path bytes, traversal and serialization cost
O(N + P) plus filesystem I/O. Merge sorting and collision checks require
O(N log N) path comparisons, each linear in the compared path length.
For B total file bytes and M chunks in the capture, content reads and final
verification cost O(B) data work plus O(M log(1 + C)) bucket lookups for C
candidate keys and time proportional to candidate bytes compared. Hash
collisions can increase that last term. Use a fixed-size input buffer and
bounded candidate and read-back buffers. Working metadata is O(N + P) for the two inventories
and O(M) for the new chunk references, plus the existing version catalog
and snapshot pins. Reusing raw chunks saves payload writes while source
reads, comparisons, and new manifests still incur work.

## Named acceptance cases

Use disposable trees and separate CLI invocations for restart checks.
Inspect final manifests, stage files and raw chunk ownership where a
failure can leave artifacts.

| Case | Fixture and expected behavior |
| --- | --- |
| `captures_empty_and_nested_directories` | Capture an empty root, an empty descendant, and a nested file. Reopen and verify the root is implicit and all descendant directories are explicit. |
| `empty_file_is_content_bearing` | A zero-byte file has an exact `CHUNKED` reference with zero chunks. A metadata-only reference fails validation. |
| `references_exact_version_after_rename` | Capture a file, rename and edit it, then capture again. The original snapshot still resolves the original spelling and bytes through its saved ID. |
| `reuses_chunks_after_restart` | Capture similar binary files with repeated chunks and a partial final block. Reopen and verify shared physical chunk IDs, bytewise collision handling, and unchanged logical reference counts after snapshot publication. |
| `rejects_unsafe_paths_and_aliases` | Use fixtures for traversal records, case collisions, junctions, cloud-style reparse fixtures where available, hard links and a short-name alias into internal storage. Expect rejection or verified protected exclusion as specified. |
| `incomplete_scan_creates_no_snapshot` | Inject a directory enumeration error, lock a source against reads, and mutate a path between inventories. Expect nonzero status and no final snapshot for each run. |
| `validates_snapshot_bytes_and_tree` | Reload the documented golden format. Reject altered checksums, duplicate rows, missing directory parents, wrong slot IDs, over-limit counts and extra bytes. |
| `fails_closed_on_dangling_pin` | Remove a highest version that a snapshot pins, or substitute a different valid manifest at its ID. Snapshot reads, version saves and cleanup detect the missing ID or checksum mismatch. |
| `rejects_stale_cleanup_after_capture` | Pause cleanup at confirmation, create a snapshot in another process, then answer YES. The changed snapshot catalog requires fresh confirmation and leaves orphans intact. |
| `rejects_late_slot_conflict` | Occupy the expected slot after staging. Existing snapshot bytes survive and a new success is never reported. |
| `distinguishes_stage_slot_and_final` | Inject interruption before slot reservation, after reservation, and after final publication. Expect a hidden stage, a blocked incomplete slot, and a loadable final record respectively. |
| `preserves_phase5_compatibility` | Open a Phase 5 store without modifying records during list. Activate snapshots and verify old versions still restore in the new reader, while the 5.5 executable refuses the activated store. |
| `fails_closed_after_extension_loss` | Remove the snapshot directory while preserving the guard or remove a manifest while preserving its slot. Cleanup refuses to delete an unrelated orphan. |

For Phase 6.4, extend the deterministic failure fixtures to verify corrupt
slot catalog and missing payload diagnostics on a fresh process. For
Phase 6.5, compare historically restored bytes and directory placement
against the original fixture after source deletion.

## Accepted Phase 6.1B decisions

| Decision | Accepted policy and trade-off |
| --- | --- |
| Capture scope | Use the entire selected store root and record empty descendant directories. |
| Version identity | Use fresh file histories for each capture. Share a chunk only after byte verification. Multiple captures add version manifests even when all payloads are reused. |
| Unsupported entries | Exclude verified protected entries. Abort on unreadable or other unsupported entries, including reparse points, hard links and special files. |
| Activation recovery and downgrade | Require both extension entries and block on an ambiguous slot. Continue using a Phase 6 executable after activation. |
| Limits and future metadata | Apply the same V1 row and byte bounds to writing and parsing. Permissions, directory times, named streams, link topology and rename-aware comparison remain future decisions. |

Phase 6.1B uses `phase6/6.1b-folder-snapshot-creation`. It ships the
manifest parser, inventory, locked capture, activation and publication
together with cleanup revalidation. Comparison and tree restoration
remain separate milestones.
