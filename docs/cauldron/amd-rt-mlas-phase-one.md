# Phase-one RT-MLAS technical report for AMD

## Executive summary

Adaptive Ray Tracing tested `VK_AMDX_multi_level_acceleration_structure` on Radeon RX 9070 with Cauldron 2 and a focused Vulkan ray probe. RT-MLAS reduced acceleration-structure memory and recurring build cost in several distant and dynamic workloads. Dense near-field traversal remained slower in the probe and in the Cauldron workloads where MDLAS coverage was high. The corrected classic BLAS/TLAS path remains the default layout family and `classic-refit` is the performance reference. The experimental one-TLAS `hybrid-refit` remains available with a distance-based selection policy and hysteresis.

The phase-one tests left the causes of the near-field slowdown unresolved. Profiling that separates the relevant costs remains a priority for the next phase. [Development roadmap](../ROADMAP.md)

## Observations

| Question | Measured result |
|---|---|
| Distant groups and repeated dynamic geometry | In the warmed 4K binary first-hit probe, distant dense geometry went from **0.923 to 0.523 ms** GPU and recurring AS builds from **0.431 to 0.154 ms**. With 100 dynamic poses, GPU time went from **0.479 to 0.338 ms** and builds from **0.189 to 0.102 ms**. The probe outputs hit or miss and excludes Cauldron lighting and materials. [Probe data](rt-mlas-audit.md#sonde-vulkan-à-résultats-binaires) |
| Structure memory | Probe result bytes expressed in MiB fell from **19.890 to 2.107** for distant dense and **5.697 to 2.127** for 100 poses. In the new Cauldron full-pipeline short screen, hybrid TLAS + MDLAS result capacity fell from **2.107 to 1.138 MiB**, with 133 live MDLAS placements at the logged sample. The capacity excludes BLAS and build workspaces. [Full-pipeline data](phase-one-validation.md) |
| Cache correctness and allocation reuse | Exact local-transform signatures avoid translation-induced key duplication. Requests are deduplicated per frame and protected from eviction while active. Inactive same-size storage can be reused with ordering and forced TLAS rebuild on recycled addresses. The 1,200-frame test with 72 independently phased canopy animations logged 82,853 recycles and 4.375 MiB across the three cache buffers at its recorded sample. [Cache investigation](rt-mlas-targeted.md#1-saturation-du-cache) |
| Single `Proceed()` | Triangles with nonopaque candidates culled use a single `Proceed()` in the MDLAS-capable Vulkan shader permutations. The benchmark kept first-hit shadows and closest-hit reflections. The isolated change saved about **1.21–1.22 ms** GPU versus historical native in the two matched 600-frame orders. It did not close the gap to corrected classic. The specialization depends on the geometry and opacity contract. [Shader study](rt-mlas-targeted.md#2-parcours-proche) |
| AMDX pipeline creation flag | Removing the flag from the classic KHR pipeline while keeping the same TLAS, rendering inputs and refit saved **2.143 / 1.954 ms** GPU in the two 600-frame orders and yielded zero pixels over the two-level RGB tolerance. Static ISA and register counts differed despite identical application shader inputs. The flag remains required for affected pipelines when their TLAS can reference MDLAS. [Flag audit](rt-mlas-audit.md) |
| Experimental MDLAS refit | On the 72-animation workload, updating compatible MDLAS in place reduced median MDLAS time from **1.605 to 0.459 ms** and **1.608 to 0.457 ms** in the two 600-frame orders. Total GPU saved **0.845 / 1.066 ms** with no pixels past the RGB gate. The experiment reserved `ALLOW_UPDATE` capacity and remains archived pending evidence on mixed or static scenes. Integrated hybrid uses the validated skinned **BLAS** refit and cached MDLAS build/recycle. [Refit data](rt-mlas-targeted.md#1-saturation-du-cache) |
| Dense near-field penalty | The later first-hit probe still measured **1.487 ms classic vs 2.124 ms MDLAS**, or **+0.637 ms (+42.8%)**, after the shader specialization. The full pipeline's new 60-frame matched comparison gave **31.512 vs 33.296 ms GPU** for classic-refit and selective hybrid-refit with pixel-exact terminal RGB. This last A/B changes both layout and its required pipeline permutation. [Near-field controls](rt-mlas-near.md) · [Global screen](phase-one-validation.md) |

## Experiments archived without promotion

- Finer sibling MDLAS partitions multiplied top-level references and increased probe GPU time. Morton lane ordering and the coherence permutations did not clear the performance criterion.
- Forcing opacity and varying build preference did not remove the observed urban gap. A visibility-code reorder decreased static VGPR usage but did not improve end-to-end rendering in the retained test.
- A downstream HSR shader reorder preserved RGB but changed the affected pass by **+0.009 / −0.025 ms** over the two long orders. The total-frame change did not establish a gain attributable to that change.
- The two-TLAS probe preserved the nearest hit but increased AS memory and GPU time. The dense near capture sent every measured ray through both structures. This prototype remains archival. [Experiment details](rt-mlas-near.md) · [Audit details](rt-mlas-audit.md)

## Attribution limits and data requested

Cauldron GPU timestamps cover the corresponding dispatch or pass. `VK_AMD_shader_info` reported static ISA and register usage. The tested Radeon Raytracing Analyzer CLI detected the application but failed to enable ray tracing capture with the experimental ICD. Radeon GPU Profiler did not produce a usable counter capture for the tested dispatch. These observations establish a pipeline-flag effect on generated code and an end-to-end timing difference. They leave the residual costs of traversal, cache effects, box tests and occupancy unassigned.

Plausible explanations include extra MDLAS descents, overlap or layout differences in the implementation-built BVH, memory behavior, and longer live query state in the compiled path. The experiments do not establish which of these dominates. They do not identify a driver defect, a compiler defect or a hardware bottleneck.

A follow-up would benefit from an ICD and Radeon tooling combination able to capture Vulkan inline ray queries using AMDX. Useful data would include node visits by level, MDLAS entries and returns, box and triangle tests, traversal-cache misses and memory traffic, intersection-unit cycles and stalls, and dynamic occupancy. Per-dispatch mapping between those counters, wave state and KHR/AMDX shader ISA on the same ray streams would help distinguish compiler resource use from the hardware cost of traversal. Visibility into implementation-built hierarchy bounds and the intended MDLAS update contract under mixed workloads would help explain the scene differences. [AMDX Vulkan contract](https://docs.vulkan.org/features/latest/features/proposals/VK_AMDX_multi_level_acceleration_structure.html) · [AMD RT-MLAS overview](https://gpuopen.com/learn/amd-rt-mlas-vulkan/)

## Environment and evidence

Primary platform was Windows 11, Ryzen 9 7900X, Radeon RX 9070 16 GB and AMD 26.20.25.01 LLPC, Windows driver 32.0.32025.1005. Cauldron tests used native 3840 × 2160 with FSR, Frame Generation and VSync disabled. Paired comparisons keep scene, camera, sample budgets and terminal simulation frame aligned. The RGB gate is at most 0.10% of pixels with any channel more than two 8-bit levels apart. The binary probe uses a separate renderer and its statistics should be interpreted as probe timings.

The project archives retain per-frame exports, matched captures, cache and profiling logs, and the original experimental patches. The [validation guide](phase-one-validation.md) describes the reusable runner, comparison command, and public summary data. The local archives for the earlier experiments remain available for engineering follow-up.
