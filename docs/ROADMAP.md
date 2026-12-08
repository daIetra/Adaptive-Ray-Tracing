# Development status

Adaptive Ray Tracing is an active, experimental, open-source graphics research project. The initial validation campaign is complete, including the final standard-driver vegetation study. The next phase builds on the measured Vulkan results and investigates the open questions below.

## Completed validation and current implementation

| Area | Status |
|---|---|
| Shadow Classifier and adaptive refinement | Integrated and measured separately and together. |
| Adaptive-screen reflections | Integrated and measured against queued direct RT with the combined shadow profile. Additional reflection and denoising modes are experimental. |
| Classic BLAS/TLAS | Default layout. Corrected `classic-refit` is the primary performance reference. |
| Hybrid and native RT-MLAS | Available as experimental layouts. The current selective hybrid reduces structure memory and is slower on the tested full-pipeline trajectory. |
| MDLAS refit | Retained as an experimental study. The integrated cache rebuilds recycled MDLAS allocations. |
| Tetrahedral cages | Optional Playground prototype. Flat cages lowered GPU and AS costs on the tested procedural foliage. |
| Large vegetation and distance LOD | KHR measured up to 25,000 plants. Distance LOD is fixed within a run. Spatial MDLAS plans and MDLAS refit remain experimental and require an extension-enabled driver for GPU validation. |
| Dual-pipeline routing | CPU gate only. Most rays in the historical close view still qualify for both structures. |
| Dense near-field traversal | Native RT-MLAS was slower than corrected classic in the tested dense close-range workloads. Available profiling could not isolate the remaining traversal, compiler and memory costs. |
| Whole-pipeline measurement | Matched classic/hybrid screening complete. A three-way comparison with a pre-custom pipeline on the same setup remains open. |

Earlier experimental-driver runs found native RT-MLAS gains in selected distant and repeated workloads. The matched Cauldron screening run found lower TLAS and MDLAS result capacity with the selective hybrid, alongside higher GPU frame time. The driver used for the final vegetation study did not expose the experimental AMDX extension, so the scale and resolution GPU results cover KHR layouts only.

See the [final report](cauldron/amd-rt-mlas-final.md), [phase-one validation](cauldron/phase-one-validation.md) and [benchmark index](BENCHMARKS.md) for reproduction and archived evidence.

## Next research and development phase

### Linux and RADV research

- Set up a dedicated Linux development environment on a secondary SSD. Record the kernel, Mesa revision, driver configuration and GPU used for each run.
- Study the open-source Mesa RADV driver and relevant AMD ray-tracing implementations. Investigate acceleration-structure construction, traversal, memory management and hardware-specific limits. Verify feature exposure before attempting native RT-MLAS tests.
- Compare the Windows Vulkan and Linux RADV implementations and performance with matched workloads and conventional Vulkan controls on the same hardware where possible. Identify driver-level and application-level optimization opportunities.

### Adaptive and hybrid RT-MLAS optimization

- Investigate the dense near-field slowdown. Use controlled tests to distinguish the costs of hierarchy layout, overlap, traversal, the required pipeline permutation and memory behavior where profiling allows. Test whether changes to grouping, bounds or update policies can make native RT-MLAS beneficial at close range.
- Extend the hybrid BLAS/MLAS strategy and evaluate dynamic routing based on distance, geometry density, ray characteristics and estimated traversal cost. Preserve closest-hit and occlusion semantics when a ray can reach both layouts.
- Prototype GPU-side classification and routing beyond the final CPU-only gate. Measure switching, classification and dispatch overhead, acceleration-structure and queue memory, GPU execution time and frame-time stability. Include overlapping scenes where rays frequently need both structures.

### DirectX 12 / DXR integration

- Review AMD's DirectX 12 ray-tracing capabilities and relevant SDKs. Identify which RT-MLAS-related strategies can be expressed in DXR and which require API or driver support.
- Assess native DXR integration, interoperability and translation-layer approaches where technically appropriate. Build experimental prototypes where feasible. DXR support is a research objective.
- Use feasible prototypes to investigate compatibility with a wider range of real-world games and rendering engines, including their acceleration-structure and update requirements.

### Extended benchmarking and validation

- Expand coverage across scene configurations, geometry densities, camera distances and ray distributions. Compare classic BLAS/TLAS, grouped BLAS, native RT-MLAS and hybrid layouts where supported.
- Complete the matched whole-pipeline comparison of the pre-custom baseline, optimized `classic-refit` and experimental `hybrid-refit`. Match the driver, scene, camera trajectory, resolution and image-quality criteria. Use longer runs in both orders to confirm screening results.
- Investigate interactions with denoising, FidelityFX Super Resolution (FSR) and existing rendering pipelines. Measure timing and image quality with controlled changes to those settings.
- Publish reproducible configurations, commands and benchmark data. Document successful approaches, negative results and hardware and driver limitations.

### Quake II RTX real-game research (in progress)

- Initial Vulkan game integration and matched 1080p/1440p/4K ray-query replay completed. See [results](QUAKE-II-RTX.md).
- Complete the optimization matrix, retry invalid 1440p RT-pipeline coverage, validate conditional pipeline selection and semantic hit equivalence.
- Investigate AMDX flag-only overhead with matched shader and hierarchy controls; distinguish compiler, traversal and metadata costs.
- Evaluate repeated multi-BLAS hierarchies, cross-placement pose sharing, spatial grouping and changing-content MDLAS UPDATE. Publish raw evidence and source patches after review.
