# Technical introduction for AMD

We are sharing results from Adaptive Ray Tracing, a Vulkan investigation of VK_AMDX_multi_level_acceleration_structure on Radeon RX 9070. It includes a like-for-like Cauldron pipeline-flag control, an AMDX-aware Proceed() specialization, and a standalone tetrahedral-cage benchmark based on Acceleration Structure Playground.

In the two 600-frame Cauldron controls, removing the AMDX flag from pipelines using only the classic BLAS/TLAS path saved **2.143 and 1.954 ms GPU**. No pixel differed by more than two RGB levels. We include the corresponding static VGPR and ISA changes.

At native 4K with 1,000 independent plants near the camera, classic cages reduced GPU time from **34.00 to 5.72 ms**. Grouping the same cages in MDLAS raised it to **8.82 ms**. Ten shared poses reduced AS result memory from **10.75 to 1.90 MiB**. A later KHR-only campaign scaled the fixture to 25,000 plants and measured 1080p, 1440p and 4K. In the longer 1080p pair, classic cages cut GPU time and AS memory against the uncut skinned reference, while CPU wall time increased. The current driver environment blocked a new matched AMDX comparison, so the earlier working-ICD results remain our RT-MLAS timing evidence.

We would appreciate guidance on a Radeon capture setup for AMDX Vulkan ray queries and on the partition-refit contract. Per-level traversal counts and dispatch-level occupancy/cycle data would help interpret the residual timing differences.

[Adaptive Ray Tracing repository](https://github.com/daIetra/Adaptive-Ray-Tracing) · [Historical Cauldron baseline and procedure](https://github.com/daIetra/Adaptive-Ray-Tracing/blob/997d782507b0d3c62c2f6b5db0794a1e2634f566/docs/cauldron/phase-one-validation.md)
