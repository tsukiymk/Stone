param(
    [Parameter(Mandatory)][string]$Endpoint,
    [Parameter(Mandatory)][ValidateSet('tap','text','key','close','checkpoint','diagnostic')][string]$Action,
    [int]$X=0,
    [int]$Y=0,
    [int]$Width=0,
    [int]$Height=0,
    [string]$Text='',
    [string]$Activity='',
    [switch]$Rendered,
    [ValidateSet(8,13,27,37,38,39,40)][int]$Key=27,
    [ValidateRange(0,2147483647)][int]$Id=0,
    [ValidateSet('Debug','Release','RelWithDebInfo','MinSizeRel')][string]$Configuration='Release',
    [ValidateRange(1,120)][int]$TimeoutSeconds=30
)
$ErrorActionPreference='Stop'
$repo=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../../..'))
$allowed=[IO.Path]::GetFullPath((Join-Path $repo "bin/x64/${Configuration}Test"))
$directory=[IO.Path]::GetFullPath($Endpoint)
if(!$directory.StartsWith($allowed+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)){
    throw 'APK input endpoint must be inside the selected x64 configuration test tree'
}
for($item=Get-Item -LiteralPath $directory;$item -and $item.FullName -ne $allowed;$item=$item.Parent){
    if($item.Attributes -band [IO.FileAttributes]::ReparsePoint){throw 'Reparse points are not accepted for test input endpoints'}
}
function ReadJson([string]$path){
    $stream=[IO.FileStream]::new($path,[IO.FileMode]::Open,[IO.FileAccess]::Read,([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
    try {
        $bytes=New-Object byte[] 4097
        $length=0
        while($length -lt $bytes.Length){$count=$stream.Read($bytes,$length,$bytes.Length-$length);if(!$count){break};$length+=$count}
        if($length -gt 4096){throw 'Test input metadata exceeds 4096 bytes'}
        return ([Text.UTF8Encoding]::new($false,$true).GetString($bytes,0,$length)|ConvertFrom-Json -ErrorAction Stop)
    } finally {$stream.Dispose()}
}
$lock=[IO.FileStream]::new((Join-Path $directory 'input.sender.lock'),[IO.FileMode]::OpenOrCreate,[IO.FileAccess]::Write,[IO.FileShare]::None)
$stage=Join-Path $directory ('input.'+[guid]::NewGuid().ToString('N')+'.tmp')
try {
    $ready=ReadJson (Join-Path $directory 'input-ready.json')
    $session=[guid]::Empty
    if($ready.version -ne 1 -or ![guid]::TryParse([string]$ready.session,[ref]$session) -or $ready.pid -le 0){throw 'Invalid APK test endpoint identity'}
    $receiver=Get-Process -Id ([int]$ready.pid) -ErrorAction Stop
    if(!$receiver.Path.StartsWith($allowed+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase) -or
        [IO.Path]::GetFileName($receiver.Path) -ne 'stone-art-probe.exe'){throw 'Endpoint is not owned by an isolated ART test probe'}
    $started=$receiver.StartTime
    $last=Join-Path $directory 'input-result.json'
    $lastId=0L
    if(Test-Path -LiteralPath $last){
        $result=ReadJson $last
        if($result.session -eq $ready.session){
            $lastId=[Math]::Max(0L,[long]$result.lastId)
            if([long]$result.id -le [int]::MaxValue){$lastId=[Math]::Max($lastId,[long]$result.id)}
        }
    }
    if(!$Id){
        if($lastId -ge [int]::MaxValue){throw 'Input request ID exhausted'}
        $Id=[int]($lastId+1)
    }elseif($Id -le $lastId){throw 'Input ID must exceed the last reply; stale acknowledgements cannot confirm a replay'}
    if($Id -le 0){throw 'Input request ID exhausted'}
    $request=[ordered]@{version=1;session=$ready.session;id=$Id;action=$Action}
    switch($Action){
        'tap' {
            if($Width -ne $ready.width -or $Height -ne $ready.height -or $Width -le 0 -or $Height -le 0 -or
                $X -lt 0 -or $Y -lt 0 -or $X -ge $Width -or $Y -ge $Height){throw 'Tap viewport differs from current captured frame'}
            $request.x=$X;$request.y=$Y;$request.width=$Width;$request.height=$Height
        }
        'text' {if(!$Text -or $Text.Length -gt 256 -or $Text -match '[\x00-\x1f\x7f]'){throw 'Invalid test text'};$request.text=$Text}
        'key' {$request.key=$Key}
        'checkpoint' {
            if(!$Activity -or $Activity.Length -gt 256){throw 'Invalid checkpoint Activity'}
            $request.activity=$Activity
            if($Rendered){$request.rendered=$true}
            if($PSBoundParameters.ContainsKey('Text')){
                if($Text.Length -gt 256){throw 'Invalid checkpoint text length'}
                $request.text=$Text
            }
        }
    }
    if($Action -ne 'close' -and $ready.captureProtection -ne 0){throw 'Test input refuses a capture-protected or unavailable window'}
    $encoded=[Text.UTF8Encoding]::new($false,$true).GetBytes(($request|ConvertTo-Json -Compress))
    if($encoded.Length -gt 4096){throw 'Input request exceeds 4096 bytes'}
    [IO.File]::WriteAllBytes($stage,$encoded)
    [IO.File]::Move($stage,(Join-Path $directory 'input.request'))
    $deadline=[DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    do {
        $resultPath=Join-Path $directory 'input-result.json'
        if(Test-Path -LiteralPath $resultPath){
            $result=ReadJson $resultPath
            if($result.session -eq $ready.session -and $result.id -eq $Id){
                $result|ConvertTo-Json
                if($Action -eq 'checkpoint'){
                    if($result.status -ne 'verified' -and $result.status -ne 'pending'){throw 'APK test checkpoint was rejected'}
                }elseif($result.status -ne 'queued'){throw 'APK test input was rejected'}
                return
            }
        }
        $receiver.Refresh()
        if($receiver.HasExited -or $receiver.StartTime -ne $started){throw 'APK test receiver retired before acknowledgement'}
        if([DateTime]::UtcNow -ge $deadline){throw 'APK input acknowledgement timed out; outcome is unknown, do not replay the same action'}
        Start-Sleep -Milliseconds 50
    }while($true)
} finally {
    if([IO.File]::Exists($stage)){[IO.File]::Delete($stage)}
    $lock.Dispose()
}
