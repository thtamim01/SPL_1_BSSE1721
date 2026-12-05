# Phase 4.6C — Repeatable organization and safe undo

A journal is a log of intended moves and their recorded outcomes. The old
organizer used creation of the entire `.folderflow-undo` directory to reserve
a session. Undo left that directory behind even after the last file was
restored, so another organization could never reserve it.

## Lifecycle

1. Organization inspects the undo area. An active `moves.log` or an unsafe or
   unexpected entry stops the operation. Existing numbered archives are kept.
2. When the first move is ready, Windows creates a new `moves.log` exclusively.
   The program records each created destination folder. For a file, it writes
   `PENDING` with both paths before moving, then writes `MOVED` or `FAILED`.
3. Undo reads the V1 journal. For each recorded successful move it calls
   `push_back()` to put the move at the end of a vector. A previous `UNDONE`
   record removes the last outstanding move. A malformed or incomplete
   record stops replay.
4. The undo loop takes the last outstanding record with `back()`. If the
   moved file and both parents are safe and the original destination is free,
   it moves the file back. It appends `UNDONE` and only then calls `pop_back()`
   to remove the record from the outstanding vector. Those two operations
   make the vector behave like a stack.
5. After finding no outstanding moves, undo checks recorded restores and
   attempts any remaining cleanup. It renames the same open journal to a
   free `moves-N.log` name, retaining existing archives. A failed rename
   leaves `moves.log` active. A retry can finalize a completed journal
   without moving the files again.

Reverse order reverses the order in which changes were made. If a sequence
depends on earlier state, taking the last change off first is the natural way
to return to that state. For m outstanding records, stack processing uses
**O(m)** time and **O(m)** record storage, apart from path strings and filesystem
I/O. V1 parsing also tracks distinct successful source and destination paths,
which costs **O(m log m)** comparisons for m successful records. Cleanup and
archive-name checks have costs of their own.

## Three-file trace

This is an example V1 journal after organizing three files into one folder.

```text
FOLDERFLOW_MOVE_JOURNAL_V1
CREATED "Documents"
PENDING "a.txt" "Documents/a.txt"
MOVED
PENDING "b.txt" "Documents/b.txt"
MOVED
PENDING "c.txt" "Documents/c.txt"
MOVED
```

| Step | Outstanding vector from first to last | Action |
| --- | --- | --- |
| Parse | a, b, c | Add each successful move in journal order. |
| Undo 1 | a, b | Restore c, append `UNDONE`, remove c from the vector. |
| Undo 2 | a | Restore b, append `UNDONE`, remove b from the vector. |
| Undo 3 | empty | Restore a, append `UNDONE`, remove a from the vector. |
| Finalize | empty | Check restored paths, record `CLEANUP`, try to remove empty `Documents`, then archive the log. |

## Safety and limits

The program refuses to guess when a pending record has no outcome, a moved
file is missing, a conflicting original exists, or either a recorded restore
or a failed move disagrees with the expected file locations. A `CREATED`
record also needs a matching move attempt with a recorded outcome before the
folder can be considered for cleanup. If any of these checks fail, undo keeps
the journal. A later undo can resume if the recorded paths can be verified.
An existing V1 journal with no outstanding moves can be finalized when its
paths still agree with its recorded state.

`CLEANUP` means cleanup was started. It is written before attempting directory
removal, and it does not say which removals succeeded. Undo considers only
folders recorded as created by that session. Windows removes an empty
ordinary directory with `RemoveDirectoryW`. Nonempty, linked and pre-existing
folders are kept. A retry with `CLEANUP` already present skips directory
removal, so an interruption can leave an empty folder behind.

Ordinary scans exclude `.git`, `.folderflow-quarantine` and `.folderflow-undo`
at every level. Selecting a protected location as a root is rejected,
including Windows case variants, short-name aliases and routes that resolve
inside a protected directory. Organization and quarantine check the paths
they operate on, and index creation and refresh refuse protected destinations.

V1 records paths and outcomes. They cannot prove that a file or directory is
still the same object if an external process replaces it. A separate hard-link
name outside the protected tree is not identified by the directory-name checks.
A crash between a move and its outcome can leave an ambiguous journal that requires
manual inspection. Stream flushing checks stream errors. It does not make
the move and journal update atomic or guarantee power-loss durability.
Organization and undo remain Windows-only.

## Source map

