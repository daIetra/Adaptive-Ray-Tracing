# Adaptive Ray Tracing — RT-MLAS validation on Radeon RX 9070

## What we measured

Adaptive Ray Tracing evaluated Vulkan RT-MLAS in a Cauldron 2 renderer, a binary first-hit ray probe, and a tetrahedral-cage extension of AMD's Acceleration Structure Playground. These are separate workloads. Where indicated, each comparison keeps the ray stream and scene fixed. The conventional reference uses classic KHR pipelines and skinned BLAS refits. The classic cage control and the opt-in RT-MLAS variants run alongside it.

The initial cage study reduced near-field GPU frame time from **34.003 to 5.718 ms** with 1,000 independently animated plants at native 4K. Enabling one MDLAS per cage pose raised it to **8.817 ms**. With ten recurring poses at the same plant count, shared MDLAS reduced cage AS result allocations from **10.75 to 1.90 MiB**. The driver-reported local-memory estimate stayed at approximately **212 MiB** in those two repeated-pose cage cases.

The final vegetation fixture reached **25,000 animated plants** with three distance-selected geometry and cage tiers. On the available KHR driver, the longer 1080p runs measured **3.405 / 3.393 ms GPU** for classic cages versus **9.267 / 9.446 ms** for the stronger uncut skinned reference. CPU wall time reversed that ranking, at **16.306 / 16.080 ms** versus **9.298 / 9.518 ms**. This supports a GPU and AS memory trade-off, while showing the CPU submission cost of the flat cage layout. AMDX execution in the final scale and resolution suite was blocked by the driver state. Historical working-ICD results remain the direct evidence for RT-MLAS.

## Hardware, software and measurement boundaries

| Item | Adaptive Ray Tracing |
|---|---|
| CPU and memory | AMD Ryzen 9 7900X, 32 GB installed |
| GPU | AMD Radeon RX 9070, 16 GB |
| Operating system | Windows 11 Pro, build 26300 |
| Historical Vulkan ICD | AMD 26.20.25.01 LLPC, reported internal driver version 2.0.421. The historical Windows display driver was 32.0.32025.1005. |
| Final-campaign driver | Windows reported display driver 32.0.32029.2010. The final KHR measurements record Vulkan 26.11.2 LLPC. |
| Render settings | Native resolution, FSR, Frame Generation and VSync disabled. Playground measures off-screen GPU timestamps. Cauldron screen-presented historical runs use observed frame intervals for FPS and 1% lows. |

The Cauldron baseline derives from FidelityFX SDK 2.4.0 with the Vulkan shadow bridge from FidelityFX SDK 1.1.4. The phase-two Playground binary reused AMD's RT shaders and acceleration-structure implementation with a local cage and telemetry patch. Set VK_DRIVER_FILES to select the experimental userspace ICD explicitly and disable implicit Vulkan layers in the benchmark process. Require a positive MDLAS count for each RT-MLAS result. [Historical integration and reproduction](https://github.com/daIetra/Adaptive-Ray-Tracing/blob/997d782507b0d3c62c2f6b5db0794a1e2634f566/docs/cauldron/phase-one-validation.md) · [AMD experimental driver release](https://www.amd.com/en/resources/support-articles/release-notes/RN-RAD-WIN-26-20-25-01-EXPANDED-VLK-SUPPORT.html)

GPU timestamps include the work inside their markers. The RT dispatch includes ray generation, the ray query or trace call, and any associated intersection or shading work. Treat GPU frame time, dispatch time and hardware traversal cycles as distinct quantities. AS result allocation excludes build scratch unless listed. The Playground local heap reading is an estimate after draining the queue. CPU wall time includes submission and queue waits. CPU pose timing covers animation evaluation. Present-based FPS and 1% lows apply only to the explicitly identified historical Cauldron runs.

## Historical controls and corrections

