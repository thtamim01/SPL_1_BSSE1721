# FolderFlow Guardian - Development Roadmap

## Current development sequence

Phase 4.7A reviews source checkpoint
`49c35fba13f4f82be7860fb350cadc5f33018123` on
`phase4/4.7a-requirements-and-roadmap-reconciliation`. The application on that
checkpoint includes Phase 4.6C. Phase 4.7A reconciles documentation and records
requirements coverage before Phase 5.

The tables describe the acceptance scope in each row. Use the
[requirements traceability matrix](REQUIREMENTS_TRACEABILITY.md) for the
functions, tests, limitations and remaining work behind a status. Runtime
evidence applies to the named checkpoint. Publication and integration into
`main` are separate Git milestones.

## Historical checkpoints

- The 3 November 2026 audit replaced the earlier 14-phase planning scheme with
  development phases 0–7. Its storage-branch baseline was `32bd6a5` and its
  recorded main was `b9b9b7f`. The original phase tracker is preserved in Git
  (`git show a30fa1e:docs/DEVELOPMENT_ROADMAP.md`).
- The early scanner commits cover basic scan `0cd749d`, recursive traversal
  `d5f1be1`, Git exclusion `b9b9b7f`, byte totals `8dca41f`, size errors
  `827958a` and link policy `32bd6a5`. The modular implementation `21c4bf9`
  and tests `69bb869` subsequently recorded 25 Linux passes. Phase 1.5 Windows
  verification at source `8999f4b` recorded 19 passes, 0 failures and 6 skips.
  [Linux scanner evidence](evidence/phase1-1.5-linux.txt) · [Windows scanner evidence](evidence/phase1-1.5-windows.txt)
