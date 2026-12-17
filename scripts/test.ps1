param([string]$Compiler = "g++")
$ErrorActionPreference = "Stop"
$projectRoot = Split-Path -Parent $PSScriptRoot
& (Join-Path $PSScriptRoot "build.ps1") -Compiler $Compiler
$executable = Join-Path (Join-Path $projectRoot "build") "scanner_tests.exe"
$sources = @(
    (Join-Path $projectRoot "tests/scanner_tests.cpp"),
    (Join-Path $projectRoot "src/scanner.cpp"),
    (Join-Path $projectRoot "src/protected_paths.cpp"),
    (Join-Path $projectRoot "src/application.cpp"),
    (Join-Path $projectRoot "src/file_index.cpp"),
    (Join-Path $projectRoot "src/storage_analyzer.cpp")
)
& $Compiler -std=c++17 -Wall -Wextra -Wpedantic @sources -o $executable
if ($LASTEXITCODE -ne 0) { throw "Test build failed. An old test executable was not run." }
& $executable
if ($LASTEXITCODE -ne 0) { throw "Scanner tests failed. Read FAIL lines above." }

$indexExecutable = Join-Path (Join-Path $projectRoot "build") "file_index_tests.exe"
& $Compiler -std=c++17 -Wall -Wextra -Wpedantic (Join-Path $projectRoot "tests/file_index_tests.cpp") (Join-Path $projectRoot "src/file_index.cpp") -o $indexExecutable
if ($LASTEXITCODE -ne 0) { throw "Index test build failed." }
& $indexExecutable
if ($LASTEXITCODE -ne 0) { throw "Index tests failed." }

$storageExecutable = Join-Path (Join-Path $projectRoot "build") "storage_analyzer_tests.exe"
$storageSources = @(
    (Join-Path $projectRoot "tests/storage_analyzer_tests.cpp"),
    (Join-Path $projectRoot "src/storage_analyzer.cpp")
)
& $Compiler -std=c++17 -Wall -Wextra -Wpedantic @storageSources -o $storageExecutable
if ($LASTEXITCODE -ne 0) { throw "Storage analyzer test build failed." }
& $storageExecutable
if ($LASTEXITCODE -ne 0) { throw "Storage analyzer tests failed." }

$menuExecutable = Join-Path (Join-Path $projectRoot "build") "menu_tests.exe"
$menuSources = @(
    (Join-Path $projectRoot "tests/menu_tests.cpp"),
    (Join-Path $projectRoot "src/menu.cpp")
)
& $Compiler -std=c++17 -Wall -Wextra -Wpedantic @menuSources -o $menuExecutable
if ($LASTEXITCODE -ne 0) { throw "Menu test build failed." }
Push-Location $projectRoot
try {
    & $menuExecutable
    if ($LASTEXITCODE -ne 0) { throw "Menu tests failed." }
} finally {
    Pop-Location
}

$cliExecutable = Join-Path (Join-Path $projectRoot "build") "cli_dispatcher_tests.exe"
$cliSources = @("tests/cli_dispatcher_tests.cpp", "src/cli_dispatcher.cpp", "src/menu.cpp",
                "src/application.cpp", "src/scanner.cpp", "src/file_index.cpp", "src/index_management.cpp",
                "src/rule_config.cpp", "src/organization.cpp", "src/storage_analyzer.cpp",
                "src/duplicate_detector.cpp", "src/quarantine.cpp", "src/protected_paths.cpp",
                "src/version_store.cpp", "src/snapshot_manifest.cpp") | ForEach-Object {
    Join-Path $projectRoot $_
}
& $Compiler -std=c++17 -Wall -Wextra -Wpedantic -DFOLDERFLOW_VERSION_TESTING @cliSources -o $cliExecutable
if ($LASTEXITCODE -ne 0) { throw "CLI dispatcher test build failed." }
& $cliExecutable
if ($LASTEXITCODE -ne 0) { throw "CLI dispatcher tests failed." }

$duplicateExecutable = Join-Path (Join-Path $projectRoot "build") "duplicate_detector_tests.exe"
$duplicateSources = @("tests/duplicate_detector_tests.cpp", "src/duplicate_detector.cpp",
                      "src/scanner.cpp", "src/protected_paths.cpp") | ForEach-Object { Join-Path $projectRoot $_ }
& $Compiler -std=c++17 -Wall -Wextra -Wpedantic @duplicateSources -o $duplicateExecutable
if ($LASTEXITCODE -ne 0) { throw "Duplicate detector test build failed." }
& $duplicateExecutable
if ($LASTEXITCODE -ne 0) { throw "Duplicate detector tests failed." }

$quarantineExecutable = Join-Path (Join-Path $projectRoot "build") "quarantine_tests.exe"
$quarantineSources = @("tests/quarantine_tests.cpp", "src/quarantine.cpp",
                       "src/scanner.cpp", "src/protected_paths.cpp") | ForEach-Object { Join-Path $projectRoot $_ }
& $Compiler -std=c++17 -Wall -Wextra -Wpedantic @quarantineSources -o $quarantineExecutable
if ($LASTEXITCODE -ne 0) { throw "Quarantine test build failed." }
& $quarantineExecutable
if ($LASTEXITCODE -ne 0) { throw "Quarantine tests failed." }

powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $projectRoot "tests/version_metadata_tests.ps1") `
    -Executable (Join-Path $projectRoot "build/folderflow.exe")
if ($LASTEXITCODE -ne 0) { throw "Version metadata integration tests failed." }
