# Phase-one Vulkan integration and validation

## Profiles and results

The performance reference uses the optimized shadow classifier, adaptive shadow refinement, adaptive-screen HSR, classic Vulkan BLAS/TLAS and the validated skinned BLAS refit. The same-binary comparison changes the acceleration-structure layout and its required Vulkan pipeline permutation. The experimental hybrid uses the current MDLAS cache and the triangle-only query specialization with the same enabled rendering passes.

| Native 4K, 60 measured frames, classic first | Corrected classic-refit | Experimental hybrid-refit |
|---|---:|---:|
| GPU frame median, ms | 31.512 | 33.296 |
| CPU frame median, ms | 31.667 | 33.358 |
| Mean FPS / 1% low | 31.00 / 25.19 | 29.21 / 22.46 |
| CPU selection and submission, ms | 0.244 | 0.964 |
| BLAS / TLAS pass, ms | 0.039 / 0.157 | 0.040 / 0.129 |
| MDLAS build pass, ms | — | 0.024 |
| Classifier / multisample shadows / reconstruction, ms | 0.131 / 0.245 / 0.341 | 0.128 / 0.241 / 0.334 |
| RT lighting / HSR classify and trace, ms | 24.442 / 2.862 | 25.935 / 2.936 |
| VRAM median / peak, MiB | 2,436.43 / 2,469.93 | 2,427.24 / 2,482.43 |
| TLAS + MDLAS result capacity, MiB | 2.107 | 1.138 |
| Active MDLAS placements at logged sample | 0 | 133 |
| RGB pixels differing by more than two levels | Reference | 0.00000%, pixel-exact |

The hybrid reduced logged result capacity by **46.0%** and the TLAS pass by **0.028 ms**. GPU frame time increased by **1.784 ms** and the 1% low fell from 25.19 to 22.46 FPS. The short result supports keeping the classic default and the hybrid opt-in. The result does not isolate a cause for the hybrid frame-time increase. The capacity excludes BLAS, scratch and AS input buffers. The log samples are periodic and are not matched to the terminal capture. Both list 6,159 BLAS leaves. The hybrid reported 3,733 TLAS instances, 12 resident MDLAS allocations, 74 cumulative recycles and zero budget blocks at its final periodic sample. CPU selection and submission is the median of the per-frame `layout_cpu_ms` marker. VRAM is Vulkan's local heap usage estimate. The median and peak use the same 60 measured frames in each run. Full precision and case fingerprints are in the [benchmark data](phase-one-global-60.json).

### Compatible evidence and coverage

