# FolderFlow Guardian - Progress Log

## 3 November 2026 - Phase 0 audit and Phase 1 planning

- Re-read the original audit, supplied approved-scope proposal and historical Windows evidence.
- Inspected the current public repository and preserved all original branches/commits.
- Verified remote storage head 32bd6a5 and main b9b9b7f. No latest Windows working-tree state is assumed.
- Reviewed the two requested public reference repositories for modularity, tests and learning-document organization.
- Replaced the 14-phase planning convention with DEVELOPMENT PHASE 0-7 and numbered A-E checkpoints; no old history was renamed or rewritten.
- Created DEVELOPMENT_ROADMAP.md, MIDTERM_READINESS.md and this log.
- Verification: public Git refs/tree and exact source blob comparison; implementation/test execution belongs to later entries.
- Commit: a30fa1e (phase1/1.5 tracker and board). No publication was claimed at that point.
- Next: 1.3/1.4 error reporting and metadata, then 1.5 modular scanner/tests. This session stops after that checkpoint and Windows handoff.

## 3 November 2026 - Phase 1 / 1.3-1.5 A-D checkpoint

- A Develop: extracted FileScanner and application; introduced FileMetadata/ScanResult records.
- Completed extension/time metadata, explicit directory/measurement issues, exclusions, guarded totals and stable output.
- B Verify: 25 named cases passed, 0 failed, 0 skipped on Linux/GCC 13.3.0. Actual permission denial, cycle/broken links, injected size failures, disappearing metadata and overflow were exercised.
- C Integrate: application consumes scanner records; tests check its actual warning and exit status.
- D Smoke Check: real executable passed the 1500000-byte fixture and invalid-root exit 1.
- Both executables compiled with -Werror and no diagnostics.
- Commits: 21c4bf9 implementation; 69bb869 tests. Both descend from published 32bd6a5.
- Evidence: docs/evidence/phase1-1.5-linux.txt.
- Windows scripts, Win32-only code, ACL behavior and current Windows smoke remain unverified.

## 3 November 2026 - Phase 1 / 1.5 E documentation

- Added architecture, Phase 0/1 manuals, learning index, viva notes, demo and native evidence.
- Updated roadmap and midterm checklist; retained historical progress/testing files.
- Related implementation/test references: 21c4bf9 and 69bb869; this documentation follows them in history.
- Stop boundary: this Phase 1 checkpoint. Phases 2-6 and final integration are not implemented.
- Next: verify remote publication, preserve Windows local edits, run Windows tests and review main integration.

## 3 November 2026 - Phase 1 / 1.5 publication gate

- Local checkpoint documentation commit: 99f4357.
- Attempted a normal non-force push to origin/phase1/1.5-modular-scanner.
- Result: BLOCKED. Git could not obtain a GitHub username because this workspace has no write credentials; no remote update succeeded.
- Main and the existing feature/storage-analysis branch remain unchanged.
- A complete-history Git bundle is provided for import into the existing Windows repository.
- Next: guarded local import, actual Windows test evidence, then a normal feature-branch push using the student's existing Git authentication.
- No new Windows test results or remote publication are claimed by this entry.

## 2026-11-03T02:44:44.0713628+06:00 - Phase 1 / 1.5 native Windows verification

- Source checkpoint: 8999f4b766155a4e5aa64a0e0df405bd24ca34f8.
- Actual result: RESULT: 19 passed, 0 failed, 6 skipped.
- Evidence: docs/evidence/phase1-1.5-windows.txt.
- Skipped cases remain unverified; no pass is inferred from a skip.
- This entry and its report are committed together after the tested source.
- Main integration remains pending. The handoff verifies a normal feature-branch push separately.

## Phase 2 / 2.1 - Index checkpoint applied

