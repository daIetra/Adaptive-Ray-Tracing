param(
    [Parameter(Mandatory)][string]$Output,
    [Parameter(Mandatory)][string]$BinaryDir,
    [Parameter(Mandatory)][string]$VariantDir,
    [Parameter(Mandatory)][string[]]$Scene,
    [ValidateSet('kernels','budgets','layouts')][string]$Study = 'kernels',
    [ValidatePattern('^[a-z][a-z0-9-]*$')][string[]]$Variants = @('stock','early-exit','eight-taps','native-wave'),
    [ValidateSet('classic','adaptive','native')][string[]]$Layouts = @('classic','adaptive','native'),
    [ValidateRange(32,10000)][int]$Frames = 120,
    [ValidateRange(0.25,4)][double]$MotionScale = 1.0,
    [int[]]$Budgets = @(8, 24, 40),
    [ValidateRange(0,2)][int]$TileGuard = 0,
    [ValidateRange(0,512)][int]$DynamicBufferPoolMiB = 0,
    [ValidateRange(0,10000)][int]$ShadowSurveyFrame = 0,
    [switch]$NoCapture, [switch]$SkipDirect, [switch]$Reverse,
    [switch]$Resume, [switch]$Compact,
    [ValidateRange(0,2)][int]$RetryCount = 0,
    [string[]]$CacheInput
)

$ErrorActionPreference = 'Stop'
$bin = (Resolve-Path -LiteralPath $BinaryDir).Path
$variantsPath = (Resolve-Path -LiteralPath $VariantDir).Path
. "$PSScriptRoot/CauldronStudy.ps1"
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

$runtime = Open-CauldronStudy $bin
try {
    $inputKey = if ($Resume) { Get-CauldronInputs $runtime $Scene @('classifier', [bool]$Reverse, $cases.name, [bool]$SkipDirect) $CacheInput }
    $hashes = @{}
    foreach ($case in $cases) {
        if ($SkipDirect -and !$case.variant) { continue }
        $builtVariant = if ($case.variant) { $case.variant } else { 'stock' }
        $variantDll = Join-Path $variantsPath "$builtVariant.dll"
        if (!$hashes.ContainsKey($builtVariant)) { $hashes[$builtVariant] = (Get-FileHash -LiteralPath $variantDll).Hash }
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
        $tag = @{ name = 'classifier-binary.json'; data = @{ Algorithm = 'SHA256'; Hash = $hashes[$builtVariant] } }
        Invoke-CauldronCase $runtime $common $arguments $variantDll $hashes[$builtVariant] $tag $inputKey $RetryCount $Compact
    }
} finally {
    Close-CauldronStudy $runtime
}