- **Pre-custom reference.** No cached pre-custom run matches this driver, scene, enabled passes and trajectory. Historical direct shadows use reflections off, while the paired HSR control already uses combined adaptive shadows.
- **Current optimized classic.** Cached long corrected classic-refit runs on the wet district measured **29.173 / 28.951 ms GPU** in forward and reverse order, with **33.86 / 34.11 FPS** and **24.82 FPS 1% low** in both runs. These are historical full-pipeline measurements from a separate binary and run series. [Historical timings and settings](rt-mlas-targeted.md#3-validation)
- **Integrated hybrid.** The table above measures the assembled selection, cache, refit and shader path. No long run was triggered for this slower candidate. An earlier hybrid prototype saved **41.0%** of TLAS + MDLAS result capacity and was **0.287 ms slower / 0.027 ms faster** than classic-refit over the two long orders. That prototype predates the current cache. [Archived prototype](rt-mlas-results.md)

The different historical savings are individual comparisons. A pre-custom to phase-one full-pipeline gain remains unmeasured.

## Pass review

| Candidate | Decision |
|---|---|
| Share depth, normals and reconstructed positions | Lighting, adaptive refinement and adaptive-screen HSR already bind the same G-buffer depth and packed normals. The paths decode or reconstruct locally at different stages, and HSR samples other pixels for its screen hit. A full-size RGBA16F position image at native 4K would require about 63.3 MiB and add a full-frame write plus reads. The available measurements did not establish a bandwidth or GPU-time saving for that trade. |
| Fuse shadow reconstruction with HSR or lighting | Shadow reconstruction reads neighboring visibility and validates the surface before lighting consumes its output. HSR has its own tile-local classification and writes the reflection result the lighting pass reads. A fusion would have to preserve cross-tile producer/consumer ordering or repeat work, while extending shader live ranges. The already measured HSR fusion is kept. |
| Share temporary storage or narrow synchronization | Adaptive-screen HSR already avoids the separate depth hierarchy, intermediate queues and indirect dispatch of the other modes. The dynamic MDLAS cache already deduplicates exact frame requests and recycles its input, result and scratch allocations. The audited transitions protect actual compute reads, writes or AS builds. A shared mutable build workspace would serialize reuse and needs separate evidence of a net win. |

These were source reviews. No additional pass transformation reached the benchmark stage.

## Modular integration

| Component | Source and integration contract |
|---|---|
| Shadow Classifier | [FidelityFX bridge](../../Kits/Cauldron2/rendermodules/lighting/legacy_vk/README.md). Provide raster cascades for the first directional light plus the depth and normal inputs expected by the shader. The compact tile list is scattered into a mask for the inline path. |
| Adaptive shadow refinement | [Reconstruction shader](../../Kits/Cauldron2/rendermodules/lighting/shaders/shadow_reconstruction.h). Match the full-budget ray sequence, visibility input and depth/normal conventions. The combined profile can recheck classifier decisions. |
| Hybrid Stochastic Reflections | [Vulkan HSR integration](reflections-vulkan.md). Match depth and G-buffer layout, bind the active TLAS and supply off-screen hit material data with consistent instance and primitive IDs. The selected adaptive-screen profile does not use the experimental AMD reflection denoiser. |
| BLAS/refit and MDLAS | `rtresources_vk.cpp` in the [Cauldron source patch](../../Integrations/fidelityfx-sdk-2.4.0.patch). Keep skinned meshes in direct BLAS. The hybrid checks exact local geometry keys, aggregate bounds, a minimum of eight matching placements, and entry/exit distances of 92/73.6 scene units, subject to the projected-area rule. Eligible grouped animation may reuse or recycle allocations. The experimental layout falls back to classic BLAS/TLAS with BLAS refit when the extension is unavailable. |
| Shared resources | `lightingrendermodule.cpp` in the [Cauldron source patch](../../Integrations/fidelityfx-sdk-2.4.0.patch). Preserve producer/consumer ordering for the G-buffer, first-light mask, reconstructed visibility, reflection result and AS builds. Enable the AMDX pipeline flag for pipelines that can read a TLAS with MDLAS children. |

## Reproduce the full-pipeline A/B

Measured on a Ryzen 9 7900X, Radeon RX 9070 16 GB, 32 GB DDR5 and Windows 11 Pro build 26300. Cauldron 2 is based on FidelityFX SDK 2.4.0. The Vulkan study uses the 1.1.4 shadow bridge and AMD 26.20.25.01 LLPC (Windows driver 32.0.32025.1005). Vulkan reported internal driver version 2.0.421 in the preceding extension audit. Use the same AMD ICD explicitly if multiple ICDs are installed. [AMD driver release notes](https://www.amd.com/en/resources/support-articles/release-notes/RN-RAD-WIN-26-20-25-01-EXPANDED-VLK-SUPPORT.html)

1. Prepare MSBuild x64 and a dedicated runtime directory under the Vulkan sample's `x64` directory. Build with `Build-CauldronVulkan.ps1`. Its recorded defaults are v145/MSVC 14.50.35717. Supply compatible Vulkan Headers and generated include directories if outside the layout in the [build guide](../../.agents/skills/cauldron-vulkan-development/references/build-and-diagnosis.md).
2. Build the eight-tap bridge from upstream FidelityFX 1.1.4 at `c6efa6bf7f2027b3ec94f28578bb5965eabb9e55`. Generate the classifier source with `prepare_shadow_classifier.py <stock-source> <output> --variant eight-taps` before rebuilding the legacy backend. See the [bridge instructions](../../Kits/Cauldron2/rendermodules/lighting/legacy_vk/README.md). Install PowerShell 7.2+ and Python with Pillow for the comparator.
3. Generate the wet district with `generate_rt_district.py <fixture-dir> --reflection-stress --grid 14 --detail 5 --additional-lights 1 --character <CesiumMan.glb>`. Obtain the GLB from the [upstream Cesium Man model](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/CesiumMan). The district GLTF regenerated from these settings matches the measured input hash. Use the [benchmark data](phase-one-global-60.json) to check the model, dependencies and bridge against the archived inputs.
4. Use the fixed-step camera (1/60 s) at normal speed and native 3840 × 2160 with FSR, Frame Generation and VSync off. The runner sets the render options. If using the experimental Windows ICD, set `VK_DRIVER_FILES` to its manifest and supply the manifest and loaded ICD DLL in `-CacheInput`. The logged MDLAS instance count must be positive for the hybrid.

Run from the root of the materialized FidelityFX tree with the indicated paths set to your inputs. The [dependency guide](../DEPENDENCIES.md) describes how to assemble that tree.

```powershell
$vk = 'Samples/Upscalers/FidelityFX_FSR/vk'
& "$vk/Run-HsrStudy.ps1" -Output $run -BinaryDir $runtime `
    -Scene @($district, $actor) -Bridge $eightTapBridge `
    -Layouts classic-refit,hybrid-refit -Modes adaptive-screen `
    -Frames 60 -CombinedShadows -AnimateSamples -CacheInput @($icdManifest, $icdDll)

python "$vk/report_hsr_study.py" --compare-layouts `
    --reference "$run/classic-refit-adaptive-screen-1" `
    --case "$run/hybrid-refit-adaptive-screen-1" --output "$run/report.json"
```

The comparator checks matching settings, driver, resolution and simulation key. The 60-frame pair captures simulation frame 93. The acceptance threshold is at most 0.10% of pixels with any RGB channel differing by over two 8-bit levels. GPU and CPU spans and pass timestamps are medians. FPS and 1% low come from observed frame intervals. Use a short screen first. Reserve 600 frames in both orders for promising changes, with a separate run folder and `-Reverse` for the second order. The [benchmark runbook](../../.agents/skills/cauldron-vulkan-benchmarks/references/runbook.md) describes cache keys, evidence and recovery.
