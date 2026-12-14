param([Parameter(Mandatory = $true)][string]$Executable)

$ErrorActionPreference = 'Stop'
$versionExe = (Resolve-Path -LiteralPath $Executable).Path
$firstId = '0000000000000001'
$secondId = '0000000000000002'
$metadataLabel = 'METADATA_ONLY (metadata only, no stored bytes, non-restorable)'
$fixtureTime = [DateTime]::FromFileTimeUtc(134417772000000000)
$fixtureParent = (Resolve-Path -LiteralPath ([IO.Path]::GetTempPath())).Path
$suiteFolder = (New-Item -ItemType Directory -Path (Join-Path $fixtureParent ('FolderFlow-version-tests-' + [guid]::NewGuid().ToString('N')))).FullName
$script:versionPasses = 0
$script:versionFailures = 0
$script:versionSkips = 0

function Assert-Version([bool]$Condition, [string]$Message) {
    if (!$Condition) { throw $Message }
}

function Invoke-Version([string[]]$Arguments, [string]$Answer = '') {
    $ErrorActionPreference = 'Continue'
    if ($Answer) {
        $lines = @($Answer | & $versionExe @Arguments 2>&1)
    } else {
        $lines = @(& $versionExe @Arguments 2>&1)
    }
    $status = $LASTEXITCODE
    [pscustomobject]@{ Status = $status; Output = (($lines | ForEach-Object { $_.ToString() }) -join "`n") }
}

function New-VersionFixture {
    (New-Item -ItemType Directory -Path (Join-Path $suiteFolder ([guid]::NewGuid().ToString('N')))).FullName
}

function Write-VersionInput([string]$Path, [string]$Bytes) {
    [IO.File]::WriteAllText($Path, $Bytes, [Text.Encoding]::ASCII)
    [IO.File]::SetLastWriteTimeUtc($Path, $fixtureTime)
}

function Test-VersionCase([string]$Name, [scriptblock]$Body) {
    try {
        & $Body
        $script:versionPasses++
        Write-Output "PASS $Name"
    } catch [System.NotSupportedException] {
        $script:versionSkips++
        Write-Output "SKIP ${Name}: $($_.Exception.Message)"
    } catch {
        $script:versionFailures++
        Write-Output "FAIL ${Name}: $($_.Exception.Message)"
    }
}

function New-SavedFixture {
    $root = New-VersionFixture
    Write-VersionInput (Join-Path $root 'report.txt') 'abc'
    $save = Invoke-Version @('--version-save', $root, 'report.txt', '--new', '--metadata-only')
    Assert-Version ($save.Status -eq 0) "Fixture save failed. $($save.Output)"
    $root
}

