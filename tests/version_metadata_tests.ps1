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

function Assert-ChunkReferences($Report, [string[]]$ExpectedRows) {
    $actual = @(($Report.Output -split "`n") | Where-Object { $_ -clike 'Chunk: *' })
    Assert-Version ($Report.Status -eq 0 -and ($actual -join "`n") -ceq ($ExpectedRows -join "`n")) $Report.Output
}

function Assert-NoRestoreTemporary([string]$Directory) {
    Assert-Version (@(Get-ChildItem -LiteralPath $Directory -Force |
        Where-Object { $_.Name -match '^\._folderflow_restore_[0-9a-f]{32}\.tmp$' }).Count -eq 0) 'An owned restore temporary was left behind'
}

function Get-VersionObjectHashes([string]$Store) {
    @(Get-ChildItem -LiteralPath $Store -File -Recurse | Sort-Object FullName |
        ForEach-Object { "$($_.FullName) $((Get-FileHash -LiteralPath $_.FullName).Hash)" }) -join "`n"
}

function New-CleanupFixture {
    $root = New-VersionFixture
    Write-VersionInput (Join-Path $root 'cleanup.txt') 'saved'
    $save = Invoke-Version @('--version-save', $root, 'cleanup.txt', '--new')
    Assert-Version ($save.Status -eq 0) $save.Output
    Write-VersionInput (Join-Path $root ".folderflow-versions/chunks/$secondId.bin") 'orphan'
    $root
}