- Local date: 2026-11-03T03:44:10.7871629+06:00.
- Added file index, path and extension lookup, application count, tests and manual.
- Native Linux evidence: 11 index tests and 25 scanner/application tests passed.
- Windows verification: 19 scanner tests passed, 0 failed, 6 skipped; 11 index tests passed, 0 failed. Output saved in docs/evidence/phase2-2.1-windows.txt.
- Commit/publication reference: pending the tested Windows commit on phase2/2.1-index-data-structures.
- Next: read learnings/phase2-2.1-file-index.md, run Windows tests, record actual output, commit and push.

## 5 December 2026 — Phase 4.6A core algorithm reconstruction

- At `8ed754e3c677259d4014d6d0e848ed1b83de7d5f`, the default scanner began
  counting bytes through buffered binary reads. It kept the injectable size
  reader, scan diagnostics and overflow handling.
- Replaced library sorting of scan records with stable merge sort using one
  scratch vector. Path order and associated metadata are preserved.
- The recorded Windows MSYS2 GCC 16.1.0 run produced 88 effective passes,
  0 failures and 8 skips, including five newly passing scanner cases. A
  disposable CLI smoke test checked scan summaries and index compatibility.
  [Phase 4.6A guide](../learnings/phase4-4.6a-core-algorithm-reconstruction.md)

## 5 December 2026 — Phase 4.6B interactive index management

- Started from published Phase 4.6A commit `8ed754e3c677259d4014d6d0e848ed1b83de7d5f`.
- Implemented explicit filename substring matching, menu options 11–14,
  safe V1 index creation and confirmed refresh, added-file comparison, and
  extension search. Creation now refuses occupied and in-source destinations.
- A fresh Windows MSYS2 GCC 16.1.0 run of `scripts/test.ps1` built and ran all
  seven suites in a disposable checkout. Effective result was 100 passed,
  0 failed, and 8 skipped. A duplicate symlink skip was counted once as a skip.
- A real CLI smoke run exercised the new menu and index commands, and the old
  and new executables read each other's V1 indexes. Windows junction and
  replacement-blocked checks preserved the old index.
- Pre-commit verification made refresh cancel when reading confirmation fails
  and checked that an incomplete comparison reports no changes. The full
  Windows rerun again recorded 100 passed, 0 failed, and 8 skipped. Injected
  serialization and validation failures preserved the old index and left no
  temporary output in disposable copies.
- Local implementation and verification on `phase4/4.6b-interactive-index-management`.
  See the [Phase 4.6B guide](../learnings/phase4-4.6b-interactive-index-management.md).
- Published branch checkpoint `3112547cca948253823fd270bcb514a2c3185921` became
  the Phase 4.6C baseline.

## 5 December 2026 — Phase 4.6C repeatable organization and safe undo

- Started from published Phase 4.6B commit `3112547cca948253823fd270bcb514a2c3185921`.
- Separated the active V1 journal from completed archives. Undo still restores
  moves in reverse order, preserves conflicts and incomplete records, and
  finalizes completed journals without replacing earlier history.
- The pre-commit audit added validation for unpaired folder creation records
  and for failed moves whose original file is missing or unsafe. These cases
  now keep the active journal for inspection.
- Shared the protected-path checks across scanning, organization, quarantine,
  and index destinations. Root and nested undo data are excluded from scans.
- Windows MSYS2 GCC 16.1.0 built the application and ran all seven suites in a
  disposable checkout. Effective result was 114 passed, 0 failed, and 9 skipped.
  The duplicate runner's symlink skip is counted once, as a skip.
- The real executable completed two cycles, kept both archives, and refused a
  junction in place of the journal directory. Verified locally on
  `phase4/4.6c-repeatable-organization-and-undo`.
  See the [Phase 4.6C guide](../learnings/phase4-4.6c-repeatable-organization-and-undo.md).
- Publication verified `49c35fba13f4f82be7860fb350cadc5f33018123` on the
  Phase 4.6C branch. Remote `main` stayed at `945170192bee85a950374daa0c28feecb4ebd13c`.

## 13 December 2026 — Phase 4.7A requirements and documentation audit

