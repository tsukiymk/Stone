param(
    [Parameter(Mandatory=$true)][string]$Executable,
    [ValidateRange(2,30)][int]$Rounds=6,
    [string]$RunDirectory='',
    [ValidateSet('Debug','Release')][string]$Configuration='Debug',
    [ValidateSet('Backend','ShortVeneers','ShortCalls','LocalCache','LocalCacheCapacity','Hotness','Dynarmic','ScalarTransfers')][string]$Compare='Backend'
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
    'STONE_ARM64_SHORT_CALLS','STONE_ARM64_BLOCK_CHAIN','STONE_ARM64_DISK_CACHE','STONE_ARM64_LOCAL_CACHE_GROW',
    'STONE_ARM64_HOTNESS_DIRECT','STONE_ARM64_DYNARMIC','STONE_ARM64_SCALAR_TRANSFERS','STONE_ARM64_LOCAL_CACHE_LARGE')) {
    $saved[$name]=[Environment]::GetEnvironmentVariable($name,'Process')
}
$records=@()
$dynarmicRuns=@()
$capacityRuns=@()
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
            $localGrowth=if($Compare -eq 'LocalCache'){$enabled}else{1}
            $hotnessDirect=if($Compare -eq 'Hotness'){1-$enabled}else{0}
            $dynarmic=if($Compare -eq 'Dynarmic'){$enabled}else{0}
            $scalarTransfers=if($Compare -eq 'ScalarTransfers'){$enabled}else{0}
            $localLarge=if($Compare -eq 'LocalCacheCapacity'){$enabled}else{0}
            $env:STONE_ARM64_BLOCK_JIT=[string]$backend
            $env:STONE_ARM64_SHORT_VENEERS=[string]$shortVeneers
            $env:STONE_ARM64_SHORT_CALLS=[string]$shortCalls
            $env:STONE_ARM64_LOCAL_CACHE_GROW=[string]$localGrowth
            $env:STONE_ARM64_HOTNESS_DIRECT=[string]$hotnessDirect
            $env:STONE_ARM64_DYNARMIC=[string]$dynarmic
            $env:STONE_ARM64_SCALAR_TRANSFERS=[string]$scalarTransfers
            $env:STONE_ARM64_LOCAL_CACHE_LARGE=[string]$localLarge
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
                            backend=[int]$Matches[2];shortVeneers=$shortVeneers;shortCalls=$shortCalls;localGrowth=$localGrowth;localLarge=$localLarge;hotnessDirect=$hotnessDirect;dynarmic=$dynarmic;scalarTransfers=$scalarTransfers;
                            iterations=[long]$Matches[3];elapsedUs=[long]$Matches[4];
                            nativeCalls=[long]$Matches[5];nativeInstructions=[long]$Matches[6]}
                        $expectNative=[bool]$backend -and !($hotnessDirect -eq 1 -and $record.case -eq 'hotness-collision-loop')
                        if($record.backend -ne $backend -or ($Compare -ne 'Dynarmic' -and ($record.nativeInstructions -gt 0) -ne $expectNative)) {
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
                if($Compare -eq 'Dynarmic') {
                    $text=Get-Content -LiteralPath "$file.stdout.txt" -Raw
                    if($text -notmatch 'arm64-dynarmic-summary enabled=(\d) executions=(\d+) instructions=(\d+)') {
                        throw 'Benchmark did not report actual Dynarmic execution'
                    }
                    if([int]$Matches[1] -ne $dynarmic -or ([long]$Matches[3] -gt 0) -ne [bool]$dynarmic) {
                        throw 'Benchmark did not execute the requested Dynarmic backend'
                    }
                    $dynarmicRuns += [pscustomobject]@{round=$round;enabled=$dynarmic;pid=$process.Id;
                        executions=[long]$Matches[2];instructions=[long]$Matches[3]}
                }
                if($Compare -eq 'ScalarTransfers') {
                    $text=Get-Content -LiteralPath "$file.stdout.txt" -Raw
                    if($text -notmatch 'arm64-scalar-transfers-summary enabled=(\d)' -or [int]$Matches[1] -ne $scalarTransfers) {
                        throw 'Benchmark did not select the requested scalar-transfer lowering'
                    }
                }
                if($Compare -eq 'LocalCacheCapacity') {
                    $text=Get-Content -LiteralPath "$file.stdout.txt" -Raw
                    if($text -notmatch 'arm64-local-cache-capacity lookups=(\d+) warmup-skips=(\d+) expanded-buckets=(\d+)') {
                        throw 'Missing local-cache capacity execution evidence'
                    }
                    $lookups=[long]$Matches[1];$skips=[long]$Matches[2];$buckets=[int]$Matches[3]
                    $expectedBuckets=if($localLarge){4096}else{512}
                    if($buckets -ne $expectedBuckets -or ($localLarge -eq 1 -and $lookups -ge 8000) -or
                        ($localLarge -eq 0 -and $lookups -le 100000)) {
                        throw 'The collision workload did not exercise the selected local-cache capacity'
                    }
                    $capacityRuns += [pscustomobject]@{round=$round;enabled=$localLarge;pid=$process.Id;
                        buckets=$buckets;globalLookups=$lookups;warmupSkips=$skips}
                }
                if(($cases|Sort-Object) -join ',' -ne 'guarded-byte-sum,guarded-indexed-word-sum,guarded-load-store-loop,hotness-collision-loop,indirect-load-call-loop,integer-conditional-loop,integer-hash-mix-loop,integer-rotate-mix-loop,ip-veneer-loop,jni-get-version-calls,local-cache-capacity-loop,local-cache-working-set,simd-byte-widen-filter-loop,simd-indexed-filter-loop,simd-lane-average-loop,simd-popcount-loop,simd-rounding-filter-loop,simd-threshold-rank-loop,simd-widen-filter-loop') {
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
        records=$records;summary=$summary;dynarmicRuns=$dynarmicRuns;capacityRuns=$capacityRuns}|ConvertTo-Json -Depth 5|Set-Content -Encoding UTF8 -LiteralPath (Join-Path $out 'results.json')
    $summary|Format-Table -AutoSize
} finally {
    foreach($name in $saved.Keys){[Environment]::SetEnvironmentVariable($name,$saved[$name],'Process')}
}
