param(
    [Parameter(Mandatory)][string]$Output,
    [ValidateSet('classic','native','adaptive','classic-refit','hybrid-refit','switch')][string]$Layout = 'classic',
    [int]$Width = 2560, [int]$Height = 1440, [int]$Frames = 240,
    [switch]$Fsr, [switch]$FsrNativeAA, [switch]$FsrNoSharpening, [switch]$Capture,
    [ValidateRange(0,48)][int]$ShadowRays = 1,
    [ValidateRange(-1,48)][int]$SecondaryShadowRays = -1,
    [ValidateSet('off','raw','spatial','refine','temporal')][string]$CustomShadowDenoiser = 'off',
    [ValidateRange(0,10000)][int]$ShadowHistoryResetFrame = 0,
    [ValidateRange(1,3)][int]$ShadowRefineRadius = 1,
    [switch]$ShadowCompactVisibility, [switch]$ShadowRecheckClassified,
    [switch]$ShadowDenoiser, [switch]$ShadowClassifier, [switch]$ShadowClassifierInline,
    [ValidateRange(0,2)][int]$ShadowClassifierGuard = 0,
    [ValidateRange(0,10000)][int]$ShadowSurveyFrame = 0,
    [switch]$RawShadowMask, [switch]$ShadowCenterRay,
    [switch]$HybridReflections,
    [ValidateSet('legacy','direct','hybrid','queued-direct','queued','guarded','filtered','filtered-2d','filtered-guarded','filtered-fused','fused','selective','short-march','adaptive-screen')][string]$ReflectionMode = 'legacy',
    [ValidateRange(1,32)][int]$ReflectionSamples = 1,
    [ValidateRange(0,10000)][int]$ReflectionSurveyFrame = 0,
    [string]$ReflectionDenoiserBridge,
    [switch]$ReflectionAnimateSamples,
    [ValidateSet(0,160,512)][int]$ReflectionRange = 160,
    [string[]]$Scene, [string]$Camera, [switch]$Motion,
    [ValidateRange(0.25,4)][double]$MotionScale = 1.0,
    [ValidateRange(0,512)][int]$DynamicBufferPoolMiB = 0,
    [string]$BinaryDir = "$PSScriptRoot/x64/Release"
)