- Audited the published Phase 4.6C source baseline from
  `phase4/4.7a-requirements-and-roadmap-reconciliation`. Reconciled milestone
  statuses with source and test evidence and documented the implemented modules.
- Mapped recorded requirements in the [requirements traceability matrix](REQUIREMENTS_TRACEABILITY.md).
  The original approved proposal was unavailable. The historical roadmap
  summary supports a provisional trace only.
- The remaining application scope includes broader rules and filters,
  version history, persistent chunk storage and reconstruction, and snapshots.
  Recovery policy and final integration/verification remain open.
- Documentation-only review. The application and tests were not changed or rerun.

## 15 December 2026 — Phase 5.1 persistent version metadata

- Started implementation from the approved design commit
  `3c7e956e2c83ddfa7284380686624ad9db0fbe00` on
  `phase5/5.1-persistent-version-metadata`.
- Added persistent metadata-only save, list and show on Windows NTFS.
  Histories require explicit selection, and original paths remain recorded
  across renames. The scanner's buffered byte counter is reused through the
  version source handle, and no payload bytes are retained.
- Publish checksummed V1 manifests without replacing earlier records. The
  catalog is rebuilt from final names under an exclusive store lock.
  Interrupted staging files are excluded from history, and internal version
  storage is protected from ordinary file workflows.
- Built with MSYS2 GCC 16.1.0 and ran all eight suites. The Windows result
  was 127 effective passes, 0 failures and 9 skips, including 13 new
  passing cases. The duplicate runner's skipped symlink counts once as a skip.
- A disposable run created a history, saved a later version after a rename,
  created a second ID for a reused path, and loaded both histories from new
  processes. The recorded versions are non-restorable. Chunk storage and
  restoration remain future milestones.
  [Implementation guide](../learnings/phase5-5.1-persistent-version-metadata.md)
- The final implementation audit moved source validation and opening ahead
  of store initialization. The source handle stays open through publication.
  Added coverage for missing and write-locked sources and for a checksum
  mismatch in an otherwise valid manifest. The Windows rerun recorded 129
  effective passes, 0 failures and 9 skips.

## 15 December 2026 — Phase 5.2 fixed-size chunk storage

- Started from `342f21fcf656bd82dd2b8997942183a019ddc209` on
  `phase5/5.2-fixed-size-chunk-storage`. Content saves assign distinct chunk
  IDs and store raw 1 MiB blocks plus any short final block. Empty captures
  have no chunk objects. Older metadata-only history remains unchanged.
- Stage and verify every chunk before publishing the V1 manifest. Tests
  denied chunk and manifest publication independently and confirmed
  preservation of previous versions, orphan retention and retry behavior.
- Built with MSYS2 GCC 16.1.0. All Windows suites recorded 138 effective
  passes, 0 failures and 9 skips. A fresh process showed the two ordered
  references in the 1 MiB plus three bytes demonstration.
  [Implementation, demonstration and limits](../learnings/phase5-5.2-fixed-size-chunk-storage.md)
- The final audit required read access when checking existing chunk objects
  before a save. Regression cases cover an exclusively held chunk and
  manifests with valid checksums but invalid chunk structure or references.
  A sparse file one byte over 256 GiB was refused before any chunk or
  manifest publication. The Windows rerun recorded 140 effective passes,
  0 failures and 9 skips.

## 15 December 2026 — Phase 5.3 chunk deduplication and reference counting

- Started from `258525601de1ce4960343a8b2f946eac9d23c477` on
  `phase5/5.3-chunk-deduplication-and-reference-counting`. Reuse requires
  matching bytes after candidate validation. Existing V1 records and raw
  objects remain intact.
- Rebuild counts from each occurrence in published manifests. The
  `--version-chunks` report exposes those counts. Failed saves can leave
  unreferenced objects that do not enter the reuse index.
