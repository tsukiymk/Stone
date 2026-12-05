param(
    [Parameter(Mandatory)][string]$Runtime,
    [Parameter(Mandatory)][string]$Apk,
    [Parameter(Mandatory)][string]$SystemImage,
    [Parameter(Mandatory)][string]$DataDirectory,
    [switch]$WarmWithoutJdk,
    [switch]$EnableAot,
    [switch]$EnableJit,
    [switch]$EnableBootAot,
    [switch]$EnableNativeBridge,
    [switch]$SkipDuplicate,
    [switch]$ShutdownService,
    [ValidateSet('x86_64', 'arm64')][string]$ExpectedAotInstructionSet = 'x86_64',
    [ValidateSet('speed', 'speed-profile')][string]$ExpectedAotFilter = 'speed',
    [int]$TimeoutSeconds = 180,
    [int]$ExpectedExitCode = 0,
    [ValidateRange(0, 3600)][int]$ObserveSeconds = 0,
    [string[]]$ReadyMarkers = @(),
    [ValidateRange(1, 120)][int]$RetirementTimeoutSeconds = 10,
    [ValidateSet('Hidden', 'Normal')][string]$ClientWindowStyle = 'Hidden'
)
$ErrorActionPreference = 'Stop'
$runtimePath = (Resolve-Path -LiteralPath $Runtime).Path
$apkPath = (Resolve-Path -LiteralPath $Apk).Path
$imagePath = (Resolve-Path -LiteralPath $SystemImage).Path
$dataPath = [IO.Path]::GetFullPath($DataDirectory)
[IO.Directory]::CreateDirectory($dataPath) | Out-Null
$logs = Join-Path $dataPath 'launch-test'
[IO.Directory]::CreateDirectory($logs) | Out-Null
if (-not ('StoneArtLaunchWindow' -as [type])) { Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class StoneArtLaunchWindow {
    [DllImport("user32.dll", CharSet=CharSet.Unicode)]
    public static extern int GetClassName(IntPtr window, StringBuilder name, int capacity);
    [DllImport("user32.dll")]
    public static extern bool PostMessage(IntPtr window, uint message, IntPtr wparam, IntPtr lparam);
}
'@
}
$originalJava = $env:JAVA_HOME
$originalLogs = $env:STONE_LOG_DIRECTORY
$originalBootAot = $env:STONE_ART_BOOT_AOT
if ($EnableBootAot) { $env:STONE_ART_BOOT_AOT = '1' }
$bootAot = $env:STONE_ART_BOOT_AOT -eq '1'
if ($WarmWithoutJdk) { $env:JAVA_HOME = Join-Path $dataPath 'deliberately-missing-jdk' }
$arguments = '--apk "{0}" --data-dir "{1}" --system-image "{2}"' -f $apkPath, $dataPath, $imagePath
if ($EnableAot) { $arguments += ' --enable-aot' }
if ($EnableJit) { $arguments += ' --enable-jit' }
if ($EnableNativeBridge) { $arguments += ' --enable-native-bridge' }
$errorLog = Join-Path $logs 'launch.stderr.txt'
$process = $null
$timings=[ordered]@{windowReadyMs=$null;readinessMs=$null;vmReadyMs=$null;apkEntryMs=$null;firstFrameMs=$null;warmWithoutJdk=[bool]$WarmWithoutJdk;outcome='starting';forcedTermination=$false;observation='polled log, upper-bound milliseconds';startPoint='before Start-Process'}
$timings.bootAot=$bootAot
$timings.nativeBridge=[bool]$EnableNativeBridge
$timings.retirementTimeoutSeconds=$RetirementTimeoutSeconds
$timings.clientWindowStyle=$ClientWindowStyle
$nativeDiskCache=$env:STONE_ARM64_DISK_CACHE -eq '1' -and $env:STONE_ARM64_BLOCK_JIT -eq '1' -and
    ($EnableNativeBridge -or $ExpectedAotInstructionSet -eq 'arm64')
