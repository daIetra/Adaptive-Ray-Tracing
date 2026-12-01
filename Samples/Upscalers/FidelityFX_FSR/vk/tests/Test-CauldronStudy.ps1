#requires -Version 7.2
param([Parameter(Mandatory)][string]$Output)

$ErrorActionPreference = 'Stop'
$out = (New-Item -ItemType Directory -Path $Output).FullName
$bin = (New-Item -ItemType Directory -Path "$out/bin").FullName
$null = New-Item -ItemType Directory -Path "$bin/configs"
$dll = "$bin/CauldronFidelityFXShadowVulkan.dll"
$config = "$bin/configs/fsrapiconfig.json"
$bridge = "$out/variant.dll"
[IO.File]::WriteAllText($dll, 'original DLL')
[IO.File]::WriteAllText($config, 'original config')
[IO.File]::WriteAllText($bridge, 'selected variant')
Copy-Item -LiteralPath "$PSScriptRoot/../CauldronStudy.ps1" -Destination $out
@'
param($Output, $Capture)
$null = New-Item -ItemType Directory -Path $Output
$counter = Join-Path $PSScriptRoot 'launches'
$launches = if (Test-Path -LiteralPath $counter) { [int](Get-Content -LiteralPath $counter) } else { 0 }
Set-Content -LiteralPath $counter -Value (++$launches)
if ($launches -eq 1) {
    Set-Content -LiteralPath "$Output/stderr.txt" -Value 'simulated failure'
    throw 'Cauldron benchmark exited with code -1073741819.'
}
Set-Content -LiteralPath "$Output/settings.json" -Value '{}'
Set-Content -LiteralPath "$Output/fixture-perf.json" -Value '{}'
'@ | Set-Content -LiteralPath "$out/Run-RtBenchmark.ps1"
. "$out/CauldronStudy.ps1"

function Assert-Restored {
    if ([IO.File]::ReadAllText($dll) -ne 'original DLL' -or
        [IO.File]::ReadAllText($config) -ne 'original config') {
        throw 'Study did not restore the staged files.'
    }
}

$runtime = Open-CauldronStudy $bin
try {
    $second = $null
    try { $second = Open-CauldronStudy $bin } catch [IO.IOException] {}
    if ($second) {
        $second.Lock.Dispose()
        throw 'Study accepted a concurrent writer.'
    }
    [IO.File]::WriteAllText($dll, 'interrupted DLL')
    [IO.File]::WriteAllText($config, 'interrupted config')
} finally {
    $runtime.Lock.Dispose() # Simulates termination before the files were restored.
}

$runtime = Open-CauldronStudy $bin
try {
    Assert-Restored
    $case = @{ Output = "$out/test-case" }
    $tag = @{ name = 'bridge.json'; data = @{ test = $true } }
    $hash = (Get-FileHash -LiteralPath $bridge).Hash
    $events = @(Invoke-CauldronCase $runtime @{ Capture = $false } $case $bridge $hash $tag 'key-1' 1 $true)
    if ($events.Count -ne 2 -or $events[0] -notlike 'retry *' -or $events[1] -ne 'ran test-case') { throw 'Retry failed.' }
    $reuse = Invoke-CauldronCase $runtime @{ Capture = $false } $case $bridge $hash $tag 'key-1' 1 $true
    if ($reuse -ne 'reused test-case') { throw 'Valid case was not reused.' }
    Set-Content -LiteralPath "$($case.Output)/settings.json" -Value 'corrupt'
    $rerun = Invoke-CauldronCase $runtime @{ Capture = $false } $case $bridge $hash $tag 'key-1' 1 $true
    if ($rerun -ne 'ran test-case') { throw 'Corrupt case was reused.' }
    $rerun = Invoke-CauldronCase $runtime @{ Capture = $false } $case $bridge $hash $tag 'key-2' 1 $true
    if ($rerun -ne 'ran test-case') { throw 'Changed fingerprint was reused.' }
    if ([int](Get-Content -LiteralPath "$out/launches") -ne 4 -or
        @(Get-ChildItem $out -Directory -Filter 'test-case.previous-*').Count -ne 3) {
        throw 'The case history is incomplete.'
    }
} finally {
    Close-CauldronStudy $runtime
}
Assert-Restored
'PASS lock, interrupted staging recovery, retry, cache reuse, damaged evidence and changed fingerprint'