$ErrorActionPreference = 'Stop'
$bin = (Resolve-Path -LiteralPath $BinaryDir).Path
if ($ShadowClassifierInline -and (!$ShadowClassifier -or $ShadowDenoiser -or $RawShadowMask)) {
    throw 'Inline classifier experiments require the classifier on its own.'
}
if ($ShadowClassifierGuard -and !$ShadowClassifierInline) {
    throw 'The tile guard requires inline classifier mode.'
}
if ($CustomShadowDenoiser -ne 'off' -and (!$ShadowRays -or $ShadowDenoiser -or $RawShadowMask -or
    ($ShadowClassifier -and !$ShadowClassifierInline) -or $Fsr -or $FsrNativeAA -or
    ($CustomShadowDenoiser -eq 'refine' -and $ShadowRays -gt 40))) {
    throw 'Custom shadow reconstruction requires native resolution, a valid ray budget and optional inline classification.'
}
if ($ShadowSurveyFrame -and (!$Motion -or !$ShadowRays -or $ShadowSurveyFrame -gt $Frames -or $ShadowDenoiser -or
    ($ShadowClassifier -and !$ShadowClassifierInline) -or $RawShadowMask -or $Fsr -or $FsrNativeAA)) {
    throw 'The shadow-ray survey requires motion, native resolution, and direct or inline multisample shadows.'
}
if ($ShadowHistoryResetFrame -and ($CustomShadowDenoiser -ne 'temporal' -or !$Motion)) {
    throw 'History reset controls require temporal reconstruction with a fixed simulation step.'
}
if ($ShadowCompactVisibility -and $CustomShadowDenoiser -ne 'refine') {
    throw 'Compact shadow visibility requires adaptive refinement.'
}
if ($ShadowRecheckClassified -and ($CustomShadowDenoiser -ne 'refine' -or !$ShadowClassifierInline)) {
    throw 'Rechecking classified pixels requires combined shadow refinement and inline classification.'
}
if ($ShadowSurveyFrame -and $CustomShadowDenoiser -ne 'off' -and $ShadowRays -gt 40) {
    throw 'The custom shadow survey compares to a reference of 40 rays.'
}
if (($ShadowDenoiser -or $ShadowClassifier) -and !(Test-Path -LiteralPath (Join-Path $bin 'CauldronFidelityFXShadowVulkan.dll'))) {
    throw 'Build and stage CauldronFidelityFXShadowVulkan.dll before enabling FidelityFX shadow passes.'
}
if (($HybridReflections -or $ReflectionMode -ne 'legacy') -and ($Fsr -or $FsrNativeAA -or $ReflectionRange -eq 0 -or $Width -lt 64 -or $Height -lt 64)) {
    throw 'The experimental hybrid reflections require native resolution and enabled reflections.'
}
if ($ReflectionMode -in 'queued','guarded','filtered','filtered-2d','filtered-guarded','filtered-fused','fused','selective','short-march','adaptive-screen' -and $ReflectionSamples -ne 1) {
    throw 'The queued hybrid path currently supports one sample per pixel.'
}
if ($ReflectionSurveyFrame -and ($ReflectionMode -notin 'queued-direct','queued','guarded','filtered','filtered-2d','filtered-guarded','filtered-fused','fused','selective','short-march','adaptive-screen' -or
    !$Motion -or $ReflectionSurveyFrame -gt $Frames)) { throw 'Reflection surveys require an eligible queued benchmark frame.' }
