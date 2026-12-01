# FidelityFX Vulkan shadow experiments

The bridge links the Vulkan backend and the original AMD FidelityFX Classifier and Denoiser from SDK v1.1.4, commit `c6efa6bf7f2027b3ec94f28578bb5965eabb9e55`. The bridge keeps the legacy headers and backend separate from the SDK 2.x loader. It adapts the legacy KHR buffer memory requirements lookup to the equivalent Vulkan core entry point where necessary.

Build the legacy SDK from its `sdk` directory with `FFX_API_BACKEND=VK_X64`, `FFX_CLASSIFIER=ON`, and `FFX_DENOISER=ON`. Build the bridge in Release x64 with this directory as its CMake source and pass `-DFFX_LEGACY_SDK=<path to the v1.1.4 checkout>`. Stage `CauldronFidelityFXShadowVulkan.dll` next to the Cauldron Vulkan executable.

For the district with a single directional light, run `Run-RtBenchmark.ps1` with `-ShadowClassifier` or `-ShadowDenoiser`, or enable both switches. The classifier consumes the raster cascades and drives the tile list and lane mask. Ray queries use the selected Cauldron TLAS. The denoiser consumes the hit mask, copied depth, normals and motion vectors and writes a shadow texture sampled by deferred lighting. Each experiment uses at most one stochastic shadow ray per pixel. The default lighting configuration uses the existing RT path.

These are experimental rendering modes. The classifier needs one to four shadow cascades for the sun. The native 4K evaluation showed visible differences against the 40-ray reference. Hybrid Stochastic Reflections was evaluated in the separate SDK 1.1.4 Vulkan sample.