try {
    Test-VersionCase 'captures_empty_and_nested_directories' {
        $root = New-VersionFixture
        $before = Invoke-Version @('--snapshot-list', $root)
        Assert-Version ($before.Status -eq 0 -and $before.Output -match 'No folder snapshots' -and
                        !(Test-Path (Join-Path $root '.folderflow-versions'))) $before.Output
        $empty = Invoke-Version @('--snapshot-create', $root)
        Assert-Version ($empty.Status -eq 0 -and $empty.Output.Contains("Snapshot ID: $firstId") -and
                        $empty.Output.Contains("Directories: 0`nFiles: 0")) $empty.Output
        $null = New-Item -ItemType Directory -Path (Join-Path $root 'empty'), (Join-Path $root 'notes')
        $nested = Join-Path $root 'notes/report.txt'
        Write-VersionInput $nested 'abc'
        $create = Invoke-Version @('--snapshot-create', $root)
        $show = Invoke-Version @('--snapshot-show', $root, $secondId)
        $list = Invoke-Version @('--snapshot-list', $root)
        Assert-Version ($create.Status -eq 0 -and $show.Status -eq 0 -and $list.Status -eq 0 -and
                        $show.Output.Contains("DIR `"empty`"`nDIR `"notes`"`nFILE `"notes/report.txt`" $firstId $firstId ") -and
                        $list.Output.IndexOf("Snapshot ID: $firstId") -lt $list.Output.IndexOf("Snapshot ID: $secondId")) ($create.Output + $show.Output + $list.Output)
    }

    Test-VersionCase 'empty_file_is_content_bearing' {
        $root = New-VersionFixture
        Write-VersionInput (Join-Path $root 'empty.bin') ''
        $create = Invoke-Version @('--snapshot-create', $root)
        $version = Invoke-Version @('--version-show', $root, $firstId, $firstId)
        $show = Invoke-Version @('--snapshot-show', $root, $firstId)
        Assert-Version ($create.Status -eq 0 -and $version.Status -eq 0 -and $show.Status -eq 0 -and
                        $show.Output.Contains("FILE `"empty.bin`" $firstId $firstId ") -and
                        $version.Output.Contains('Content: CHUNKED') -and
                        $version.Output.Contains("Chunks: 0`nFile FNV-1a: cbf29ce484222325")) ($create.Output + $version.Output + $show.Output)
    }

    Test-VersionCase 'reuses_chunks_after_restart_and_binds_exact_versions' {
        $root = New-VersionFixture
        $bytes = [byte[]]::new(2MB + 3)
        $bytes[0] = 255
        [Array]::Copy($bytes, 0, $bytes, 1MB, 1MB)
        $bytes[2MB] = 42
        $source = Join-Path $root 'first.bin'
        $renamed = Join-Path $root 'renamed.bin'
        [IO.File]::WriteAllBytes($source, $bytes)
        $one = Invoke-Version @('--snapshot-create', $root)
        [IO.File]::Move($source, $renamed)
        $bytes[2MB] = 43
        [IO.File]::WriteAllBytes($renamed, $bytes)
        $two = Invoke-Version @('--snapshot-create', $root)
        $old = Invoke-Version @('--snapshot-show', $root, $firstId)
        $new = Invoke-Version @('--snapshot-show', $root, $secondId)
        $counts = Invoke-Version @('--version-chunks', $root)
        Assert-Version ($one.Status -eq 0 -and $two.Status -eq 0 -and $old.Status -eq 0 -and $new.Status -eq 0 -and
                        $old.Output.Contains("FILE `"first.bin`" $firstId $firstId ") -and
                        $new.Output.Contains("FILE `"renamed.bin`" $secondId $firstId ") -and
                        $counts.Status -eq 0 -and $counts.Output.Contains('Logical chunk references: 6') -and
                        $counts.Output.Contains('Referenced chunk files present: 3')) ($one.Output + $two.Output + $old.Output + $new.Output + $counts.Output)
        Assert-ChunkReferences $counts @("Chunk: $firstId | Bytes: 1048576 | References: 4",
            "Chunk: $secondId | Bytes: 3 | References: 1", 'Chunk: 0000000000000003 | Bytes: 3 | References: 1')
        $restore = Invoke-Version @('--version-restore', $root, $firstId, $firstId)
        $bytes[2MB] = 42
        Assert-Version ($restore.Status -eq 0 -and
                        [Convert]::ToBase64String([IO.File]::ReadAllBytes($source)) -ceq
                        [Convert]::ToBase64String($bytes)) $restore.Output
    }

    Test-VersionCase 'snapshot_ignores_protected_names_at_every_depth' {
        $root = New-VersionFixture
        foreach ($relative in @('.git', 'nested/.FOLDERFLOW-VERSIONS', 'nested/.folderflow-undo')) {
            $dir = (New-Item -ItemType Directory -Path (Join-Path $root $relative) -Force).FullName
            Write-VersionInput (Join-Path $dir 'secret.txt') 'excluded'
        }
        $create = Invoke-Version @('--snapshot-create', $root)
        $show = Invoke-Version @('--snapshot-show', $root, $firstId)
        Assert-Version ($create.Status -eq 0 -and $create.Output.Contains('Excluded protected entries: 4') -and
                        $show.Status -eq 0 -and $show.Output.Contains("Directories: 1`nFiles: 0`nDIR `"nested`"") -and
                        !$show.Output.Contains('secret.txt')) ($create.Output + $show.Output)
    }

    Test-VersionCase 'incomplete_scan_creates_no_snapshot' {
        $root = New-VersionFixture
        $source = Join-Path $root 'z-unreadable.txt'
        Write-VersionInput (Join-Path $root 'a-first.txt') 'readable'
        Write-VersionInput $source 'locked'
        $handle = [IO.File]::Open($source, 'Open', 'ReadWrite', 'None')
        try {
            $try = Invoke-Version @('--snapshot-create', $root)
            Assert-Version ($try.Status -eq 2 -and $try.Output.Contains('z-unreadable.txt') -and
                            !$try.Output.Contains('Created folder snapshot.')) $try.Output
        } finally {
            $handle.Dispose()
        }
        $list = Invoke-Version @('--snapshot-list', $root)
        $retry = Invoke-Version @('--snapshot-create', $root)
        Assert-Version ($list.Status -eq 0 -and $list.Output.Contains('No folder snapshots') -and
                        $retry.Status -eq 0 -and $retry.Output.Contains("Snapshot ID: $firstId")) ($list.Output + $retry.Output)
    }

    Test-VersionCase 'corrupted_dedup_candidate_aborts_capture_and_cleanup' {
        $root = New-CleanupFixture
        $store = Join-Path $root '.folderflow-versions'
        $live = Join-Path $store "chunks/$firstId.bin"
        $orphan = Join-Path $store "chunks/$secondId.bin"
        Write-VersionInput $live 'wrong'
        $capture = Invoke-Version @('--snapshot-create', $root)
        $list = Invoke-Version @('--snapshot-list', $root)
        $clean = Invoke-Version @('--version-cleanup', $root, '--apply') 'YES'
        Assert-Version ($capture.Status -eq 2 -and $capture.Output.Contains('Could not validate candidate chunk') -and
                        $list.Status -eq 0 -and $list.Output.Contains('No folder snapshots') -and
                        $clean.Status -eq 2 -and [IO.File]::ReadAllText($live) -ceq 'wrong' -and
                        [IO.File]::ReadAllText($orphan) -ceq 'orphan') ($capture.Output + $list.Output + $clean.Output)
    }

    Test-VersionCase 'snapshot_rejects_unprotected_junctions_and_hard_links' {
        $root = New-VersionFixture
        $target = New-VersionFixture
        $link = Join-Path $root 'linked-dir'
        try {
            $null = New-Item -ItemType Junction -Path $link -Target $target
        } catch {
            throw [System.NotSupportedException]::new('Could not create the disposable snapshot junction.')
        }
        try {
            $result = Invoke-Version @('--snapshot-create', $root)
            Assert-Version ($result.Status -eq 2 -and $result.Output.Contains('linked-dir')) $result.Output
        } finally {
            [IO.Directory]::Delete($link, $false)
        }
        $file = Join-Path $root 'one.txt'
        Write-VersionInput $file 'linked'
        $null = New-Item -ItemType HardLink -Path (Join-Path $root 'two.txt') -Target $file
        $result = Invoke-Version @('--snapshot-create', $root)
        $list = Invoke-Version @('--snapshot-list', $root)
        Assert-Version ($result.Status -eq 2 -and $result.Output.Contains('unsafe snapshot entry') -and
                        $list.Status -eq 0 -and $list.Output.Contains('No folder snapshots')) ($result.Output + $list.Output)
    }

    Test-VersionCase 'snapshot_parses_golden_manifest_and_rejects_corruption_and_limits' {
        $root = New-VersionFixture
        $null = New-Item -ItemType Directory -Path (Join-Path $root 'empty'), (Join-Path $root 'notes')
        Write-VersionInput (Join-Path $root 'notes/outline.txt') 'abc'
        $save = Invoke-Version @('--snapshot-create', $root)
        Assert-Version ($save.Status -eq 0) $save.Output
        $manifest = Join-Path $root ".folderflow-versions/snapshots/$firstId/snapshot.ffs"
        $gold = @('FOLDERFLOW_SNAPSHOT 1',"SNAPSHOT $firstId",'CREATED_FILETIME 134417772000000000',
                  'DIRECTORIES 2','FILES 1','DIR "empty"','DIR "notes"',
                  "FILE `"notes/outline.txt`" $firstId $firstId 741db00625721f2c",
                  'END','MANIFEST_FNV64 40106b409a8ece5a','') -join "`n"
        [IO.File]::WriteAllText($manifest, $gold, [Text.Encoding]::ASCII)
        $valid = Invoke-Version @('--snapshot-show', $root, $firstId)
        Assert-Version ($valid.Status -eq 0 -and $valid.Output.Contains("DIR `"empty`"`nDIR `"notes`"")) $valid.Output
        foreach ($invalid in @($gold.Replace('DIR "empty"', 'DIR "altered"'),
                                $gold.Replace('DIRECTORIES 2', 'DIRECTORIES 65536'),
                                $gold.Replace("SNAPSHOT $firstId", "SNAPSHOT $secondId"),
                                ($gold + "`n"), $gold.TrimEnd("`n"))) {
            [IO.File]::WriteAllText($manifest, $invalid, [Text.Encoding]::ASCII)
            $bad = Invoke-Version @('--snapshot-list', $root)
            Assert-Version ($bad.Status -eq 2 -and $bad.Output.Contains('snapshot manifest') -and
                            !$bad.Output.Contains('Snapshot ID:')) $bad.Output
        }
        $file = [IO.File]::Open($manifest, 'Open', 'Write')
        try { $file.SetLength(16MB + 1) } finally { $file.Dispose() }
        $oversized = Invoke-Version @('--snapshot-list', $root)
        Assert-Version ($oversized.Status -eq 2 -and $oversized.Output.Contains('snapshot manifest')) $oversized.Output
    }

    Test-VersionCase 'snapshot_pins_detect_dangling_or_substituted_versions_before_cleanup' {
        $root = New-CleanupFixture
        $create = Invoke-Version @('--snapshot-create', $root)
        Assert-Version ($create.Status -eq 0) $create.Output
        $store = Join-Path $root '.folderflow-versions'
        $orphan = Join-Path $store "chunks/$secondId.bin"
        $pinned = Join-Path $store "files/$secondId/$firstId.ffv"
        $saved = [IO.File]::ReadAllBytes($pinned)
        $ancestor = [IO.File]::ReadAllText((Join-Path $store "files/$firstId/$firstId.ffv"))
        [IO.File]::Delete($pinned)
        foreach ($substitute in @('missing', 'metadata only', 'different content version')) {
            if ($substitute -ne 'missing') {
                # Reuse the ID through a valid Phase 5 save only while the fixture's extension is absent.
                $park = New-VersionFixture
                [IO.Directory]::Move((Join-Path $store 'snapshots'), (Join-Path $park 'snapshots'))
                [IO.File]::Move((Join-Path $store 'snapshot.guard'), (Join-Path $park 'snapshot.guard'))
                [IO.File]::Delete($pinned)
                [IO.Directory]::Delete((Join-Path $store "files/$secondId"), $false)
                $options = @('--version-save', $root, 'cleanup.txt', '--new')
                if ($substitute -eq 'metadata only') {
                    $options += '--metadata-only'
                } else {
                    [IO.File]::SetLastWriteTimeUtc((Join-Path $root 'cleanup.txt'), $fixtureTime.AddSeconds(1))
                }
                $replacement = Invoke-Version $options
                [IO.Directory]::Move((Join-Path $park 'snapshots'), (Join-Path $store 'snapshots'))
                [IO.File]::Move((Join-Path $park 'snapshot.guard'), (Join-Path $store 'snapshot.guard'))
                Assert-Version ($replacement.Status -eq 0 -and $replacement.Output.Contains("File ID: $secondId")) $replacement.Output
            }
            $show = Invoke-Version @('--snapshot-show', $root, $firstId)
            $clean = Invoke-Version @('--version-cleanup', $root, '--apply') 'YES'
            $save = Invoke-Version @('--version-save', $root, 'cleanup.txt', '--new')
            foreach ($result in @($show, $clean, $save)) {
                Assert-Version ($result.Status -eq 2 -and $result.Output.Contains('Invalid snapshot pin')) $result.Output
            }
            Assert-Version ([IO.File]::ReadAllText($orphan) -ceq 'orphan') 'A dangling pin allowed orphan deletion'
        }
        [IO.File]::WriteAllBytes($pinned, $saved)
        $clean = Invoke-Version @('--version-cleanup', $root, '--apply') 'YES'
        [IO.File]::Delete((Join-Path $root 'cleanup.txt'))
        $restore = Invoke-Version @('--version-restore', $root, $secondId, $firstId)
        Assert-Version ($clean.Status -eq 0 -and $clean.Output.Contains('Deleted chunks: 1') -and $restore.Status -eq 0 -and
                        [IO.File]::ReadAllText((Join-Path $root 'cleanup.txt')) -ceq 'saved' -and
                        [IO.File]::ReadAllText((Join-Path $store "files/$firstId/$firstId.ffv")) -ceq $ancestor) ($clean.Output + $restore.Output)
    }

    Test-VersionCase 'distinguishes_interrupted_activation_incomplete_slots_and_staging' {
        foreach ($phase in @('directory only', 'guard only', 'bad guard', 'empty slot', 'stage only')) {
            $root = New-CleanupFixture
            $store = Join-Path $root '.folderflow-versions'
            $slots = Join-Path $store 'snapshots'
            $guard = Join-Path $store 'snapshot.guard'
            $orphan = Join-Path $store "chunks/$secondId.bin"
            if ($phase -ne 'guard only' -and $phase -ne 'stage only') { $null = New-Item -ItemType Directory -Path $slots }
            if ($phase -ne 'directory only' -and $phase -ne 'stage only') {
                $marker = if ($phase -eq 'bad guard') { 'malformed guard' } else { "FOLDERFLOW_SNAPSHOT_STORE 1`n" }
                Write-VersionInput $guard $marker
            }
            if ($phase -eq 'empty slot') { $null = New-Item -ItemType Directory -Path (Join-Path $slots $firstId) }
            if ($phase -eq 'stage only') {
                Write-VersionInput (Join-Path $store 'staging/stage-0123456789abcdef0123456789abcdef.tmp') 'unfinished snapshot'
                $list = Invoke-Version @('--snapshot-list', $root)
                Assert-Version ($list.Status -eq 0 -and $list.Output.Contains('No folder snapshots') -and
                                !(Test-Path $guard) -and !(Test-Path $slots)) $list.Output
                continue
            }
            foreach ($argsToCheck in @(@('--snapshot-list', $root), @('--snapshot-create', $root),
                                      @('--version-cleanup', $root, '--apply'))) {
                $result = Invoke-Version $argsToCheck 'YES'
                Assert-Version ($result.Status -eq 2 -and [IO.File]::ReadAllText($orphan) -ceq 'orphan') "$phase $($result.Output)"
            }
        }
    }

    Test-VersionCase 'snapshot_creation_listing_and_cleanup_respect_existing_store_lock' {
        $root = New-CleanupFixture
        $lock = Join-Path $root '.folderflow-versions/store.lock'
        $held = [IO.File]::Open($lock, 'Open', 'Read', 'None')
        try {
            foreach ($command in @('--snapshot-create', '--snapshot-list', '--version-cleanup')) {
                $result = Invoke-Version @($command, $root)
                Assert-Version ($result.Status -eq 2 -and $result.Output.Contains('store is busy')) $result.Output
            }
        } finally {
            $held.Dispose()
        }
        $result = Invoke-Version @('--snapshot-create', $root)
        Assert-Version ($result.Status -eq 0 -and $result.Output.Contains("Snapshot ID: $firstId")) $result.Output
    }

    Test-VersionCase 'cleanup_rejects_redirected_snapshot_storage_and_linked_manifests' {
        $root = New-CleanupFixture
        $store = Join-Path $root '.folderflow-versions'
        $orphan = Join-Path $store "chunks/$secondId.bin"
        $slots = Join-Path $store 'snapshots'
        $create = Invoke-Version @('--snapshot-create', $root)
        Assert-Version ($create.Status -eq 0) $create.Output
        $parked = Join-Path (New-VersionFixture) 'snapshots'
        [IO.Directory]::Move($slots, $parked)
        try {
            try {
                $null = New-Item -ItemType Junction -Path $slots -Target $parked
            } catch {
                throw [System.NotSupportedException]::new('Could not create a disposable snapshot-store junction.')
            }
            try {
                $list = Invoke-Version @('--snapshot-list', $root)
                $clean = Invoke-Version @('--version-cleanup', $root, '--apply') 'YES'
                Assert-Version ($list.Status -eq 2 -and $clean.Status -eq 2 -and
                                [IO.File]::ReadAllText($orphan) -ceq 'orphan') ($list.Output + $clean.Output)
            } finally {
                [IO.Directory]::Delete($slots, $false)
            }
        } finally {
            [IO.Directory]::Move($parked, $slots)
        }
        $manifest = Join-Path $slots "$firstId/snapshot.ffs"
        $alias = Join-Path (New-VersionFixture) 'snapshot-copy.ffs'
        $null = New-Item -ItemType HardLink -Path $alias -Target $manifest
        try {
            $clean = Invoke-Version @('--version-cleanup', $root, '--apply') 'YES'
            Assert-Version ($clean.Status -eq 2 -and $clean.Output.Contains('snapshot manifest') -and
                            [IO.File]::ReadAllText($orphan) -ceq 'orphan') $clean.Output
        } finally {
            [IO.File]::Delete($alias)
        }
        $show = Invoke-Version @('--snapshot-show', $root, $firstId)
        Assert-Version ($show.Status -eq 0) $show.Output
    }

    Test-VersionCase 'rejects_stale_cleanup_after_capture_with_same_orphan_candidates' {
        $root = New-CleanupFixture
        $orphan = Join-Path $root ".folderflow-versions/chunks/$secondId.bin"
        $start = [Diagnostics.ProcessStartInfo]::new()
        $start.FileName = $versionExe
        $start.Arguments = '--version-cleanup "{0}" --apply' -f $root
        $start.UseShellExecute = $false
        $start.RedirectStandardInput = $true
        $start.RedirectStandardOutput = $true
        $start.RedirectStandardError = $true
        $waiting = [Diagnostics.Process]::Start($start)
        try {
            $stderr = $waiting.StandardError.ReadToEndAsync()
            foreach ($expected in @('Chunk cleanup preview', "Orphan chunk $secondId (6 payload bytes)",
                                     'Candidate chunks: 1', 'Candidate payload bytes: 6')) {
                $line = $waiting.StandardOutput.ReadLineAsync()
                Assert-Version ($line.Wait(10000) -and $line.Result -ceq $expected) "Waiting cleanup did not show $expected"
            }
            $create = Invoke-Version @('--snapshot-create', $root)
            $preview = Invoke-Version @('--version-cleanup', $root)
            Assert-Version ($create.Status -eq 0 -and $preview.Status -eq 0 -and
                            $preview.Output.Contains("Orphan chunk $secondId (6 payload bytes)")) ($create.Output + $preview.Output)
            $waiting.StandardInput.WriteLine('YES')
            $waiting.StandardInput.Close()
            $stdout = $waiting.StandardOutput.ReadToEndAsync()
            Assert-Version ($waiting.WaitForExit(10000) -and $stdout.Wait(10000) -and $stderr.Wait(10000)) 'Waiting cleanup did not finish'
            Assert-Version ($waiting.ExitCode -eq 1 -and $stderr.Result.Contains('cleanup plan changed') -and
                            [IO.File]::ReadAllText($orphan) -ceq 'orphan') ($stdout.Result + $stderr.Result)
        } finally {
            if (!$waiting.HasExited) {
                $waiting.Kill()
                $null = $waiting.WaitForExit(10000)
            }
            $waiting.Dispose()
        }
    }

    Test-VersionCase 'cleanup on empty and orphan-free stores has no candidates' {
        $root = New-VersionFixture
        $empty = Invoke-Version @('--version-cleanup', $root)
        $store = Join-Path $root '.folderflow-versions'
        Assert-Version ($empty.Status -eq 0 -and $empty.Output.Contains('No version store exists') -and
                        !(Test-Path -LiteralPath $store)) $empty.Output
        Write-VersionInput (Join-Path $root 'file.txt') 'saved'
        $save = Invoke-Version @('--version-save', $root, 'file.txt', '--new')
        Assert-Version ($save.Status -eq 0) $save.Output
        $before = Get-VersionObjectHashes $store
        $clean = Invoke-Version @('--version-cleanup', $root, '--apply')
        Assert-Version ($clean.Status -eq 0 -and $clean.Output.Contains('Candidate chunks: 0') -and
                        $clean.Output.Contains('Candidate payload bytes: 0') -and
                        !$clean.Output.Contains('Type YES') -and (Get-VersionObjectHashes $store) -ceq $before) $clean.Output
    }

    Test-VersionCase 'cleanup preview and cancellation preserve orphan objects' {
        $root = New-CleanupFixture
        $store = Join-Path $root '.folderflow-versions'
        $before = Get-VersionObjectHashes $store
        $preview = Invoke-Version @('--version-cleanup', $root) 'YES'
        $cancel = Invoke-Version @('--version-cleanup', $root, '--apply') 'yes'
        Assert-Version ($preview.Status -eq 0 -and $preview.Output.Contains("Orphan chunk $secondId (6 payload bytes)") -and
                        !$preview.Output.Contains('Type YES') -and
                        $cancel.Status -eq 0 -and $cancel.Output.Contains('Cleanup cancelled.') -and
                        (Get-VersionObjectHashes $store) -ceq $before) ($preview.Output + $cancel.Output)
    }

    Test-VersionCase 'confirmed cleanup preserves shared history even after reusing a deleted orphan ID' {
        $root = New-VersionFixture
        $source = Join-Path $root 'repeat.bin'
        $first = [byte[]]::new(2MB + 3)
        $first[0] = 255
        [Array]::Copy($first, 0, $first, 1MB, 1MB)
        $first[2MB + 1] = 7
        [IO.File]::WriteAllBytes($source, $first)
        $one = Invoke-Version @('--version-save', $root, 'repeat.bin', '--new')
        $second = [byte[]]$first.Clone()
        $second[2MB + 1] = 8
        [IO.File]::WriteAllBytes($source, $second)
        $two = Invoke-Version @('--version-save', $root, 'repeat.bin', '--file-id', $firstId)
        Assert-Version ($one.Status -eq 0 -and $two.Status -eq 0) ($one.Output + $two.Output)
        $store = Join-Path $root '.folderflow-versions'
        $stage = Join-Path $store 'staging/stage-1234567890abcdef1234567890abcdef.tmp'
        Write-VersionInput $stage 'incomplete staging bytes'
        $before = Get-VersionObjectHashes $store
        $orphanA = Join-Path $store 'chunks/0000000000000004.bin'
        $orphanB = Join-Path $store 'chunks/0000000000000005.bin'
        Write-VersionInput $orphanB 'four'
        Write-VersionInput $orphanA 'abc'
        $clean = Invoke-Version @('--version-cleanup', $root, '--apply') 'YES'
        Assert-Version ($clean.Status -eq 0 -and $clean.Output.Contains('Candidate payload bytes: 7') -and
                        $clean.Output.IndexOf('Orphan chunk 0000000000000004') -lt
                        $clean.Output.IndexOf('Orphan chunk 0000000000000005') -and
                        $clean.Output.Contains('Deleted chunks: 2') -and $clean.Output.Contains('Failed deletions: 0') -and
                        $clean.Output.Contains('Remaining orphan chunks: 0') -and
                        !(Test-Path -LiteralPath $orphanA) -and !(Test-Path -LiteralPath $orphanB) -and
                        (Get-VersionObjectHashes $store) -ceq $before) $clean.Output
        $counts = Invoke-Version @('--version-chunks', $root)
        Assert-ChunkReferences $counts @(
            "Chunk: $firstId | Bytes: 1048576 | References: 4"
            "Chunk: $secondId | Bytes: 3 | References: 1"
            'Chunk: 0000000000000003 | Bytes: 3 | References: 1')
        [IO.File]::Delete($source)
        $restoreOne = Invoke-Version @('--version-restore', $root, $firstId, $firstId)
        $restoreTwo = Invoke-Version @('--version-restore', $root, $firstId, $secondId, '--to', 'second.bin')
        Assert-Version ($restoreOne.Status -eq 0 -and $restoreTwo.Status -eq 0 -and
                        [Convert]::ToBase64String([IO.File]::ReadAllBytes($source)) -ceq [Convert]::ToBase64String($first) -and
                        [Convert]::ToBase64String([IO.File]::ReadAllBytes((Join-Path $root 'second.bin'))) -ceq [Convert]::ToBase64String($second) -and
                        (Get-VersionObjectHashes $store) -ceq $before) ($restoreOne.Output + $restoreTwo.Output)
        Write-VersionInput $source 'novel'
        $next = Invoke-Version @('--version-save', $root, 'repeat.bin', '--file-id', $firstId)
        Assert-Version ($next.Status -eq 0 -and $next.Output.Contains('Chunk: 0000000000000004 ') -and
                        [IO.File]::ReadAllText($orphanA) -ceq 'novel') $next.Output
        $afterReuseOne = Invoke-Version @('--version-restore', $root, $firstId, $firstId, '--to', 'reuse-v1.bin')
        $afterReuseTwo = Invoke-Version @('--version-restore', $root, $firstId, $secondId, '--to', 'reuse-v2.bin')
        Assert-Version ($afterReuseOne.Status -eq 0 -and $afterReuseTwo.Status -eq 0 -and
                        [Convert]::ToBase64String([IO.File]::ReadAllBytes((Join-Path $root 'reuse-v1.bin'))) -ceq [Convert]::ToBase64String($first) -and
                        [Convert]::ToBase64String([IO.File]::ReadAllBytes((Join-Path $root 'reuse-v2.bin'))) -ceq [Convert]::ToBase64String($second)) ($afterReuseOne.Output + $afterReuseTwo.Output)
    }

    foreach ($damage in @('manifest gap', 'malformed manifest', 'unreadable manifest', 'missing chunk', 'corrupt chunk')) {
        Test-VersionCase "cleanup fails closed with $damage" {
            $root = New-CleanupFixture
            $store = Join-Path $root '.folderflow-versions'
            $manifest = Join-Path $store "files/$firstId/$firstId.ffv"
            $live = Join-Path $store "chunks/$firstId.bin"
            $orphan = Join-Path $store "chunks/$secondId.bin"
            $hold = $null
            switch ($damage) {
                'manifest gap' {
                    $next = Invoke-Version @('--version-save', $root, 'cleanup.txt', '--file-id', $firstId)
                    Assert-Version ($next.Status -eq 0) $next.Output
                    [IO.File]::Delete($manifest)
                }
                'malformed manifest' { Write-VersionInput $manifest 'damaged' }
                'unreadable manifest' { $hold = [IO.File]::Open($manifest, 'Open', 'Read', 'None') }
                'missing chunk' { [IO.File]::Delete($live) }
                'corrupt chunk' { Write-VersionInput $live 'xaved' }
            }
            try {
                $blocked = Invoke-Version @('--version-cleanup', $root, '--apply') 'YES'
                Assert-Version ($blocked.Status -eq 2 -and !$blocked.Output.Contains('Type YES') -and
                                [IO.File]::ReadAllText($orphan) -ceq 'orphan') $blocked.Output
            } finally {
                if ($null -ne $hold) { $hold.Dispose() }
            }
        }
    }

    Test-VersionCase 'cleanup rejects a valid manifest checksum with an inconsistent whole-file fingerprint' {
        $root = New-CleanupFixture
        $store = Join-Path $root '.folderflow-versions'
        $manifest = Join-Path $store "files/$firstId/$firstId.ffv"
        $original = [IO.File]::ReadAllText($manifest)
        $modified = $original.Substring(0, $original.IndexOf('MANIFEST_FNV64 ')).Replace(
            'FILE_FNV64 853a300d6fd23524', 'FILE_FNV64 0000000000000000') + "MANIFEST_FNV64 3606ed7c588e91ea`n"
        [IO.File]::WriteAllText($manifest, $modified, [Text.Encoding]::ASCII)
        $before = Get-VersionObjectHashes $store
        $blocked = Invoke-Version @('--version-cleanup', $root, '--apply') 'YES'
        Assert-Version ($blocked.Status -eq 2 -and $blocked.Output.Contains('inconsistent file fingerprint') -and
                        !$blocked.Output.Contains('Type YES') -and (Get-VersionObjectHashes $store) -ceq $before) $blocked.Output
    }

    Test-VersionCase 'capture restore and cleanup all refuse a store lock held by another process' {
        $root = New-CleanupFixture
        $store = Join-Path $root '.folderflow-versions'
        $lock = [IO.File]::Open((Join-Path $store 'store.lock'), 'Open', 'Read', 'None')
        try {
            foreach ($arguments in @(
                ,@('--version-save', $root, 'cleanup.txt', '--file-id', $firstId)
                ,@('--version-restore', $root, $firstId, $firstId, '--to', 'blocked.txt')
                ,@('--version-cleanup', $root, '--apply')
            )) {
                $busy = Invoke-Version $arguments 'YES'
                Assert-Version ($busy.Status -eq 2 -and $busy.Output.Contains('store is busy')) $busy.Output
            }
            Assert-Version (!(Test-Path -LiteralPath (Join-Path $root 'blocked.txt')) -and
                            !(Test-Path -LiteralPath (Join-Path $store "files/$firstId/$secondId.ffv")) -and
                            [IO.File]::ReadAllText((Join-Path $store "chunks/$secondId.bin")) -ceq 'orphan') 'A blocked operation changed the fixture'
        } finally {
            $lock.Dispose()
        }
    }

    Test-VersionCase 'a second cleanup process can invalidate a waiting confirmation' {
        $root = New-CleanupFixture
        $chunks = Join-Path $root '.folderflow-versions/chunks'
        $original = Join-Path $chunks "$secondId.bin"
        $replacement = Join-Path $chunks '0000000000000003.bin'
        $start = [Diagnostics.ProcessStartInfo]::new()
        $start.FileName = $versionExe
        $start.Arguments = '--version-cleanup "{0}" --apply' -f $root
        $start.UseShellExecute = $false
        $start.RedirectStandardInput = $true
        $start.RedirectStandardOutput = $true
        $start.RedirectStandardError = $true
        $waiting = [Diagnostics.Process]::Start($start)
        try {
            $stderr = $waiting.StandardError.ReadToEndAsync()
            foreach ($expected in @('Chunk cleanup preview', "Orphan chunk $secondId (6 payload bytes)",
                                     'Candidate chunks: 1', 'Candidate payload bytes: 6')) {
                $line = $waiting.StandardOutput.ReadLineAsync()
                Assert-Version ($line.Wait(10000) -and $line.Result -ceq $expected) "Waiting cleanup did not show $expected"
            }
            $second = Invoke-Version @('--version-cleanup', $root, '--apply') 'YES'
            Assert-Version ($second.Status -eq 0 -and $second.Output.Contains('Deleted chunks: 1') -and
                            !(Test-Path -LiteralPath $original)) $second.Output
            Write-VersionInput $replacement 'new orphan'
            $waiting.StandardInput.WriteLine('YES')
            $waiting.StandardInput.Close()
            $stdout = $waiting.StandardOutput.ReadToEndAsync()
            Assert-Version ($waiting.WaitForExit(10000) -and $stdout.Wait(10000) -and $stderr.Wait(10000)) 'Waiting cleanup did not finish'
            Assert-Version ($waiting.ExitCode -eq 1 -and $stderr.Result.Contains('cleanup plan changed') -and
                            $stdout.Result.Contains('Orphan chunk 0000000000000003') -and
                            [IO.File]::ReadAllText($replacement) -ceq 'new orphan') ($stdout.Result + $stderr.Result)
        } finally {
            if (!$waiting.HasExited) {
                $waiting.Kill()
                $null = $waiting.WaitForExit(10000)
            }
            $waiting.Dispose()
        }
    }

    Test-VersionCase 'a chunk with an alternate data stream blocks cleanup and preserves both streams' {
        $root = New-CleanupFixture
        $orphan = Join-Path $root ".folderflow-versions/chunks/$secondId.bin"
        Set-Content -LiteralPath $orphan -Stream 'untracked' -Value 'extra bytes' -NoNewline
        $blocked = Invoke-Version @('--version-cleanup', $root, '--apply') 'YES'
        Assert-Version ($blocked.Status -eq 2 -and $blocked.Output.Contains('Unsafe or unreadable cleanup chunk') -and
                        !$blocked.Output.Contains('Type YES') -and [IO.File]::ReadAllText($orphan) -ceq 'orphan' -and
                        (Get-Content -LiteralPath $orphan -Stream 'untracked' -Raw) -ceq 'extra bytes') $blocked.Output
    }

    Test-VersionCase 'unknown chunk entries and protected roots block cleanup' {
        $root = New-CleanupFixture
        $store = Join-Path $root '.folderflow-versions'
        $unknown = Join-Path $store 'chunks/notes.txt'
        Write-VersionInput $unknown 'user bytes'
        $before = Get-VersionObjectHashes $store
        $blocked = Invoke-Version @('--version-cleanup', $root, '--apply') 'YES'
        $protected = Invoke-Version @('--version-cleanup', $store, '--apply') 'YES'
        Assert-Version ($blocked.Status -eq 2 -and $blocked.Output.Contains('Unexpected chunk directory entry') -and
                        $protected.Status -eq 1 -and (Get-VersionObjectHashes $store) -ceq $before) ($blocked.Output + $protected.Output)
    }

    Test-VersionCase 'a reparse point with an otherwise eligible chunk name blocks cleanup' {
        $root = New-CleanupFixture
        $outside = New-VersionFixture
        $sentinel = Join-Path $outside 'keep.txt'
        Write-VersionInput $sentinel 'untouched'
        $junction = Join-Path $root '.folderflow-versions/chunks/0000000000000003.bin'
        try { $null = New-Item -ItemType Junction -Path $junction -Target $outside }
        catch { throw [System.NotSupportedException]::new('Could not create the disposable Windows junction.') }
        try {
            $blocked = Invoke-Version @('--version-cleanup', $root, '--apply') 'YES'
            Assert-Version ($blocked.Status -eq 2 -and $blocked.Output.Contains('Unsafe or unreadable cleanup chunk') -and
                            [IO.File]::ReadAllText($sentinel) -ceq 'untouched' -and
                            [IO.File]::ReadAllText((Join-Path $root ".folderflow-versions/chunks/$secondId.bin")) -ceq 'orphan') $blocked.Output
        } finally {
            [IO.Directory]::Delete($junction, $false)
        }
    }

    Test-VersionCase 'single chunk restores to an alternate destination without overwriting the original' {
        $root = New-VersionFixture
        $source = Join-Path $root 'report.txt'
        Write-VersionInput $source 'abc'
        $saved = Invoke-Version @('--version-save', $root, 'report.txt', '--new')
        Assert-Version ($saved.Status -eq 0 -and
                        $saved.Output.Contains('Content: CHUNKED (stored bytes, payload not checked by list/show)')) $saved.Output
        Write-VersionInput $source 'existing'
        $conflict = Invoke-Version @('--version-restore', $root, $firstId, $firstId)
        Assert-Version ($conflict.Status -eq 1 -and $conflict.Output.Contains('already exists')) $conflict.Output
        $restored = Invoke-Version @('--version-restore', $root, $firstId, $firstId, '--to', 'restored.txt')
        Assert-Version ($restored.Status -eq 0 -and $restored.Output.Contains('restored.txt (3 bytes)') -and
                        [IO.File]::ReadAllText($source) -ceq 'existing' -and
                        [IO.File]::ReadAllText((Join-Path $root 'restored.txt')) -ceq 'abc') $restored.Output
        Assert-NoRestoreTemporary $root
    }

    Test-VersionCase 'two historical versions restore ordered binary chunks without the original source' {
        $root = New-VersionFixture
        $source = Join-Path $root 'report.dat'
        $out = (New-Item -ItemType Directory -Path (Join-Path $root 'out')).FullName
        $original = [byte[]]::new(2MB + 3)
        $original[0] = 1
        $original[1MB - 1] = 255
        [Array]::Copy($original, 0, $original, 1MB, 1MB)
        $original[2MB + 1] = 23
        [IO.File]::WriteAllBytes($source, $original)
        $first = Invoke-Version @('--version-save', $root, 'report.dat', '--new')
        $rows = @($first.Output -split "`n" | Where-Object { $_ -clike 'Chunk: *' })
        Assert-Version ($first.Status -eq 0 -and $rows.Count -eq 3 -and $rows[0] -ceq $rows[1]) $first.Output
        $edited = [byte[]]$original.Clone()
        $edited[0] = 45
        $edited[2MB + 1] = 57
        [IO.File]::WriteAllBytes($source, $edited)
        $second = Invoke-Version @('--version-save', $root, 'report.dat', '--file-id', $firstId)
        Assert-Version ($second.Status -eq 0) $second.Output

        $store = Join-Path $root '.folderflow-versions'
        $before = Get-VersionObjectHashes $store
        $refs = Invoke-Version @('--version-chunks', $root)
        [IO.File]::Delete($source)
        $older = Invoke-Version @('--version-restore', $root, $firstId, $firstId)
        $newer = Invoke-Version @('--version-restore', $root, $firstId, $secondId, '--to', 'out\edited.dat')
        Assert-Version ($older.Status -eq 0 -and $newer.Status -eq 0) ($older.Output + $newer.Output)
        Assert-Version ([Convert]::ToBase64String([IO.File]::ReadAllBytes($source)) -ceq [Convert]::ToBase64String($original) -and
                        [Convert]::ToBase64String([IO.File]::ReadAllBytes((Join-Path $out 'edited.dat'))) -ceq [Convert]::ToBase64String($edited)) 'Restore changed bytes or their order'
        $afterRefs = Invoke-Version @('--version-chunks', $root)
        Assert-Version ($refs.Status -eq 0 -and $afterRefs.Status -eq 0 -and $refs.Output -ceq $afterRefs.Output -and
                        (Get-VersionObjectHashes $store) -ceq $before) 'Restore changed stored chunks, records or reference counts'
        Assert-NoRestoreTemporary $root
        Assert-NoRestoreTemporary $out
    }

    Test-VersionCase 'empty content restores and metadata-only versions cannot create output' {
        $root = New-VersionFixture
        Write-VersionInput (Join-Path $root 'empty.txt') ''
        Write-VersionInput (Join-Path $root 'notes.txt') 'notes'
        foreach ($argsToSave in @(
            ,@('--version-save', $root, 'empty.txt', '--new')
            ,@('--version-save', $root, 'empty.txt', '--new', '--metadata-only')
            ,@('--version-save', $root, 'notes.txt', '--new', '--metadata-only')
        )) {
            $saved = Invoke-Version $argsToSave
            Assert-Version ($saved.Status -eq 0) $saved.Output
        }
        [IO.File]::Delete((Join-Path $root 'empty.txt'))
        $empty = Invoke-Version @('--version-restore', $root, $firstId, $firstId)
        Assert-Version ($empty.Status -eq 0 -and (Get-Item -LiteralPath (Join-Path $root 'empty.txt')).Length -eq 0) $empty.Output
        foreach ($id in @($secondId, '0000000000000003')) {
            $metadata = Invoke-Version @('--version-restore', $root, $id, $firstId, '--to', 'blocked.dat')
            Assert-Version ($metadata.Status -eq 1 -and $metadata.Output.Contains('metadata-only') -and
                            !(Test-Path -LiteralPath (Join-Path $root 'blocked.dat'))) $metadata.Output
        }
        Assert-NoRestoreTemporary $root
    }

    foreach ($damage in @('missing', 'unreadable', 'short', 'wrong bytes')) {
        Test-VersionCase "restore stops on a $damage final chunk after writing an earlier chunk" {
            $root = New-VersionFixture
            Write-VersionInput (Join-Path $root 'report.txt') (([string]::new([char]'A', 1MB)) + 'abc')
            $saved = Invoke-Version @('--version-save', $root, 'report.txt', '--new')
            Assert-Version ($saved.Status -eq 0) $saved.Output
            $store = Join-Path $root '.folderflow-versions'
            $manifest = Join-Path $store "files/$firstId/$firstId.ffv"
            $before = [IO.File]::ReadAllText($manifest)
            $chunk = Join-Path $store "chunks/$secondId.bin"
            $hold = $null
            switch ($damage) {
                'missing' { [IO.File]::Delete($chunk) }
                'unreadable' { $hold = [IO.File]::Open($chunk, 'Open', 'Read', 'None') }
                'short' { Write-VersionInput $chunk 'ab' }
                'wrong bytes' { Write-VersionInput $chunk 'abd' }
            }
            try {
                $failed = Invoke-Version @('--version-restore', $root, $firstId, $firstId, '--to', 'partial.dat')
                Assert-Version ($failed.Status -eq 2 -and $failed.Output.Contains("validate restore chunk $secondId") -and
                                !(Test-Path -LiteralPath (Join-Path $root 'partial.dat'))) $failed.Output
                Assert-NoRestoreTemporary $root
            } finally {
                if ($null -ne $hold) { $hold.Dispose() }
            }
            Assert-Version ([IO.File]::ReadAllText($manifest) -ceq $before) 'Failed restore changed the manifest'
        }
    }

    Test-VersionCase 'malformed manifests and inconsistent whole-file fingerprints block restore' {
        $root = New-VersionFixture
        Write-VersionInput (Join-Path $root 'report.txt') 'abc'
        $save = Invoke-Version @('--version-save', $root, 'report.txt', '--new')
        Assert-Version ($save.Status -eq 0) $save.Output
        $manifest = Join-Path $root ".folderflow-versions/files/$firstId/$firstId.ffv"
        $golden = [IO.File]::ReadAllText($manifest)
        [IO.File]::WriteAllText($manifest, 'malformed', [Text.Encoding]::ASCII)
        $malformed = Invoke-Version @('--version-restore', $root, $firstId, $firstId, '--to', 'blocked.dat')
        Assert-Version ($malformed.Status -eq 2 -and $malformed.Output.Contains('version manifest') -and
                        !(Test-Path -LiteralPath (Join-Path $root 'blocked.dat'))) $malformed.Output

        $invalid = $golden.Substring(0, $golden.IndexOf('MANIFEST_FNV64 ')).Replace(
            'FILE_FNV64 e71fa2190541574b', 'FILE_FNV64 0000000000000000') + "MANIFEST_FNV64 3d9750c8112a9c2c`n"
        [IO.File]::WriteAllText($manifest, $invalid, [Text.Encoding]::ASCII)
        $inconsistent = Invoke-Version @('--version-restore', $root, $firstId, $firstId, '--to', 'blocked.dat')
        Assert-Version ($inconsistent.Status -eq 2 -and $inconsistent.Output.Contains('Reconstructed bytes do not match') -and
                        !(Test-Path -LiteralPath (Join-Path $root 'blocked.dat')) -and
                        [IO.File]::ReadAllText($manifest) -ceq $invalid) $inconsistent.Output
        Assert-NoRestoreTemporary $root
    }

    Test-VersionCase 'legacy paths that match the new reserved pattern remain readable' {
        $root = New-VersionFixture
        Write-VersionInput (Join-Path $root 'report.txt') 'abc'
        $save = Invoke-Version @('--version-save', $root, 'report.txt', '--new')
        Assert-Version ($save.Status -eq 0) $save.Output
        $legacy = '._folderflow_restore_0123456789abcdef0123456789abcdef.tmp'
        $manifest = Join-Path $root ".folderflow-versions/files/$firstId/$firstId.ffv"
        $golden = [IO.File]::ReadAllText($manifest)
        $record = $golden.Substring(0, $golden.IndexOf('MANIFEST_FNV64 ')).Replace(
            '"report.txt"', ('"' + $legacy + '"')) + "MANIFEST_FNV64 7e8e4d0ffd1859ca`n"
        [IO.File]::WriteAllText($manifest, $record, [Text.Encoding]::ASCII)
        $list = Invoke-Version @('--version-list', $root, '--path', $legacy)
        $default = Invoke-Version @('--version-restore', $root, $firstId, $firstId)
        $alternative = Invoke-Version @('--version-restore', $root, $firstId, $firstId, '--to', 'recovered.txt')
        Assert-Version ($list.Status -eq 0 -and $list.Output.Contains("Path: $legacy") -and
                        $default.Status -eq 1 -and !(Test-Path -LiteralPath (Join-Path $root $legacy)) -and
                        $alternative.Status -eq 0 -and [IO.File]::ReadAllText((Join-Path $root 'recovered.txt')) -ceq 'abc' -and
                        [IO.File]::ReadAllText($manifest) -ceq $record) ($list.Output + $default.Output + $alternative.Output)
    }

    Test-VersionCase 'restore rejects unsafe and protected destinations or junctions without changing an orphan' {
        $root = New-VersionFixture
        Write-VersionInput (Join-Path $root 'report.txt') 'abc'
        $save = Invoke-Version @('--version-save', $root, 'report.txt', '--new')
        Assert-Version ($save.Status -eq 0) $save.Output
        $reserved = '._FOLDERFLOW_RESTORE_0123456789ABCDEF0123456789ABCDEF.TMP'
        $orphan = Join-Path $root $reserved
        Write-VersionInput $orphan 'untouched'
        foreach ($invalid in @('../outside.txt', 'report.txt:stream', 'nul.txt', 'trailing. ', 'missing/output.txt',
                                '.FOLDERFLOW-VERSIONS/chunks/output.txt', ".git/output.txt",
                                '._folderflow_restore_bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb.tmp', $reserved)) {
            $failed = Invoke-Version @('--version-restore', $root, $firstId, $firstId, '--to', $invalid)
            Assert-Version ($failed.Status -eq 1) "Accepted unsafe destination: $invalid. $($failed.Output)"
        }
        $scan = Invoke-Version @('--scan', $root)
        $quarantine = Invoke-Version @('--quarantine', $root, $reserved) 'YES'
        Assert-Version ($scan.Status -eq 0 -and $scan.Output.Contains('Total Files: 1') -and
                        $quarantine.Status -eq 1 -and [IO.File]::ReadAllText($orphan) -ceq 'untouched') ($scan.Output + $quarantine.Output)
        $outside = New-VersionFixture
        $junction = Join-Path $root 'junction'
        try { $null = New-Item -ItemType Junction -Path $junction -Target $outside }
        catch { throw [System.NotSupportedException]::new('Could not create the disposable Windows junction.') }
        try {
            $blocked = Invoke-Version @('--version-restore', $root, $firstId, $firstId, '--to', 'junction/output.txt')
            Assert-Version ($blocked.Status -eq 1 -and @(Get-ChildItem -LiteralPath $outside -Force).Count -eq 0) $blocked.Output
        } finally {
            [IO.Directory]::Delete($junction, $false)
        }
    }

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
        Assert-Version ($third.Status -eq 0 -and $third.Output.Contains("Chunk: $firstId ") -and
                        $third.Output.Contains("Chunk: $secondId ")) 'An identical capture failed to reuse the original IDs'
        Assert-ChunkReferences (Invoke-Version @('--version-chunks', $root)) @(
            "Chunk: $firstId | Bytes: 1048576 | References: 2"
            "Chunk: $secondId | Bytes: 3 | References: 2")
    }

    Test-VersionCase 'repeat references, partial edits and separate histories share chunks across invocations' {
        $root = New-VersionFixture
        $source = Join-Path $root 'report.txt'
        $block = [string]::new([char]'A', 1MB)
        Write-VersionInput $source ($block + $block + 'abc')
        $first = Invoke-Version @('--version-save', $root, 'report.txt', '--new')
        Assert-Version ($first.Status -eq 0) $first.Output
        $ordered = @($first.Output -split "`n" | Where-Object { $_ -clike 'Chunk: *' })
        Assert-Version ($ordered.Count -eq 3 -and $ordered[0] -ceq $ordered[1] -and
                        $ordered[2].StartsWith("Chunk: $secondId 3 ")) 'The first manifest did not retain two references to the same block'
        Assert-ChunkReferences (Invoke-Version @('--version-chunks', $root)) @(
            "Chunk: $firstId | Bytes: 1048576 | References: 2"
            "Chunk: $secondId | Bytes: 3 | References: 1")

        $copy = Join-Path $root 'copy.txt'
        [IO.File]::Copy($source, $copy)
        $secondHistory = Invoke-Version @('--version-save', $root, 'copy.txt', '--new')
        Assert-Version ($secondHistory.Status -eq 0 -and $secondHistory.Output.Contains("File ID: $secondId")) $secondHistory.Output
        Write-VersionInput $source ($block + $block + 'def')
        $edit = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
        Assert-Version ($edit.Status -eq 0 -and $edit.Output.Contains('Chunk: 0000000000000003 3 ')) $edit.Output
        $show = Invoke-Version @('--version-show', $root, $firstId, $secondId)
        $editedRows = @($show.Output -split "`n" | Where-Object { $_ -clike 'Chunk: *' })
        Assert-Version ($show.Status -eq 0 -and $editedRows.Count -eq 3 -and
                        $editedRows[0] -ceq $ordered[0] -and $editedRows[1] -ceq $ordered[1] -and
                        $editedRows[2].StartsWith('Chunk: 0000000000000003 3 ')) $show.Output
        $metadata = Invoke-Version @('--version-save', $root, 'copy.txt', '--file-id', $secondId, '--metadata-only')
        Write-VersionInput (Join-Path $root 'empty.txt') ''
        $empty = Invoke-Version @('--version-save', $root, 'empty.txt', '--new')
        Assert-Version ($metadata.Status -eq 0 -and $empty.Status -eq 0 -and $empty.Output.Contains('Chunks: 0')) ($metadata.Output + $empty.Output)
        Assert-ChunkReferences (Invoke-Version @('--version-chunks', $root)) @(
            "Chunk: $firstId | Bytes: 1048576 | References: 6"
            "Chunk: $secondId | Bytes: 3 | References: 2"
            'Chunk: 0000000000000003 | Bytes: 3 | References: 1')
        Assert-Version (@(Get-ChildItem -LiteralPath (Join-Path $root '.folderflow-versions/chunks') -File).Count -eq 3) 'Only three distinct objects should exist'
    }

    Test-VersionCase 'identical physical chunks from Phase 5.2 are preserved and counted separately' {
        $root = New-VersionFixture
        Write-VersionInput (Join-Path $root 'report.txt') 'abc'
        $first = Invoke-Version @('--version-save', $root, 'report.txt', '--new')
        Assert-Version ($first.Status -eq 0) $first.Output
        $store = Join-Path $root '.folderflow-versions'
        $history = Join-Path $store "files/$firstId"
        $firstRecord = Join-Path $history "$firstId.ffv"
        $old = [IO.File]::ReadAllText($firstRecord)
        $legacy = @('FOLDERFLOW_VERSION 1', "FILE $firstId", "VERSION $secondId", 'PATH "report.txt"',
                    'NAME "report.txt"', 'SIZE 3', 'MTIME_FILETIME 134417772000000000', 'CONTENT CHUNKED',
                    'CHUNK_SIZE 1048576', 'CHUNKS 1', "CHUNK $secondId 3 e71fa2190541574b",
                    'FILE_FNV64 e71fa2190541574b', 'END', 'MANIFEST_FNV64 2d9d14790f2556fc', '') -join "`n"
        $legacyPath = Join-Path $history "$secondId.ffv"
        $legacyChunk = Join-Path $store "chunks/$secondId.bin"
        Write-VersionInput $legacyChunk 'abc'
        [IO.File]::WriteAllText($legacyPath, $legacy, [Text.Encoding]::ASCII)
        $third = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
        Assert-Version ($third.Status -eq 0 -and $third.Output.Contains("Chunk: $firstId ") -and
                        [IO.File]::ReadAllText($firstRecord) -ceq $old -and
                        [IO.File]::ReadAllText($legacyPath) -ceq $legacy -and
                        [IO.File]::ReadAllText($legacyChunk) -ceq 'abc' -and
                        @(Get-ChildItem -LiteralPath (Join-Path $store 'chunks') -File).Count -eq 2) $third.Output
        Assert-ChunkReferences (Invoke-Version @('--version-chunks', $root)) @(
            "Chunk: $firstId | Bytes: 3 | References: 2"
            "Chunk: $secondId | Bytes: 3 | References: 1")
    }

    Test-VersionCase 'existing orphan objects and incomplete staging files are retained without reusing IDs' {
        $root = New-SavedFixture
        $store = Join-Path $root '.folderflow-versions'
        $chunks = (New-Item -ItemType Directory -Path (Join-Path $store 'chunks')).FullName
        $orphan = Join-Path $chunks '0000000000000005.bin'
        $partial = Join-Path $store 'staging/stage-0123456789abcdef0123456789abcdef.tmp'
        Write-VersionInput $orphan 'abc'
        Write-VersionInput $partial 'incomplete'
        $saved = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
        Assert-Version ($saved.Status -eq 0 -and $saved.Output.Contains('Chunk: 0000000000000006 ') -and
                        [IO.File]::ReadAllText($orphan) -ceq 'abc' -and
                        [IO.File]::ReadAllText($partial) -ceq 'incomplete') $saved.Output
        $max = Join-Path $chunks 'ffffffffffffffff.bin'
        Write-VersionInput $max 'maximum'
        $reuse = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
        Assert-Version ($reuse.Status -eq 0 -and $reuse.Output.Contains('Chunk: 0000000000000006 ')) $reuse.Output
        Write-VersionInput (Join-Path $root 'report.txt') 'xyz'
        $failed = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
        Assert-Version ($failed.Status -eq 2 -and $failed.Output.Contains('range exhausted') -and
                        [IO.File]::ReadAllText($max) -ceq 'maximum' -and
                        @(Get-ChildItem -LiteralPath (Join-Path $store "files/$firstId") -File).Count -eq 3) $failed.Output
        Assert-ChunkReferences (Invoke-Version @('--version-chunks', $root)) @(
            'Chunk: 0000000000000006 | Bytes: 3 | References: 2')
    }

    Test-VersionCase 'missing payload blocks saves while list still reports the captured manifest' {
        $root = New-SavedFixture
        $null = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
        $chunk = Join-Path $root ".folderflow-versions/chunks/$firstId.bin"
        [IO.File]::Delete($chunk)
        $listing = Invoke-Version @('--version-list', $root)
        $report = Invoke-Version @('--version-chunks', $root)
        $failed = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
        Assert-Version ($listing.Status -eq 0 -and $listing.Output.Contains('payload not checked') -and
                        $report.Status -eq 0 -and $report.Output.Contains('Logical chunk references: 1') -and
                        $report.Output.Contains('Referenced chunk files present: 0') -and
                        $report.Output.Contains('Missing referenced chunk files: 1') -and
                        $report.Output.Contains('Total chunk payload bytes (file lengths): 0') -and
                        $failed.Status -eq 2 -and $failed.Output.Contains('chunk objects are missing')) ($listing.Output + $failed.Output)
    }

    Test-VersionCase 'chunk report separates logical references and physical file lengths' {
        $root = New-VersionFixture
        Write-VersionInput (Join-Path $root 'report.txt') 'abc'
        $first = Invoke-Version @('--version-save', $root, 'report.txt', '--new')
        $second = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
        Assert-Version ($first.Status -eq 0 -and $second.Status -eq 0) ($first.Output + $second.Output)
        $store = Join-Path $root '.folderflow-versions'
        $referenced = Join-Path $store "chunks/$firstId.bin"
        $orphan = Join-Path $store "chunks/$secondId.bin"
        $partial = Join-Path $store 'staging/stage-0123456789abcdef0123456789abcdef.tmp'
        Write-VersionInput $referenced 'ab'
        Write-VersionInput $orphan 'orphan'
        Write-VersionInput $partial 'unfinished'
        $report = Invoke-Version @('--version-chunks', $root)
        Assert-ChunkReferences $report @("Chunk: $firstId | Bytes: 3 | References: 2")
        $expected = @(
            'Committed chunk references (payloads not checked):'
            'Logical chunk references: 2'
            'Referenced chunk IDs: 1'
            'Referenced chunk files present: 1'
            'Missing referenced chunk files: 0'
            'Referenced chunk files with length mismatch: 1'
            'Orphan chunk files: 1'
            'Referenced payload bytes (file lengths): 2'
            'Orphan payload bytes (file lengths): 6'
            'Total chunk payload bytes (file lengths): 8')
        $actual = $report.Output -split "`n"
        foreach ($line in $expected) {
            Assert-Version ($actual -ccontains $line) "Missing report line: $line. $($report.Output)"
        }
        Assert-Version ([IO.File]::ReadAllText($referenced) -ceq 'ab' -and
                        [IO.File]::ReadAllText($orphan) -ceq 'orphan' -and
                        [IO.File]::ReadAllText($partial) -ceq 'unfinished') 'The report changed the store'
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
            $report = Invoke-Version @('--version-chunks', $root)
            $failed = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
            Assert-Version ($list.Status -eq 0 -and $failed.Status -eq 2 -and
                            $report.Status -eq 0 -and $report.Output.Contains('Referenced chunk files present: 1') -and
                            $failed.Output.Contains('Invalid or unreadable chunk object') -and
                            @(Get-ChildItem -LiteralPath $history -File).Count -eq 2 -and
                            @(Get-ChildItem -LiteralPath (Join-Path $store 'chunks') -File).Count -eq 1) ($list.Output + $failed.Output)
        } finally {
            $hold.Dispose()
        }
        $retry = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
        Assert-Version ($retry.Status -eq 0 -and $retry.Output.Contains('Version: 0000000000000003') -and
                        $retry.Output.Contains("Chunk: $firstId ") -and
                        [IO.File]::ReadAllText($record) -ceq $before -and
                        [IO.File]::ReadAllText($chunk) -ceq 'abc') $retry.Output
    }

    Test-VersionCase 'a same-length corrupt candidate stops the save and is kept for inspection' {
        $root = New-VersionFixture
        Write-VersionInput (Join-Path $root 'report.txt') 'abc'
        $first = Invoke-Version @('--version-save', $root, 'report.txt', '--new')
        Assert-Version ($first.Status -eq 0) $first.Output
        $store = Join-Path $root '.folderflow-versions'
        $chunk = Join-Path $store "chunks/$firstId.bin"
        $manifest = Join-Path $store "files/$firstId/$firstId.ffv"
        $old = [IO.File]::ReadAllText($manifest)
        Write-VersionInput $chunk 'abd'
        $failed = Invoke-Version @('--version-save', $root, 'report.txt', '--file-id', $firstId)
        Assert-Version ($failed.Status -eq 2 -and $failed.Output.Contains("Could not validate candidate chunk $firstId") -and
                        [IO.File]::ReadAllText($chunk) -ceq 'abd' -and
                        [IO.File]::ReadAllText($manifest) -ceq $old -and
                        !(Test-Path -LiteralPath (Join-Path $store "files/$firstId/$secondId.ffv")) -and
                        @(Get-ChildItem -LiteralPath (Join-Path $store 'chunks') -File).Count -eq 1) $failed.Output
        Assert-ChunkReferences (Invoke-Version @('--version-chunks', $root)) @(
            "Chunk: $firstId | Bytes: 3 | References: 1")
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