- Built with MSYS2 GCC 16.1.0. All eight Windows suites recorded 144
  effective passes, 0 failures and 9 skips. The three-version demo held
  six logical references in four physical chunks totaling 2,097,158
  payload bytes. [Phase 5.3 learning guide](../learnings/phase5-5.3-chunk-deduplication-and-reference-counting.md)
- The final audit separated logical references, missing and present objects,
  length mismatches, and orphan file bytes in the read-only report. The
  forced-collision fixture passed, and its test entry point was absent
  from the production binary. The Windows rerun recorded 145 effective
  passes, 0 failures and 9 skips.

## 15 December 2026 — Phase 5.4 file reconstruction and restoration

- Started from `b9e98db981f7ebc3c663d05299c144594222058a` on
  `phase5/5.4-file-reconstruction-and-restoration`. Restore replays the
  selected manifest's ordered chunks, checks the assembled bytes and
  re-reads the flushed temporary before publishing by handle.
- The real CLI saved two binary versions, deleted the original, and
  restored version 1 with an exact match. A dispatcher regression created
  an occupant after verification and confirmed the rename preserved it.
- MSYS2 GCC 16.1.0 built the program. All eight suites reported
  156 effective passes, 0 failures and 9 skips, including 37 version-store
  integration passes. [Phase 5.4 learning guide](../learnings/phase5-5.4-file-reconstruction-and-restoration.md)

## 17 December 2026 — Phase 5.5 safe chunk cleanup

- Started from `76eb33a59fd869ca1d936729d954c54acbd811cd`. Cleanup previews
  orphan IDs and payload bytes and rebuilds the plan under the store lock
  after confirmation. Changed plans and invalid catalogs block deletion.
- The disposable demo removed two orphans totaling seven payload bytes,
  then restored both committed versions byte-for-byte.
- All eight Windows C++17 suites recorded 171 effective passes, 0 failures
  and 9 skips, including 49 version-store integration passes. The dispatcher
  verified stale consent, lock contention and a partial deletion failure.
  [Phase 5.5 learning guide](../learnings/phase5-5.5-safe-chunk-cleanup.md)
- The safety audit found that deleting a chunk could also erase its attached
  NTFS alternate data. Cleanup now rejects these objects before confirmation
  and before deletion. Cross-process tests verified lock contention and stale
  consent. Both historical versions still restored after reusing a deleted
  orphan ID. The audit run recorded 173 effective passes, 0 failures and 9 skips.

## 18 December 2026 — Phase 6.1B folder snapshot creation

- Started from `4b5a220b9ac86847592738a8a7099b7bf7f4e8d6`. Added
  bounded whole-root capture, explicit empty directories, persistent
  snapshot listing and inspection, and exact content version references.
- The compatibility guard blocks older executables from accessing an
  activated store. Capture, listing and cleanup use the existing store
  lock. Cleanup checks pins and requires fresh confirmation when the
  snapshot catalog changes between preview and apply.
- In a disposable CLI run, two snapshots with four logical chunk
  references shared two physical chunks. Cleanup removed an injected
  orphan, and file restore recovered the three original bytes after the
  source was deleted. A separate Phase 5.5 build refused cleanup after
  snapshot activation with exit 2.
- MSYS2 GCC 16.1.0 built the application and all eight Windows suites
  recorded 188 effective passes, 0 failures and 9 skips, including
  63 version-store and snapshot integration passes. Snapshot comparison
  and tree restoration remain later milestones. [Learning guide and verification](../learnings/phase6-6.1b-folder-snapshot-creation.md)
- The pre-commit audit reproduced a Win32 path alias that let an invalid
  `.git.` directory go unreported. Capture now validates each enumerated
  spelling before opening it. Added regressions for trailing-dot and
  trailing-space names, a junction replacing the snapshot directory, and
  a hard-linked snapshot manifest. The full Windows rerun recorded
  190 effective passes, 0 failures and 9 skips. A separate Phase 5.5
  build refused cleanup after activation. Phase 6 read the legacy file
  manifest byte-for-byte after activation.
