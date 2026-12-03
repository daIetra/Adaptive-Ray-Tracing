#requires -Version 7.2
param(
    [Parameter(Mandatory)][string]$Output,
    [Parameter(Mandatory)][string]$BinaryDir,
    [Parameter(Mandatory)][string[]]$Scene,
    [Parameter(Mandatory)][string]$Bridge,
    [ValidateSet('off','legacy','legacy-hybrid','direct','hybrid','queued-direct','queued','guarded','filtered','filtered-2d','filtered-guarded','filtered-fused','fused','selective','short-march','adaptive-screen')][string[]]$Modes = @('queued-direct','queued','guarded'),
    [ValidateSet('classic','native','adaptive','classic-refit','hybrid-refit')][string[]]$Layouts = @('classic'),
    [ValidateRange(1,32)][int]$Samples = 1,
    [ValidateRange(32,1200)][int]$Frames = 60,
    [ValidateRange(0.25,4)][double]$MotionScale = 1.0,
    [ValidateRange(0,10000)][int]$SurveyFrame = 0,
    [string]$DenoiserBridge,
    [string[]]$CacheInput,
    [switch]$NoCapture, [switch]$Reverse, [switch]$CombinedShadows, [switch]$AnimateSamples,
    [ValidateRange(0,2)][int]$RetryCount = 0
)

$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/CauldronStudy.ps1"
$null = New-Item -ItemType Directory -Force -Path $Output
$bridgePath = (Resolve-Path -LiteralPath $Bridge).Path
$hash = (Get-FileHash -LiteralPath $bridgePath).Hash
$runtime = Open-CauldronStudy $BinaryDir
try {
    $extras = @($CacheInput | Where-Object { $_ })
    if ($DenoiserBridge) { $extras += $DenoiserBridge }
    $key = Get-CauldronInputs $runtime $Scene @('hsr', [bool]$Reverse, $Modes, $Layouts) $extras
    $common = @{
        BinaryDir = $runtime.BinaryDir; Width = 3840; Height = 2160; Frames = $Frames; Capture = !$NoCapture
        Scene = $Scene; Camera = 'DistrictCamera'; Motion = $true; MotionScale = $MotionScale
        DynamicBufferPoolMiB = 192; SecondaryShadowRays = 40
    }
    $cases = @(foreach ($layout in $Layouts) {
        foreach ($mode in $Modes) {
            $world = $mode -in 'direct','hybrid','queued-direct','queued','guarded','filtered','filtered-2d','filtered-guarded','filtered-fused','fused','selective','short-march','adaptive-screen'
            @{
                Output = Join-Path $Output "$layout-$mode-$Samples"
                Layout = $layout
                ReflectionMode = if ($world) { $mode } else { 'legacy' }
                ReflectionSamples = if ($world) { $Samples } else { 1 }
                ReflectionSurveyFrame = $SurveyFrame
                ReflectionDenoiserBridge = $DenoiserBridge
                ReflectionAnimateSamples = [bool]$AnimateSamples
                ReflectionRange = if ($mode -eq 'off') { 0 } else { 160 }
                HybridReflections = $mode -eq 'legacy-hybrid'
                ShadowRays = if ($CombinedShadows) { 16 } else { 40 }
                ShadowClassifier = [bool]$CombinedShadows
                ShadowClassifierInline = [bool]$CombinedShadows
                ShadowClassifierGuard = if ($CombinedShadows) { 2 } else { 0 }
                CustomShadowDenoiser = if ($CombinedShadows) { 'refine' } else { 'off' }
                ShadowRefineRadius = if ($CombinedShadows) { 3 } else { 1 }
                ShadowRecheckClassified = [bool]$CombinedShadows
            }
        }
    })
    if ($Reverse) { [Array]::Reverse($cases) }
    $tag = @{ name = 'bridge.json'; data = @{ SHA256 = $hash; File = Split-Path -Leaf $bridgePath } }
    foreach ($case in $cases) {
        Invoke-CauldronCase $runtime $common $case $bridgePath $hash $tag $key $RetryCount $true
    }
} finally {
    Close-CauldronStudy $runtime
}
