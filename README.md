# Adaptive Ray Tracing

Adaptive Ray Tracing is an active, experimental, open-source graphics research project built on AMD Cauldron 2 and Vulkan. It investigates how to reduce the cost of real-time shadows, reflections and acceleration structures while meeting measured image-quality targets.

The initial validation campaign is complete. The next phase will study Mesa RADV on Linux, investigate dense near-field traversal and hybrid RT-MLAS routing, assess DirectX 12 / DXR feasibility, and extend matched benchmarks.

**[Development roadmap](docs/ROADMAP.md)**

## Real-game validation: Quake II RTX

An isolated Quake II RTX v1.8.0 prototype validates native and adaptive RT-MLAS layouts on RX 9070. Classic remains faster in the matched 1080p, 1440p and 4K replay; combined TLAS/MDLAS capacity increases in this workload. A preliminary flag-only control isolates +10.2% ray-query and +7.8% RT-pipeline GPU frame-time overhead at 1080p with unchanged hierarchy. The extended optimization campaign remains in progress. See [game validation and limitations](docs/QUAKE-II-RTX.md).

## Cauldron Vulkan

- **Shadows.** The eight-tap FidelityFX Shadow Classifier identifies uncertain pixels. Adaptive refinement starts at 16 rays for the first directional light and completes the 40-ray sequence where visibility is uncertain or conflicts with its neighborhood.
- **Reflections.** Adaptive-screen Hybrid Stochastic Reflections (HSR) combines tile classification, a bounded screen-space trace and hardware fallback. The selected path reads the original G-buffer and avoids the separate depth pyramid and intermediate reflection queues used by other modes.
- **Acceleration structures.** The default layout is classic BLAS/TLAS. Use corrected Vulkan `classic-refit` as the performance reference. Experimental `hybrid-refit` uses one TLAS and the same BLAS refit, placing eligible distant and repeated groups in MDLAS with distance hysteresis and a bounded pose cache. `native` and the earlier `adaptive` layout remain available.

On the phase-one matched 60-frame, native 4K run with the optimized shadows and HSR enabled, `classic-refit` ran at **31.512 ms GPU, 31.00 FPS**. The experimental hybrid ran at **33.296 ms GPU, 29.21 FPS** with identical terminal RGB. It used **1.138 MiB** of TLAS and MDLAS result capacity versus **2.107 MiB** for classic. On this scene, the memory savings came with a frame-time cost. [Full-pipeline measurements and reproduction](docs/cauldron/phase-one-validation.md)

## Tetrahedral cages and final scale tests

The standalone Playground prototype partitions rest-pose geometry into static mini-BLASes and animates their affine instance transforms. On the experimental driver, 1,000 near-field plants with independent poses ran at **5.72 ms GPU** with flat cage instancing and **8.82 ms** with one MDLAS per pose. With ten repeated poses, the MDLAS cage layout reduced AS result allocation from **10.75 to 1.90 MiB**.

The final standard-driver campaign measured KHR layouts up to **25,000 plants** at native 1080p, 1440p and 4K. In both 120-frame 1080p orders, flat cages used **3.39–3.41 ms GPU** against **9.27–9.45 ms** for uncut GPU skinning. The cage path had higher CPU wall time. These figures come from off-screen passes. The host driver no longer exposed RT-MLAS during this campaign, so the scale and resolution results cover KHR only.

The existing classic renderer remains the default. The tetrahedral prototype is optional, and the final MDLAS refit, spatial workload and dual-pipeline probes are isolated on the research branch. [Final technical report for AMD](docs/cauldron/amd-rt-mlas-final.md) · [Phase-two study](docs/cauldron/phase-two-tetrahedral-mlas.md)

## Integration and reproduction

- [Pinned dependencies, clean setup and build](docs/DEPENDENCIES.md)
- [Build, component boundaries and benchmark commands](docs/cauldron/phase-one-validation.md)
- [Final and historical benchmarks](docs/BENCHMARKS.md)
- [Known issues](https://github.com/daIetra/Adaptive-Ray-Tracing/issues)

The project retains applicable [AMD licensing](docs/license.md), [third-party notices](3rdpartynotice.md) and source headers. Obtain the experimental driver, legacy FidelityFX SDK, build dependencies and scene assets from their original distributions. This is independent research using AMD technology.
