param(
    [Parameter(Mandatory=$true)][string]$Executable,
    [ValidateRange(2,30)][int]$Rounds=6,
    [string]$RunDirectory='',
    [ValidateSet('Debug','Release')][string]$Configuration='Debug',
    [ValidateSet('Backend','ShortVeneers','ShortCalls')][string]$Compare='Backend'
)
$ErrorActionPreference='Stop'
$repo=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../../../..'))
$testRoot=[IO.Path]::GetFullPath((Join-Path $repo "bin/x64/${Configuration}Test"))
function TestPath([string]$Path) {
    $absolute=[IO.Path]::GetFullPath($Path)
    if(!$absolute.StartsWith($testRoot+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)) {
        throw "Benchmark executables and outputs must stay inside bin/x64/${Configuration}Test"
    }
    return $absolute
}
$exe=TestPath $Executable
if(!(Test-Path -LiteralPath $exe -PathType Leaf) -or [IO.Path]::GetExtension($exe) -ne '.exe') {
    throw "Specify the staged $Configuration stone-core-tests executable"
}
if(!$RunDirectory){$RunDirectory=Join-Path $testRoot 'arm64-block-benchmark'}
$out=TestPath $RunDirectory
New-Item -ItemType Directory -Path (Join-Path $out 'temp') -Force | Out-Null
$saved=@{}
foreach($name in @('TEMP','TMP','STONE_ARM64_BLOCK_JIT','STONE_ARM64_PROFILE','STONE_ARM64_SHORT_VENEERS',
    'STONE_ARM64_SHORT_CALLS','STONE_ARM64_BLOCK_CHAIN','STONE_ARM64_DISK_CACHE')) {
    $saved[$name]=[Environment]::GetEnvironmentVariable($name,'Process')
}
$records=@()
try {
    $env:TEMP=Join-Path $out 'temp';$env:TMP=$env:TEMP
    $env:STONE_ARM64_PROFILE='0'
    $env:STONE_ARM64_BLOCK_CHAIN='0'
    $env:STONE_ARM64_DISK_CACHE='0'
    for($round=0;$round -lt $Rounds;++$round) {
        # Alternate order across fresh processes; each case validates its result.
        $order=if($round%2){@(1,0)}else{@(0,1)}
        foreach($enabled in $order) {
            $backend=if($Compare -ne 'Backend'){1}else{$enabled}
            $shortVeneers=if($Compare -eq 'ShortVeneers'){$enabled}else{0}
            $shortCalls=if($Compare -eq 'ShortCalls'){$enabled}else{0}
            $env:STONE_ARM64_BLOCK_JIT=[string]$backend
            $env:STONE_ARM64_SHORT_VENEERS=[string]$shortVeneers
            $env:STONE_ARM64_SHORT_CALLS=[string]$shortCalls
            $file=Join-Path $out "round-$round-$enabled"
            $process=Start-Process -FilePath $exe -ArgumentList 'arm64-block-benchmark' -WorkingDirectory $out `
                -WindowStyle Hidden -PassThru -RedirectStandardOutput "$file.stdout.txt" -RedirectStandardError "$file.stderr.txt"
            try {
                $null=$process.Handle;$process.WaitForExit()
                if($process.ExitCode -ne 0){throw "Benchmark failed; inspect $file.stderr.txt"}
                $cases=@()
                foreach($line in Get-Content -LiteralPath "$file.stdout.txt") {
                    if($line -match '^arm64-benchmark (\S+) enabled=(\d) iterations=(\d+) elapsed-us=(\d+) native-calls=(\d+) native-instructions=(\d+)$') {
                        $record=[pscustomobject]@{round=$round;pid=$process.Id;case=$Matches[1];enabled=$enabled;
                            backend=[int]$Matches[2];shortVeneers=$shortVeneers;shortCalls=$shortCalls;
                            iterations=[long]$Matches[3];elapsedUs=[long]$Matches[4];
                            nativeCalls=[long]$Matches[5];nativeInstructions=[long]$Matches[6]}
                        if($record.backend -ne $backend -or ($record.nativeInstructions -gt 0) -ne [bool]$backend) {
                            throw 'Benchmark did not execute the requested backend'
                        }
                        if($Compare -eq 'ShortVeneers' -and $record.case -eq 'ip-veneer-loop') {
                            $expectedInstructions=$record.iterations*(4+3*$shortVeneers)
                            if([Math]::Abs($record.nativeInstructions-$expectedInstructions) -gt $expectedInstructions*0.05) {
                                throw 'Benchmark did not execute the requested veneer admission policy'
                            }
                        }
                        if($Compare -eq 'ShortCalls' -and $record.case -eq 'indirect-load-call-loop') {
                            $expectedInstructions=$record.iterations*(4+2*$shortCalls)
                            if([Math]::Abs($record.nativeInstructions-$expectedInstructions) -gt $expectedInstructions*0.05) {
                                throw 'Benchmark did not execute the requested short-call admission policy'
                            }
                        }
                        $records+=$record;$cases+=$record.case
                    }
                }
                if(($cases|Sort-Object) -join ',' -ne 'guarded-byte-sum,guarded-load-store-loop,indirect-load-call-loop,integer-conditional-loop,ip-veneer-loop,simd-popcount-loop') {
                    throw 'Missing, duplicate or unknown benchmark cases'
                }
            } finally {$process.Dispose()}
        }
    }
    $summary=@()
    foreach($case in ($records.case|Select-Object -Unique)) {
        foreach($enabled in @(0,1)) {
            $times=@($records|Where-Object {$_.case -eq $case -and $_.enabled -eq $enabled}|
                ForEach-Object {[long]$_.elapsedUs}|Sort-Object)
            $median=($times[[int][Math]::Floor(($times.Count-1)/2)]+$times[[int][Math]::Floor($times.Count/2)])/2
            $summary+=[pscustomobject]@{case=$case;enabled=$enabled;rounds=$times.Count;
                medianUs=$median;minUs=$times[0];maxUs=$times[-1]}
        }
    }
    @{executable=$exe;configuration=$Configuration;comparison=$Compare;blockChain=$false;diskCache=$false;profile=$false;
        sha256=(Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash;
        records=$records;summary=$summary}|ConvertTo-Json -Depth 5|Set-Content -Encoding UTF8 -LiteralPath (Join-Path $out 'results.json')
    $summary|Format-Table -AutoSize
} finally {
    foreach($name in $saved.Keys){[Environment]::SetEnvironmentVariable($name,$saved[$name],'Process')}
}
