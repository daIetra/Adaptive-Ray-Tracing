param(
    [Parameter(Mandatory)][string]$Output,
    [Parameter(Mandatory)][string]$BinaryDir,
    [Parameter(Mandatory)][string[]]$Scene,
    [Parameter(Mandatory)][string]$ProfiledBridge,
    [Parameter(Mandatory)][string]$ClassifierBridge,
    [ValidateSet('direct','amd','amd-input','classifier','raw','spatial','refine','combined','temporal')][string[]]$Modes =
        @('direct','amd','amd-input','classifier','raw','spatial','refine','combined'),
    [ValidateSet('classic','native','adaptive')][string[]]$Layouts = @('classic'),
    [ValidateRange(1,40)][int[]]$Budgets = @(1,2,4,8,16,24,40),
    [ValidateRange(32,10000)][int]$Frames = 120,
    [ValidateRange(0,10000)][int]$ShadowSurveyFrame = 0,
    [ValidateRange(0,10000)][int]$ShadowHistoryResetFrame = 0,
    [ValidateRange(1,3)][int]$ShadowRefineRadius = 1,
    [ValidateRange(0,3)][int]$CombinedRefineRadius = 0,
    [ValidateRange(0.25,4)][double]$MotionScale = 1.0,
    [ValidateRange(75,512)][int]$DynamicBufferPoolMiB = 192,
    [switch]$NoCapture, [switch]$Reverse, [switch]$ShadowCompactVisibility, [switch]$ShadowRecheckClassified,
    [switch]$Resume, [switch]$Compact,
    [ValidateRange(0,2)][int]$RetryCount = 0,
    [string[]]$CacheInput
)

$ErrorActionPreference = 'Stop'
$bin = (Resolve-Path -LiteralPath $BinaryDir).Path
. "$PSScriptRoot/CauldronStudy.ps1"
$bridges = @{
    amd = (Resolve-Path -LiteralPath $ProfiledBridge).Path
    classifier = (Resolve-Path -LiteralPath $ClassifierBridge).Path
}
$hashes = @{}
foreach ($key in $bridges.Keys) {
    $hashes[$key] = (Get-FileHash -LiteralPath $bridges[$key] -Algorithm SHA256).Hash
}
$common = @{
    Width = 3840
    Height = 2160
    Frames = $Frames
    ShadowSurveyFrame = $ShadowSurveyFrame
    Scene = $Scene
    Camera = 'DistrictCamera'
    Motion = $true
    MotionScale = $MotionScale
    Capture = !$NoCapture
    ReflectionRange = 0
    SecondaryShadowRays = 40
    DynamicBufferPoolMiB = $DynamicBufferPoolMiB
    BinaryDir = $bin
}

$cases = @(foreach ($layout in $Layouts) {
    foreach ($mode in $Modes) {
        $rays = switch ($mode) {
            { $_ -in 'direct','classifier' } { 40 }
            { $_ -in 'amd','amd-input' } { 1 }
            default { $Budgets }
        }
        foreach ($budget in $rays) {
            @{ layout = $layout; mode = $mode; budget = $budget }
        }
    }
})
if ($Reverse) { [Array]::Reverse($cases) }
$null = New-Item -ItemType Directory -Force -Path $Output
$runtime = Open-CauldronStudy $bin
try {
    $inputKey = if ($Resume) { Get-CauldronInputs $runtime $Scene @('denoiser', [bool]$Reverse, $Modes, $Layouts, $Budgets) $CacheInput }
    foreach ($case in $cases) {
        $mode = $case.mode
        $classified = $mode -in 'classifier','combined'
        $bridge = if ($classified) { 'classifier' } else { 'amd' }
        $modeLabel = if ($mode -eq 'combined') { 'refine' } elseif ($mode -in 'raw','spatial','refine','temporal') { $mode } else { 'off' }
        $name = "$($case.layout)-$mode-$($case.budget)"
        $directory = Join-Path $Output $name
        $settings = @{
            Output = $directory
            Layout = $case.layout
            ShadowRays = $case.budget
            ShadowDenoiser = ($mode -eq 'amd')
            RawShadowMask = ($mode -eq 'amd-input')
            CustomShadowDenoiser = $modeLabel
            ShadowClassifier = $classified
            ShadowClassifierInline = $classified
            ShadowClassifierGuard = if ($classified) { 2 } else { 0 }
            ShadowRefineRadius = if ($mode -eq 'combined' -and $CombinedRefineRadius) { $CombinedRefineRadius } else { $ShadowRefineRadius }
            ShadowHistoryResetFrame = if ($mode -eq 'temporal') { $ShadowHistoryResetFrame } else { 0 }
            ShadowCompactVisibility = $ShadowCompactVisibility -and $modeLabel -eq 'refine'
            ShadowRecheckClassified = $ShadowRecheckClassified -and $mode -eq 'combined'
        }
        $tag = @{ name = 'bridge.json'; data = @{ SHA256 = $hashes[$bridge]; File = [IO.Path]::GetFileName($bridges[$bridge]) } }
        Invoke-CauldronCase $runtime $common $settings $bridges[$bridge] $hashes[$bridge] $tag $inputKey $RetryCount $Compact
    }
} finally {
    Close-CauldronStudy $runtime
}
