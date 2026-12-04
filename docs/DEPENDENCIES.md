# Dependencies and build reproduction

The public tree contains the project-owned Vulkan additions, benchmark tools, source patches, and evidence. The setup command creates separate working copies of official dependencies. AMD SDK binaries, drivers, demo assets, caches, and installed third-party components are supplied externally.

## Pinned sources

| Component | Pin | Integration |
|---|---|---|
| [FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/tree/7539ae8b6568ad29ed78a753404351daf3b5cca7) | v2.4.0, `7539ae8b6568ad29ed78a753404351daf3b5cca7` | `Integrations/fidelityfx-sdk-2.4.0.patch` modifies existing AMD files. New project-owned code under `Kits` and `Samples` is installed at its original relative paths. |
| [FidelityFX SDK legacy](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/tree/c6efa6bf7f2027b3ec94f28578bb5965eabb9e55) | v1.1.4, `c6efa6bf7f2027b3ec94f28578bb5965eabb9e55` | Separate shadow bridge build. The bounded SSSR marcher patch applies to a checksum-verified source file from this tag. The legacy GGX helper is imported unchanged. |
| [Acceleration Structure Playground](https://github.com/GPUOpen-LibrariesAndSDKs/AccelerationStructurePlayground/tree/d652b37078bdeb375a6ac5a1884c9447b457c8f1) | `d652b37078bdeb375a6ac5a1884c9447b457c8f1` | `Integrations/playground-base.patch` reconstructs the source of the local RX 9070 fork at `7ad114ff945817c933a50e24b1a104be5e37f939`. The materializer applies the tetrahedral overlay afterward when present. The same official repository provides the provisional AMDX header used by Cauldron. |
| [Dear ImGui](https://github.com/ocornut/imgui/tree/8ba9eb061f64f5363833c590f16f2308f02f2f66) | `8ba9eb061f64f5363833c590f16f2308f02f2f66` | Playground's official submodule. FidelityFX uses the ImGui pinned and supplied by its own official source tree. |
| [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers/tree/6802bb4733b63ed5efd3adb308a6c885ef180ea1) | v1.4.363 | Header path for both integrations. Obtain the Vulkan loader and its import library from the [LunarG Vulkan SDK](https://vulkan.lunarg.com/sdk/home). |
| [Volk](https://github.com/zeux/volk/tree/54fc0d7a72887cbfc5b030d26897b2b40ac53fb8) | vulkan-sdk-1.4.363.0 | Playground external source directory. |
| [Vulkan Memory Allocator](https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator/tree/1d8f600fd424278486eade7ed3e877c99f0846b1) | v3.3.0 | Playground expects `vma/vk_mem_alloc.h` under its include root. |
| [GLM](https://github.com/g-truc/glm/tree/a532f5b1cf27d6a3c099437e6959cf7e398a0a67) | 1.0.2 | Playground external include directory. |
| [Microsoft DXC](https://github.com/microsoft/DirectXShaderCompiler/releases/tag/v1.9.2609) | v1.9.2609 | Playground SPIR-V compiler used in testing. Cauldron uses its upstream MSBuild project and [vcpkg baseline](https://github.com/microsoft/vcpkg/tree/c01dc6ea7353758f2ed70df0bc29c97dfc650b3a) for host `directx-dxc` and Vulkan. |
| [Experimental AMD driver](https://www.amd.com/en/resources/support-articles/release-notes/RN-RAD-WIN-26-20-25-01-EXPANDED-VLK-SUPPORT.html) | 26.20.25.01 LLPC | Install independently for RT-MLAS. The tests use the package's experimental ICD explicitly and disable implicit layers. |

The [source lock](../Integrations/dependencies.json) records exact refs, commits and imported-file hashes. Upstream transitive dependencies supplied by FidelityFX and Playground stay in their official workspaces. Keep their source notices and licenses when building or distributing results. The historical wet district generator optionally takes Cesium Man from [Khronos glTF-Sample-Assets](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/CesiumMan). The model is separately licensed. Compare the generated scene and dependency hashes against the [archived phase-one run](cauldron/phase-one-global-60.json). The procedural foliage benchmark needs only Python dependencies and generates its own meshes.

## Materialize a fresh checkout

Use Git and Python 3.10 or later on Windows. Set `$external` to an absolute, preferably short, path outside the project. Run from the Adaptive Ray Tracing checkout.

```powershell
python Tools/materialize_dependencies.py --output $external `
    --component fidelityfx --component legacy --component playground `
    --component vulkan-headers --component volk --component vma --component glm
```

The materializer validates pins before applying patches. An existing matching source tree is reused. A destination with local source edits or a different recipe is rejected. Use `--playground-base-only` for the fork prerequisite without the final experiment overlay.

## Build Cauldron Vulkan

Install Visual Studio Build Tools with C++, x64 MSBuild, MSVC 14.50.35717 and the Windows SDK. Configure vcpkg MSBuild integration from the pinned manifest baseline. Set `$generatedHeaders` to a directory with `directx-dxc/dxcapi.h` and compatible companion headers, such as the DXC package's `inc` directory staged as the `directx-dxc` subdirectory. Build from the materialized SDK tree. Legacy bridge build, scene generation and paired benchmark steps are in the [phase-one procedure](cauldron/phase-one-validation.md#reproduce-the-full-pipeline-ab).

The upstream sample project links the Vulkan import library at `Kits/Cauldron2/vk/vcpkg_installed/x64-windows/x64-windows/lib/vulkan-1.lib` within the materialized SDK tree. When reusing an existing toolchain without a vcpkg restore, stage the full x64 import library from the Vulkan SDK at that path. Set `VcpkgEnabled=false` and `VcpkgManifestInstall=false` in the build shell and still pass explicit header paths. A limited import library that only exports `vkGetInstanceProcAddr` suffices for Volk-based clients and cannot link this Cauldron sample.

```powershell
$vk = Join-Path $external 'fidelityfx/Samples/Upscalers/FidelityFX_FSR/vk'
$bin = Join-Path $vk 'x64/Validation'
New-Item -ItemType Directory -Force $bin | Out-Null
& "$vk/Build-CauldronVulkan.ps1" -BinaryDir $bin -Output "$external/cauldron-logs" `
    -VulkanHeaders "$external/vulkan-headers/include" -GeneratedHeaders $generatedHeaders
& "$vk/tests/Test-CauldronStudy.ps1" -Output "$external/workflow-test"
```

## Build Playground

Use CMake, x64 MSVC, DXC with SPIR-V support, and the Vulkan SDK. Set `$dxc` to the absolute DXC executable. The official SDK provides `$env:VULKAN_SDK/Lib/vulkan-1.lib`.

```powershell
$vmaInclude = Join-Path $external 'playground-vma-include'
New-Item -ItemType Directory -Force "$vmaInclude/vma" | Out-Null
Copy-Item "$external/vma/include/vk_mem_alloc.h" "$vmaInclude/vma/vk_mem_alloc.h"
cmake -S "$external/playground" -B "$external/playground-build" -A x64 `
    "-DASP_GLM_INCLUDE_DIR=$external/glm" "-DVOLK_INCLUDE_DIR=$external/volk" `
    "-DVMA_INCLUDE_DIR=$vmaInclude" "-DVulkan_INCLUDE_DIR=$external/vulkan-headers/include" `
    "-DVulkan_LIBRARY=$env:VULKAN_SDK/Lib/vulkan-1.lib" "-DASP_DXC_EXECUTABLE=$dxc"
cmake --build "$external/playground-build" --config RelWithDebInfo `
    --target AccelerationStructurePlayground --parallel
```

Install NumPy and Pillow to generate and compare the cage experiment. The `Tools/Experimental/TetrahedralMLAS` procedure records the matching workload and timings. The optional official FSR bridge is omitted from the native-resolution build.

## License and repository history

The SDK notice lists the AMD source files available under the permissive source exception. The Cauldron patch is limited to those listed files and preserves their notices. The Playground overlay operates on the upstream MIT project. File notices, [AMD terms](license.md), and [third-party attributions](../3rdpartynotice.md) apply where indicated.

The pre-consolidation main tree (`997d782`) had 998 tracked blobs totaling 337,840,861 uncompressed bytes, including 27 files totaling 180,393,892 bytes with binary extensions (`.exe`, `.dll`, `.lib`, `.pdb`, `.sys`, or `.bin`). The source tree after consolidation excludes those files, the rest of the full SDK and its accompanying media. Historical Git commits still expose the earlier trees. Their removal would require a separately authorized history rewrite.
