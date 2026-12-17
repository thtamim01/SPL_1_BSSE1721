# FolderFlow Guardian

Folder organization, storage analysis, indexing and recoverable file moves.
SPL-1 at IIT, University of Dhaka.
Student: Md. Tasnimul Hasan Tamim (BSSE1721).
C++17; primary platform: Windows, VS Code, MSYS2 GCC/G++.

## Current capabilities through Phase 6.1B

- Scan a selected folder and report relative paths, entry kinds, file extensions,
  byte lengths, modification metadata and logical totals. The scanner excludes
  `.git`, `.folderflow-quarantine`, `.folderflow-undo` and `.folderflow-versions`,
  skips links and non-regular entries, and reports incomplete results.
- Analyze a live folder by extension, measured bytes and its largest files and
  folder subtrees.
- Create, load, refresh and compare saved V1 metadata indexes. Search by
  filename substring or extension. The saved-index summary reports file count.
- Evaluate `.extension=Folder` rules and preview moves. On Windows, organize
  files without overwriting, undo the active session and keep its journal history.
- Report byte-verified whole-file duplicates without changing files.
  Quarantine or restore a selected file separately with confirmation.
- Save and reload metadata-only and content-bearing file histories on local
  Windows NTFS. Content uses ordered 1 MiB chunks with byte-verified reuse
  and can be restored to an unoccupied path. Preview and reclaim orphan
  chunks after confirmation.
- Capture and list persistent folder snapshots with empty directories and
  exact saved file versions. Repeated content can share stored chunks.

    .\build\folderflow.exe --analyze-storage "C:\Path\To\Folder" 5

See [Storage analysis](learnings/phase4-4.1-storage-analysis.md) for its demo
and algorithm. Broader metadata rules, search filters, snapshot comparison
and snapshot restoration remain open. Duplicate reporting does
not store chunks or reclaim disk space.

## Build and test on Windows

Open PowerShell at the repository root with g++ on PATH:

    .\scripts\build.ps1
    .\scripts\test.ps1

If local script policy blocks execution, use a process-scoped invocation:

    powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\test.ps1

No global policy change is required. The test script builds the application,
then the tests, and stops after compilation/test failures. Read PASS/FAIL/SKIP
separately; unavailable privileges can make link tests SKIP.

Find verified, content-identical files without changing them:

    .\build\folderflow.exe --find-duplicates "C:\path\to\folder"

The interactive menu also offers option 7. See the
[duplicate detection guide](learnings/phase4-4.4-duplicate-detection.md)
for the algorithm, limitations, and a disposable Windows demonstration.

Quarantine one specifically chosen file, list its recovery ID, or restore it
without overwriting a newly occupied original path:

    .\build\folderflow.exe --quarantine "C:\path\to\folder" "relative\file.txt"
    .\build\folderflow.exe --list-quarantine "C:\path\to\folder"
    .\build\folderflow.exe --restore-quarantine "C:\path\to\folder" RECOVERY_ID

The two moves ask for `YES`; menu options 8–10 expose the same operations.
See the [quarantine and recovery guide](learnings/phase4-4.5a-safe-quarantine.md)
for the disposable PowerShell demonstration and interruption limitations.

Run the interactive menu from the repository root:

    .\build\folderflow.exe

The menu includes scanning, storage analysis, saved index management,
organization preview, duplicates and quarantine. On Windows the menu also
offers organization and undo with confirmation. See the
[console menu guide](learnings/phase4-4.2-interactive-menu.md).

### Repeatable organization and undo on Windows

Use menu **5** to organize and **6** to undo, or run `--organize <folder> <rules-file>`
and `--undo <folder>`. The menu asks for `YES`. The direct commands execute
without a separate confirmation prompt. An active `.folderflow-undo/moves.log`
blocks new organization. A successful undo archives it as `moves-N.log` in the
same directory, so the next organization starts its own journal. Running undo
with no active journal reports that there is nothing to undo.

Keep the undo directory in place. If a file is missing, an original path is
occupied, or the journal cannot be finalized, the program keeps the active
journal for inspection or retry. Undo only attempts to remove empty folders
recorded as created by that session. Ordinary scans exclude undo data at every
level. A crash between a move and its journal update can require manual
inspection. See the [Phase 4.6C guide](learnings/phase4-4.6c-repeatable-organization-and-undo.md).