| Configuration and comparison | Observation |
|---|---|
| 4K binary first-hit probe, distant dense | Classic to MDLAS GPU frame **0.923 → 0.523 ms**, recurring builds **0.431 → 0.154 ms**, result allocation **19.890 → 2.107 MiB**. |
| Same probe, 100 dynamic poses | GPU frame **0.479 → 0.338 ms**, recurring builds **0.189 → 0.102 ms**, result allocation **5.697 → 2.127 MiB**. |
| Later near-field first-hit probe | Classic **1.487 ms**, MDLAS **2.124 ms**, a **0.637 ms (+42.8%)** GPU-frame increase after the one-Proceed() specialization. |
| Cauldron wet-district, corrected classic-refit versus integrated selective hybrid-refit | Short 60-frame matched comparison **31.512 → 33.296 ms** GPU, **24.442 → 25.935 ms** RT lighting, and **2.107 → 1.138 MiB** TLAS + MDLAS result capacity. The terminal RGB image is pixel-exact. The hybrid result includes its required pipeline permutation. |
| Cauldron compatible in-place MDLAS refit, 72 animated canopy phases | Two 600-frame orders reduced median MDLAS time **1.605 → 0.459 ms** and **1.608 → 0.457 ms**. GPU frame savings were **0.845 / 1.066 ms**, with zero pixels exceeding the RGB threshold. This was an archived MDLAS refit experiment. The integrated hybrid uses skinned BLAS refit and cached MDLAS build/recycle. |
| Cauldron exact-pose MDLAS cache | Exact local-transform signatures, per-frame deduplication, eviction protection for active entries, byte budgeting and safe reuse of inactive storage. A 1,200-frame run with 72 independent phases recorded **82,853** recycles and **4.375 MiB** across result, instance and scratch buffers at the reported sample. |

