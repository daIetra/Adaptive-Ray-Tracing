# Runbook

Run these commands from the workspace that contains `work`:

```powershell
$vk = 'work/FidelityFX-SDK/Samples/Upscalers/FidelityFX_FSR/vk'
$actor = 'work/cauldron-district/character.gltf'
$env:PYTHONPATH = (Resolve-Path work/python-deps).Path
& "$vk/Run-CauldronWorkflow.ps1" -Output 'work/rt-next-study' -BinaryDir "$vk/x64/Retest" `
    -Scene @('work/rt-quality-dense/district.gltf', $actor) `
    -FastScene @('work/rt-classifier-stress-one/district.gltf', $actor) `
    -ProfiledBridge 'work/rt-fidelityfx-bridge/Release/CauldronFidelityFXShadowVulkan.dll' `
    -ClassifierBridge 'work/rt-classifier-variants/eight-taps.dll' -Through Final
```

Use PowerShell 7.2+ and Python with Pillow. The example uses the local Pillow bundle. Add `-Build` after changing engine code. For the classifier alone, pass `-Study classifier -VariantDir 'work/rt-classifier-variants'` instead of the two bridge arguments. Existing study scripts remain available for arbitrary controls, adjacent captures and separate logical ray surveys.

| Stage | Default |
|---|---|
| Quick | 120 frames, dense BLAS/TLAS, capture and RGB gate |
| Intermediate | 240 frames, dense and optional fast scene at ×2.5, requested layouts, capture and RGB gate |
| Long | 600 frames, dense BLAS/TLAS, forward order, capture |
| Final | Repeat Long in reverse order without capture and require the minimum GPU gain in both orders |

The 240 checkpoint means a **240-frame benchmark duration**, not simulation frame 240. The analyzer checks the actual terminal simulation index and the light budgets. GPU time is the median span. CPU time is the median CPU span. The 1% low uses the mean of the slowest 1% of measured frame intervals. The RGB gate stays at 0.10% of pixels with a channel error greater than 2. PNG, SSIM, PSNR, luminance and pass timings are preserved in raw folders or stage JSON. The existing `summarize_shadow_denoiser.py --temporal` compares successive capture pairs.

A cache hit requires successful exit and matching fingerprints and evidence hashes. The key covers the runtime, shaders, configs, bridge, scenes and local glTF dependencies, IBL, Windows adapter/driver identities, settings and the case order. Include other loaded assets through `-CacheInput`. Use a new output directory when changing an external condition the runner cannot fingerprint, such as a power profile or display mode. A partial or stale case is renamed to preserve its artifacts. Process exits and timeouts can be retried once by default. A runtime lock prevents concurrent study staging, and a recovery journal restores the original DLL and config on the next launch after an abrupt interruption.

Save accepted results, rejected examples, DLL hashes, exact settings, the commit and the compact report. Use a local incremental Git bundle when an experiment needs to be transferable.

Run `tests/Test-CauldronStudy.ps1 -Output <fresh directory>` from the Vulkan sample to check the recovery and cache logic without launching a renderer.
