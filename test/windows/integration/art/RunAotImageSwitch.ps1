param(
    [Parameter(Mandatory)][string]$SourceRuntime,
    [Parameter(Mandatory)][string]$Apk,
    [Parameter(Mandatory)][string]$ImageA,
    [Parameter(Mandatory)][string]$ImageB,
    [Parameter(Mandatory)][string]$Output,
    [string]$TestRoot,
    [switch]$SoftwareRendering,
    [switch]$SeparatePackageRegistries,
    [ValidateSet('x86_64', 'arm64')][string]$InstructionSet = 'x86_64',
    [int]$TimeoutSeconds = 1800
)
$ErrorActionPreference = 'Stop'
$repository = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../../..'))
if (!$TestRoot) { $TestRoot = Join-Path $repository 'bin/x64/DebugTest' }
$testRoot = [IO.Path]::GetFullPath($TestRoot).TrimEnd('\', '/')
if (!$testRoot.StartsWith((Join-Path $repository 'bin') + '\', [StringComparison]::OrdinalIgnoreCase)) {
    throw 'The test root must be inside this repository''s bin directory'
}
$destination = [IO.Path]::GetFullPath($Output).TrimEnd('\', '/')
if (!$destination.StartsWith($testRoot + '\', [StringComparison]::OrdinalIgnoreCase)) {
    throw "AOT image-switch outputs must be under $testRoot"
}
if (Test-Path -LiteralPath $destination) { throw 'Use a fresh output directory for the cold A/B/A test' }
[IO.Directory]::CreateDirectory($destination) | Out-Null
$inputs = Join-Path $destination 'inputs'
$runtime = Join-Path $destination 'runtime'
$data = Join-Path $destination 'profile'
foreach ($directory in @($inputs, $runtime, $data, (Join-Path $destination 'temp'))) {
    [IO.Directory]::CreateDirectory($directory) | Out-Null
}
$samples = [ordered]@{}
foreach ($sample in @(@('apk', $Apk, 'application.apk'), @('A', $ImageA, 'image-a.img'), @('B', $ImageB, 'image-b.img'))) {
    $source = (Resolve-Path -LiteralPath $sample[1]).Path
    $target = Join-Path $inputs $sample[2]
    Copy-Item -LiteralPath $source -Destination $target
    $samples[$sample[0]] = [ordered]@{source=$source; path=$target; sha256=(Get-FileHash -LiteralPath $target).Hash}
}
if ($samples.A.sha256 -eq $samples.B.sha256) { throw 'Two distinct system images are required' }
foreach ($name in @('StoneClient.exe', 'StoneService.exe', 'StoneArtCompiler.exe', 'StoneImageTool.exe', 'stone-art-runtime.jar')) {
    Copy-Item -LiteralPath (Join-Path $SourceRuntime $name) -Destination $runtime
}
Get-ChildItem -LiteralPath $SourceRuntime -Filter '*.dll' -File | Copy-Item -Destination $runtime
Copy-Item -LiteralPath (Join-Path $SourceRuntime 'settings') -Destination $runtime -Recurse

function SnapshotCache {
    $cache = Join-Path $data ('data/dalvik-cache/stone-apk')
    $result = [ordered]@{}
    foreach ($marker in @(Get-ChildItem -LiteralPath $cache -Recurse -Filter '*.stone-aot' -File -ErrorAction SilentlyContinue)) {
        if ($marker.Directory.Name -ne $InstructionSet) { throw 'Unexpected cache ISA' }
        $oat = $marker.FullName.Substring(0, $marker.FullName.Length - '.stone-aot'.Length)
        $vdex = [IO.Path]::ChangeExtension($oat, '.vdex')
        foreach ($file in @($oat, $vdex, $marker.FullName)) {
            $item = Get-Item -LiteralPath $file
            $result[$file] = [ordered]@{sha256=(Get-FileHash -LiteralPath $file).Hash; ticks=$item.LastWriteTimeUtc.Ticks}
        }
    }
    return $result
}
function AssertUnchanged($Expected, $Actual) {
    foreach ($key in $Expected.Keys) {
        if (!$Actual.Contains($key) -or $Expected[$key].sha256 -ne $Actual[$key].sha256 -or
                $Expected[$key].ticks -ne $Actual[$key].ticks) {
            throw "Cached artifact was replaced or removed: $key"
        }
    }
}
function MoveTestRegistry([string]$Source, [string]$Target) {
    foreach ($path in @($Source, $Target)) {
        if (![IO.Path]::GetFullPath($path).StartsWith($destination + '\', [StringComparison]::OrdinalIgnoreCase)) {
            throw 'Package-registry fixture paths must remain inside the test output'
        }
    }
    if (Test-Path -LiteralPath $Target) { throw "Registry fixture already exists: $Target" }
    if ((Get-Item -LiteralPath $Source -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw 'Package-registry fixture must not be a reparse point'
    }
    [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($Target)) | Out-Null
    Move-Item -LiteralPath $Source -Destination $Target
}
$previous = @{}
foreach ($name in @('TEMP', 'TMP', 'LOCALAPPDATA', 'STONE_LOG_DIRECTORY', 'STONE_ART_DIAGNOSTICS',
        'STONE_ART_BOOT_AOT', 'STONE_ART_APK_AOT_FILTER', 'STONE_ART_AOT_PROFILE_SYSTEM', 'STONE_ART_SOFTWARE_RENDERING')) {
    $previous[$name] = [Environment]::GetEnvironmentVariable($name, 'Process')
}
$executables = [ordered]@{}
foreach ($name in @('StoneClient.exe', 'StoneArtCompiler.exe', 'stone-art-runtime.jar')) {
    $executables[$name] = (Get-FileHash -LiteralPath (Join-Path $runtime $name)).Hash
}
$report = [ordered]@{
    samples=$samples; executables=$executables; host=$env:PROCESSOR_ARCHITECTURE
    windows=[Environment]::OSVersion.VersionString; isa=$InstructionSet
    apkAot='speed'; javaJit=$true; bootAot=$false; diagnostics=$true
    shutdown='test-service-request'
    separatePackageRegistries=[bool]$SeparatePackageRegistries
    softwareRendering=($SoftwareRendering -or $env:STONE_ART_SOFTWARE_RENDERING -eq '1')
    stages=@(); outcome='running'
}
try {
    $env:TEMP = $env:TMP = Join-Path $destination 'temp'
    $env:LOCALAPPDATA = Join-Path $destination 'local'
    $env:STONE_LOG_DIRECTORY = Join-Path $destination 'Logs'
    $env:STONE_ART_DIAGNOSTICS = '1'
    if ($SoftwareRendering) { $env:STONE_ART_SOFTWARE_RENDERING = '1' }
    $env:STONE_ART_BOOT_AOT = $null
    $env:STONE_ART_APK_AOT_FILTER = $null
    $env:STONE_ART_AOT_PROFILE_SYSTEM = $null
    $original = $null
    foreach ($stage in @('A1', 'B', 'A2')) {
        if ($SeparatePackageRegistries) {
            $registry = Join-Path $data 'data/system/stone-packages'
            if ($stage -eq 'B') {
                MoveTestRegistry $registry (Join-Path $destination 'package-registries/A')
            } elseif ($stage -eq 'A2') {
                MoveTestRegistry $registry (Join-Path $destination 'package-registries/B')
                MoveTestRegistry (Join-Path $destination 'package-registries/A') $registry
            }
        }
        $image = if ($stage -eq 'B') { $samples.B.path } else { $samples.A.path }
        & (Join-Path $PSScriptRoot 'RunLaunch.ps1') -Runtime (Join-Path $runtime 'StoneClient.exe') `
            -Apk $samples.apk.path -SystemImage $image -DataDirectory $data -EnableAot -EnableJit `
            -WarmWithoutJdk -SkipDuplicate -ShutdownService -ExpectedAotInstructionSet $InstructionSet `
            -TimeoutSeconds $TimeoutSeconds -ObserveSeconds 10 `
            -ReadyMarkers @('[win32] first Android native frame painted')
        $stageLogs = Join-Path $destination $stage
        Copy-Item -LiteralPath (Join-Path $data 'launch-test') -Destination $stageLogs -Recurse
        $diagnostics = Join-Path $data 'data/stone-diagnostics'
        if (Test-Path -LiteralPath $diagnostics) {
            Copy-Item -LiteralPath $diagnostics -Destination (Join-Path $stageLogs 'diagnostics') -Recurse
        }
        $log = Get-Content -LiteralPath (Join-Path $stageLogs 'launch.stderr.txt') -Raw
        $snapshot = SnapshotCache
        if ($stage -eq 'A2') {
            if ($log -notmatch '\[art-aot\] reused ' -or $log -match '\[art-aot\] compiling ') {
                throw 'Returning to image A did not reuse its APK AOT cache'
            }
            AssertUnchanged $afterB $snapshot
        } else {
            if ($log -notmatch '\[art-aot\] compiled ') { throw "Expected cold compilation for $stage" }
            if ($stage -eq 'A1') {
                if ($snapshot.Count -ne 3) { throw 'Expected one APK cache after A1' }
                $original = $snapshot
            } else {
                AssertUnchanged $original $snapshot
                if ($snapshot.Count -ne 6) { throw 'Expected two isolated APK caches after B' }
                $afterB = $snapshot
            }
        }
        $report.stages += [ordered]@{name=$stage; cache=$snapshot; logs=$stageLogs}
        $report | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath (Join-Path $destination 'result.json')
    }
    $report.outcome = 'passed'
} catch {
    $report.outcome = 'failed'
    $report.failure = $_.Exception.Message
    throw
} finally {
    $stop = Start-Process -FilePath (Join-Path $runtime 'StoneService.exe') -ArgumentList '--stop-service' `
        -WorkingDirectory $runtime -WindowStyle Hidden -PassThru `
        -RedirectStandardOutput (Join-Path $destination 'shutdown.stdout.txt') `
        -RedirectStandardError (Join-Path $destination 'shutdown.stderr.txt')
    $null = $stop.Handle
    try {
        if (!$stop.WaitForExit(15000)) {
            $stop.Kill()
            $null = $stop.WaitForExit(5000)
            $report.outcome = 'failed'
            $report.failure = 'Test runtime shutdown timed out'
        } elseif ($stop.ExitCode) {
            $report.outcome = 'failed'
            $report.failure = "Test runtime shutdown failed: $($stop.ExitCode)"
        }
    } finally { $stop.Dispose() }
    $report | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath (Join-Path $destination 'result.json')
    foreach ($name in $previous.Keys) { [Environment]::SetEnvironmentVariable($name, $previous[$name], 'Process') }
    if ($report.outcome -ne 'passed') { throw $report.failure }
}
Write-Output "PASS: real APK A/B/A executable AOT acceptance; both caches retained and A reused without compilation: $destination"
