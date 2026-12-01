#requires -Version 7.2
param(
    [Parameter(Mandatory)][string]$Output,
    [Parameter(Mandatory)][string]$BinaryDir,
    [Parameter(Mandatory)][string[]]$Scene,
    [string[]]$FastScene,
    [ValidateSet('classifier','denoiser')][string]$Study = 'denoiser',
    [ValidateSet('Quick','Intermediate','Long','Final')][string]$Through = 'Quick',
    [ValidateSet('classic','native','adaptive')][string[]]$Layouts = @('classic','native','adaptive'),
    [ValidateSet('amd','amd-input','classifier','raw','spatial','refine','combined','temporal')][string[]]$Modes = @('refine','combined'),
    [string[]]$Variants = @('eight-taps'),
    [int]$Budget = 0,
    [string]$VariantDir, [string]$ProfiledBridge, [string]$ClassifierBridge,
    [ValidateRange(60,120)][int]$QuickFrames = 120,
    [ValidateRange(240,300)][int]$IntermediateFrames = 240,
    [ValidateRange(600,1200)][int]$LongFrames = 600,
    [ValidateRange(0,100)][double]$MinGainMs = 0.15,
    [ValidateRange(0,2)][int]$RetryCount = 1,
    [string[]]$CacheInput,
    [string]$Python = 'python',
    [switch]$Build,
    [string]$BuildScript
)

$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/CauldronStudy.ps1"
if (!$Budget) { $Budget = if ($Study -eq 'classifier') { 40 } else { 16 } }
if ($Budget -lt 1 -or $Budget -gt 40) { throw 'Budget must be between 1 and 40.' }
if ($Study -eq 'classifier' -and !$VariantDir) { throw 'Provide VariantDir.' }
if ($Study -eq 'denoiser' -and (!$ProfiledBridge -or !$ClassifierBridge)) { throw 'Provide both bridge DLL paths.' }
$null = New-Item -ItemType Directory -Force -Path $Output
$out = (Resolve-Path -LiteralPath $Output).Path
$settings = @{
    BinaryDir = $BinaryDir; Budgets = @($Budget); DynamicBufferPoolMiB = 192
    Resume = $true; Compact = $true; RetryCount = $RetryCount; CacheInput = $CacheInput
}
& $Python -c 'import PIL'
if ($LASTEXITCODE) { throw 'The benchmark analyzer requires Python with Pillow.' }
if ($Build -or $BuildScript) {
    $runtime = Open-CauldronStudy $BinaryDir -LockOnly
    try {
        if ($Build) { & "$PSScriptRoot/Build-CauldronVulkan.ps1" -BinaryDir $runtime.BinaryDir -Output $out }
        if ($BuildScript) { & (Resolve-Path -LiteralPath $BuildScript).Path -BinaryDir $runtime.BinaryDir -Output $out }
    }
    finally { Close-CauldronStudy $runtime }
}

$chosen = if ($Study -eq 'classifier') { $Variants } else { $Modes }
$active = @($chosen | Select-Object -Unique)
$phases = @(
    @{ name = 'Quick'; frames = $QuickFrames; capture = $true; scopes = @(@{ name = 'dense-classic'; layout = 'classic'; scene = $Scene; speed = 1.0 }) }
    @{ name = 'Intermediate'; frames = $IntermediateFrames; capture = $true; scopes = @(foreach ($layout in $Layouts) {
        @{ name = "dense-$layout"; layout = $layout; scene = $Scene; speed = 1.0 }
        if ($FastScene) { @{ name = "fast-$layout"; layout = $layout; scene = $FastScene; speed = 2.5 } }
    }) }
    @{ name = 'Long'; frames = $LongFrames; capture = $true; scopes = @(@{ name = 'dense-classic'; layout = 'classic'; scene = $Scene; speed = 1.0 }) }
    @{ name = 'Final'; frames = $LongFrames; capture = $false; scopes = @(@{ name = 'dense-classic'; layout = 'classic'; scene = $Scene; speed = 1.0 }) }
)
$index = @("# Cauldron Vulkan workflow", "", "Study $Study · requested through $Through")
foreach ($phase in $phases) {
    if (!$active.Count) { break }
    $pairs = @()
    $events = @(foreach ($scope in $phase.scopes) {
        $relative = "$($phase.name)/$($scope.name)"
        $common = @{
            Output = Join-Path $out $relative; Scene = $scope.scene; Layouts = @($scope.layout)
            Frames = $phase.frames; MotionScale = $scope.speed
            NoCapture = !$phase.capture; Reverse = $phase.name -eq 'Final'
        }
        if ($Study -eq 'classifier') {
            & "$PSScriptRoot/Run-ShadowClassifierStudy.ps1" @settings @common -Study layouts -Variants $active -VariantDir $VariantDir -TileGuard 2
        } else {
            & "$PSScriptRoot/Run-ShadowDenoiserStudy.ps1" @settings @common -Modes (@('direct') + $active) `
                -ProfiledBridge $ProfiledBridge -ClassifierBridge $ClassifierBridge -ShadowRefineRadius 2 `
                -CombinedRefineRadius 3 -ShadowRecheckClassified
        }
        foreach ($candidate in $active) {
            $rays = switch ($candidate) {
                { $Study -eq 'denoiser' -and $_ -in 'amd','amd-input' } { 1; break }
                { $Study -eq 'denoiser' -and $_ -eq 'classifier' } { 40; break }
                default { $Budget }
            }
            $referenceRays = if ($Study -eq 'classifier') { $Budget } else { 40 }
            $prefix = "$relative/$($scope.layout)"
            $pairs += @{ id = $candidate; reference = "$prefix-direct-$referenceRays"; candidate = "$prefix-$candidate-$rays" }
        }
    })
    $threshold = if ($phase.name -eq 'Final') { $MinGainMs }
    $plan = Join-Path $out "$($phase.name).plan.json"
    Save-CauldronJson $plan @{ name = $phase.name; frames = $phase.frames; capture = $phase.capture; pairs = $pairs; min_gain_ms = $threshold }
    $analysis = & $Python "$PSScriptRoot/report_cauldron_workflow.py" $plan
    if ($LASTEXITCODE) { throw "Analysis failed for $($phase.name)." }
    $summary = $analysis | ConvertFrom-Json
    $active = @($summary.passing)
    $ran = @($events -like 'ran *').Count
    $reused = @($events -like 'reused *').Count
    $retries = @($events -like 'retry *').Count
    $line = "$($phase.name) ran=$ran reused=$reused retries=$retries pairs=$($summary.pairs) passing=$($active -join ',')"
    $line
    $index += "", "- [$($phase.name)]($($phase.name).md) · $line"
    $index | Set-Content -LiteralPath (Join-Path $out 'rapport.md') -Encoding utf8
    if ($phase.name -eq $Through) { break }
}