if ($ReflectionMode -like 'filtered*') {
    if (!$ReflectionDenoiserBridge) { throw 'Provide the Vulkan Reflection Denoiser bridge DLL.' }
    $ReflectionDenoiserBridge = (Resolve-Path -LiteralPath $ReflectionDenoiserBridge).Path
}
$out = New-Item -ItemType Directory -Path $Output
$config = Join-Path $bin 'configs/fsrapiconfig.json'
$original = [IO.File]::ReadAllBytes($config)
$setup = [Text.Encoding]::UTF8.GetString($original) | ConvertFrom-Json -AsHashtable
$options = $setup['FidelityFX FSR FFXAPI']
$options.BuildRayTracingAccelerationStructure = $true
$options.RayTracingLayout = $Layout
$options.BenchmarkRawTimings = $true
if (!$options.Contains('Presentation')) { $options.Presentation = @{} }
$options.Presentation.Vsync = $false
if ($DynamicBufferPoolMiB) {
    if (!$options.Contains('Allocations')) { $options.Allocations = @{} }
    $options.Allocations.DynamicBufferPoolSize = $DynamicBufferPoolMiB * 1MB
}
$options.RenderModuleOverrides.LightingRenderModule = @{
    RayTracedShadows = $true
    ShadowRays = $ShadowRays
    FidelityFXShadowDenoiser = [bool]$ShadowDenoiser
    FidelityFXShadowClassifier = [bool]$ShadowClassifier
    FidelityFXShadowClassifierInline = [bool]$ShadowClassifierInline
    FidelityFXShadowClassifierGuard = $ShadowClassifierGuard
    FidelityFXRawShadowMask = [bool]$RawShadowMask
    FidelityFXShadowCenterRay = [bool]$ShadowCenterRay
    FidelityFXHybridReflections = [bool]$HybridReflections
    ReflectionRange = $ReflectionRange
}
if ($ShadowSurveyFrame) {
    $options.RenderModuleOverrides.LightingRenderModule.FidelityFXShadowSurveyFrame = $ShadowSurveyFrame
}
if ($SecondaryShadowRays -ge 0) {
    $options.RenderModuleOverrides.LightingRenderModule.SecondaryShadowRays = $SecondaryShadowRays
}
if ($ReflectionMode -ne 'legacy') {
    $options.RenderModuleOverrides.LightingRenderModule.FidelityFXReflectionMode = $ReflectionMode
    $options.RenderModuleOverrides.LightingRenderModule.FidelityFXReflectionSamples = $ReflectionSamples
    if ($ReflectionAnimateSamples) {
        $options.RenderModuleOverrides.LightingRenderModule.FidelityFXReflectionAnimateSamples = $true
    }
    if ($ReflectionSurveyFrame) {
        $options.RenderModuleOverrides.LightingRenderModule.FidelityFXReflectionSurveyFrame = $ReflectionSurveyFrame
    }
    if ($ReflectionMode -like 'filtered*') {
        $options.RenderModuleOverrides.LightingRenderModule.FidelityFXReflectionDenoiserBridge = $ReflectionDenoiserBridge
    }
}
if ($CustomShadowDenoiser -ne 'off') {
    $options.RenderModuleOverrides.LightingRenderModule.FidelityFXCustomShadowDenoiser = @('off','raw','spatial','refine','temporal').IndexOf($CustomShadowDenoiser)
}
if ($ShadowHistoryResetFrame) {
    $options.RenderModuleOverrides.LightingRenderModule.FidelityFXShadowHistoryResetFrame = $ShadowHistoryResetFrame
}
if ($CustomShadowDenoiser -eq 'refine') {
    $options.RenderModuleOverrides.LightingRenderModule.FidelityFXShadowRefineRadius = $ShadowRefineRadius
    $options.RenderModuleOverrides.LightingRenderModule.FidelityFXShadowCompactVisibility = [bool]$ShadowCompactVisibility
    $options.RenderModuleOverrides.LightingRenderModule.FidelityFXShadowRecheckClassified = [bool]$ShadowRecheckClassified
}
$options.RenderModuleOverrides.FSRApiRenderModule.DisableFrameGeneration = $true
$options.RenderModuleOverrides.FSRApiRenderModule.NativeResolution = !($Fsr -or $FsrNativeAA)
$options.RenderModuleOverrides.FSRApiRenderModule.FsrNativeAA = [bool]$FsrNativeAA
$options.RenderModuleOverrides.FSRApiRenderModule.FsrDisableSharpening = [bool]$FsrNoSharpening
if ($Motion) {
    $options.BenchmarkFixedDelta = $MotionScale / 60.0
    $options.BenchmarkCameraMotion = $true
}
if ($Scene) {
    $options.NoParticles = $true
    $options.Content.Scenes = @($Scene | ForEach-Object {
        [IO.Path]::GetRelativePath($bin, (Resolve-Path -LiteralPath $_).Path)
    })
    $options.Content.Camera = $Camera
}
$settings = $setup | ConvertTo-Json -Depth 40
$settings | Set-Content (Join-Path $out 'settings.json') -Encoding utf8
$previousLayerFilter = $env:VK_LOADER_LAYERS_DISABLE
$env:VK_LOADER_LAYERS_DISABLE = '~implicit~'
$p = $null
try {
    $settings | Set-Content -LiteralPath $config -Encoding utf8
    $arguments = "-resolution $Width $Height -benchmark duration=$Frames path=`"$($out.FullName)`" json"
    if ($Capture) { $arguments = "-screenshot $arguments" }
    $p = Start-Process -FilePath "$bin/FidelityFX_FSR.exe" -WorkingDirectory $bin -WindowStyle Normal -PassThru `
        -ArgumentList $arguments -RedirectStandardOutput (Join-Path $out 'stdout.txt') `
        -RedirectStandardError (Join-Path $out 'stderr.txt')
    if (!$p.WaitForExit(150000)) {
        Stop-Process -InputObject $p
        throw "Cauldron benchmark timed out (PID $($p.Id))."
    }
    if ($p.ExitCode -ne 0) { throw "Cauldron benchmark exited with code $($p.ExitCode)." }
    $result = Get-ChildItem -LiteralPath $out.FullName -File -Filter '*perf*.json'
    if (!$result) { throw 'Cauldron did not export a benchmark.' }
    $data = Get-Content -LiteralPath $result.FullName -Raw | ConvertFrom-Json
    if ($data.DisplayResolution[0] -ne $Width -or $data.DisplayResolution[1] -ne $Height) {
        throw "Unexpected display resolution $($data.DisplayResolution -join 'x')."
    }
    if ($data.FrameTimings.Count -ne $Frames -or !$data.FrameTimings[0].gpu_pass_ms.'RT lighting dispatch') {
        throw 'Cauldron did not export the requested ray-query benchmark frames.'
    }
    if ($ShadowDenoiser -and ($data.FrameTimings | Where-Object { !$_.gpu_pass_ms.'FidelityFX Shadow Denoiser dispatch' } | Select-Object -First 1)) {
        throw 'FidelityFX denoiser timings are missing.'
    }
    if ($ShadowClassifier -and ($data.FrameTimings | Where-Object { !$_.gpu_pass_ms.'FidelityFX Shadow Classifier dispatch' } | Select-Object -First 1)) {
        throw 'FidelityFX classifier timings are missing.'
    }
    if ($ReflectionMode -ne 'adaptive-screen' -and ($HybridReflections -or $ReflectionMode -in 'hybrid','queued','guarded','filtered','filtered-2d','filtered-guarded','filtered-fused','fused','selective','short-march') -and
        ($data.FrameTimings | Where-Object { !$_.gpu_pass_ms.'FidelityFX reflection depth hierarchy' } | Select-Object -First 1)) {
        throw 'FidelityFX reflection hierarchy timings are missing.'
    }
    if ($ReflectionMode -eq 'adaptive-screen' -and
        ($data.FrameTimings | Where-Object { !$_.gpu_pass_ms.'HSR classify and trace' } | Select-Object -First 1)) {
        throw 'Fused adaptive HSR timings are missing.'
    }
    if ($ReflectionMode -ne 'legacy' -and !(Select-String -LiteralPath "$bin/Cauldron.log" -SimpleMatch 'HSR geometry table:' -Quiet)) {
        throw 'The renderer did not initialize the reflection geometry table.'
    }
    if ($ReflectionMode -like 'filtered*' -and !$data.FrameTimings[0].gpu_pass_ms.'HSR AMD Reflection Denoiser') {
        throw 'AMD Reflection Denoiser timing is missing.'
    }
    if ($data.FrameTimings | Where-Object {
        $_.display_width -ne $Width -or $_.display_height -ne $Height -or
        $_.render_width -ne $data.RenderResolution[0] -or $_.render_height -ne $data.RenderResolution[1]
    } | Select-Object -First 1) {
        throw 'The render or display resolution changed during the measured frames.'
    }
    if ($Capture) {
        $captureFile = Get-ChildItem -LiteralPath $out.FullName -File -Filter '*.png'
        if (@($captureFile).Count -ne 1 -or $captureFile.Name -notlike "*_${Width}x${Height}_*.png") {
            throw 'The requested full-resolution PNG was not exported.'
        }
    }
    $data | Select-Object GPU,DriverVersion,DisplayResolution,RenderResolution,AvgFPS | ConvertTo-Json -Compress
} finally {
    if ($p -and !$p.HasExited) {
        Stop-Process -InputObject $p -ErrorAction SilentlyContinue
        $p.WaitForExit()
    }
    $env:VK_LOADER_LAYERS_DISABLE = $previousLayerFilter
    [IO.File]::WriteAllBytes($config, $original)
    if (Test-Path -LiteralPath "$bin/Cauldron.log") { Copy-Item -LiteralPath "$bin/Cauldron.log" -Destination $out.FullName }
}