For the original one-folder scanner prompt, run `folderflow.exe --scan`.
Press Enter at that prompt to scan the current directory, or supply the folder
directly with `folderflow.exe --scan "C:\Path With Spaces"`. Scanner exit codes
are 0 for complete, 1 for invalid or missing input, and 2 for incomplete.
Relative output paths use forward slashes.

## Disposable demonstration

    $fixture = & .\demo\create_fixture.ps1
    $fixture | .\build\folderflow.exe --scan

Expected: 2 files, 2 folders, 1500000 bytes, 1500.00 KB, 1.50 MB.
The fixture is uniquely created under TEMP; no personal files are modified.

## Persistent file versions on Windows

Use a local NTFS folder and a source path relative to that folder. Start a
history with `--new`. To add a version after editing, renaming or moving a file
within that root, pass the file's printed ID explicitly with `--file-id`.
A different file at an old path can start a separate history with `--new`.

```text
folderflow --version-save <root> <relative-file> --new [--metadata-only]
folderflow --version-save <root> <relative-file> --file-id <id> [--metadata-only]
folderflow --version-list <root> [--file-id <id> | --path <relative-file>]
folderflow --version-show <root> <file-id> <version-number>
folderflow --version-chunks <root>
folderflow --version-restore <root> <file-id> <version-number> [--to <relative-file>]
folderflow --version-cleanup <root> [--apply]
```

By default, a save records ordered references under the protected
`.folderflow-versions` directory. If a committed or newly written chunk matches
the incoming bytes exactly, the save reuses its ID. An empty content-bearing file has
zero chunks. Use `--metadata-only` to record the path, filename, byte count
and last-write time without copying content. All existing metadata-only
versions remain non-restorable. List and show display the stored references
without reading the payload. `--version-chunks` counts each occurrence in
published manifests and reports present, missing and orphaned chunk files.
Its byte totals come from file lengths and exclude filesystem allocation
overhead. The report does not verify content integrity.

Restore uses the recorded path by default. Use `--to` to choose a different
path under the same root. The parent must exist and the destination must
be free. The original source file can be absent. Restore checks chunk
lengths and fingerprints and re-reads the temporary file before publishing
it without replacement. Restore recovers file bytes. [Disposable restore demo](learnings/phase5-5.4-file-reconstruction-and-restoration.md)

Cleanup without flags previews orphan IDs and payload bytes. With `--apply`,
type `YES` to approve the displayed plan. The command rebuilds the catalog
and verifies the plan before deleting. If the plan changes, it displays the
new plan and requires a fresh run and confirmation. [Disposable cleanup and restore demo](learnings/phase5-5.5-safe-chunk-cleanup.md)

When upgrading a Phase 5.1 script, append `--metadata-only` to retain its
previous output and avoid storing readable copies of source bytes. The
Phase 5.1 executable cannot open a store after its `chunks/` directory has
been created. Use Phase 5.2 or later to read that store.

## Folder snapshots on Windows

```text
folderflow --snapshot-create <root>
folderflow --snapshot-list <root>
folderflow --snapshot-show <root> <snapshot-id>
```

Menu options **15** and **16** create and list snapshots through the same
commands. Creation uses the selected local NTFS root, records empty directories
and stores a fresh content-bearing version for each included file. Recognized
protected entries are excluded at all depths. An unsupported or unreadable
entry aborts capture. Phase 5 file versions already committed during a failed
capture remain available.

Listing and showing validate the snapshot format and its exact file version
references. Payload reads happen during capture and cleanup. Cleanup checks
the snapshot references before deleting and requires a fresh confirmation
if the snapshot catalog changes after preview. Snapshots activate an extension
in the store. Use the Phase 6 executable on activated stores, since older
executables reject their layout. Existing Phase 5 file versions stay readable
with the Phase 6 executable.

