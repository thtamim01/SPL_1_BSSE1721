# FolderFlow Guardian

Automated File Organization, Storage Analysis, Versioning and Recovery System.
SPL-1, IIT, University of Dhaka.
Student: Md. Tasnimul Hasan Tamim (BSSE1721).
C++17; primary platform: Windows, VS Code, MSYS2 GCC/G++.

## Current checkpoint

The scanner accepts a root, traverses ordinary child folders, returns relative
paths/type/extension/size/modification metadata, and prints file/folder counts
and logical byte/decimal KB/MB totals. .git and quarantine data are excluded. Links and non-regular
entries are skipped. Inaccessible content or measurement failures produce
issues and partial results instead of silently complete totals.

Saved index creation, refresh, comparison, filename search and extension search
are available from the CLI and interactive menu. Phase 3
adds extension rules, evaluation, dry-run preview, and Windows organization
and undo. Phase 4.1 adds a read-only storage report with counts and bytes by
extension and rankings for files and folders.

    .\build\folderflow.exe --analyze-storage "C:\Path\To\Folder" 5

See [Storage analysis](learnings/phase4-4.1-storage-analysis.md) for the demo,
algorithm and references. Versioning and snapshots are future work.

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

Choose a number for scanning, storage analysis, saved index search, or an
organization preview. Windows also offers organizing and undoing with
confirmation. See the [console menu guide](learnings/phase4-4.2-interactive-menu.md).

### Repeatable organization and undo on Windows

Use menu **5** to organize and **6** to undo, or run `--organize <folder> <rules-file>`
and `--undo <folder>`. An active `.folderflow-undo/moves.log` blocks new
organization. A successful undo archives it as `moves-N.log` in the same
directory, so the next organization starts its own journal. Running undo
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

## Verification boundaries

The Phase 1.5 Linux checkpoint is archived in `docs/evidence/phase1-1.5-linux.txt`.
The current Windows index workflow and test evidence are recorded in the
[Phase 4.6B guide](learnings/phase4-4.6b-interactive-index-management.md).

Windows conservatively skips all reparse points, including cloud placeholders.
The read-only scanner is not an atomic snapshot or protection against hostile
concurrent path replacement. Sizes are per-path logical lengths, not physical
allocation; hard links may count data multiple times. File times are filesystem
clock values, not yet a portable persistence format. No benchmark is claimed.

## Navigation

- [Master phase tracker](docs/DEVELOPMENT_ROADMAP.md)
- [Dated progress and commit evidence](docs/PROGRESS_LOG.md)
- [Four-session board and midterm checklist](docs/MIDTERM_READINESS.md)
- [Architecture](docs/architecture.md)
- [Learning manuals](learnings/README.md)
- [Test instructions](tests/README.md)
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
