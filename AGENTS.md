# FolderFlow Guardian development instructions

## Project and workflow

FolderFlow Guardian is an academic Software Project Lab (SPL-1) project at
IIT, University of Dhaka. It is a C++17 command-line application for file
organization, storage analysis, indexing, duplicate detection, and recovery.
Windows with PowerShell and MSYS2 GCC/G++ is the primary development setup.

- Before editing, check `git status` and relevant diffs. Read `README.md`, the
  affected source and tests, and the relevant phase notes and Git history.
  Check project requirements in `docs/DEVELOPMENT_ROADMAP.md`. Use source and
  tests to establish current behavior when older documentation describes a
  different checkpoint.
- Preserve existing features and user edits, including local changes in
  `config/extension-rules.txt`. Keep changes scoped to the task. Implement the
  requested feature through its normal entry points, including necessary tests
  and documentation.
- Follow the surrounding C++ conventions. Use the `folderflow` namespace,
  `.hpp`/`.cpp` module pairs, four-space indentation, and descriptive names.
  Prefer simple, readable, maintainable code and existing standard-library
  facilities such as `std::filesystem`. Avoid unnecessary third-party libraries
  and frameworks.

## Academic implementation

- Implement academically significant algorithms explicitly when a high-level
  call would hide the steps the student needs to explain. Use standard
  containers, basic file I/O, path utilities and necessary operating-system
  interfaces. Justify library calls that perform a core operation.
- Keep algorithm steps in small, readable functions with descriptive names.
  Explain the inputs, outputs, invariants, complexity and failure behavior.
  Prefer a feature the student can demonstrate and defend over broader scope.
- Before implementing a substantial feature, explain the proposed data flow,
  algorithm and safety boundaries in plain language. Resolve key requirements
  and favor understanding and verification over rushing to implementation.

## Architecture and compatibility

- Keep `src/main.cpp` thin. `runCli` in `src/cli_dispatcher.cpp` routes both
  direct commands and commands from `src/menu.cpp` to shared handlers. Keep
  stream injection for tests and keep console I/O out of `FileScanner`.
- Reuse `FileMetadata` and `ScanResult` for scan consumers. Keep scan and storage
  output deterministic, preserve unknown metadata, and report partial results.
  Keep `.git`, `.folderflow-quarantine` and `.folderflow-undo` excluded, and
  retain symlink and Windows reparse-point checks. Preserve CLI arguments,
  exit codes, and compatibility with existing saved indexes and recovery
  records unless the task changes them.
- Keep extension rules in `.extension=Folder` form with one destination folder
  name. Preserve read-only previews and duplicate reports. Confirm duplicate
  content byte-for-byte after size and hash filtering. Preserve path validation,
  confirmation, no-overwrite moves, and recovery records in file-moving flows.

## Build, test, and explain

- From the repository root, use `.\scripts\build.ps1` for a build alone and
  `.\scripts\test.ps1` after implementation. The test script builds the app and
  runs the C++ test suites with the repository's C++17 and warning flags. If
  PowerShell blocks the script, use the process-scoped command below.

  ```powershell
  powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\test.ps1
  ```

- Extend the relevant suite in `tests/` and cover affected CLI and menu paths.
  Use uniquely created disposable fixtures for filesystem tests and demos.
  Independently investigate and fix errors introduced by the change, then rerun
  the checks. Report fresh `PASS`, `FAIL`, and `SKIP` results separately, identify
  the platform, and call out checks you could not run. Never fabricate results
  or progress. Before committing implementation changes, run the applicable
  tests and review the evidence.
- Update usage or test instructions where behavior changes. For the viva,
  explain important algorithms, data structures, design decisions, failure
  handling, complexity where useful, and how to demonstrate the change. Follow
  the existing examples in `learnings/` and `docs/viva-notes.md`.

## Git and task reports

- Use meaningful, professional commit subjects. Follow the existing
  `type(phaseN.N): summary` pattern when a phase applies. Review staged diffs
  and exclude unrelated user edits, credentials, secrets, and unnecessary
  generated files.
- Commit or push only with explicit authorization for that action. When the
  user authorizes both, perform both directly and verify the destination branch
  points to the expected commit using `git ls-remote`. Record main integration
  only when verified on main. Never force-push, reset, delete branches, or
  perform other destructive operations without explicit permission.
- After every task, report changed files, implemented features or other work
  completed, actual test results, known limitations, and Git status. Include the
  current branch and any commit or remote result that applies.
