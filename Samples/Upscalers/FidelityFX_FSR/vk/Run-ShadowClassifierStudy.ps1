param(
    [Parameter(Mandatory)][string]$Output,
    [Parameter(Mandatory)][string]$BinaryDir,
    [Parameter(Mandatory)][string]$VariantDir,
    [Parameter(Mandatory)][string[]]$Scene,
    [ValidateSet('kernels','budgets','layouts')][string]$Study = 'kernels',
    [string[]]$Variants = @('stock','early-exit','eight-taps','native-wave'),
    [ValidateSet('classic','adaptive','native')][string[]]$Layouts = @('classic','adaptive','native'),
    [ValidateRange(32,10000)][int]$Frames = 120,
    [ValidateRange(0.25,4)][double]$MotionScale = 1.0,
    [int[]]$Budgets = @(8, 24, 40),
    [ValidateRange(0,2)][int]$TileGuard = 0,
    [ValidateRange(0,512)][int]$DynamicBufferPoolMiB = 0,
    [ValidateRange(0,10000)][int]$ShadowSurveyFrame = 0,
    [switch]$NoCapture, [switch]$SkipDirect, [switch]$Reverse
)

$ErrorActionPreference = 'Stop'
$bin = (Resolve-Path -LiteralPath $BinaryDir).Path
$variantsPath = (Resolve-Path -LiteralPath $VariantDir).Path
$dll = Join-Path $bin 'CauldronFidelityFXShadowVulkan.dll'
$original = [IO.File]::ReadAllBytes($dll)
$null = New-Item -ItemType Directory -Force -Path $Output
$common = @{
    Width = 3840
    Height = 2160
    Frames = $Frames
    Motion = $true
    MotionScale = $MotionScale
    Capture = !$NoCapture
    Camera = 'DistrictCamera'
    Scene = $Scene
    ReflectionRange = 0
    DynamicBufferPoolMiB = $DynamicBufferPoolMiB
    ShadowSurveyFrame = $ShadowSurveyFrame
    BinaryDir = $bin
}

$cases = @(switch ($Study) {
    'kernels' {
        foreach ($variant in $Variants) {
            @{ name = $variant; layout = 'classic'; rays = 1; variant = $variant; denoise = $true }
        }
    }
    'budgets' {
        foreach ($rays in $Budgets) {
            @{ name = "direct-$rays"; layout = 'classic'; rays = $rays }
            foreach ($variant in $Variants) {
                @{ name = "$variant-$rays"; layout = 'classic'; rays = $rays; variant = $variant; inline = $true }
            }
        }
    }
    'layouts' {
        foreach ($layout in $Layouts) {
            foreach ($rays in $Budgets) {
                @{ name = "$layout-direct-$rays"; layout = $layout; rays = $rays }
                foreach ($variant in $Variants) {
                    @{ name = "$layout-$variant-$rays"; layout = $layout; rays = $rays; variant = $variant; inline = $true }
                }
            }
        }
    }
})
if ($Reverse) { [Array]::Reverse($cases) }

try {
    foreach ($case in $cases) {
        if ($SkipDirect -and !$case.variant) { continue }
        $builtVariant = if ($case.variant) { $case.variant } else { 'stock' }
        $variantDll = Join-Path $variantsPath "$builtVariant.dll"
        [IO.File]::WriteAllBytes($dll, [IO.File]::ReadAllBytes($variantDll))
        $directory = Join-Path $Output $case.name
        $arguments = @{
            Output = $directory
            Layout = $case.layout
            ShadowRays = $case.rays
            ShadowClassifier = [bool]$case.variant
            ShadowDenoiser = [bool]$case.denoise
            ShadowClassifierInline = [bool]$case.inline
            ShadowClassifierGuard = if ($case.inline) { $TileGuard } else { 0 }
        }
        $case.name
        & "$PSScriptRoot/Run-RtBenchmark.ps1" @arguments @common
        Get-FileHash -LiteralPath $variantDll -Algorithm SHA256 |
            Select-Object Algorithm, Hash | ConvertTo-Json |
            Set-Content -LiteralPath (Join-Path $directory 'classifier-binary.json') -Encoding utf8
    }
} finally {
    [IO.File]::WriteAllBytes($dll, $original)
}