Capture checks the tree twice and reads files separately. Changes between
checks can escape detection. Snapshot manifests allow up to 65,536 entries
and 16 MiB of encoded data. Interrupted activation and detectable catalog
errors require inspection before cleanup can proceed. [Folder snapshot design](docs/FOLDER_SNAPSHOT_DESIGN.md) ·
[Disposable capture demo](learnings/phase6-6.1b-folder-snapshot-creation.md)

## Verification boundaries

The Phase 6.1B pre-commit Windows regression had **190 effective passes, 0 failures and
9 skips**. [Suite and fixture details](learnings/phase6-6.1b-folder-snapshot-creation.md#windows-verification)

The Phase 5.5 Windows regression had **173 effective passes, 0 failures and
9 skips**. The [Phase 5.5 guide](learnings/phase5-5.5-safe-chunk-cleanup.md#windows-verification)
describes the skipped fixtures. [Earlier Linux scanner evidence](docs/evidence/phase1-1.5-linux.txt)
covers its own checkpoint.

Windows scanning rejects a linked or reparse-point root and skips reparse
points encountered during traversal, including cloud placeholders. The scanner
checks the selected root's resolved location for protected data. An ordinary
selected root can still have a linked ancestor.
The read-only scanner is not an atomic snapshot or protection against hostile
concurrent path replacement. Sizes are per-path logical lengths, not physical
allocation and hard links may count data multiple times. Saved indexes use
filesystem-clock values with no cross-platform time format. Quarantine
needs the original parent directory for restoration and checks payload size.
Recovery journals can require manual inspection after interruption. No benchmark
or crash-atomic recovery result is claimed.

## Navigation

- [Master phase tracker](docs/DEVELOPMENT_ROADMAP.md)
- [Requirements, code and test evidence](docs/REQUIREMENTS_TRACEABILITY.md)
- [Dated progress and commit evidence](docs/PROGRESS_LOG.md)
- [Historical midterm board](docs/MIDTERM_READINESS.md)
- [Architecture](docs/architecture.md)
- [Learning manuals](learnings/README.md)
- [Test notes by milestone](tests/README.md)
- [Historical manual tests](docs/testing.md)
- [Viva notes](docs/viva-notes.md)

New branches use phase/subphase IDs. Historical branches/commits remain intact.
Tested locally, published on a branch, and integrated into main are distinct
checkpoints.

## Saved index demo

In the interactive menu, use **11** to create an index, **12** to refresh it,
**13** to compare it, and **14** to search by extension. Option **3** searches
filenames in a saved index. Create and refresh require an existing destination
parent outside the source folder. Creation refuses occupied paths. Refresh
requires a valid FolderFlow V1 index and asks for an exact uppercase **YES**.

After building FolderFlow Guardian, run the following in PowerShell from the
project folder.

```powershell
$demo = New-Item -ItemType Directory -Path (Join-Path $env:TEMP ("folderflow-demo-" + [guid]::NewGuid()))
$files = New-Item -ItemType Directory -Path (Join-Path $demo.FullName "files")
Set-Content -Path (Join-Path $files.FullName "report.txt") -Value "Sample report"
$demoIndex = Join-Path $demo.FullName "index.txt"

.\build\folderflow.exe --save-index "$($files.FullName)" "$demoIndex"
.\build\folderflow.exe --load-index "$demoIndex"
.\build\folderflow.exe --find-name "$demoIndex" "report"
.\build\folderflow.exe --find-extension "$demoIndex" ".TXT"
.\build\folderflow.exe --index-summary "$demoIndex"
.\build\folderflow.exe --check-index "$($files.FullName)" "$demoIndex"

Set-Content -Path (Join-Path $files.FullName "new.txt") -Value "A new entry"
.\build\folderflow.exe --check-index "$($files.FullName)" "$demoIndex"
'YES' | .\build\folderflow.exe --refresh-index "$($files.FullName)" "$demoIndex"
```

Both searches show `report.txt` and `Matches: 1`. The first comparison reports
one unchanged file. The next reports `new.txt` as added, and refresh writes the
updated two-file index. Comparison uses size and modification time and stops
without reporting changes if the scan is incomplete. Same-size edits with
preserved modification times can escape detection, and V1 depends on the folder
you supply. See the [Phase 4.6B guide](learnings/phase4-4.6b-interactive-index-management.md).