$timings.nativeDiskCache=$nativeDiskCache
function SaveLaunchTiming {
    $path=Join-Path $logs 'launch-timing.json'
    $temporary=Join-Path $logs ("launch-timing.$PID.tmp")
    try {
        [IO.File]::WriteAllText($temporary,($timings|ConvertTo-Json -Depth 4)+[Environment]::NewLine,[Text.UTF8Encoding]::new($true))
        for($attempt=0;;++$attempt){
            try {
                if([IO.File]::Exists($path)){
                    # PowerShell 5 requires NullString for a real null backup path.
                    [IO.File]::Replace($temporary,$path,[NullString]::Value)
                }else{
                    [IO.File]::Move($temporary,$path)
                }
                return
            }catch [IO.IOException]{
                if($attempt -ge 9){throw}
                Start-Sleep -Milliseconds 20
            }
        }
    }finally{
        if([IO.File]::Exists($temporary)){[IO.File]::Delete($temporary)}
    }
}
function ObserveLaunchTiming {
    if(!(Test-Path -LiteralPath $errorLog)){return}
    $markers=@{vmReadyMs='[art] JNI_CreateJavaVM ready';apkEntryMs='Stone: starting the original APK on image ART';firstFrameMs=@('[win32] first Android native frame painted','[win32-gpu] first DXGI GPU frame')}
    $changed=$false
    foreach($key in $markers.Keys){
        if($null -eq $timings[$key] -and (Select-String -LiteralPath $errorLog -SimpleMatch $markers[$key] -Quiet)){
            $timings[$key]=$launchClock.ElapsedMilliseconds;$changed=$true
            if($key -eq 'firstFrameMs') {
                $timings.firstFrameCpuMs=$process.TotalProcessorTime.TotalMilliseconds
                $timings.firstFramePeakWorkingSetBytes=$process.PeakWorkingSet64
            }
        }
    }
    if($changed){SaveLaunchTiming}
}
function AssertLaunchStartup {
    if ((Test-Path -LiteralPath $errorLog) -and
            (Get-Content -LiteralPath $errorLog -Tail 12 | Select-String -SimpleMatch 'Stone: ART application startup or execution failed' -Quiet)) {
        throw "ART application startup failed. See $errorLog"
    }
}
try {
    $env:STONE_LOG_DIRECTORY = Join-Path $logs 'Logs'
    $launchClock = [Diagnostics.Stopwatch]::StartNew()
    $process = Start-Process -FilePath $runtimePath -ArgumentList $arguments -PassThru -WindowStyle $ClientWindowStyle `
        -RedirectStandardError $errorLog -RedirectStandardOutput (Join-Path $logs 'launch.stdout.txt')
    $null = $process.Handle
    $timings.processId=$process.Id;$timings.processStartedUtc=$process.StartTime.ToUniversalTime().ToString('o');SaveLaunchTiming
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    $window = [IntPtr]::Zero
    while ([DateTime]::UtcNow -lt $deadline) {
        ObserveLaunchTiming
        AssertLaunchStartup
        $process.Refresh()
        if ($process.HasExited) { throw "ART launch exited before opening its window. See $errorLog" }
        $window = $process.MainWindowHandle
        if ($window -ne [IntPtr]::Zero) {
            $windowClass = [Text.StringBuilder]::new(256)
            [void][StoneArtLaunchWindow]::GetClassName($window, $windowClass, 256)
            if ($windowClass.ToString() -eq 'Stone.Windows.Runtime') { break }
            if ($windowClass.ToString() -ne 'Stone.LaunchScreen') { throw "Unexpected ART window class: $windowClass" }
            $window = [IntPtr]::Zero
        }
        Start-Sleep -Milliseconds 100
    }
    if ($window -eq [IntPtr]::Zero) { throw "ART window startup timed out. See $errorLog" }
    $windowReadyMs=$launchClock.ElapsedMilliseconds
    $timings.windowReadyMs=$windowReadyMs;SaveLaunchTiming
    $name = [Text.StringBuilder]::new(256)
    [void][StoneArtLaunchWindow]::GetClassName($window, $name, 256)
    if ($name.ToString() -ne 'Stone.Windows.Runtime') { throw "Unexpected ART window class: $name" }
    foreach($marker in $ReadyMarkers){
        while(!(Select-String -LiteralPath $errorLog -SimpleMatch $marker -Quiet)){
            ObserveLaunchTiming
            AssertLaunchStartup
            $process.Refresh()
            if($process.HasExited){throw "ART exited before readiness marker '$marker'. See $errorLog"}
            if([DateTime]::UtcNow -ge $deadline){throw "ART readiness marker timed out: '$marker'. See $errorLog"}
            Start-Sleep -Milliseconds 100
        }
    }
    ObserveLaunchTiming
    $launchClock.Stop()
    $timings.readinessMs=$launchClock.ElapsedMilliseconds;$timings.outcome='ready';SaveLaunchTiming
    if (@($process.Modules | Where-Object ModuleName -eq 'jvm.dll').Count) { throw 'The ART application loaded a Windows JVM' }
    if (!$SkipDuplicate) {
        $duplicate = Start-Process -FilePath $runtimePath -ArgumentList $arguments -PassThru -WindowStyle Hidden `
            -RedirectStandardError (Join-Path $logs 'duplicate.stderr.txt') -RedirectStandardOutput (Join-Path $logs 'duplicate.stdout.txt')
        $null = $duplicate.Handle
        try {
            if (!$duplicate.WaitForExit(15000)) { throw 'Duplicate ART launch did not exit' }
            if ($duplicate.ExitCode -ne 1 -or !(Select-String -LiteralPath (Join-Path $logs 'duplicate.stderr.txt') -SimpleMatch 'APK already running' -Quiet)) {
                throw 'Duplicate ART launch was not rejected'
            }
        } finally {
            if (!$duplicate.HasExited) { Stop-Process -Id $duplicate.Id -Force }
            $duplicate.Dispose()
        }
    }
    $process.Refresh()
    $observationCpuStart = $process.TotalProcessorTime.TotalMilliseconds
    $observationClock = [Diagnostics.Stopwatch]::StartNew()
    $observeUntil = [DateTime]::UtcNow.AddSeconds($ObserveSeconds)
    while ([DateTime]::UtcNow -lt $observeUntil) {
        $process.Refresh()
        if ($process.HasExited) { throw "ART application exited during observation. See $errorLog" }
        Start-Sleep -Milliseconds 100
    }
    $process.Refresh()
    if ($process.HasExited) { throw "ART application exited at the end of observation. See $errorLog" }
    $timings.observationCpuMs = $process.TotalProcessorTime.TotalMilliseconds - $observationCpuStart
    $timings.observationWallMs = $observationClock.ElapsedMilliseconds
    SaveLaunchTiming
    Start-Sleep -Milliseconds 300
    if ($ShutdownService) {
        # Callers must use a test-owned runtime; this stops its session broker.
        $service = Join-Path ([IO.Path]::GetDirectoryName($runtimePath)) 'StoneService.exe'
        $stop = Start-Process $service -ArgumentList '--stop-service' -PassThru -WindowStyle Hidden `
            -RedirectStandardOutput (Join-Path $logs 'shutdown.stdout.txt') -RedirectStandardError (Join-Path $logs 'shutdown.stderr.txt')
        $null = $stop.Handle
        try {
            if (!$stop.WaitForExit(15000)) { throw 'Service shutdown request timed out' }
            if ($stop.ExitCode -ne 0) { throw 'Service shutdown request failed' }
        } finally {
            if (!$stop.HasExited) { $stop.Kill(); $null = $stop.WaitForExit(5000) }
            $stop.Dispose()
        }
    } elseif (![StoneArtLaunchWindow]::PostMessage($window, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)) {
        throw 'Could not close the ART window'
    }
    if (!$process.WaitForExit($RetirementTimeoutSeconds * 1000)) { throw "ART window retirement timed out. See $errorLog" }
    if ($process.ExitCode -ne $ExpectedExitCode) { throw "ART window exited with $($process.ExitCode), expected $ExpectedExitCode. See $errorLog" }
    if ($EnableAot) {
        if (!(Select-String -LiteralPath $errorLog -Pattern ('\[art-aot\] loaded /data/dalvik-cache/' + $ExpectedAotInstructionSet + '/') -Quiet) `
                -or !(Select-String -LiteralPath $errorLog -SimpleMatch "kOatUpToDate with filter '$ExpectedAotFilter' executable 'true'" -Quiet)) {
            throw "ART did not accept executable AOT code. See $errorLog"
        }
    }
    if ($EnableJit -and !(Select-String -LiteralPath $errorLog -Pattern 'Stone: experimental (x64|ARM64) ART Java JIT enabled for this launch' -Quiet)) {
        throw "ART did not enable JIT. See $errorLog"
    }
    if ($EnableNativeBridge -and !(Select-String -LiteralPath $errorLog -SimpleMatch '[native-bridge] x64 image ART with translated ARM64 application libraries enabled' -Quiet)) {
        throw "ART did not enable the native bridge. See $errorLog"
    }
    if ($nativeDiskCache) {
        $nativeLog=Get-Content -LiteralPath $errorLog -Raw
        if ($nativeLog -notmatch '(?m)^\[arm64-cache\] images-loaded=(\d+) blocks-loaded=(\d+) hits=(\d+) .*?files-written=(\d+) errors=(\d+) ') {
            throw "ART did not finalize the requested native cache. See $errorLog"
        }
        $timings.nativeCache=[ordered]@{imagesLoaded=[long]$Matches[1];blocksLoaded=[long]$Matches[2];hits=[long]$Matches[3];filesWritten=[long]$Matches[4];errors=[long]$Matches[5]}
        if ($timings.nativeCache.errors) { throw "ART native cache finalization reported errors. See $errorLog" }
    }
    if ($bootAot) {
        $bootLog = Get-Content -LiteralPath $errorLog -Raw
        if ($bootLog -notmatch '\[art-boot-aot\] (compiled|reused) ' -or
                $bootLog.Contains('Attempting to fall back to imageless running') -or
                ($ExpectedAotInstructionSet -eq 'x86_64' -and !$bootLog.Contains('[art-boot-aot] adapted mapped OAT'))) {
            throw "ART did not load the requested boot image. See $errorLog"
        }
    }
    $timings.outcome='passed';$timings.exitCode=$process.ExitCode;SaveLaunchTiming
    Write-Output "PASS: Stone ART original APK window, no Windows JVM and exit code $ExpectedExitCode. DuplicateChecked=$(!$SkipDuplicate). WarmWithoutJdk=$WarmWithoutJdk. ObserveSeconds=$ObserveSeconds. Logs: $logs"
} catch {
    $timings.outcome='failed';$timings.failure=$_.Exception.Message
    ObserveLaunchTiming;SaveLaunchTiming
    throw
} finally {
    $env:JAVA_HOME = $originalJava
    $env:STONE_LOG_DIRECTORY = $originalLogs
    $env:STONE_ART_BOOT_AOT = $originalBootAot
    if ($process) {
        if (!$process.HasExited) { $timings.forcedTermination=$true;Stop-Process -Id $process.Id -Force;[void]$process.WaitForExit(5000) }
        $timings.exitCode=$process.ExitCode;SaveLaunchTiming
        $process.Dispose()
    }
}
