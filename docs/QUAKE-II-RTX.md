# Quake II RTX — experimental RT-MLAS validation

Status: initial game validation complete; optimization and extended validation in progress. These are maintainer-reported measurements, not independently reproduced. The local prototype, raw logs, patches and CSVs have not yet been published in this repository.

## Environment and methodology

Quake II RTX v1.8.0, upstream [d65761f](https://github.com/NVIDIA/Q2RTX/tree/d65761f27be5cece1d36b21d03dd1437ef383399), RX 9070, Ryzen 9 7900X, Windows display driver 32.0.32029.2010. The standard Vulkan ICD reports 26.11.2 (LLPC) and does not expose AMDX. An extracted experimental AMD ICD (DLL 9.2.10.421) exposes VK_AMDX_multi_level_acceleration_structure revision 1 through process-local VK_DRIVER_FILES; no global driver installation. Steam installation preserved. FSR, dynamic resolution, VSync and implicit layers disabled; no frame generation.

Installation q2demo1 replay, 631 frames, two replays per process, second replay FPS, forward/reverse layout order. GPU timings are medians of nine 60-sample windows. Classic uses conventional BLAS/TLAS; Native uses one geometry MDLAS; Adaptive keeps world, rebuilt and near rigid BLAS direct and groups distant rigid leaves (256 Quake units). Effects TLAS unchanged. Stable leaf slots preserve hit metadata. Unsupported AMDX falls back to Classic.

## Initial matched ray-query results

| Resolution | Layout | FPS forward/reverse | GPU ms forward/reverse | BVH ms forward/reverse |
|---|---|---|---|---|
|1080p|Classic|151.07 / 146.13|6.349 / 6.514|0.357 / 0.358|
|1080p|Native|126.35 / 125.80|7.628 / 7.641|0.371 / 0.367|
|1080p|Adaptive|133.49 / 135.00|7.252 / 7.143|0.363 / 0.357|
|1440p|Classic|89.99 / 89.26|10.833 / 10.848|0.369 / 0.371|
|1440p|Native|74.47 / 72.39|13.136 / 13.465|0.379 / 0.383|
|1440p|Adaptive|78.33 / 77.46|12.535 / 12.553|0.381 / 0.380|
|4K|Classic|41.13 / 40.73|23.969 / 24.039|0.392 / 0.389|
|4K|Native|34.05 / 32.46|28.838 / 29.626|0.397 / 0.404|
|4K|Adaptive|36.46 / 36.24|27.223 / 27.245|0.385 / 0.389|

Unmodified standard-ICD reference: 150.38, 89.78 and 41.74 FPS respectively; not the matched experimental-ICD control.

| Layout | TLAS bytes | MDLAS bytes | Combined bytes | Max sampled children |
|---|---:|---:|---:|---:|
|Classic|21628|0|21628|0|
|Native|10000|16432|26432|36|
|Adaptive|14612|12340|26952|27|

Combined capacity increases 22.2% and 24.6%; dynamic BLAS capacity 7,688,584 bytes and scratch 33,554,432 bytes unchanged. These are requested result capacities, not total VRAM. The synthetic memory savings do not transfer to this replay. Distance sweep at 0 and 512 units did not establish a clear gain. Both tracing backends completed smoke replays; fallback verified.

Image screening at three 1080p poses: Classic repeat PSNR 43.17–44.62 dB, Native 40.80–41.11, Adaptive 41.56–42.14. Pixels exceeding 10 RGB levels: 0.122–0.269%, 0.551–0.593%, 0.365–0.473% respectively. Two additional spawn views had at most 0.027% over-threshold pixels in the upper half; weapon animation was not synchronized. Full image and per-ray equivalence remain unverified.

## Optimization campaign — preliminary ablation

Separate instrumented campaign, 1080p Installation. Flag-only keeps Classic hierarchy and hit metadata identical, enabling only the AMDX pipeline creation flag.

| Backend | Classic GPU ms | Flag-only GPU ms | Classic BLAS ms | Refit BLAS ms | Refit GPU ms |
|---|---:|---:|---:|---:|---:|
|Ray query|6.535|7.203|0.280|0.263|6.689|
|RT pipeline|6.253|6.742|0.286|0.267|6.301|

Flag-only overhead: 0.668 ms (+10.2%) and 0.489 ms (+7.8%), without changing result capacities. Ray-query direct lighting increased from 0.727 to 0.922 ms. Native and Adaptive add further cost at the same flag state; hierarchy and hit-ID decoding are not individually isolated. Compiler or traversal causes require further profiling.

Implemented locally: dynamic triangle BLAS UPDATE with periodic 64-frame rebuild and topology checks; frame-slot-local exact immutable MDLAS reuse; transformed bounds, projected-area/leaf-count gate and 0.8 distance exit ratio; combined configuration; paired conventional/AMDX pipelines with matching shader binding tables, selecting conventional only when no MDLAS children are live; semantic primary-hit/depth audit. Refit reduced build time but increased total GPU time and reserved capacity. Exact cache showed no sampled hits in the moving replay. Bounds rejected the aggregate; fixed AMDX permutation retained its overhead. Conditional pipeline selection is implemented but its performance validation remains pending.

## Portability and next steps

- Cross-placement pose sharing remains blocked by placement-specific leaf IDs and missing corresponding AMDX level intrinsic in the pinned GLSL compiler. The original multi-pose cache is not ported.
- Changing-content MDLAS UPDATE, spatial grouping, GPU ray routing and tetrahedral cage asset conversion remain open.
- Cauldron shadow classifier, adaptive ray budgets, HSR and denoising cannot be transferred directly without preserving Q2RTX stochastic estimator, path throughput, material and temporal semantics.
- Complete the matched optimization matrix at all resolutions and both backends; retry invalid 1440p Classic RT-pipeline coverage (excluded), validate conditional pipeline selection, hit parity, long runs and additional levels.
- Test repeated multi-BLAS hierarchies separately from ordinary game geometry; compare memory and GPU time, including AMDX flag controls.
- Investigate driver/compiler overhead and Linux RADV feature exposure; publish patches and raw evidence after review.

The evidence supports workload-dependent benefits, not universal MDLAS acceleration. See [roadmap](ROADMAP.md) and [Cauldron final report](cauldron/amd-rt-mlas-final.md).
