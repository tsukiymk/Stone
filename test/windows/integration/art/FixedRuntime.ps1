# All ART UI/background runs share executable paths. Profiles and logs remain per run.
function Find-StoneClientLog([string]$RuntimeDirectory, [int]$ProcessId) {
    # Filenames identify applications and time; process identity stays in records.
    Get-ChildItem -LiteralPath (Join-Path $RuntimeDirectory 'Logs/StoneClient/Applications') -Filter '*.log' -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending |
        Where-Object { Select-String -LiteralPath $_.FullName -SimpleMatch "[p-$ProcessId]" -Quiet -ErrorAction SilentlyContinue } |
        Select-Object -First 1
}

function New-StoneTestRuntime([string]$SourceRuntime,[string]$OutputDirectory,
    [ValidatePattern('^windows-runtime(?:-[a-z0-9]+)*$')][string]$RuntimeName='windows-runtime') {
    $repository=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../../..')).TrimEnd('\','/')
    $source=[IO.Path]::GetFullPath($SourceRuntime).TrimEnd('\','/')
    $debugRoot=Join-Path $repository 'bin/x64/Debug'
    if (![string]::Equals($source,$debugRoot,[StringComparison]::OrdinalIgnoreCase)) {
        throw 'ART tests require the x64 Debug runtime from bin/x64/Debug'
    }
    $output=[IO.Path]::GetFullPath($OutputDirectory)
    $testRoot=Join-Path $repository 'bin/x64/DebugTest'
    if (!$output.StartsWith($testRoot+'\',[StringComparison]::OrdinalIgnoreCase)) {
        throw 'ART test output must be inside bin/x64/DebugTest'
    }
    $directory=Join-Path $testRoot $RuntimeName
    $identity='Stone shared Windows test runtime: '+$repository
    $marker=Join-Path $directory '.stone-test-runtime'
    if (!(Test-Path -LiteralPath $marker)) {
        if ((Test-Path -LiteralPath $directory) -and @(Get-ChildItem -LiteralPath $directory -Force).Count) { throw 'Shared test runtime is not marked as owned' }
        [IO.Directory]::CreateDirectory($directory) | Out-Null
        [IO.File]::WriteAllText($marker,$identity)
    }
    if ([IO.File]::ReadAllText($marker) -cne $identity) { throw 'Shared test runtime ownership mismatch' }
    $lease=[IO.File]::Open((Join-Path $directory '.runtime-lock'),[IO.FileMode]::OpenOrCreate,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None)
    $previousLocal=$env:LOCALAPPDATA; $previousLogs=$env:STONE_LOG_DIRECTORY
    try {
        $env:LOCALAPPDATA=Join-Path $output 'local'
        $env:STONE_LOG_DIRECTORY=Join-Path $directory 'Logs'
        foreach ($process in @(Get-Process StoneClient,StoneService -ErrorAction SilentlyContinue)) {
            try {
                if ($process.Path -and [string]::Equals([IO.Path]::GetDirectoryName($process.Path),$directory,[StringComparison]::OrdinalIgnoreCase)) {
                    throw 'The shared test runtime still has an active process; finish its cleanup before starting another run'
                }
            } finally { $process.Dispose() }
        }
        foreach ($name in @('StoneService.exe','StoneClient.exe','StoneArtCompiler.exe','stone-art-runtime.jar','StoneImageTool.exe')) {
            Copy-StoneTestFile (Join-Path $SourceRuntime $name) (Join-Path $directory $name)
        }
        foreach ($library in Get-ChildItem -LiteralPath $SourceRuntime -Filter '*.dll' -File) {
            Copy-StoneTestFile $library.FullName (Join-Path $directory $library.Name)
        }
        $settings=Join-Path $directory 'settings'; $target=(Resolve-Path -LiteralPath (Join-Path $SourceRuntime 'settings')).Path
        if (Test-Path -LiteralPath $settings) {
            $item=Get-Item -LiteralPath $settings -Force
            if ($item.LinkType -ne 'Junction') { throw 'Shared settings path must be an owned junction' }
            if (![string]::Equals([string]@($item.Target)[0],$target,[StringComparison]::OrdinalIgnoreCase)) {
                [IO.Directory]::Delete($settings) # Remove the junction itself, without traversing its target.
            }
        }
        if (!(Test-Path -LiteralPath $settings)) { New-Item -ItemType Junction -Path $settings -Target $target | Out-Null }
        # A fixed Service path has one profile catalog. Clear only its own state
        # before a new run, so old fixtures cannot wake during an unrelated test.
        $stdout=Join-Path $OutputDirectory 'runtime-profile-store.txt'
        $query=Start-Process (Join-Path $directory 'StoneService.exe') -ArgumentList '--profile-store' -WorkingDirectory $directory -WindowStyle Hidden -PassThru `
            -RedirectStandardOutput $stdout -RedirectStandardError (Join-Path $OutputDirectory 'runtime-profile-store.stderr.txt')
        $null=$query.Handle
        try {
            if (!$query.WaitForExit(15000)) { $query.Kill(); $null=$query.WaitForExit(5000); throw 'Shared test Service state query timed out' }
            if ($query.ExitCode -ne 0) { throw 'Cannot locate shared test Service state' }
        }
        finally { $query.Dispose() }
        $catalog=[IO.Path]::GetFullPath([IO.File]::ReadAllText($stdout).Trim())
        $boundary=[IO.Path]::GetFullPath((Join-Path $env:LOCALAPPDATA 'Trebledot Productions/Stone/Service')).TrimEnd('\')+'\'
        if (!$catalog.StartsWith($boundary,[StringComparison]::OrdinalIgnoreCase) -or [IO.Path]::GetFileName($catalog) -ne 'job-profiles.bin') { throw 'Unexpected shared test state path' }
        foreach ($name in @('job-profiles.bin','pending-intents.json')) {
            $path=Join-Path ([IO.Path]::GetDirectoryName($catalog)) $name
            if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path -Force }
        }
        return [pscustomobject]@{Directory=$directory;Lease=$lease;PreviousLocal=$previousLocal;PreviousLogs=$previousLogs}
    } catch { $lease.Dispose(); $env:LOCALAPPDATA=$previousLocal; $env:STONE_LOG_DIRECTORY=$previousLogs; throw }
}

function Close-StoneTestRuntime($Runtime) {
    try { $Runtime.Lease.Dispose() }
    finally { $env:LOCALAPPDATA=$Runtime.PreviousLocal; $env:STONE_LOG_DIRECTORY=$Runtime.PreviousLogs }
}

function Copy-StoneTestFile([string]$Source,[string]$Destination) {
    # Windows can briefly retain an image section after process exit or a file
    # scan. Active test processes were checked above; bound the remaining wait.
    $deadline=[DateTime]::UtcNow.AddSeconds(3)
    while ($true) {
        try { Copy-Item -LiteralPath $Source -Destination $Destination -Force -ErrorAction Stop; return }
        catch [IO.IOException] {
            if ([DateTime]::UtcNow -ge $deadline) { throw }
            Start-Sleep -Milliseconds 100
        }
    }
}
