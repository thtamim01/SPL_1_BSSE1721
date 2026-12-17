# FolderFlow Guardian architecture

Current feature checkpoint includes Phase 5.5 orphan cleanup. The application is a C++17
console tool for one selected root at a time. Windows is the primary verified
platform. See the [traceability matrix](REQUIREMENTS_TRACEABILITY.md) for test
coverage and open requirements.

## Entry points and data flow

`main` passes arguments and streams to `runCli`. With arguments, the
dispatcher calls `runCommand` directly. With no arguments, `runMenu` collects
paths and choices, then calls the same handler through a callback. Streams
are injectable for tests. The scanner returns structured data without writing
console output.

```mermaid
flowchart TD
    Main["main / runCli"] -->|"direct command"| Dispatch["runCommand"]
    Main -->|"no arguments"| Menu["runMenu"]
    Menu --> Dispatch
    Dispatch --> Scan["FileScanner::scan"]
    Scan --> Data["ScanResult and FileMetadata"]
    Data --> Reports["Scan output, storage analysis and duplicate detection"]
    Data --> Index["V1 index create, refresh and live comparison"]
    Data --> Plan["Extension rules and organization preview"]
    Plan --> Organize["Windows organizer"]
    Organize --> Journal["Active V1 move journal"]
    Dispatch --> Undo["Windows undo and archive"]
    Undo --> Journal
    Dispatch --> Search["Read and search a saved V1 index"]
    Dispatch --> Quarantine["Quarantine, list and restore by recovery ID"]
    Dispatch --> Versions["Save, inspect and restore versions, preview and reclaim orphan chunks"]
```

The diagram shows data dependencies. Storage, duplicate detection, and index
management invoke the shared scanner through their own entry points. Undo,
quarantine, and loading or searching an existing index do not require a scan.

## Implemented modules

| Module | Responsibility and key functions |
| --- | --- |
| [main.cpp](../src/main.cpp), [cli_dispatcher.cpp](../src/cli_dispatcher.cpp), [menu.cpp](../src/menu.cpp) | `main` delegates to `runCli`. `runCommand` routes arguments and confirms quarantine moves and recovery. `runMenu` validates inputs and confirms organization and undo. Direct `--organize` and `--undo` do not prompt. |
| [application.cpp](../src/application.cpp) | `runApplication`, `runFolderScan`, and `runStorageAnalysis` present results and partial-result exit codes. The ordinary scan prints an in-memory index count. |
| [file_metadata.hpp](../src/file_metadata.hpp), [scanner.cpp](../src/scanner.cpp) | `FileScanner::scan` classifies entries, records `ScanIssue` values and returns `ScanResult`. `measureFileSizeByReading` counts buffered binary reads. `mergeSortEntries` and `mergeEntries` order records. |
| [protected_paths.cpp](../src/protected_paths.cpp) | `isProtectedName`, `hasProtectedComponent`, `isProtectedLocation` and `isOrdinaryPathComponent` support protected names, resolved-root and destination checks, and component validation. Callers also enforce their own parent, link and reparse checks. |
| [storage_analyzer.cpp](../src/storage_analyzer.cpp) | `analyzeStorage` aggregates by extension and adds measured bytes to each ancestor folder. `TopItems` uses explicit heap operations for bounded file and folder rankings. |
| [file_index.cpp](../src/file_index.cpp) | `FileIndex::add` and `findByPath` use normalized, case-sensitive relative keys. `findByExtension` uses normalized buckets and `findByName` calls `containsSubstring`. `saveToFile` and `loadFromFile` serialize metadata in V1. |
| [index_management.cpp](../src/index_management.cpp) | `writeSavedIndex` creates a fresh index or refreshes a validated index after `YES`. `scanIntoIndex` requires a complete scan. `compareSavedIndex` compares the saved records with a live scan. `publishIndex` handles filesystem publication. |
| [rule_config.cpp](../src/rule_config.cpp), [cli_dispatcher.cpp](../src/cli_dispatcher.cpp) | `loadExtensionRules` parses one extension-to-folder mapping per rule and rejects duplicate extensions. The rule branch of `runCommand` groups proposals by destination, reports conflicts, and passes single-source proposals to the organizer. |
| [organization.cpp](../src/organization.cpp) | Windows-only `organizeFiles` validates and moves without overwriting. `undoOrganization`, `parseJournal`, `restoreMoves`, `cleanCreatedFolders` and `archiveJournal` implement reverse replay, nonrecursive cleanup and archival. |
| [duplicate_detector.cpp](../src/duplicate_detector.cpp) | `detectDuplicates` buckets by size, hashes candidates with `hashFile`, then compares bytes using `compareFiles`. `runDuplicateDetection` reports groups, logical-byte estimates and unverifiable files. |
| [quarantine.cpp](../src/quarantine.cpp) | `quarantineFile` moves one explicitly chosen file and records its metadata. `listQuarantine` reports record state. `restoreQuarantine` uses the recovery ID and refuses an occupied original destination. |
| [version_store.cpp](../src/version_store.cpp) | `restoreVersion` loads a selected content version from the catalog, streams its ordered chunks, verifies the temporary output and publishes it without replacement. |
| [Version-store cleanup](../learnings/phase5-5.5-safe-chunk-cleanup.md) | `runChunkCleanup` plans orphan deletion from confirmed, revalidated store data. `deleteCleanupObject` rechecks the object before removing it by handle. |

