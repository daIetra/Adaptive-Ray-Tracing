# Adaptive Ray Tracing

Adaptive Ray Tracing is a Vulkan research project built on AMD Cauldron 2. It reduces the work spent on real-time shadows, reflections and acceleration structures while preserving a measured image-quality target.

## Phase one

- **Shadows.** The eight-tap FidelityFX Shadow Classifier identifies uncertain pixels. Adaptive refinement starts at 16 rays for the first directional light and completes the 40-ray sequence where visibility is uncertain or conflicts with its neighborhood.
- **Reflections.** Adaptive-screen Hybrid Stochastic Reflections (HSR) combines tile classification, a bounded screen-space trace and hardware fallback. The selected path reads the original G-buffer and avoids the separate depth pyramid and intermediate reflection queues used by other modes.
- **Acceleration structures.** The default layout is classic BLAS/TLAS. Use corrected Vulkan `classic-refit` as the performance reference. Experimental `hybrid-refit` uses one TLAS and the same BLAS refit, placing eligible distant and repeated groups in MDLAS with distance hysteresis and a bounded pose cache. `native` and the earlier `adaptive` layout remain available.

On the phase-one matched 60-frame, native 4K run with the optimized shadows and HSR enabled, `classic-refit` ran at **31.512 ms GPU, 31.00 FPS**. The experimental hybrid ran at **33.296 ms GPU, 29.21 FPS** with identical terminal RGB. It used **1.138 MiB** of TLAS and MDLAS result capacity versus **2.107 MiB** for classic. On this scene, the memory savings came with a frame-time cost. [Full-pipeline measurements and reproduction](docs/cauldron/phase-one-validation.md)

Targeted dense near-field RT-MLAS traversal work is paused pending better profiling support or new technical information. The experimental Vulkan layout and historical findings remain available. Measurements cover one primary platform and specific scenes and trajectories. [Technical report for AMD](docs/cauldron/amd-rt-mlas-phase-one.md)

## Integration and reproduction

- [Pinned dependencies, clean setup and build](docs/DEPENDENCIES.md)
- [Build, component boundaries and benchmark commands](docs/cauldron/phase-one-validation.md)
- [Historical benchmarks](docs/BENCHMARKS.md)
- [Development status](docs/ROADMAP.md)
- [Known issues](https://github.com/daIetra/Adaptive-Ray-Tracing/issues)

The project retains applicable [AMD licensing](docs/license.md), [third-party notices](3rdpartynotice.md) and source headers. Obtain the experimental driver, legacy FidelityFX SDK, build dependencies and scene assets from their original distributions. This is independent research using AMD technology.
