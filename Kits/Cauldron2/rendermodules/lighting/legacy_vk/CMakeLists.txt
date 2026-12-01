cmake_minimum_required(VERSION 3.25)
project(CauldronFidelityFXShadowVulkan LANGUAGES CXX)

set(FFX_LEGACY_SDK "" CACHE PATH "Built FidelityFX SDK v1.1.4 checkout")
find_package(Vulkan REQUIRED)

add_library(CauldronFidelityFXShadowVulkan SHARED shadow_denoiser.cpp)
target_compile_features(CauldronFidelityFXShadowVulkan PRIVATE cxx_std_17)
target_include_directories(CauldronFidelityFXShadowVulkan PRIVATE "${FFX_LEGACY_SDK}/sdk/include")
target_link_libraries(CauldronFidelityFXShadowVulkan PRIVATE Vulkan::Vulkan
    "${FFX_LEGACY_SDK}/sdk/bin/ffx_sdk/ffx_classifier_x64.lib"
    "${FFX_LEGACY_SDK}/sdk/bin/ffx_sdk/ffx_denoiser_x64.lib"
    "${FFX_LEGACY_SDK}/sdk/bin/ffx_sdk/ffx_backend_vk_x64.lib")
