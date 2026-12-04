# Development status

RT-MLAS research is paused after the final validation campaign.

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
| Dense near-field traversal | Paused pending usable hardware profiling or new implementation details. |
| Whole-pipeline measurement | Matched classic/hybrid screening complete. A three-way comparison with a pre-custom pipeline on the same setup remains open. |

See the [final report](cauldron/amd-rt-mlas-final.md) and [phase-one validation](cauldron/phase-one-validation.md) for reproduction and archived evidence.
