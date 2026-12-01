# Adaptive Ray Tracing

Experimental research project focused on improving real-time ray tracing efficiency through adaptive acceleration structures, shadow sampling and hybrid reflections.

**Status: early research prototype — source available on the development branch.** Results below are reported by the project author, not independently reproduced.

## Experimental results

AMD Radeon RX 9070, Vulkan, native 3840 × 2160, no upscaling or frame generation. Dense urban test scene with 8,986 BLAS leaves; reflections disabled for the shadow benchmark.

| Configuration | GPU time | FPS | 1% low |
|---|---:|---:|---:|
| Direct ray tracing | 18.854 ms | 54.14 | 39.81 |
| Optimized Shadow Classifier | 16.110 ms | 62.04 | 47.17 |
| Combined adaptive shadows | 14.163 ms | 67.76 | 51.60 |

The combined pipeline achieved +25.16% FPS and avoided 86.82% of measured logical ray queries on the first directional light. These results are scene-specific, not guaranteed game-wide gains.

## Components

- Experimental native Vulkan RT-MLAS and hybrid BLAS/MDLAS selection.
- Static acceleration structure reuse and caching.
- Optimized FidelityFX Shadow Classifier.
- Adaptive Shadow Refinement (ASR), using selective additional samples.
- Hybrid Stochastic Reflections and reflection denoising (in development).
- Experimental FSR 4.1.2 integration.
- Automated benchmark campaigns and result caching.

## Roadmap

1. Resolve HSR validation overhead, reflection denoiser artifacts and MDLAS traversal regressions.
2. Optimize the combined native rendering pipeline.
3. Stabilize FSR 4.1 and integrate frame generation.
4. Validate in real Vulkan games or engines.
5. Investigate DirectX 12 compatibility through existing open-source translation infrastructure.

## Environment

Ryzen 9 7900X, Radeon RX 9070 16 GB, 32 GB DDR5, Windows 11, AMD Cauldron 2, FidelityFX SDK 1.1.4 and 2.4.0, experimental AMD driver 26.20.25.01 and VK_AMDX_multi_level_acceleration_structure.

## Limitations

Single primary hardware configuration; experimental driver required for native RT-MLAS; MDLAS traversal can regress; reflections and FSR are not fully validated. No universal game compatibility or scientific novelty is claimed.

## Licensing

Built on AMD FidelityFX SDK 2.4.0 and Cauldron 2. Upstream components retain their applicable licenses and notices. This independent research project is not affiliated with AMD. Project-specific licensing and redistribution review remain pending.

## Repository guide

- [Rendering framework and shaders](Kits/Cauldron2/)
- [Vulkan sample and benchmark scripts](Samples/Upscalers/FidelityFX_FSR/vk/)
- [Benchmark report](https://github.com/daletra-devs/Adaptive-Ray-Tracing/blob/main/docs/BENCHMARKS.md)
- [Roadmap](https://github.com/daletra-devs/Adaptive-Ray-Tracing/blob/main/docs/ROADMAP.md)
- [Original AMD SDK documentation](docs/UPSTREAM-README.md)
- [SDK license](docs/license.md), [FidelityFX license](Kits/FidelityFX/docs/license.md), [third-party notices](3rdpartynotice.md)
