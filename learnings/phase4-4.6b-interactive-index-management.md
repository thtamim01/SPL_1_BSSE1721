# Phase 4.6B — Interactive index management and custom searching

The menu could search only an index previously created at the command line.
Filename matching delegated the substring step to the standard library.
Comparison reported changed and missing paths, and save could truncate an
existing destination.

## Commands and menu

| Menu | CLI | Result |
| --- | --- | --- |
| 3 | `--find-name <index-file> <name-part>` | Print matching basenames as relative paths and a match count. |
| 11 | `--save-index <folder> <index-file>` | Create an index at a new path and print its location and file count. |
| 12 | `--refresh-index <folder> <index-file>` | Show the source and existing index, ask for uppercase `YES`, and replace the index after validation. |
| 13 | `--check-index <folder> <index-file>` | Print changed, missing, and added paths plus counts for all four categories. |
| 14 | `--find-extension <index-file> <extension>` | Print paths from the extension index and a match count. |

The CLI and menu share the same operations. `--load-index` and `--index-summary`
still read existing V1 indexes.

## Search and comparison

`containsSubstring` rejects an empty or overlong query. It tries each possible
starting position in the filename and compares query bytes one by one. A
mismatch advances the starting position by one, which also handles overlaps.
For example, `aaab` matches `aaaab.txt` at position one after failing at
position zero. Matching is case-sensitive and follows the original UTF-8
byte-sequence behavior. `FileIndex::findByName` examines the basename of each
record in ordered path-map order.

For a name of length n and query of length m, matching costs up to
**O((n - m + 1) × m)** comparisons for 1 ≤ m ≤ n, or **O(nm)**, with **O(1)**
auxiliary space. A complete search adds those costs across all filenames,
including basename conversion and space for the returned matches.

Extension search uses the existing extension-to-path-key map and the primary
path map. It accepts `txt`, `.txt`, and ASCII case variants. If E is the number
of extension buckets and F the number of indexed files, an extension query
costs **O(log(E + 1) + k log(F + 1))** map comparisons for k matches, plus
normalization and output.

Comparison builds a current path map from a complete scan. It visits saved
records first and classifies them as missing, changed, or unchanged. It then
visits current records to report added paths. With S saved and F current
entries, the comparison uses **O(S log(F + 1) + F log(S + 1) + S + F)** map
and iteration work after building both maps. Within each pass the order is
deterministic. Differences are a successful comparison and return status `0`.
An incomplete scan exits with status `2` before printing any changes. Links,
reparse points and excluded directories remain outside the scan. If a saved
regular path becomes excluded, it can appear as missing from the indexable set.

## Safe creation and refresh

Create and refresh validate the source, index filename, and existing parent.
The parent must be outside the source, even when the path contains normalized
components or uses a Windows case alias. Linked components and Windows reparse
points are refused. Windows write paths must resolve to local volumes.

Both operations scan through `FileScanner` and serialize through `FileIndex`.
The V1 header and record layout are unchanged. The writer opens a uniquely
named sibling temporary file exclusively, writes the records, checks close,
and reloads the result to validate it. A new index is published with a Windows
move that refuses an occupied destination. Refresh revalidates the old index
and its size and modification time, then requests replacement in a single
same-volume move. An incomplete scan exits with status `2` before any write.
Other rejected destinations or failed publication return status `1`. A
cancelled confirmation or failed confirmation read returns `0` and leaves the
index in place.

Direct `--save-index` now refuses all existing destinations and requires the
same outside-source location as the menu. Use `--refresh-index` for deliberate
replacement. The program does not pre-delete the original, and cleanup is
limited to the temporary file it created. V1 stores no source-root identity.
Supply the intended folder when refreshing or comparing. A same-size content
edit with a preserved timestamp may still appear unchanged. Path validation
and the final metadata recheck do not lock out simultaneous external writes or
guarantee power-loss durability.

Windows references for [exclusive binary open](https://learn.microsoft.com/en-us/cpp/c-runtime-library/reference/fopen-wfopen?view=msvc-170),
[resolved volume paths](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-getfinalpathnamebyhandlew),
and [same-volume file replacement](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-movefileexw).

## Windows test evidence

`scripts/test.ps1` ran all seven suites with MSYS2 GCC 16.1.0 in a disposable
checkout. The effective totals were **100 passed, 0 failed, and 8 skipped**.
The baseline had 88 effective passes. The duplicate runner prints one
unavailable symlink case as both skipped and passed. It is counted only as
skipped here. The other skips were unavailable link, POSIX FIFO, and real
directory-permission fixtures.

The tests cover successful and cancelled refresh, failed confirmation reads,
occupied destinations, invalid V1 input, and normalized and case-aliased source
containment. A locked source file made the scan incomplete without reporting
comparison changes. A separate Windows handle prevented the final replacement.
Injected serialization and validation failures exercised the two other abort
paths in a disposable build. All four failure cases left the old index bytes
intact and no sibling temporary file.
The rebuilt executable also refused writes through junctions. Phase 4.6A and
4.6B executables each loaded an index written by the other.

## Supervisor demonstration

From the repository root after building with `.\scripts\build.ps1`, use only
the files created here.

```powershell
$demo = New-Item -ItemType Directory -Path (Join-Path $env:TEMP ("FolderFlow-46B-" + [guid]::NewGuid()))
$source = New-Item -ItemType Directory -Path (Join-Path $demo.FullName "files")
$index = Join-Path $demo.FullName "saved.index"
$report = Join-Path $source.FullName "Report.txt"
$notes = Join-Path $source.FullName "Notes.TXT"
Set-Content -LiteralPath $report -Value "report"
Set-Content -LiteralPath $notes -Value "notes"

@('11', $source.FullName, $index, '14', $index, '.TXT', '0') | .\build\folderflow.exe
.\build\folderflow.exe --find-name $index "port"
Set-Content -LiteralPath $report -Value "a longer report"
Set-Content -LiteralPath (Join-Path $source.FullName "New.txt") -Value "new"
.\build\folderflow.exe --check-index $source.FullName $index
@('12', $source.FullName, $index, 'YES', '13', $source.FullName, $index, '0') | .\build\folderflow.exe
```

The first menu session prints two extension matches. Filename search prints
one match. Comparison reports one changed, one added, and one unchanged file.
After refresh it reports three unchanged files.