## Algorithms and failure behavior

- **Scan.** A vector holds pending directories for iterative depth-first
  traversal. File lengths are measured with a 64 KiB buffer. The stable merge
  sort uses one reusable record buffer and O(N log N) path comparisons for N
  records. Traversal and retained records add filesystem work and O(N) storage
  in the worst case. Reading byte lengths also costs O(B) for B bytes consumed.
  Unknown sizes stay optional. Invalid roots return 1. Successful entries
  from an incomplete scan are reported with warnings and exit 2.
- **Storage and search.** A bounded heap keeps its weakest retained item at
  the root. Size descending and relative path ascending resolve ranking ties.
  Filename search checks each possible starting position with explicit byte
  comparisons. Extension search looks up an ASCII-normalized bucket. Saved
  index comparison checks relative path, optional size and clock tick values
  and suppresses the comparison when the live scan reports an issue.
- **File safety.** Ordinary scanning excludes `.git`, `.folderflow-quarantine`,
  `.folderflow-undo`, `.folderflow-versions`, and reserved restore temporary names. Windows skips reparse points and checks resolved
  locations for protected aliases. Path validation and native no-overwrite
  operations reduce accidental data loss. The code does not provide an atomic
  filesystem view or protection against hostile concurrent mutation.
- **Duplicate reporting.** A 64-bit FNV-1a fingerprint narrows candidates.
  Buffered byte comparison establishes equality. The report is read-only.
  Quarantine is a separate confirmed, file-by-file operation.

## Persistent data

| Data | Contents and behavior | Boundaries |
| --- | --- | --- |
| User-chosen V1 index | `FOLDERFLOW_INDEX 1` with quoted relative regular-file paths and extensions, optional byte lengths and filesystem clock ticks. Create and refresh use a temporary, validated index outside the source tree. Create refuses overwrite. Refresh requires confirmation. | A metadata inventory with no root identity, payload bytes, directory manifest or portable timestamp contract. A same-size edit with unchanged modification time can escape comparison. |
| `.folderflow-undo/moves.log` and `moves-N.log` | Exclusive active `FOLDERFLOW_MOVE_JOURNAL_V1` file. Undo parses recorded moves to a vector, restores from its end, and records each restore before popping it. A completed session is archived without replacing earlier logs. | Only the active session is replayed. A V1 record tracks paths and outcomes. Crash ambiguity may require inspection. Cleanup tries only recorded session-created empty folders. |
| `.folderflow-quarantine/<id>/record.txt` and `payload` | `FOLDERFLOW_QUARANTINE_V1` stores the original path, stored path, size and status. The payload is the whole moved file. Restoration checks the record, size, parent path and destination. | A path/size sanity check with no content integrity proof. Windows and supported Linux filesystems have no-replace move implementations. Crash-atomic recovery and a retention policy are open. |
| `.folderflow-versions/files/<file-id>/<version>.ffv` and `chunks/<chunk-id>.bin` | `FOLDERFLOW_VERSION 1` records metadata and ordered chunk references. `version_store.cpp` rebuilds reference counts under the store lock, groups live IDs by length and FNV-1a, and reuses candidates only after comparing bytes. New chunks publish before the manifest. | Local Windows NTFS. Reports describe manifest references without validating current payload bytes. Failed saves can leave unreferenced chunks outside the reuse index. |

Folder snapshots remain open. The scanner
and duplicate detector use transient read buffers. The saved index, undo
archives, and quarantine payloads have the distinct roles described above.

## Verification

[build.ps1](../scripts/build.ps1) compiles the application with C++17 and
warnings enabled. [test.ps1](../scripts/test.ps1) builds and runs the scanner,
file index, storage, menu, dispatcher, duplicate, and quarantine suites, then
runs the version metadata and chunk integration suite against separate CLI invocations.
Failures stop the script. Tests inject scanner size errors and hash collisions,
script console input, and use disposable folders. Historical Linux and
Windows evidence, current test coverage, and remaining native fixture gaps are
listed in the [roadmap](DEVELOPMENT_ROADMAP.md) and
[traceability matrix](REQUIREMENTS_TRACEABILITY.md).