| Source | What to show |
| --- | --- |
| `src/cli_dispatcher.cpp:109–117, 242–249` | `runCommand` routes undo and planned organization moves. |
| `src/organization.cpp:92–134` | `inspectJournalArea` separates the active log from numbered history and rejects unexpected entries. |
| `src/organization.cpp:145–205` | `JournalFile::open`, `append` and `renameWithoutOverwrite` manage the exclusive journal handle. |
| `src/organization.cpp:260–392` | `parseJournal`, `verifyFailedMoves`, `verifyRestored` and `restoreMoves` validate records and implement the reverse-order loop. |
| `src/organization.cpp:394–462` | `cleanCreatedFolders`, `archiveJournal` and `startJournal` manage session boundaries. |
| `src/organization.cpp:466–629` | `organizeFiles` and `undoOrganization` coordinate the operations. |
| `src/protected_paths.cpp:42–122` and `src/scanner.cpp:135–292` | `isProtectedName`, `isProtectedLocation` and `FileScanner::scan` prevent ordinary scans through protected locations. |
| `src/quarantine.cpp:68, 216–229` and `src/index_management.cpp:210–234` | `validRelative`, `rootPath`, `ordinaryParent` and `writeSavedIndex` apply the shared path checks. |

`CreateFileW` reserves and locks the active log. `MoveFileExW` moves a file
without replacing another file. `SetFileInformationByHandle` renames the
specific open journal with replacement disabled. `GetFinalPathNameByHandleW`
resolves Windows path aliases. The operating system enforces these path and
permission operations. The project implements journal parsing, ordering and
recovery decisions. [Windows handle-based rename](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-setfileinformationbyhandle) · [Rename options](https://learn.microsoft.com/en-us/windows/win32/api/winbase/ns-winbase-file_rename_info) · [Resolved paths](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-getfinalpathnamebyhandlew)

## Windows verification

The full `scripts/test.ps1` run with MSYS2 GCC 16.1.0 passed in a disposable
checkout. The effective totals were **114 passed, 0 failed, 9 skipped**.
The scanner reported 24 passes and 6 skips, the file index 17 passes,
the storage analyzer 10, the menu 15, CLI dispatch 32 passes and 1 skip,
duplicate detection 7 passes and 1 skip, and quarantine 9 passes and 1 skip.
The duplicate runner prints its unavailable link as both skipped and passed,
so it is counted once as skipped. The other skips were unavailable link
fixtures, the POSIX FIFO fixture, and a directory access-denial fixture.

A Windows ACL fixture prevented archival after a successful restore. It
confirmed that organization remained blocked and that undo could archive on
retry without replaying the file move. The short-name alias test passed.
The real executable refused a junction in place of the undo directory and
refused a scan rooted beneath an alias to protected data.

## Supervisor demonstration

From the repository root, run the build script. Use the temporary fixture
below for two organization and undo cycles.

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\scripts\build.ps1
$demo = New-Item -ItemType Directory -Path (Join-Path $env:TEMP ("FolderFlow-46C-" + [guid]::NewGuid()))
$folder = New-Item -ItemType Directory -Path (Join-Path $demo.FullName 'files')
$rules = Join-Path $demo.FullName 'rules.txt'
Set-Content -LiteralPath $rules -Value '.txt=Documents' -Encoding ASCII
foreach ($name in 'a', 'b', 'c') {
    Set-Content -LiteralPath (Join-Path $folder.FullName "$name.txt") -Value $name -Encoding ASCII
}
for ($cycle = 1; $cycle -le 2; ++$cycle) {
    .\build\folderflow.exe --organize $folder.FullName $rules
    if ($LASTEXITCODE -ne 0) { throw "Organization failed in cycle $cycle" }
    .\build\folderflow.exe --undo $folder.FullName
    if ($LASTEXITCODE -ne 0) { throw "Undo failed in cycle $cycle" }
}
Get-ChildItem -Force -LiteralPath (Join-Path $folder.FullName '.folderflow-undo')
.\build\folderflow.exe --undo $folder.FullName
```

Both cycles restored c, b and a in that order. The two archives were
`moves-1.log` and `moves-2.log`. The last undo reported no active journal.

## Ten likely supervisor questions

1. **What is a journal?** A record of move intent, results and restoration.
2. **Why did the second organization fail before?** The old code expected to create the undo directory, which the first undo left behind.
3. **What is active now?** Only `moves.log` represents the current session. The numbered files are completed history.
4. **Why record `PENDING` first?** A later run can see that a move was attempted even if its result was never recorded.
5. **How does a vector behave like a stack?** `push_back()` adds an item at the end, `back()` reads it, and `pop_back()` removes it.
6. **When is an item popped during undo?** After restoration succeeds and the `UNDONE` record has been written.
7. **What happens if the original already exists?** The move is refused, the existing file stays in place, and the journal remains active.
8. **Why use a Windows rename API for history?** It renames the open journal without replacing an occupied archive name.
9. **Does `CLEANUP` prove a folder was deleted?** It records that cleanup started. A nonempty folder or an interruption can leave it behind.
10. **What happens if power fails between a move and the record?** The result may be ambiguous. The program keeps the journal for inspection.
