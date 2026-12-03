# Development status

Phase one is closed on the Vulkan research renderer.

| Area | Status |
|---|---|
| Shadow Classifier and adaptive refinement | Integrated and measured separately and together. |
| Adaptive-screen reflections | Integrated and measured against queued direct RT with the combined shadow profile. Additional reflection and denoising modes are experimental. |
| Classic BLAS/TLAS | Default layout. Corrected `classic-refit` is the primary performance reference. |
| Hybrid and native RT-MLAS | Available as experimental layouts. The current selective hybrid reduces structure memory and is slower on the tested full-pipeline trajectory. |
| MDLAS refit | Retained as an experimental study. The integrated cache rebuilds recycled MDLAS allocations. |
| Dense near-field traversal | Paused pending usable hardware profiling or new implementation details. |
| Whole-pipeline measurement | Matched classic/hybrid screening complete. A three-way comparison with a pre-custom pipeline on the same setup remains open. |

See the [phase-one validation](cauldron/phase-one-validation.md) and [technical report](cauldron/amd-rt-mlas-phase-one.md). Future work can resume from the pinned scene, driver, runtime, comparison tools and archived evidence described there.
