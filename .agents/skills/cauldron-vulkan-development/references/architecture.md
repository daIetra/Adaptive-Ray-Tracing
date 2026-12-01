# Architecture map

| Question | Entry point |
|---|---|
| Dispatch order, formats, and GPU timing markers | `Kits/Cauldron2/rendermodules/lighting/lightingrendermodule.cpp`, `VkShadowDenoiser::Execute` |
| Tile scatter, inline ray queries, shadow visibility | `Kits/Cauldron2/rendermodules/lighting/shaders/lighting.hlsl` |
| Spatial, temporal, and selective refinement | `Kits/Cauldron2/rendermodules/lighting/shaders/shadow_reconstruction.h` |
| Per-light mask ownership | `Kits/Cauldron2/framework/shaders/lightingcommon.h`, `PBRLighting` |
| Legacy bridge and SDK pass timestamps | `Kits/Cauldron2/rendermodules/lighting/legacy_vk/shadow_denoiser.cpp` |
| Actual BLAS, MDLAS and TLAS selection | `Kits/Cauldron2/framework/render/vk/rtresources_vk.cpp` |
| Raw frame telemetry and benchmark simulation | `Kits/Cauldron2/framework/core/framework.cpp` |

Use the source path for edits and diff review. Use `Samples/Upscalers/FidelityFX_FSR/vk/x64/Retest` for the staged executable, shaders and configs. Keep original vendor SDK libraries and reference DLLs available for A/B.
