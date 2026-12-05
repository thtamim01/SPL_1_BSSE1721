# Phase 4.6A — Core algorithm reconstruction

The scanner previously obtained file lengths with `std::filesystem::file_size`
and passed its collected records to `std::sort`. Phase 4.6A makes both algorithms
visible so they can be explained and demonstrated during the SPL evaluation.

## Measure a file by reading it

`measureFileSizeByReading` in `src/scanner.cpp` receives a path already selected
as a regular file by `FileScanner::scan` and an output `std::error_code`.
It opens a binary input stream and reads into a fixed 64 KiB buffer. After each
read, `gcount()` reports how many bytes the stream actually delivered. The loop
checks for read failure and overflow before adding those bytes to the total.
The final short block contributes its actual length. An exact multiple of the
buffer reaches EOF on the next read, which contributes zero bytes.

Normal EOF returns the complete count. An empty file therefore returns zero
with a clear error code. An open or read failure sets `io_error`, and overflow
sets `value_too_large`. The scanner uses the error code to leave the size unknown,
report an issue and exclude that file from the measured total. The stream closes
when the function returns. The constructor still accepts an injected reader for
tests.

Reading takes **O(B)** time for B bytes and **O(1)** auxiliary memory relative
to file size. Metadata queries are normally faster. This change demonstrates
byte counting and can make scans slower, especially when a later feature reads
the same content again. A scan measures the bytes observed during its read.
Concurrent writes can change that view. Duplicate detection and quarantine
continue to use metadata size queries for their own file-change and payload
checks.

## Sort scan records by merging

`mergeSortEntries` receives an interval of records and stops on intervals of
length zero or one. It splits the interval at the midpoint, sorts each half,
then calls `mergeEntries`. The merge compares the front records by
`relativePath.generic_u8string()`, takes the earlier one and advances that
side. Equal keys take the left record first. The merge drains the remaining
half and moves the complete records back into their original interval.

`FileScanner::scan` allocates one reusable merge vector. It uses the same
case-sensitive UTF-8 path ordering as the previous comparator, and moves the
whole `FileMetadata` record so its kind, extension, size and modification time
stay with its path. Sorting makes **O(n log n)** key comparisons plus the cost
of converting and comparing path strings. It uses **O(n)** auxiliary record
storage and **O(log n)** recursion depth.

## Changes and verification

| File | Change |
| --- | --- |
| `src/scanner.cpp` | Buffered size measurement and explicit merge sort. |
| `tests/scanner_tests.cpp` | Default-reader, boundary, unreadable-file and metadata-order regressions. |
| `AGENTS.md` | Academic implementation policy. |
| `learnings/phase4-4.6a-core-algorithm-reconstruction.md` | Algorithms, test evidence and demonstration. |

Windows, MSYS2 GCC 16.1.0. `scripts/test.ps1` built the application and ran all
seven suites in a disposable copy. The baseline had 83 passed, 0 failed and 8
skipped. Phase 4.6A had **88 passed, 0 failed and 8 skipped**, including all five
new scanner cases. The skip count includes a duplicate symlink case that the
existing runner also prints as a pass. The other skips were unavailable link,
POSIX FIFO and real directory-permission fixtures.

The rebuilt executable reported the same scan, storage and duplicate output as
the baseline on the fixture below. Index save, load and comparison also succeeded.
A separate Windows byte-range lock on the last byte of a disposable 65,537-byte
file produced an unknown size, zero measured bytes and scan exit status 2.

## Supervisor demonstration in PowerShell

Run from the repository root:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\scripts\build.ps1
$demo = New-Item -ItemType Directory -Path (Join-Path $env:TEMP ("FolderFlow-46A-" + [guid]::NewGuid()))
$files = New-Item -ItemType Directory -Path (Join-Path $demo.FullName 'files')
$nested = New-Item -ItemType Directory -Path (Join-Path $files.FullName 'nested')
[IO.File]::WriteAllBytes((Join-Path $files.FullName 'z-exact.bin'), [byte[]]::new(65536))
[IO.File]::WriteAllBytes((Join-Path $nested.FullName 'a-over.bin'), [byte[]]::new(65537))
[IO.File]::WriteAllBytes((Join-Path $files.FullName 'a-copy.bin'), [byte[]]::new(65536))
[IO.File]::WriteAllBytes((Join-Path $files.FullName 'empty.bin'), [byte[]]::new(0))
$indexPath = Join-Path $demo.FullName 'scan.index'
.\build\folderflow.exe --scan $files.FullName
.\build\folderflow.exe --save-index $files.FullName $indexPath
.\build\folderflow.exe --load-index $indexPath
.\build\folderflow.exe --check-index $files.FullName $indexPath
.\build\folderflow.exe --analyze-storage $files.FullName 3
.\build\folderflow.exe --find-duplicates $files.FullName
```

Explain why the scan lists `a-copy.bin`, `empty.bin`, `nested`,
`nested/a-over.bin`, and `z-exact.bin` in that order. Show the total of
196,609 bytes, the index with four files, and one duplicate group containing
the two 65,536-byte files. In the source, trace the EOF check for both block
boundaries and trace one merge of the two sorted halves.