[Binary probe and flag controls](https://github.com/daIetra/Adaptive-Ray-Tracing/blob/997d782507b0d3c62c2f6b5db0794a1e2634f566/docs/cauldron/rt-mlas-audit.md) · [Near-field variants](https://github.com/daIetra/Adaptive-Ray-Tracing/blob/997d782507b0d3c62c2f6b5db0794a1e2634f566/docs/cauldron/rt-mlas-near.md) · [MDLAS refit and cache](https://github.com/daIetra/Adaptive-Ray-Tracing/blob/997d782507b0d3c62c2f6b5db0794a1e2634f566/docs/cauldron/rt-mlas-targeted.md) · [Integrated hybrid per-case data](https://github.com/daIetra/Adaptive-Ray-Tracing/blob/997d782507b0d3c62c2f6b5db0794a1e2634f566/docs/cauldron/phase-one-global-60.json)

### AMDX flag and static ISA

We removed the AMDX multi-level-acceleration-structure pipeline creation flag from the conventional Cauldron KHR pipeline while holding the same TLAS, rendering inputs, scene trajectory and refit configuration. Removing the flag saved **2.143 and 1.954 ms GPU** in opposite 600-frame orders and kept zero pixels above a two-level RGB difference. Pipelines whose TLAS can reference MDLAS keep the flag. [Flag-scope correction](https://github.com/daIetra/Adaptive-Ray-Tracing/commit/c006514e3f41ab8bc337fd0b91b801992e77bf0e) · [Vulkan provisional extension contract](https://docs.vulkan.org/refpages/latest/refpages/source/VK_AMDX_multi_level_acceleration_structure.html)

| Shader | VGPRs, flag on → off | Static ISA instructions, flag on → off |
|---|---:|---:|
| Multisample shadows | 82 → 53 | 592 → 503 |
| Shadow reconstruction | 83 → 56 | 884 → 817 |
| RT lighting | 158 → 142 | 2,350 → 2,285 |
| Adaptive HSR | 166 → 166 | 4,893 → 4,675 |

VK_AMD_shader_info reported image_bvh8_intersect_ray and zero shader scratch bytes in both variants for all four pairs. These static compiler outputs establish that the flag changes generated code for identical application shader inputs. Hardware instructions executed per ray, dynamic occupancy and traversal-cache behavior remain unmeasured. [ISA/register audit](https://github.com/daIetra/Adaptive-Ray-Tracing/blob/997d782507b0d3c62c2f6b5db0794a1e2634f566/docs/cauldron/rt-mlas-audit.md#outils-amd-et-isa)

The Vulkan MDLAS-capable variants use a single Proceed() when geometry consists of triangles and the ray flags cull non-opaque candidates. First-hit shadow and closest-hit reflection semantics are preserved within this contract. Holding AMDX enabled, the isolated shader change saved **1.219 / 1.213 ms** against the corresponding historical native paths in opposite 600-frame orders. Static VGPRs moved **82→78**, **83→79**, and **158→154** in multisample shadows, shadow reconstruction and lighting. Adaptive HSR remained at 166. [Shader specialization and paired timing tables](https://github.com/daIetra/Adaptive-Ray-Tracing/blob/997d782507b0d3c62c2f6b5db0794a1e2634f566/docs/cauldron/rt-mlas-targeted.md#2-parcours-proche)

The eight-tap Shadow Classifier, selective shadow refinement and adaptive-screen Hybrid Stochastic Reflections remain independently validated Cauldron components. The historical matched controls found **4.30–4.69 ms** for the combined shadow path versus direct full-budget shadows, and **1.04–1.69 ms** for adaptive-screen HSR at normal motion in its own two 600-frame orders. At 2.5× motion the corresponding HSR gain was **0.89–0.95 ms**. These measurements use separate controls and cannot be summed into a single pre-custom baseline speedup. [Shadow and HSR checkpoint](https://github.com/daIetra/Adaptive-Ray-Tracing/blob/997d782507b0d3c62c2f6b5db0794a1e2634f566/docs/cauldron/session-reprise.md) · [HSR results and temporal checks](https://github.com/daIetra/Adaptive-Ray-Tracing/blob/997d782507b0d3c62c2f6b5db0794a1e2634f566/docs/cauldron/hsr-results.md)

## Tetrahedral cages and comparison with AMD

The Playground fixture clips a procedural rest mesh into tetrahedra and uses animated cage controls to generate one affine transform per tetrahedron. Static mini-BLAS are shared across object placements and animation phases. With classic cages, the TLAS directly references those mini-BLAS instances. With one MDLAS per pose, a shared pose can collapse many placements onto one structure. Unique poses still require unique instance transforms. The conventional control uses indexed skinned geometry on the GPU and one refittable BLAS per distinct pose.

| Historical native 4K near field, independent poses | 100 plants, GPU ms | 1,000 plants, GPU ms |
|---|---:|---:|
| Classic skinned BLAS/TLAS | 10.367 | 34.003 |
| MDLAS over skinned BLAS | 12.764 | 36.830 |
| Classic tetrahedral cages | 4.996 | 5.718 |
| MDLAS tetrahedral cages | 7.181 | 8.817 |

For 1,000 independent near-field plants, putting cages behind MDLAS reduced TLAS build from **0.343 to 0.157 ms**, added **0.330 ms** of MDLAS build and raised the RT dispatch from **5.359 to 8.293 ms**. Total AS result allocation rose from **10.75 to 15.33 MiB** in that independent-pose comparison. The classic cage path used approximately **212 MiB** of local heap according to the driver, compared with approximately **3,160 MiB** for the classic skinned path. These figures come from the same clipped geometry and the same pose stream.

The 3.2 m plant had 7,936 source triangles, 12,090 triangles after clipping, 28 animated controls and 36 populated tetrahedra. In the first study all four paths used the clipped stream to match geometry. Approximation against the smooth wind field measured **14.84 mm RMS** and **44.54 mm maximum** over 2,439,648 sampled positions. Across 144 captured images, at most **0.00138%** of pixels differed from the conventional control by more than two 8-bit RGB levels per frame. The worst case for the two-frame difference test was **0.00236%**. The first study validates sampled poses and short temporal changes. Exact coverage at all viewpoints and poses is unverified. [Cage prototype and historical study](phase-two-tetrahedral-mlas.md)

The phase-two Playground patch preserves the geometric-normal fallback for skinned meshes with no supplied normals, so the four configurations shade equivalently. It raises the joint-matrix descriptor capacity to cover 1,000 independent poses across the two frame slots.

AMD's public terrain article reports approximately 25,000 independently animated plants, approximately 2.8 billion triangles at maximum LOD, and about 500 million after LOD selection. That demo uses primary and shadow rays at 1080p on an RX 9070 XT and reports about 1.7 GB of BVH memory and 3.3 ms of BVH updates. AMD's conference slides describe another scene revision with over 40,000 plants, approximately 3 billion triangles before LOD, and about 500 million after LOD. Slides 29–32 describe a flat baseline, tile-level MDLAS groups over foliage instances, refitting a stable group, rebuilding when its LOD topology changes, and a heuristic that rebuilds a partition when more than 30% of its plants are at LOD0. The comparison with PTLAS is a separate DXR design discussion. The public slides leave the driver build for the large vegetation performance figure unspecified. [GPUOpen terrain article](https://gpuopen.com/learn/how-tetrahedral-cages-significantly-reduce-bvh-memory-usage/) · [AMD GPC 2026 slides 29–32](https://gpuopen.com/download/GPC2026_Ray_Tracing_Large_Dynamic_Game_Worlds_on_AMD_GPUs.pdf#page=29) · [AMD cage paper](https://gpuopen.com/download/TetrahedralMeshes_AuthorsVersion.pdf)

AMD's separate published RX 9070 Vulkan example uses an experimental 26.20.25.01 driver, a Ryzen 7 5800X and 10,000 rigid Newton's cradles with ten recurring animation offsets. It reports **3.62 MiB** and **0.43 ms** for RT-MLAS, compared with **47.17 MiB** and **0.97 ms** for the per-component reference. That experiment illustrates repeated rigid pose reuse. Our plant workloads use deforming opaque geometry. [AMD's Vulkan RT-MLAS overview](https://gpuopen.com/learn/amd-rt-mlas-vulkan/)

For Vulkan updates, the source AS must have been built with ALLOW_UPDATE and the update must have sufficient scratch space. Updating instance transforms within a stable layout fits the general Vulkan contract. Changes to live instance count or active status require a rebuild. A parent structure that depends on changed child bounds must be refreshed or use a separately validated containment mechanism. A compatible refit can therefore reduce build cost without removing the need for child-to-parent synchronization. [Vulkan update rules](https://github.khronos.org/Vulkan-Site/spec/latest/chapters/accelstructures.html#acceleration-structure-update-rules)

## Final progressive campaign and resolution study

### Fixture and validation status

The fixed camera is at (0, 4, 5), looking at (0, 1.35, −19). Planar distances below 25 m use the near asset, those below 65 m use the middle asset, and the rest use the far asset. The three tiers contain **12,090 / 7,386 / 3,830 clipped triangles**, **7,936 / 4,800 / 2,560 uncut triangles** and **36 / 24 / 12 tetrahedra** per plant. The scene uses one procedural plant family with opaque triangles and a deterministic phase assignment capped at 128 offsets per LOD. LOD assignment adapts at scene generation to the fixed camera. Runtime LOD transitions, staggered world updates, and terrain geometry were outside this fixture.

The scene organizes plants in 8 × 8 grid chunks. The CPU planner produced **16, 81, 169 and 400** top-level MDLAS references at 1,000, 5,000, 10,000 and 25,000 plants. This creates a tile-level instance representation with stable mini-BLAS, analogous in intent to slide 30. The fixed-topology instance refit path uses ALLOW_UPDATE and sufficient scratch, updates in place, and schedules a periodic full build every 64 frames. The KHR path exercises TLAS refit on the same scenes. The optional MDLAS refit code was compiled and its layouts were planned on the CPU. Execution, per-chunk MDLAS refit performance and selective rebuilds after a changed LOD remain unverified. A fixture with 15 Hz pose changes was generated and CPU-planned. It supplies no GPU evidence for a change in AS update cadence.

The archived experimental package's userspace ICD 9.2.10.421 returned VK_ERROR_INCOMPATIBLE_DRIVER at vkCreateInstance with the current environment. The DriverStore ICD 9.2.10.416 did not supply usable MDLAS levels in the explicit capability probe. The latest KHR runs passed the RX 9070 and recorded-driver checks and contained zero MDLAS. We report those as KHR runs. The device and ICD observations identify a compatibility blocker. They do not establish its cause or supply evidence for a new RT-MLAS crossover.

### Progressive native 1080p screen

Each number is the GPU median for 16 measured frames after eight warm-up frames, with recurring TLAS rebuilds. The camera, stock Playground primary/opaque-shadow ray budget and pose schedule were fixed per scene across the paths. The AS-capacity figures use allocated result buffers.

| Plants | Clipped triangle instances | Clipped skin, ms | Uncut skin, ms | Classic cages, ms | Cage AS result, MiB |
|---:|---:|---:|---:|---:|---:|
| 1,000 | 8,049,656 | 8.660 | 7.622 | 0.898 | 9.46 |
| 5,000 | 25,479,624 | 11.267 | 9.990 | 1.049 | 23.61 |
| 10,000 | 44,624,808 | 11.311 | 10.050 | 1.180 | 39.00 |
| 25,000 | 102,079,624 | 10.486 | 9.409 | 1.945 | 85.21 |

At 25,000 plants, 192 are near, 1,334 are middle tier and 23,474 are far. Geometry complexity and phase/LOD sharing govern the actual work. The 25,000 case has 357 animated conventional BLAS compared with 384 at 5,000 and 10,000. The conventional GPU cost therefore need not increase monotonically with object count. At 25,000 plants the cage path uses 72 static BLAS and 320,616 TLAS entries. Its 1080p build-pass and RT-dispatch medians are **1.102 ms** and **0.835 ms**. Cage versus uncut skinned steady-state allocation is **85.21 versus 310.77 MiB** AS result, **37.12 versus 194.02 MiB** scratch, and **499.80 versus 884.55 MiB** estimated local heap. These observed allocations are below the 12 GiB runner gate and do not predict the footprint of 25,000 unique poses.

### Resolution screen with TLAS updates

Cells show forward / reverse process GPU medians in milliseconds. Each process measured 16 frames after eight warm-up frames. Both classic skinning and cages were eligible for TLAS UPDATE. Both skinned rows also used BLAS refits.

| Plants | Native resolution | Clipped skin, ms | Uncut skin, ms | Classic cages, ms |
|---:|---|---:|---:|---:|
| 1,000 | 1920 × 1080 | 8.608 / 8.992 | 7.580 / 7.730 | 0.739 / 0.749 |
| 1,000 | 2560 × 1440 | 8.990 / 9.365 | 7.891 / 8.090 | 1.209 / 1.164 |
| 1,000 | 3840 × 2160 | 10.375 / 10.128 | 9.157 / 8.781 | 2.093 / 2.098 |
| 25,000 | 1920 × 1080 | 10.622 / 10.528 | 9.505 / 9.290 | 3.208 / 1.523 |
| 25,000 | 2560 × 1440 | 11.108 / 10.921 | 9.934 / 9.596 | 2.368 / 3.455 |
| 25,000 | 3840 × 2160 | 12.242 / 12.024 | 11.080 / 10.620 | 5.687 / 4.515 |

The 25,000-plant cage dispatch reached about **0.82–0.83 ms** at 1080p, **1.40–1.44 ms** at 1440p and **3.00–3.16 ms** at 4K. The measured TLAS pass varies enough across orders to obscure simple scaling of total GPU time. The 1080p short recurring-build result of 1.945 ms also falls between the refit results. A single universally faster TLAS policy is unsupported. Resolution controls the number of primary rays and their workload. Without a matched MDLAS run, these KHR-only measurements cannot establish the resolution at which MDLAS build savings would compensate for dispatch overhead.

### Paired 120-frame controls at 25,000 plants

Each process warmed up 24 frames, then timed 120 frames with the periodic rebuild policy enabled. The TLAS column is the pass median under that policy. It includes both refits and rebuilds in the measured window. The uncut BLAS refit medians remain around 7.3–7.6 ms. Its individual periodic BLAS rebuilds reached 62.836–75.526 ms. GPU frame and CPU wall times measure separate work.

| Resolution and layout | GPU frame, ms F/R | Dispatch, ms F/R | TLAS pass, ms F/R | CPU wall, ms F/R | CPU pose, ms F/R |
|---|---:|---:|---:|---:|---:|
| 1080p cages | 3.405 / 3.393 | 0.923 / 0.827 | 2.459 / 2.452 | 16.306 / 16.080 | 5.775 / 5.619 |
| 1080p uncut skin | 9.267 / 9.446 | 0.612 / 0.623 | 0.042 / 0.042 | 9.298 / 9.518 | 3.988 / 4.828 |
| 4K cages | 5.512 / 3.574 | 3.084 / 3.042 | 2.396 / 0.502 | 17.106 / 14.679 | 6.268 / 5.024 |
| 4K uncut skin | 10.709 / 10.853 | 2.118 / 2.168 | 0.041 / 0.042 | 10.708 / 10.883 | 5.095 / 3.690 |

The paired 1080p startup BLAS pass was **13.976–26.624 ms** for cages and **77.591–78.246 ms** for uncut skin. During steady state, the cage path used **85.82 MiB** of AS result and **37.12 MiB** scratch, versus **310.82 MiB** and **194.02 MiB** for uncut skin. Local heap estimates were about **500 versus 885 MiB** at 1080p. A lower GPU median alongside higher CPU wall time is not evidence of higher frame throughput. No screen-presented FPS or 1% lows were collected for the final Playground scene.

### Matched surfaces and limitations

The primary comparison uses a matching clipped triangle stream and identical pose inputs. The supplementary uncut reference keeps the original indices and applies the same cage-weighted model at each original vertex. A triangle that crosses a tetrahedral boundary then interpolates between its own three deformed vertices rather than following the piecewise-affine cage on both sides. A geometry-only check compared vertices, edge midpoints and centroids of the same original triangles at 129 poses over the four-second cycle. The uncut versus clipped differences were **0.334/6.450 mm RMS/maximum** near, **0.387/7.514 mm** in the middle tier and **0.470/11.199 mm** far. This geometry test samples positions and provides no bound on silhouette or shadow errors at grazing angles. The separate cage approximation against the analytic wind has RMS errors of **14.84, 23.54 and 53.45 mm** in the three tiers. The earlier capture gate applies to the matching clipped geometry only.

The 25,000-plant native 4K capture test used three matched poses at 0.5 s, the following frame at 1/60 s, and 1.65 s. The clipped skin rebuild reference and clipped skin refit were pixel-exact. With cages, the worst spatial case was **0.001314%** of pixels exceeding two levels in any RGB channel. The corresponding temporal difference-of-differences statistic was **0.002339%**. The uncut reference reached **0.75631%** spatial and **0.38474%** temporal at the same threshold. This makes the uncut path a stronger performance comparison with a documented visual trade-off. The three capture points leave long-run temporal behavior and moving-camera LOD transitions unverified.

## Conservative dual-pipeline study

The archived two-TLAS binary probe preserved the nearest classified hit and increased GPU time and AS memory. The near-field test routed all measured rays through both structures. The final targeted experiment considered an optimization only where a conservative world-space bound or the current closest hit allows a secondary trace to be omitted. For a ray that can reach both layouts, a possible equal or closer secondary hit must remain eligible, including when its path crosses multiple partitions. Occlusion-only rays can terminate after an accepted blocking hit within the same interval. [Historical two-TLAS findings](https://github.com/daIetra/Adaptive-Ray-Tracing/blob/997d782507b0d3c62c2f6b5db0794a1e2634f566/docs/cauldron/rt-mlas-near.md)

The CPU prototype verified **4,100 synthetic rays**, including overlapping and coincident geometry, finite intervals and signed-zero directions, against a complete triangle scan. Closest-hit and opaque-shadow decisions matched in every test. In the archived 4K near-camera pose, **96.169%** of 8.29 million primary rays still required both domains. The camera lies inside the conservative AMDX bound, so shortening the segment to a known classic closest hit does not exclude it. On synthetic rays, the closest-hit cap reduced AMDX candidates from **1,101 to 1,083** and the opaque-shadow termination case left **501**. Those synthetic numbers are an algorithm check.

The proposed compacted queue and indirect dispatch representation was tested at CPU level. The archived replay would emit **16,271,023** ray IDs across both queues. One write and one read per uint32 ID would account for **124.14 MiB** of logical accesses before counters, ray state or results. A dense identity queue could be removed from a full-screen AMDX pass, while the tested bounds still exclude none of its queries. The previous dual-TLAS GPU path increased frame time from **3.328 to 3.849 ms** in this near case. The limited pruning does not justify a new GPU pass on this fixture. New GPU queue cost, GPU barriers and material lookup were outside the CPU test.

## Attribution and useful follow-up

In the earlier campaign, Radeon Raytracing Analyzer CLI detected the application but could not enable capture against the experimental ICD. Radeon GPU Profiler yielded no usable counters for the tested dispatch. Shader disassembly, static registers, timestamp markers and image comparisons establish the observations above. The residual contributions of extra hierarchy entries, implementation-chosen bounds, transient traversal state, cache behavior, stack state, instruction execution and occupancy remain unassigned. The results are specific to these scenes, builds, inputs and device.

An engineering follow-up would benefit from a capture path that supports Vulkan AMDX ray queries with comparable per-dispatch counters for both pipeline variants. Useful metrics include node and box visits by level, MDLAS entries and returns, triangle tests, traversal-cache misses, traffic, intersection-unit cycles and stalls, and dynamic occupancy. Guidance on intended update modes and performance implications for changing child bounds and stable instance topology would help us reproduce the partition-refit model in a Vulkan benchmark.

## Minimal reproduction and permanent evidence

1. Use the pinned SDK and Playground revisions from the public dependency instructions. Apply the integration and experiment patches in separate dependency checkouts.
2. Select the compatible experimental userspace ICD explicitly. Check the adapter and the ICD recorded by every run. Build with the documented C++ and DXC/SPIR-V toolchain.
3. Generate the same procedural scene, record the camera and pose parameters, and run in the stated forward and reverse order. Compare capture timestamps and the effective AS counts alongside the numeric timing. Measure AS result allocation, scratch and the local heap estimate separately.
4. For historical Cauldron runs, use Run-HsrStudy.ps1 with the original fixed-step scene, classic-refit and hybrid-refit layouts and explicit ICD files as cache inputs. The historical validation guide lists the exact runner invocation and frame matching.

For the scale fixture, generate matched assets with the same NumPy and Playground patch described in the project instructions. The following PowerShell sequence assumes the final branch and a built RelWithDebInfo executable:

```powershell
$tools = 'Tools/Experimental/TetrahedralMLAS'
python "$tools/scale_scene.py" work/scale-scenes --count 25000 --poses 128 --layout chunks
python "$tools/final_campaign.py" --executable $playground --scenes work/scale-scenes --output work/scale-replay --expect-driver 26.11.2 --count 25000 --poses 128 --resolution 1080p --mode classic-uncut --mode classic-cage --instance-refit --warmup 24 --frames 120
```

Changing resolution preserves the world, camera, shaders, configured ray budget and pose schedule. The runner fingerprints the executable, SPIR-V, device/driver identity, scenario files and options for each case. For a future new AMDX run, select the experimental ICD and require a positive MDLAS count in the resulting JSON. The latest KHR runs and the historical AMDX runs use different driver environments.

[Modular integration and dependency pins](https://github.com/daIetra/Adaptive-Ray-Tracing/blob/784059bb96e903daeee2a1fc514d1633838df09d/docs/DEPENDENCIES.md) · [Final per-frame and image evidence](https://github.com/daIetra/Adaptive-Ray-Tracing/tree/784059bb96e903daeee2a1fc514d1633838df09d/docs/benchmarks/final) · [Experimental scale reproduction](https://github.com/daIetra/Adaptive-Ray-Tracing/blob/213b3f077f5c4cc31e58fbd7b3c3e26a6374ccbc/Tools/Experimental/TetrahedralMLAS/FINAL-CAMPAIGN.md) · [Dual routing CPU experiment](https://github.com/daIetra/Adaptive-Ray-Tracing/blob/213b3f077f5c4cc31e58fbd7b3c3e26a6374ccbc/Tools/Experimental/DualPipeline/README.md)