- Phase 2 reached `main` in merge `373e016` (PR #1). Phase 3 reached
  `main` in merge `9451701` (PR #2). Phase 4.1 starts from `9451701`.
- Phases 4.6A, 4.6B and 4.6C were published on their development branches.
  The Phase 4.6C publication verified its remote at `49c35fb` and `main`
  at `945170192bee85a950374daa0c28feecb4ebd13c`. The local `main` and
  cached `origin/main` refs still match that main SHA in this audit.
  See the [dated progress log](PROGRESS_LOG.md) for verification details.

## Phase 0 - Foundation

| ID | Milestone | Current status | Evidence or remaining gate |
| --- | --- | --- | --- |
| 0.1 | Git configuration and GitHub connection | IMPLEMENTED AND VERIFIED | Recorded pushes and ref verification through Phase 4.6C |
| 0.2 | C++17 compiler and build setup | IMPLEMENTED AND VERIFIED | Windows scripts and the Phase 4.6C GCC 16.1.0 build |
| 0.3 | Project structure | IMPLEMENTED AND VERIFIED | Source, tests, scripts, docs and learning guides exist |
| 0.4 | Branch, commit and integration workflow | IMPLEMENTED AND VERIFIED | Local history, published checkpoints and Phase 2/3 merges |
| 0.5 | Repository baseline and proposal preservation | PARTIALLY IMPLEMENTED | Git history and the proposal summary are available. Obtain the approved proposal itself |

## Phase 1 - File scanning and metadata

| ID | Milestone | Current status | Evidence or remaining gate |
| --- | --- | --- | --- |
| 1.1 | Validate and scan a selected folder | IMPLEMENTED AND VERIFIED | Invalid/empty root checks and interactive or direct input |
| 1.2 | Traverse nested folders and count entries | IMPLEMENTED AND VERIFIED | Iterative traversal, nested and deep fixtures |
| 1.3 | Exclude internal data, skip links, report errors | IMPLEMENTED, NOT FULLY VERIFIED | Protected roots and junction/short-name cases verified. Root checks cover the selected directory and its resolved location. Linked ancestors can still occur. Native Windows symlink and ACL-denial skips remain |
| 1.4 | File metadata and logical storage totals | IMPLEMENTED AND VERIFIED | Optional metadata, guarded totals and Phase 4.6A buffered sizing |
| 1.5 | Modular scanner and automated coverage | IMPLEMENTED AND VERIFIED | Structured results, injected size reader and historical Windows/Linux evidence |

## Phase 2 - Persistent indexing and search

| ID | Milestone | Current status | Evidence or remaining gate |
| --- | --- | --- | --- |
| 2.1 | Path-keyed metadata and extension buckets | IMPLEMENTED AND VERIFIED | `9ba7074`, round-trip and normalized-key test coverage |
| 2.2 | V1 save, load and stale-record comparison | IMPLEMENTED AND VERIFIED | `862d871`, `ba9a1f2`, `ebb4d15`; safe create, confirmed refresh and complete-scan gate at 4.6B |
| 2.3 | Filename/extension and broader metadata search | PARTIALLY IMPLEMENTED | Filename `e7c48f2` and Phase 4.6B extension search work. Broader filters need proposal confirmation and implementation |
| 2.4 | Index summary and storage analytics | IMPLEMENTED AND VERIFIED | `b68077a` adds saved-index file count. The live extension and heap rankings ship in 4.1 |
| 2.5 | Index integration, documentation and tests | IMPLEMENTED AND VERIFIED | `c8f6cae`, merge `373e016`; Phase 4.6B adds CLI/menu and persistence regression cases |

## Phase 3 - Rule-based organization

| ID | Milestone | Current status | Evidence or remaining gate |
| --- | --- | --- | --- |
| 3.1 | Extension rule configuration | IMPLEMENTED, NOT FULLY VERIFIED | `5fdd608`; valid route tested. Add dedicated malformed and duplicate-rule cases |
| 3.2 | Evaluate rules and report matches and conflicts | PARTIALLY IMPLEMENTED | `110b098`; extension matching and conflict reports exist. Confirm what the proposal means by type. Broader type classification and size, name, date and location predicates remain |
| 3.3 | Read-only preview and destination checks | IMPLEMENTED, NOT FULLY VERIFIED | `7a43fac`; no-mutation path tested. Add assertions for specific rejected destinations and collisions |
| 3.4 | Create folders and safely move files | IMPLEMENTED, NOT FULLY VERIFIED | `7ba32ce`; Windows-only mutation. Menu confirmation and repeatable sessions verified. An occupied organizer destination lacks a direct regression case |
| 3.5 | Reverse moves and safely clean empty folders | IMPLEMENTED, NOT FULLY VERIFIED | `0055733`, merge `9451701`; 4.6C adds exclusive journals, validation and archival retry. V1 ambiguity can require inspection. Removal of an eligible empty session-created folder lacks a direct test assertion |

## Phase 4 - Storage analysis, duplicate detection and safe recovery

The original Phase 4 sketch assigned candidate grouping, hash verification and
reporting to 4.1–4.3, safe deletion to 4.4 and regression to 4.5. The actual
numbered branches are below. Duplicate grouping, byte verification and read-only
reporting shipped together in 4.4. Recoverable, user-selected file moves
shipped in 4.5A.

| ID | Milestone | Current status | Evidence or remaining gate |
| --- | --- | --- | --- |
| 4.1 | Extension storage totals and bounded-heap rankings | IMPLEMENTED AND VERIFIED | `de2a250`; file/folder rankings and tie, overflow and unknown-size cases |
| 4.2 | Interactive console menu | IMPLEMENTED AND VERIFIED | `73da935`; workflow expanded in 4.6B |
| 4.3A | Shared CLI and menu dispatcher | IMPLEMENTED AND VERIFIED | `e66ade3`; dispatcher routes both entry points |
| 4.4 | Whole-file duplicate detection and reporting | IMPLEMENTED AND VERIFIED | `1a28f45`; size buckets, buffered FNV-1a and explicit byte comparison with collision tests |
| 4.5A | Confirmed quarantine, record listing and restoration | IMPLEMENTED AND VERIFIED | `d6e6354`; Windows round trip and no-overwrite tests. Retention and broader interruption requirements remain open |
| 4.6A | Explicit buffered byte sizing and scanner merge sort | IMPLEMENTED AND VERIFIED | `8ed754e`; 88 effective Windows passes, 0 failures, 8 skips |
| 4.6B | Index management, custom filename search and extension search | IMPLEMENTED AND VERIFIED | `3112547`; 100 effective Windows passes, 0 failures, 8 skips |
| 4.6C | Repeatable organization and safe undo | IMPLEMENTED AND VERIFIED | `49c35fb`; 114 effective Windows passes, 0 failures, 9 skips |
| 4.7A | Requirements audit and documentation reconciliation | PARTIALLY IMPLEMENTED | Traceable scope mapped. Exhaustive proposal coverage awaits the original document |

## Phase 5 - File versioning and chunk deduplication

| ID | Milestone | Current status | Acceptance still needed |
| --- | --- | --- | --- |
| 5.1 | Version metadata and history | IMPLEMENTED AND VERIFIED | Windows NTFS save, list and show with persistent metadata-only manifests. Separate processes, no-replacement failure, and protected storage covered by tests |
| 5.2 | Fixed-size ordered chunk storage | IMPLEMENTED AND VERIFIED | Store and validate 1 MiB chunks before manifest publication. Windows tests cover empty files, short final chunks, persistent ordering and failed publication |
| 5.3 | Byte-verified chunk reuse and reference counting | IMPLEMENTED AND VERIFIED | Compare actual candidate bytes and rebuild counts from published manifests. Tests cover forced bucket collisions, corruption, repeated references and failed publication |
| 5.4 | Version reconstruction and restoration | IMPLEMENTED AND VERIFIED | Replay ordered chunks, verify the temporary file, and publish without replacement on Windows NTFS |
| 5.5 | Cleanup and version regression | IMPLEMENTED AND VERIFIED | Preview and confirm orphan reclamation. Windows tests cover stale plans, validation errors, partial deletion, and restoration afterward |

## Phase 6 - Snapshots and system reliability

| ID | Milestone | Current status | Acceptance still needed |
| --- | --- | --- | --- |
| 6.1 | Folder snapshot creation | IMPLEMENTED AND VERIFIED | Bounded root capture, persistent listing, exact version pins and snapshot-aware cleanup. [Phase 6.1B evidence](../learnings/phase6-6.1b-folder-snapshot-creation.md) |
| 6.2 | Snapshot comparison | NOT IMPLEMENTED | Compare stored snapshots for added, removed and changed paths |
| 6.3 | Snapshot restoration | NOT IMPLEMENTED | Preview conflicts and safely rebuild files and directories |
| 6.4 | Snapshot failure and integrity handling | PARTIALLY IMPLEMENTED | Creation and cleanup reject detectable catalog, pin and publication failures. Extend integrity handling across comparison and restoration |
| 6.5 | Recovery integration testing | NOT IMPLEMENTED | Verify snapshot and version restoration together, including failure cases |

## Phase 7 - Integration, testing, documentation and delivery

| ID | Milestone | Current status | Evidence or remaining gate |
| --- | --- | --- | --- |
| 7.1 | Final regression across modules | PARTIALLY IMPLEMENTED | Seven C++ suites and a Windows version-store integration suite cover current workflows. Final integration still needs snapshot comparison and restoration |
| 7.2 | Performance and reliability evaluation | NOT IMPLEMENTED | Measure time and memory on controlled workloads and test agreed failure cases |
| 7.3 | Technical documentation | PARTIALLY IMPLEMENTED | Current docs and guides exist. Finish the proposal cross-check and later module documentation |
| 7.4 | Academic demonstration and viva | PARTIALLY IMPLEMENTED | Disposable demonstrations and viva notes exist. Rehearse the final integrated workflow |
| 7.5 | Final release | NOT IMPLEMENTED | Complete remaining approved scope and verify a reproducible delivery |

## Proposal coverage and midterm boundary

The historical audit summarized the approved proposal as a user-space tool
for a selected directory. Its recorded scope includes scanning and metadata,
persistent indexing and search, storage analysis, rule-based organization and
undo, duplicate detection and recovery, versioning and chunk reconstruction,
snapshots and integrity, and final verification and documentation. The
summary calls out type, size, name, modification date and current location
as organization criteria. It also flags recovery expiration and interruption
handling for design clarification. The original proposal was unavailable for
the Phase 4.7A audit. The matrix preserves those gaps without assuming
unrecorded requirements. The historical midterm scope focused on Phases 1–3.
[Historical midterm board](MIDTERM_READINESS.md)

The historical scope kept GUI, background watching and cloud synchronization
outside the project. The 3 November engineering review referenced
[IIT Search Engine](https://github.com/RIFAT-x7/iit-search-engine) and
[CloneScope](https://github.com/raian-x8/SPL_01_BSSE1708) for small interfaces,
deterministic fixtures and learning-document structure. FolderFlow Guardian's
algorithms and test evidence are its own.

## Next milestone

The [Phase 5.1 version management design](VERSION_MANAGEMENT_DESIGN.md) specifies
version identity, manifests, failure behavior and proposed acceptance tests.
Phase 5.1 implements persistent metadata save, list and reload. Phase 5.2
stores new content-bearing versions in ordered chunks. Phase 5.3 adds
byte-verified chunk reuse and a read-only reference count report. Phase 5.4
restores an explicitly selected content version. Phase 5.5 reclaims
unreferenced chunks after preview and confirmation.

The [Phase 6.1A folder snapshot design](FOLDER_SNAPSHOT_DESIGN.md) defines
the tree format, version references, publication checks and cleanup
coordination implemented in Phase 6.1B. Phase 6.2 compares two committed
snapshots for added, removed and changed paths.
Confirm unresolved scope and policy against the approved proposal when available.
Chunk storage, reuse, reconstruction and reclamation are separate milestones.

Continue the existing A–E workflow of develop, verify, integrate, smoke check
and document. Keep C++17, explain core algorithms and integrity assumptions,
and retain named tests and exact commit evidence.
