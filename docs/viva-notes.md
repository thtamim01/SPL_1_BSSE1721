# FolderFlow Guardian viva notes

These answers describe the Phase 4.6C application at `49c35fb`. Phase 4.7A
reviewed the source and existing evidence without rerunning the application.

## Explain what the application does

FolderFlow Guardian is a C++17 console application for a selected folder. It
scans and reports storage usage, saves and searches file metadata, previews
and applies extension rules, and helps recover moved files. It can also
report identical whole files. Windows is the primary verified platform.
Actual organization and undo are Windows-only.

## Walk through the implementation

| Question | Answer |
| --- | --- |
| How does a user reach the code? | `main` passes arguments and streams to `runCli`. Direct commands go to `runCommand`. The menu gathers input and calls the same dispatcher. |
| How is a folder scanned? | A vector holds pending directories. The scanner pops one at a time, records its entries and pushes child directories. This is depth-first traversal. An injectable reader lets tests reproduce a size error. |
| How do byte sizing and sorting work? | The default reader adds the bytes returned by each 64 KiB read, including the short final block. One scratch vector supports stable merge sort by relative path. The sort takes O(N log N) path comparisons for N records. Reading the file contents has its own cost. |
| Why keep unknown sizes separately? | A zero-byte file has a known length. A failed measurement is unknown. Partial reports keep good measurements and flag missing data. |
| Why use a heap for storage rankings? | A bounded heap keeps the weakest retained item at its root. When a better item arrives, the code replaces the root and sifts down in O(log k) for a ranking of size k. Folder sizes include measured descendants. |
| What is stored in an index? | A path-keyed map owns regular-file metadata. An extension map groups relative path keys. A V1 index serializes relative paths, extensions, optional sizes and modification clock ticks. Filename search tries every possible starting position with byte comparisons. |
| What does index comparison prove? | It compares saved paths, sizes and modification times with a live scan and stops when the scan reports issues. A same-size edit with unchanged time can escape detection. |
| When does organization change files? | Rule checking, evaluation and preview are read-only. Windows organization applies eligible single-source proposals without overwriting. The menu asks for confirmation. Direct `--organize` executes the operation. |
| How is undo repeatable? | The active `moves.log` stores intent and outcomes. Undo restores the last outstanding move first, writes `UNDONE`, then pops it from the vector. It can archive a completed log under a free numbered name. An ambiguous or conflicting move leaves the active journal for inspection. |
| How are duplicates confirmed? | Size buckets filter candidates. A buffered FNV-1a fingerprint narrows each bucket. Explicit byte comparisons distinguish equal content from hash collisions. The report estimates reclaimable logical bytes and moves no files. |
| What does quarantine preserve? | One chosen file moves to an ID-specific directory with its original relative path, logical size and status. Restoration requires a valid record, payload and original parent. An occupied destination blocks the move. |
| What does recovery guarantee? | The code checks paths and refuses overwrites. V1 undo records do not prove file identity, and quarantine size checks do not prove content integrity. Interrupted operations can require manual inspection. |

Whole-file detection, the metadata index and the two recovery journals serve
different purposes. Version history, reusable fixed-size chunks, reconstruction
from chunks, and folder snapshot creation, comparison and restoration are
pending milestones.

## A short demonstration

1. Build from the repository root and generate a disposable folder. Scan it and
   show the counts and logical sizes, then explain the exclusions and one
   injected failure case. [Scanner demo](../README.md#disposable-demonstration)
2. Create a saved index outside the folder, search it, add a file, compare, and
   refresh with `YES`. [Saved-index demo](../README.md#saved-index-demo)
3. Preview extension rules on a disposable folder. On Windows, organize and undo
   twice and show the archived journals. [Undo demo](../learnings/phase4-4.6c-repeatable-organization-and-undo.md#supervisor-demonstration)
4. Report a verified duplicate pair and recover one explicitly quarantined
   file by ID. [Duplicate demo](../learnings/phase4-4.4-duplicate-detection.md#windows-powershell-verification) · [Quarantine demo](../learnings/phase4-4.5a-safe-quarantine.md#try-it-in-windows-powershell)

## State the evidence

The latest recorded Windows suite had **114 effective passes, 0 failures,
and 9 skips**. Unavailable link fixtures, a POSIX FIFO fixture and a Windows
directory-denial fixture account for the skips. A separate disposable
executable exercise verified two organization and undo cycles. Read earlier
Linux results in their own checkpoint context. [Windows evidence](../learnings/phase4-4.6c-repeatable-organization-and-undo.md#windows-verification) · [Requirements traceability](REQUIREMENTS_TRACEABILITY.md)

A local commit records a change, a push publishes its branch, and a merge
integrates it into a target branch. Phase 4.6C was published on its development
branch. These are separate checkpoints. [Progress log](PROGRESS_LOG.md)