try {
    foreach ($length in @(0, 3, 1MB, (1MB + 3), 3MB)) {
        Test-VersionCase "chunked capture preserves $length binary bytes in order after restart" {
            $root = New-VersionFixture
            $data = [byte[]]::new($length)
            for ($offset = 0; $offset -lt $length; $offset += 1MB) {
                $data[$offset] = [byte](33 + ($offset / 1MB))
                $data[[Math]::Min($offset + 1MB, $length) - 1] = 255
            }
            $source = Join-Path $root 'binary.dat'
            [IO.File]::WriteAllBytes($source, $data)
            $save = Invoke-Version @('--version-save', $root, 'binary.dat', '--new')
            $show = Invoke-Version @('--version-show', $root, $firstId, $firstId)
            $count = [int][Math]::Ceiling($length / 1MB)
            Assert-Version ($save.Status -eq 0 -and $show.Status -eq 0 -and
                            $show.Output.Contains('Content: CHUNKED') -and
                            $show.Output.Contains("Chunks: $count") -and
                            $show.Output.Contains("Size: $length bytes")) ($save.Output + $show.Output)

            $store = Join-Path $root '.folderflow-versions'
            $record = [IO.File]::ReadAllLines((Join-Path $store "files/$firstId/$firstId.ffv"))
            $rows = @($record | Where-Object { $_ -clike 'CHUNK *' })
            $objects = @(Get-ChildItem -LiteralPath (Join-Path $store 'chunks') -File)
            Assert-Version ($rows.Count -eq $count -and $objects.Count -eq $count) 'Incorrect chunk count'
            for ($index = 0; $index -lt $count; ++$index) {
                $id = '{0:x16}' -f ($index + 1)
                $offset = $index * 1MB
                $expectedLength = [Math]::Min(1MB, $length - $offset)
                $parts = $rows[$index].Split(' ')
                $stored = [IO.File]::ReadAllBytes((Join-Path $store "chunks/$id.bin"))
                Assert-Version ($parts[1] -ceq $id -and [int]$parts[2] -eq $expectedLength -and
                                $stored.Length -eq $expectedLength -and
                                [Convert]::ToBase64String($stored) -ceq
                                [Convert]::ToBase64String($data, $offset, $expectedLength) -and
                                $show.Output.Contains("Chunk: $id $expectedLength $($parts[3])")) "Incorrect object or order for $id"
            }
            if ($length -eq 0) {
                Assert-Version ($record -ccontains 'FILE_FNV64 cbf29ce484222325') 'Wrong empty-stream fingerprint'
            }
            Assert-Version ([Convert]::ToBase64String([IO.File]::ReadAllBytes($source)) -ceq
                            [Convert]::ToBase64String($data)) 'Saving changed the source'
        }
    }

    Test-VersionCase 'content capture matches the approved manifest and preserves earlier metadata' {
        $root = New-VersionFixture
        $notes = (New-Item -ItemType Directory -Path (Join-Path $root 'notes')).FullName
        $source = Join-Path $notes 'outline.txt'
        Write-VersionInput $source (([string]::new([char]'A', 1MB)) + 'abc')
        $metadata = Invoke-Version @('--version-save', $root, 'notes/outline.txt', '--new', '--metadata-only')
        $history = Join-Path $root ".folderflow-versions/files/$firstId"
        Assert-Version ($metadata.Status -eq 0) $metadata.Output
        $old = [IO.File]::ReadAllText((Join-Path $history "$firstId.ffv"))
        $saved = Invoke-Version @('--version-save', $root, 'notes/outline.txt', '--file-id', $firstId)
        $list = Invoke-Version @('--version-list', $root)
        Assert-Version ($saved.Status -eq 0 -and $list.Status -eq 0 -and
                        $list.Output.Contains($metadataLabel) -and $list.Output.Contains('Content: CHUNKED')) $list.Output
        $expected = @('FOLDERFLOW_VERSION 1', "FILE $firstId", "VERSION $secondId", 'PATH "notes/outline.txt"',
                      'NAME "outline.txt"', 'SIZE 1048579', 'MTIME_FILETIME 134417772000000000', 'CONTENT CHUNKED',
                      'CHUNK_SIZE 1048576', 'CHUNKS 2', "CHUNK $firstId 1048576 4a843d0de7722325",
                      "CHUNK $secondId 3 e71fa2190541574b", 'FILE_FNV64 8a348b77bbb1574b', 'END',
                      'MANIFEST_FNV64 ab613300817c9b97', '') -join "`n"
        Assert-Version ([IO.File]::ReadAllText((Join-Path $history "$secondId.ffv")) -ceq $expected -and
                        [IO.File]::ReadAllText((Join-Path $history "$firstId.ffv")) -ceq $old) 'The manifest differs from the design or changed the metadata record'
        $third = Invoke-Version @('--version-save', $root, 'notes/outline.txt', '--file-id', $firstId)
        Assert-Version ($third.Status -eq 0 -and $third.Output.Contains('Chunk: 0000000000000003 ') -and
                        $third.Output.Contains('Chunk: 0000000000000004 ')) 'An identical capture reused a chunk ID'
    }

    Test-VersionCase 'existing orphan objects and incomplete staging files are retained without reusing IDs' {
        $root = New-SavedFixture
        $store = Join-Path $root '.folderflow-versions'
        $chunks = (New-Item -ItemType Directory -Path (Join-Path $store 'chunks')).FullName
        $orphan = Join-Path $chunks '0000000000000005.bin'
        $partial = Join-Path $store 'staging/stage-0123456789abcdef0123456789abcdef.tmp'
        Write-VersionInput $orphan 'occupied'
        Write-VersionInput $partial 'incomplete'
        $saved = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
        Assert-Version ($saved.Status -eq 0 -and $saved.Output.Contains('Chunk: 0000000000000006 ') -and
                        [IO.File]::ReadAllText($orphan) -ceq 'occupied' -and
                        [IO.File]::ReadAllText($partial) -ceq 'incomplete') $saved.Output
        $max = Join-Path $chunks 'ffffffffffffffff.bin'
        Write-VersionInput $max 'maximum'
        $failed = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
        Assert-Version ($failed.Status -eq 2 -and $failed.Output.Contains('range exhausted') -and
                        [IO.File]::ReadAllText($max) -ceq 'maximum' -and
                        @(Get-ChildItem -LiteralPath (Join-Path $store "files/$firstId") -File).Count -eq 2) $failed.Output
    }

    Test-VersionCase 'missing payload blocks saves while list still reports the captured manifest' {
        $root = New-SavedFixture
        $null = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
        $chunk = Join-Path $root ".folderflow-versions/chunks/$firstId.bin"
        [IO.File]::Delete($chunk)
        $listing = Invoke-Version @('--version-list', $root)
        $failed = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
        Assert-Version ($listing.Status -eq 0 -and $listing.Output.Contains('payload not checked') -and
                        $failed.Status -eq 2 -and $failed.Output.Contains('chunk objects are missing')) ($listing.Output + $failed.Output)
    }

    Test-VersionCase 'an exclusively held chunk blocks new saves without advancing history' {
        $root = New-SavedFixture
        $saved = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
        Assert-Version ($saved.Status -eq 0) $saved.Output
        $store = Join-Path $root '.folderflow-versions'
        $chunk = Join-Path $store "chunks/$firstId.bin"
        $history = Join-Path $store "files/$firstId"
        $record = Join-Path $history "$secondId.ffv"
        $before = [IO.File]::ReadAllText($record)
        $hold = [IO.File]::Open($chunk, 'Open', 'Read', 'None')
        try {
            $list = Invoke-Version @('--version-list', $root)
            $failed = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
            Assert-Version ($list.Status -eq 0 -and $failed.Status -eq 2 -and
                            $failed.Output.Contains('Invalid or unreadable chunk object') -and
                            @(Get-ChildItem -LiteralPath $history -File).Count -eq 2 -and
                            @(Get-ChildItem -LiteralPath (Join-Path $store 'chunks') -File).Count -eq 1) ($list.Output + $failed.Output)
        } finally {
            $hold.Dispose()
        }
        $retry = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
        Assert-Version ($retry.Status -eq 0 -and $retry.Output.Contains('Version: 0000000000000003') -and
                        $retry.Output.Contains("Chunk: $secondId ") -and
                        [IO.File]::ReadAllText($record) -ceq $before -and
                        [IO.File]::ReadAllText($chunk) -ceq 'abc') $retry.Output
    }

    Test-VersionCase 'valid manifest checksums cannot hide invalid chunk structure or conflicting references' {
        $root = New-VersionFixture
        Write-VersionInput (Join-Path $root 'report.txt') 'abc'
        $saved = Invoke-Version @('--version-save', $root, 'report.txt', '--new')
        Assert-Version ($saved.Status -eq 0) $saved.Output
        $store = Join-Path $root '.folderflow-versions'
        $history = Join-Path $store "files/$firstId"
        $old = Join-Path $history "$firstId.ffv"
        $new = Join-Path $history "$secondId.ffv"
        $before = [IO.File]::ReadAllText($old)
        $row = "CHUNK $firstId 3 e71fa2190541574b"
        $valid = @('FOLDERFLOW_VERSION 1', "FILE $firstId", "VERSION $secondId", 'PATH "report.txt"',
                   'NAME "report.txt"', 'SIZE 3', 'MTIME_FILETIME 134417772000000000', 'CONTENT CHUNKED',
                   'CHUNK_SIZE 1048576', 'CHUNKS 1', $row, 'FILE_FNV64 e71fa2190541574b', 'END',
                   'MANIFEST_FNV64 00ec5522f1f181ad', '') -join "`n"
        [IO.File]::WriteAllText($new, $valid, [Text.Encoding]::ASCII)
        $validList = Invoke-Version @('--version-list', $root)
        Assert-Version ($validList.Status -eq 0 -and $validList.Output.Contains("Version: $secondId")) $validList.Output
        # The checksum for each changed body was calculated independently.
        $cases = @{
            '1181d6db64718980' = $valid.Replace('CHUNK_SIZE 1048576', 'CHUNK_SIZE 1048575')
            'e5b6013ee4e38caa' = $valid.Replace('CHUNKS 1', 'CHUNKS 2')
            'b732c6d60ff2ca52' = $valid.Replace($row, "CHUNK $firstId 2 e71fa2190541574b")
            'a8b2924d971f4b29' = $valid.Replace($row, "CHUNK $firstId 3 0000000000000000")
            '317fa2c58ad4f344' = $valid.Replace("SIZE 3`n", "SIZE 0`n").Replace("CHUNKS 1`n$row`n", "CHUNKS 0`n")
            '10e6baebc3b658d6' = $valid.Replace("SIZE 3`n", "SIZE 1048579`n").Replace('CHUNKS 1', 'CHUNKS 2').Replace($row, "$row`nCHUNK ${secondId} 1048576 4a843d0de7722325")
        }
        foreach ($case in $cases.GetEnumerator()) {
            $record = $case.Value.Replace('00ec5522f1f181ad', $case.Key)
            [IO.File]::WriteAllText($new, $record, [Text.Encoding]::ASCII)
            $list = Invoke-Version @('--version-list', $root)
            $failed = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
            Assert-Version ($list.Status -eq 2 -and $failed.Status -eq 2 -and
                            $list.Output.Contains('Invalid, unreadable or unsupported version manifest') -and
                            [IO.File]::ReadAllText($new) -ceq $record -and
                            [IO.File]::ReadAllText($old) -ceq $before -and
                            @(Get-ChildItem -LiteralPath (Join-Path $store 'chunks') -File).Count -eq 1) "Unexpected handling of amended manifest $($case.Key). $($list.Output) $($failed.Output)"
        }
    }

    Test-VersionCase 'new history stores the exact V1 metadata manifest and no payload' {
        $root = New-VersionFixture
        $none = Invoke-Version @('--version-list', $root)
        $store = Join-Path $root '.folderflow-versions'
        Assert-Version ($none.Status -eq 0 -and $none.Output -match 'No version store' -and !(Test-Path -LiteralPath $store)) 'Listing created a store or failed for an unused root'
        $notes = (New-Item -ItemType Directory -Path (Join-Path $root 'notes')).FullName
        $source = Join-Path $notes 'report.txt'
        [IO.File]::WriteAllBytes($source, [byte[]]@(0, 255, 97))
        [IO.File]::SetLastWriteTimeUtc($source, $fixtureTime)
        $save = Invoke-Version @('--version-save', $root, 'notes\report.txt', '--new', '--metadata-only')
        Assert-Version ($save.Status -eq 0 -and $save.Output.Contains($metadataLabel)) $save.Output
        $expected = @('FOLDERFLOW_VERSION 1',"FILE $firstId","VERSION $firstId",'PATH "notes/report.txt"',
                      'NAME "report.txt"','SIZE 3','MTIME_FILETIME 134417772000000000',
                      'CONTENT METADATA_ONLY','END','MANIFEST_FNV64 f94284238342413b','') -join "`n"
        $manifest = Join-Path $store "files/$firstId/$firstId.ffv"
        Assert-Version ([IO.File]::ReadAllText($manifest) -ceq $expected) 'Manifest bytes differ from the V1 fixture'
        Assert-Version ([IO.File]::ReadAllText((Join-Path $store 'store.ffv')) -ceq "FOLDERFLOW_VERSION_STORE 1`n") 'Store header differs'
        Assert-Version (!(Test-Path -LiteralPath (Join-Path $store 'chunks')) -and
                        @(Get-ChildItem -LiteralPath $store -File -Recurse).Count -eq 3) 'Metadata save persisted unexpected objects'
    }

    Test-VersionCase 'multiple versions reload in independent CLI processes' {
        $root = New-SavedFixture
        $source = Join-Path $root 'report.txt'
        $manifest = Join-Path $root ".folderflow-versions/files/$firstId/$firstId.ffv"
        $before = [IO.File]::ReadAllText($manifest)
        [IO.File]::WriteAllBytes($source, [byte[]]::new(65539))
        $second = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId, '--metadata-only')
        $listing = Invoke-Version @('--version-list', $root, '--file-id', $firstId)
        $show = Invoke-Version @('--version-show', $root, $firstId, $secondId)
        Assert-Version ($second.Status -eq 0 -and $second.Output.Contains("Version: $secondId")) $second.Output
        Assert-Version ($listing.Status -eq 0 -and $listing.Output.IndexOf("Version: $firstId") -ge 0 -and
                        $listing.Output.IndexOf("Version: $firstId") -lt $listing.Output.IndexOf("Version: $secondId")) $listing.Output
        Assert-Version ($show.Status -eq 0 -and $show.Output.Contains('Size: 65539 bytes') -and
                        $show.Output.Contains($metadataLabel)) $show.Output
        Assert-Version ([IO.File]::ReadAllText($manifest) -ceq $before) 'Saving a new version changed the previous manifest'
    }

    Test-VersionCase 'rename is explicit and a reused path can start a separate history' {
        $root = New-SavedFixture
        Move-Item -LiteralPath (Join-Path $root 'report.txt') -Destination (Join-Path $root 'renamed.txt')
        $continued = Invoke-Version @('--version-save', $root, 'renamed.txt', '--file-id', $firstId)
        Assert-Version ($continued.Status -eq 0 -and $continued.Output.Contains('Path: renamed.txt') -and $continued.Output.Contains("Version: $secondId")) $continued.Output
        Write-VersionInput (Join-Path $root 'report.txt') 'new file'
        $ambiguous = Invoke-Version @('--version-save', $root, 'report.txt')
        Assert-Version ($ambiguous.Status -eq 1) 'Implicit history association was accepted'
        $new = Invoke-Version @('--version-save', $root, 'report.txt', '--new')
        Assert-Version ($new.Status -eq 0 -and $new.Output.Contains("File ID: $secondId") -and $new.Output.Contains("Version: $firstId")) $new.Output
        $historic = Invoke-Version @('--version-list', $root, '--path', 'REPORT.TXT')
        Assert-Version ($historic.Status -eq 0 -and $historic.Output.Contains("File ID: $firstId") -and
                        $historic.Output.Contains("File ID: $secondId") -and !$historic.Output.Contains('renamed.txt')) $historic.Output
    }

    Test-VersionCase 'an empty source is still metadata-only and non-restorable' {
        $root = New-VersionFixture
        Write-VersionInput (Join-Path $root 'empty.txt') ''
        $save = Invoke-Version @('--version-save', $root, 'empty.txt', '--new', '--metadata-only')
        $show = Invoke-Version @('--version-show', $root, $firstId, $firstId)
        Assert-Version ($save.Status -eq 0 -and $show.Status -eq 0 -and
                        $show.Output.Contains('Size: 0 bytes') -and $show.Output.Contains($metadataLabel)) $show.Output
    }

    Test-VersionCase 'invalid IDs and a nonexistent history are rejected without creating a store' {
        $root = New-VersionFixture
        Write-VersionInput (Join-Path $root 'report.txt') 'abc'
        foreach ($id in @('0', '0000000000000000', '000000000000000A', '000000000000000g', '10000000000000000')) {
            $bad = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $id)
            Assert-Version ($bad.Status -eq 1 -and $bad.Output -match 'lowercase hexadecimal') "Invalid ID accepted: $id"
        }
        $unknown = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
        Assert-Version ($unknown.Status -eq 1 -and !(Test-Path -LiteralPath (Join-Path $root '.folderflow-versions'))) $unknown.Output
    }

    Test-VersionCase 'a missing source cannot initialize a new store' {
        $root = New-VersionFixture
        $failedSave = Invoke-Version @('--version-save', $root, 'missing.txt', '--new')
        Assert-Version ($failedSave.Status -eq 1 -and
                        !(Test-Path -LiteralPath (Join-Path $root '.folderflow-versions'))) $failedSave.Output
    }

    Test-VersionCase 'an open writer blocks capture without initializing or advancing history' {
        $root = New-VersionFixture
        $source = Join-Path $root 'report.txt'
        $store = Join-Path $root '.folderflow-versions'
        Write-VersionInput $source 'abc'
        $writer = [IO.File]::Open($source, 'Open', 'Write', 'ReadWrite')
        try {
            $blocked = Invoke-Version @('--version-save', $root, 'report.txt', '--new')
            Assert-Version ($blocked.Status -eq 2 -and $blocked.Output -match 'stable metadata capture' -and
                            !(Test-Path -LiteralPath $store)) $blocked.Output
        } finally {
            $writer.Dispose()
        }
        $first = Invoke-Version @('--version-save', $root, 'report.txt', '--new')
        Assert-Version ($first.Status -eq 0 -and $first.Output.Contains("File ID: $firstId")) $first.Output
        $firstManifest = Join-Path $store "files/$firstId/$firstId.ffv"
        $prior = [IO.File]::ReadAllText($firstManifest)
        $writer = [IO.File]::Open($source, 'Open', 'Write', 'ReadWrite')
        try {
            $blocked = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
            Assert-Version ($blocked.Status -eq 2 -and
                            !(Test-Path -LiteralPath (Join-Path $store "files/$firstId/$secondId.ffv")) -and
                            [IO.File]::ReadAllText($firstManifest) -ceq $prior) $blocked.Output
        } finally {
            $writer.Dispose()
        }
        $retry = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
        Assert-Version ($retry.Status -eq 0 -and $retry.Output.Contains("Version: $secondId")) $retry.Output
    }

    Test-VersionCase 'malformed or checksum-damaged final manifests block writes' {
        $root = New-SavedFixture
        $history = Join-Path $root ".folderflow-versions/files/$firstId"
        $valid = Join-Path $history "$firstId.ffv"
        $original = [IO.File]::ReadAllText($valid)
        $malformed = Join-Path $history "$secondId.ffv"
        $badPath = @('FOLDERFLOW_VERSION 1',"FILE $firstId","VERSION $secondId",'PATH "../report.txt"',
                     'NAME "report.txt"','SIZE 3','MTIME_FILETIME 134417772000000000',
                     'CONTENT METADATA_ONLY','END','MANIFEST_FNV64 41a1e1fa5af9ddd1','') -join "`n"
        $validSecond = @('FOLDERFLOW_VERSION 1',"FILE $firstId","VERSION $secondId",'PATH "report.txt"',
                         'NAME "report.txt"','SIZE 3','MTIME_FILETIME 134417772000000000',
                         'CONTENT METADATA_ONLY','END','MANIFEST_FNV64 3c5810f8088c64b0','') -join "`n"
        $badChecksum = $validSecond.Replace('SIZE 3', 'SIZE 4')
        $cases = @("FOLDERFLOW_VERSION 1`n", $original, $badPath,
                   $original.Replace('FOLDERFLOW_VERSION 1', 'FOLDERFLOW_VERSION 2'),
                   $badChecksum, $validSecond.TrimEnd("`n"))
        foreach ($bytes in $cases) {
            [IO.File]::WriteAllText($malformed, $bytes, [Text.Encoding]::ASCII)
            $list = Invoke-Version @('--version-list', $root)
            $save = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
            Assert-Version ($list.Status -eq 2 -and $save.Status -eq 2 -and
                            $list.Output -match 'manifest' -and !$list.Output.Contains($metadataLabel)) $list.Output
            Assert-Version ([IO.File]::ReadAllText($valid) -ceq $original -and
                            [IO.File]::ReadAllText($malformed) -ceq $bytes) 'Failed save changed a committed record'
        }
    }

    Test-VersionCase 'file and version identifier allocation never wraps' {
        $root = New-SavedFixture
        $files = Join-Path $root '.folderflow-versions/files'
        $maxId = 'ffffffffffffffff'
        $null = New-Item -ItemType Directory -Path (Join-Path $files $maxId)
        $emptyHistory = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $maxId)
        Assert-Version ($emptyHistory.Status -eq 1) 'Empty reservation was treated as a committed history'
        $new = Invoke-Version @('--version-save', $root, 'report.txt', '--new')
        Assert-Version ($new.Status -eq 2 -and $new.Output -match 'exhausted') $new.Output
        $maxVersion = Join-Path $files "$firstId/$maxId.ffv"
        $bytes = @('FOLDERFLOW_VERSION 1',"FILE $firstId","VERSION $maxId",'PATH "report.txt"',
                   'NAME "report.txt"','SIZE 3','MTIME_FILETIME 134417772000000000',
                   'CONTENT METADATA_ONLY','END','MANIFEST_FNV64 d311b9eab5a6adba','') -join "`n"
        [IO.File]::WriteAllText($maxVersion, $bytes, [Text.Encoding]::ASCII)
        $next = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
        Assert-Version ($next.Status -eq 2 -and $next.Output -match 'exhausted' -and
                        [IO.File]::ReadAllText($maxVersion) -ceq $bytes) $next.Output
    }

    Test-VersionCase 'incomplete staging files stay outside committed history' {
        $root = New-SavedFixture
        $partial = Join-Path $root '.folderflow-versions/staging/stage-0123456789abcdef0123456789abcdef.tmp'
        Write-VersionInput $partial 'partial data'
        $list = Invoke-Version @('--version-list', $root)
        $missing = Invoke-Version @('--version-show', $root, $firstId, $secondId)
        Assert-Version ($list.Status -eq 0 -and !$list.Output.Contains("Version: $secondId") -and $missing.Status -eq 1) $list.Output
        $next = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
        Assert-Version ($next.Status -eq 0 -and $next.Output.Contains("Version: $secondId") -and
                        [IO.File]::ReadAllText($partial) -ceq 'partial data') $next.Output
    }

    Test-VersionCase 'version data is excluded by scan, duplicate, index, rules and quarantine commands' {
        $root = New-SavedFixture
        $saved = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
        Assert-Version ($saved.Status -eq 0) $saved.Output
        $chunk = ".folderflow-versions/chunks/$firstId.bin"
        $nested = (New-Item -ItemType Directory -Path (Join-Path $root 'nested')).FullName
        $nestedStore = (New-Item -ItemType Directory -Path (Join-Path $nested '.FOLDERFLOW-VERSIONS')).FullName
        Write-VersionInput (Join-Path $nestedStore 'copy.txt') 'abc'
        $scan = Invoke-Version @('--scan', $root)
        $storage = Invoke-Version @('--analyze-storage', $root)
        $duplicates = Invoke-Version @('--find-duplicates', $root)
        Assert-Version ($scan.Status -eq 0 -and $scan.Output -match 'Total Files: 1' -and
                        $storage.Status -eq 0 -and $storage.Output -match 'Measured storage: 3 bytes' -and
                        $duplicates.Status -eq 0 -and $duplicates.Output -match 'Confirmed groups: 0') ($scan.Output + $storage.Output + $duplicates.Output)
        $copy = Join-Path $nestedStore 'copy.txt'
        foreach ($argsToCheck in @(
            ,@('--scan', $nestedStore)
            ,@('--version-list', $nestedStore)
            ,@('--load-index', $copy)
            ,@('--check-rules', $copy)
            ,@('--quarantine', $root, 'nested/.FOLDERFLOW-VERSIONS/copy.txt')
            ,@('--version-save', $root, 'nested/.FOLDERFLOW-VERSIONS/copy.txt', '--new')
            ,@('--version-save', $root, $chunk, '--new')
            ,@('--quarantine', $root, $chunk)
        )) {
            $protected = Invoke-Version $argsToCheck 'YES'
            Assert-Version ($protected.Status -eq 1) "Protected data was accepted. $($protected.Output)"
        }
        $outside = New-VersionFixture
        $newIndex = Invoke-Version @('--save-index', $outside, (Join-Path $nestedStore 'test.index'))
        Assert-Version ($newIndex.Status -eq 1 -and [IO.File]::ReadAllText($copy) -ceq 'abc') $newIndex.Output
    }

    Test-VersionCase 'invalid paths and a linked ancestor are refused' {
        $root = New-SavedFixture
        foreach ($path in @('..\report.txt', 'missing//report.txt', 'report.txt:stream', 'C:report.txt')) {
            $bad = Invoke-Version @('--version-save', $root, $path, '--new')
            Assert-Version ($bad.Status -eq 1) "Invalid path accepted: $path"
        }
        $fixture = New-VersionFixture
        $alias = Join-Path $fixture 'alias'
        try {
            $null = New-Item -ItemType Junction -Path $alias -Target $root
        } catch {
            throw [System.NotSupportedException]::new('Could not create the disposable Windows junction.')
        }
        try {
            $sub = (New-Item -ItemType Directory -Path (Join-Path $root 'sub')).FullName
            Write-VersionInput (Join-Path $sub 'note.txt') 'abc'
            $bad = Invoke-Version @('--version-save', (Join-Path $alias 'sub'), 'note.txt', '--new')
            Assert-Version ($bad.Status -eq 1 -and !(Test-Path -LiteralPath (Join-Path $sub '.folderflow-versions'))) $bad.Output
        } finally {
            [IO.Directory]::Delete($alias, $false)
        }
    }

    Test-VersionCase 'an exclusive store lock and incomplete initialization are preserved' {
        $root = New-SavedFixture
        $lock = Join-Path $root '.folderflow-versions/store.lock'
        $held = [IO.File]::Open($lock, 'Open', 'Read', 'None')
        try {
            $busy = Invoke-Version @('--version-list', $root)
            Assert-Version ($busy.Status -eq 2 -and $busy.Output -match 'busy') $busy.Output
        } finally {
            $held.Dispose()
        }
        $normal = Invoke-Version @('--version-list', $root)
        Assert-Version ($normal.Status -eq 0) $normal.Output

        $invalidRoot = New-VersionFixture
        $existing = (New-Item -ItemType Directory -Path (Join-Path $invalidRoot '.folderflow-versions')).FullName
        $marker = Join-Path $existing 'keep.txt'
        Write-VersionInput $marker 'keep'
        Write-VersionInput (Join-Path $invalidRoot 'report.txt') 'abc'
        $save = Invoke-Version @('--version-save', $invalidRoot, 'report.txt', '--new')
        Assert-Version ($save.Status -eq 2 -and [IO.File]::ReadAllText($marker) -ceq 'keep' -and
                        !(Test-Path -LiteralPath (Join-Path $existing 'store.ffv'))) $save.Output
    }
} finally {
    $resolvedSuite = (Resolve-Path -LiteralPath $suiteFolder).Path
    if ((Split-Path -Parent $resolvedSuite) -eq $fixtureParent.TrimEnd('\') -and
        (Split-Path -Leaf $resolvedSuite) -match '^FolderFlow-version-tests-[0-9a-f]{32}$') {
        Remove-Item -LiteralPath $resolvedSuite -Recurse -Force
    }
}

Write-Output "VERSION RESULT: $script:versionPasses passed, $script:versionFailures failed, $script:versionSkips skipped"
if ($script:versionFailures -ne 0) { exit 1 }
exit 0
