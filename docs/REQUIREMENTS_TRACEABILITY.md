# Requirements traceability

Audit date 13 December 2026. Source baseline `49c35fba13f4f82be7860fb350cadc5f33018123`
on `phase4/4.7a-requirements-and-roadmap-reconciliation`.

## Scope and evidence

The signed or original project proposal could not be located in the checkout,
available Git history, or supplied attachments. The [historical roadmap's proposal
summary](DEVELOPMENT_ROADMAP.md#proposal-coverage-and-midterm-boundary) and the
Phase 4.7A brief define the scope that can be traced here. The matrix covers
the recorded requirements and identifies later extensions separately. IDs
below are local audit references. A complete proposal-by-proposal audit remains
open until the original text and acceptance criteria are available.

**IMPLEMENTED AND VERIFIED** means a named case or documented exercise at the
baseline or a relevant earlier checkpoint supports the scope in that row.
**IMPLEMENTED, NOT FULLY VERIFIED** means the code path exists and some
important behavior or platform coverage remains unverified. **PARTIALLY
IMPLEMENTED** means a recorded requirement has both working and missing
behavior. **NOT IMPLEMENTED** means the required capability is absent from
the source. **BLOCKED / NEEDS CLARIFICATION** marks a missing authority or an
unsettled acceptance decision. Test references name existing test cases or
historical evidence. Phase 4.7A was a static audit without a new application
test run. The last recorded baseline Windows suite reported **114 effective
passes, 0 failures, 9 skips**. [Phase 4.6C verification][e46c]

Later checkpoint evidence preserves the original classifications below.
Phase 6.1B implements F1 and the creation and cleanup checks in F4. Snapshot
comparison, tree restoration and their recovery integration remain future
milestones. [Phase 6.1B evidence](../learnings/phase6-6.1b-folder-snapshot-creation.md)

## Scanning and storage

| ID | Requirement | Current status | Source and function | Existing test or evidence | Known limitations | Remaining work |
| --- | --- | --- | --- | --- | --- | --- |
| S1 | Scan a selected directory, including nested and empty folders, and report relative paths and counts | IMPLEMENTED AND VERIFIED | [scanner.cpp][scanner] `FileScanner::scan`, [application.cpp][app] `runApplication`, `runFolderScan` | [scanner_tests.cpp][st] nested counts, deep traversal, invalid roots and blank interactive input | Counts omit the selected root and excluded entries | Keep the nested and invalid-root checks in final regression |
| S2 | Exclude Git and private recovery data and avoid links and special entries | IMPLEMENTED, NOT FULLY VERIFIED | [scanner.cpp][scanner] `isLinkOrReparsePoint`, `FileScanner::scan`, [protected_paths.cpp][protect] `isProtectedName`, `isProtectedLocation` | [scanner_tests.cpp][st] Git pointer/root checks and link/FIFO cases, [cli_dispatcher_tests.cpp][ct] internal data and 8.3 aliases, [Phase 4.6C junction exercise][e46c] | The scanner checks the selected root itself, checks its resolved location for protected data, and skips discovered links and Windows reparse points. An ordinary selected root can still have a linked ancestor. Windows symlink fixtures were skipped | Re-run native link fixtures where privileges permit and retain alias/junction checks |
| S3 | Record entry kind, extension, byte length and modification metadata | IMPLEMENTED AND VERIFIED | [file_metadata.hpp][meta] `FileMetadata`, [scanner.cpp][scanner] `FileScanner::scan`, `measureFileSizeByReading` | [scanner_tests.cpp][st] metadata, zero-byte and extensionless files, binary bytes and block boundaries | Optional values represent unknowns. Modification time is stored in the filesystem clock | Validate timestamp interoperability before any portable format is promised |
| S4 | Show logical totals and surface metadata or traversal failures | IMPLEMENTED, NOT FULLY VERIFIED | [scanner.cpp][scanner] `FileScanner::scan`, [application.cpp][app] `runFolderScan` | [scanner_tests.cpp][st] injected size error, overflow, partial exit and denied-directory fixture, [historical Linux scanner evidence][e15] | Native Windows denial fixture did not reproduce denial. Partial totals cover measured files. Hard links may inflate per-path totals | Exercise actual Windows ACL denial and preserve the partial-result contract |
| S5 | Make scan record order reproducible | IMPLEMENTED AND VERIFIED | [scanner.cpp][scanner] `mergeSortEntries`, `mergeEntries` | [scanner_tests.cpp][st] repeatable sorted records and nested paths with metadata | Orders generic UTF-8 relative paths. The scan is a live traversal | Retain ordering and metadata regression cases |
| S6 | Summarize storage by extension and rank the largest files and folder subtrees | IMPLEMENTED AND VERIFIED | [storage_analyzer.cpp][storage] `analyzeStorage`, `TopItems::consider`, `TopItems::siftDown`, `storagePercent`, `formatStorageSize`, [application.cpp][app] `runStorageAnalysis` | [storage_analyzer_tests.cpp][sat] extension percentages, subtree totals, heap replacement and ties, overflow and decimal units | Rankings and percentages use measured logical bytes. The selected root is outside the folder ranking | Measure time and memory on larger controlled data under 7.2 |

## Persistent index and search

| ID | Requirement | Current status | Source and function | Existing test or evidence | Known limitations | Remaining work |
| --- | --- | --- | --- | --- | --- | --- |
| I1 | Index regular-file metadata by relative path and extension | IMPLEMENTED AND VERIFIED | [file_index.cpp][index] `FileIndex::add`, `pathKey`, `findByPath`, `findByExtension` | [file_index_tests.cpp][it] replacement, bucket membership, invalid keys and path normalization | Path keys are case-sensitive. The index holds regular-file records | Keep normalized-key and replacement tests |
| I2 | Save and reload an index across runs and refuse accidental overwrite | IMPLEMENTED AND VERIFIED | [file_index.cpp][index] `FileIndex::saveToFile`, `loadFromFile`, [index_management.cpp][im] `writeSavedIndex`, `publishIndex` | [file_index_tests.cpp][it] round trip and no overwrite, [cli_dispatcher_tests.cpp][ct] exclusive creation and unsafe destinations, [Phase 4.6B V1 interoperability][e46b] | V1 stores optional clock ticks and relative records, without a source-root identity, file contents or portable timestamp contract. Write destination must be outside the source tree and protected data | Preserve V1 compatibility or design explicit migration before changing it |
| I3 | Detect changed and missing indexed files | IMPLEMENTED AND VERIFIED | [index_management.cpp][im] `compareSavedIndex`, `scanIntoIndex`, [file_index.cpp][index] `FileIndex::findByPath` | [cli_dispatcher_tests.cpp][ct] added/changed/missing/unchanged and incomplete scan | Also reports additions. Same-size edits with unchanged timestamps may escape detection. Missing means absent from eligible scan records, including paths now excluded by scan policy | Confirm whether stronger root identity or content-based comparison is needed |
| I4 | Refresh an existing saved index with confirmation and preserve it on a failed refresh | IMPLEMENTED AND VERIFIED | [index_management.cpp][im] `writeSavedIndex`, `validatedIndexStamp`, `publishIndex` | Automated cases in [cli_dispatcher_tests.cpp][ct] cover cancellation, failed confirmation reads, incomplete scans and Windows replacement failure. Separate [historical Phase 4.6B fault-injection exercises][e46b] covered serialization and validation failures in a disposable build | Uses a validated temporary V1 file and checks the old index's size/time stamp. No guarantee against concurrent replacement or power loss | Verify any additional filesystem or platform requirements |
| I5 | Search by filename and handle no match | IMPLEMENTED AND VERIFIED | [file_index.cpp][index] `FileIndex::findByName`, `containsSubstring`, [cli_dispatcher.cpp][cli] `runCommand` | [file_index_tests.cpp][it] partial, overlap, UTF-8 byte matching and no-match cases | Case-sensitive byte substring over the filename, including its suffix. No tokenization or Unicode folding | Keep overlapping and non-ASCII cases in regression |
| I6 | Search by extension | IMPLEMENTED AND VERIFIED | [file_index.cpp][index] `FileIndex::findByExtension`, `normalizedExtension`, [cli_dispatcher.cpp][cli] `runCommand` | [file_index_tests.cpp][it] normalized extension bucket, [cli_dispatcher_tests.cpp][ct] CLI and menu searches, absent extension and invalid index | ASCII case normalization, optional leading dot | Confirm wider normalization only if required |
| I7 | Provide the broader metadata search filters recorded in the roadmap | NOT IMPLEMENTED | [cli_dispatcher.cpp][cli] `runCommand` exposes filename and extension search. [file_index.cpp][index] `FileIndex::findByPath` is an internal lookup | No broader-filter tests. Existing filename and extension coverage is mapped in I5 and I6 | The available material leaves the required metadata filters and their semantics unspecified | Confirm the required filters from the proposal, then implement and test them |
| I8 | Provide an index summary and storage analytics | IMPLEMENTED AND VERIFIED | [cli_dispatcher.cpp][cli] `runCommand` for `--index-summary`, [application.cpp][app] `runStorageAnalysis` | [cli_dispatcher_tests.cpp][ct] summary count and storage limit, [storage_analyzer_tests.cpp][sat] measured breakdown and rankings | Saved-index summary is file count only. Detailed analysis requires a live folder scan | Verify whether the original proposal requires detailed summaries from saved data |
| I9 | Access primary workflows from a console menu | IMPLEMENTED AND VERIFIED | [main.cpp][main] `main`, [cli_dispatcher.cpp][cli] `runCli`, [menu.cpp][menu] `runMenu` | [menu_tests.cpp][mt] command mapping, invalid input and confirmation, [cli_dispatcher_tests.cpp][ct] real shared command dispatch | Menu choices 5 and 6 are Windows-only. Some tools such as index load and summary remain direct CLI commands | Rehearse both entry points before final delivery |

## Organization and undo

| ID | Requirement | Current status | Source and function | Existing test or evidence | Known limitations | Remaining work |
| --- | --- | --- | --- | --- | --- | --- |
| O1 | Load and validate extension rules and report matches, nonmatches and conflicts | IMPLEMENTED, NOT FULLY VERIFIED | [rule_config.cpp][rule] `loadExtensionRules`, [cli_dispatcher.cpp][cli] `runCommand` | [cli_dispatcher_tests.cpp][ct] valid rule checking, matching and preview | ASCII extension rules map to one folder. Duplicate extensions are rejected. The automated CLI case covers one valid rule | Add malformed and duplicate rule, unmatched-file and collision fixtures |
| O2 | Organize by type, size, name, modification date and current location | PARTIALLY IMPLEMENTED | [rule_config.cpp][rule] `loadExtensionRules`, [cli_dispatcher.cpp][cli] `runCommand` | [cli_dispatcher_tests.cpp][ct] extension-driven evaluation and actual movement | Matching by filename extension is implemented. Whether it satisfies the type criterion depends on the original requirement's intended meaning. Broader type classification and rules based on size, name, modification date or location are absent | Confirm type semantics, priorities and broader rule syntax against the proposal |
| O3 | Preview proposed organization without changing files and report skipped or conflicting destinations | IMPLEMENTED, NOT FULLY VERIFIED | [cli_dispatcher.cpp][cli] `runCommand` for `--dry-run`, [rule_config.cpp][rule] `loadExtensionRules` | [cli_dispatcher_tests.cpp][ct] preview leaves fixture unchanged, [menu_tests.cpp][mt] preview routing | Reports proposed and occupied destinations and source collisions. Windows checks destination reparse points. A proposal can still fail the stricter move checks or become stale | Add direct assertions for collisions, occupied and unsafe destinations |
| O4 | Create required folders and move approved eligible files without overwriting | IMPLEMENTED, NOT FULLY VERIFIED | [menu.cpp][menu] `runMenu`, `confirm`, [organization.cpp][org] `organizeFiles`, `startJournal`, `safeMove` | [menu_tests.cpp][mt] covers confirmation. [cli_dispatcher_tests.cpp][ct] and the [Phase 4.6C executable exercise][e46c] cover successful organization and repeated sessions. Source checks occupied destinations and moves without replacement. The cited conflict case exercises undo | Windows only. Menu requests `YES`. Direct `--organize` executes without a separate prompt. One active journal per root | Add a regression where an occupied organizer destination leaves both files intact. Confirm any additional portability or approval requirements |
| O5 | Undo in reverse order, safely retry, and preserve legacy and completed journals | IMPLEMENTED AND VERIFIED | [organization.cpp][org] `undoOrganization`, `parseJournal`, `verifyFailedMoves`, `verifyRestored`, `restoreMoves`, `archiveJournal` | [cli_dispatcher_tests.cpp][ct] V1, LIFO, partial/conflicting restore, malformed and incomplete data, archive collision and retry | Only the active session can be undone. V1 stores paths and outcomes. Ambiguity can require manual inspection | Define stronger identity and interruption handling if required. Preserve legacy V1 reading |
| O6 | Remove only safe, empty directories created by the session | IMPLEMENTED, NOT FULLY VERIFIED | [organization.cpp][org] `parseJournal`, `cleanCreatedFolders` | [cli_dispatcher_tests.cpp][ct] asserts preservation of nonempty and pre-existing folders and rejects an unpaired `CREATED` record. The cited successful undo cases do not directly assert removal of an eligible empty session-created folder | `CLEANUP` marks an attempt. Interruption can leave an empty folder, and V1 cannot establish the identity of a replaced folder at the same path | Add a direct assertion that undo removes an eligible empty session-created folder. Retain nonrecursive cleanup and strengthen identity only with an agreed recovery format |

## Duplicate detection, quarantine and recovery

| ID | Requirement | Current status | Source and function | Existing test or evidence | Known limitations | Remaining work |
| --- | --- | --- | --- | --- | --- | --- |
| D1 | Find identical whole files by grouping by size, fingerprinting and verifying bytes | IMPLEMENTED AND VERIFIED | [duplicate_detector.cpp][dup] `detectDuplicates`, `hashFile`, `compareFiles`, `stableFile` | [duplicate_detector_tests.cpp][dt] equal/different files, forced hash collisions, changed files and buffered reads | FNV-1a is a noncryptographic candidate filter. Verification is performed on live files. No stored or reusable chunks | Preserve byte confirmation and investigate stronger consistency if required |
| D2 | Report duplicate groups and possible savings without automatically deleting | IMPLEMENTED AND VERIFIED | [duplicate_detector.cpp][dup] `runDuplicateDetection`, `detectDuplicates` | [duplicate_detector_tests.cpp][dt] empty files, unavailable metadata, confirmed groups, [cli_dispatcher_tests.cpp][ct] CLI/menu parity without changes | Savings estimate logical bytes, and hard-link paths can inflate it. The report flags unverifiable data | Keep savings labelled as an estimate and retain the read-only workflow |
| Q1 | Move an explicitly selected file to recoverable storage, list its record, and restore without overwrite | IMPLEMENTED AND VERIFIED | [cli_dispatcher.cpp][cli] `runCommand`, [quarantine.cpp][q] `quarantineFile`, `listQuarantine`, `restoreQuarantine`, `moveWithoutOverwrite` | [quarantine_tests.cpp][qt] exact content, unique IDs, zero-byte file and target collision, [cli_dispatcher_tests.cpp][ct] confirmation and list/restore | Verified on Windows. Linux has a filesystem-dependent no-replace code path. Restore needs the original parent. No automatic duplicate cleanup | Verify Linux on the intended filesystem if it is a supported target |
| Q2 | Handle malformed, missing or interrupted recovery records safely | PARTIALLY IMPLEMENTED | [quarantine.cpp][q] `readRecord`, `storedLocation`, `syncRecord`, `syncDirectory`, [organization.cpp][org] `parseJournal`, `verifyRestored` | [quarantine_tests.cpp][qt] missing payload, damaged record and pending move with a payload, [cli_dispatcher_tests.cpp][ct] ambiguous V1 and archival retry | Some interrupted states can be retried. Others require inspection. Quarantine checks payload size rather than content identity. No crash-atomic transaction or power-loss guarantee | Confirm interruption/durability acceptance and test the agreed failure model |
| Q3 | Set a recovery retention or expiration policy | BLOCKED / NEEDS CLARIFICATION | No expiration or purge command in [cli_dispatcher.cpp][cli] or [quarantine.cpp][q] | No acceptance test | The historical roadmap flags a policy decision. Duration and deletion approvals are unavailable | Confirm whether expiry is required and agree on retention and safe cleanup before implementing any purge |

## Versioning, chunks and snapshots

| ID | Requirement | Current status | Source and function | Existing test or evidence | Known limitations | Remaining work |
| --- | --- | --- | --- | --- | --- | --- |
| V1 | Save and list version identifiers and metadata for a file | NOT IMPLEMENTED | No version module or CLI route | No version tests | The saved index holds metadata for one scan. Quarantine keeps a selected moved file | Define version identity and a persistent manifest |
| V2 | Persist fixed-size file chunks and record their order | NOT IMPLEMENTED | No chunk store. [duplicate_detector.cpp][dup] `hashFile` uses transient read buffers | No chunk storage tests | Buffered reading never publishes reusable chunks | Define the chunk size, final partial chunk, empty file, chunk format and publication rules |
| V3 | Identify candidate chunks by hash, verify bytes before reuse, and maintain reference counts | NOT IMPLEMENTED | No chunk IDs, chunk comparison or reference tracking. `detectDuplicates` compares whole files | No chunk reuse, collision or reference-count tests | Whole-file hash matches and duplicate reports do not provide a reusable block store | Design collision handling and reference accounting after chunk persistence |
| V4 | Reconstruct a selected version in order and verify integrity | NOT IMPLEMENTED | No reconstruction function. `restoreQuarantine` moves an intact payload | No reconstruction tests | Existing recovery moves whole files or reverses file paths | Reassemble into a temporary file, verify length and integrity, and publish safely |
| V5 | Reclaim unreferenced chunks and verify version-store failure handling | NOT IMPLEMENTED | No chunk lifecycle or garbage collection | No tests for corrupt/missing chunks, changed versions or reclaim | Requires reliable manifests and reference counts first | Define validation and safe cleanup after versions round-trip |
| F1 | Capture a folder snapshot with structure and file state | NOT IMPLEMENTED | No snapshot module. `FileIndex::saveToFile` records regular-file metadata only | No snapshot-creation tests | No folder/tree manifest or retained content for restoration | Build a snapshot manifest after version reconstruction works |
| F2 | Compare snapshots for added, changed and removed paths | NOT IMPLEMENTED | No snapshot comparison. `compareSavedIndex` compares metadata with a live folder | No snapshot-to-snapshot tests | Saved-index comparison cannot compare two snapshot manifests | Define comparison of two stored manifests and required change semantics |
| F3 | Preview and restore a snapshot safely | NOT IMPLEMENTED | No snapshot restore route or tree reconstruction function | No snapshot restore tests | File-level undo and quarantine have different inputs and storage | Plan conflict handling and validate paths/content before any restore |
| F4 | Detect missing references, partial publication and corrupt snapshot metadata | NOT IMPLEMENTED | No snapshot persistence or integrity layer | No snapshot integrity or recovery integration tests | Current V1 journal and index checks cover their own formats | Define snapshot completeness and corruption checks, then exercise failure paths |
| F5 | Verify snapshot restoration and version reconstruction together | NOT IMPLEMENTED | No snapshot or reconstruction entry point | No integrated snapshot recovery tests | Existing recovery tests cover organizer and quarantine paths | Add end-to-end tests after version and snapshot modules exist |

## Acceptance and delivery

| ID | Requirement | Current status | Source and function | Existing test or evidence | Known limitations | Remaining work |
| --- | --- | --- | --- | --- | --- | --- |
| E1 | Build and regress implemented modules on the target C++17 setup | IMPLEMENTED, NOT FULLY VERIFIED | [build.ps1](../scripts/build.ps1), [test.ps1](../scripts/test.ps1) | Seven existing suites and [Phase 4.6C Windows evidence][e46c] | Nine Windows skips at the baseline. Earlier Linux results cover only their checkpoints | Revisit skipped fixtures and run final integration regression after remaining phases |
| E2 | Measure performance and reliability on controlled workloads | NOT IMPLEMENTED | Core algorithms are documented in [architecture.md](architecture.md). There is no formal benchmark runner | [duplicate_detector_tests.cpp][dt] checks large-input results and unchanged file contents. [storage_analyzer_tests.cpp][sat] checks heap rankings and ties. These are correctness tests | Formal performance benchmarking has not been completed. No measured runtime or memory results or formal reliability acceptance results are recorded | Define workloads, measure runtime and memory, and test reliability against agreed criteria |
| E3 | Maintain technical documentation and learning materials | PARTIALLY IMPLEMENTED | [README](../README.md), [architecture](architecture.md), [learning guides](../learnings/README.md) | Archived checkpoint evidence and source cross-references | Documentation covers the available implementation and provisional requirements | Complete the proposal cross-check and document later modules |
| E4 | Deliver a reproducible viva demonstration | PARTIALLY IMPLEMENTED | [Viva notes](viva-notes.md), [demo/create_fixture.ps1](../demo/create_fixture.ps1) | Disposable checkpoints for scan, index, undo and recovery | Final integrated rehearsal remains open | Rehearse the completed workflows with the approved acceptance criteria |
| E5 | Deliver a reproducible final release | NOT IMPLEMENTED | No final release checkpoint in the reviewed history | Phase 4.6C is a published development checkpoint | Future features and final acceptance remain open | Verify the final build, integration and delivery artifacts |
| E6 | Trace every original proposal requirement to an approved acceptance criterion | BLOCKED / NEEDS CLARIFICATION | [Historical proposal coverage](DEVELOPMENT_ROADMAP.md#proposal-coverage-and-midterm-boundary) is a secondary source | No original document to cross-check | Original wording, priorities and completeness remain unverified | Obtain the approved proposal and reconcile its clauses with these audit IDs |

[app]: ../src/application.cpp
[cli]: ../src/cli_dispatcher.cpp
[ct]: ../tests/cli_dispatcher_tests.cpp
[dt]: ../tests/duplicate_detector_tests.cpp
[dup]: ../src/duplicate_detector.cpp
[e15]: evidence/phase1-1.5-linux.txt
[e46b]: ../learnings/phase4-4.6b-interactive-index-management.md#windows-test-evidence
[e46c]: ../learnings/phase4-4.6c-repeatable-organization-and-undo.md#windows-verification
[im]: ../src/index_management.cpp
[index]: ../src/file_index.cpp
[it]: ../tests/file_index_tests.cpp
[main]: ../src/main.cpp
[menu]: ../src/menu.cpp
[meta]: ../src/file_metadata.hpp
[mt]: ../tests/menu_tests.cpp
[org]: ../src/organization.cpp
[protect]: ../src/protected_paths.cpp
[q]: ../src/quarantine.cpp
[qt]: ../tests/quarantine_tests.cpp
[rule]: ../src/rule_config.cpp
[sat]: ../tests/storage_analyzer_tests.cpp
[scanner]: ../src/scanner.cpp
[st]: ../tests/scanner_tests.cpp
[storage]: ../src/storage_analyzer.cpp
