"""Generate scoped Vulkan shader experiments against the pinned SDK 1.1.4 source."""

import argparse
from pathlib import Path


def variant(source, name):
    if name == "wave32-backend":
        needle = "    // create the compute pipeline\n    VkComputePipelineCreateInfo pipelineCreateInfo"
        if source.count(needle) != 1:
            raise ValueError("Unexpected FidelityFX Vulkan pipeline source")
        source = source.replace("#include <FidelityFX/host/ffx_interface.h>",
                                "#include <FidelityFX/host/ffx_interface.h>\n#include <FidelityFX/host/ffx_classifier.h>", 1)
        return source.replace(needle, """    // Shadow classification uses 32 threads and subgroup-wide tile reductions.
    if (effect == FFX_EFFECT_CLASSIFIER && pass == FFX_CLASSIFIER_SHADOW_PASS_CLASSIFIER &&
        capabilities.waveLaneCountMin <= 32 && capabilities.waveLaneCountMax >= 32)
    {
        subgroupSizeCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO_EXT;
        subgroupSizeCreateInfo.requiredSubgroupSize = 32;
        shaderStageCreateInfo.pNext = &subgroupSizeCreateInfo;
    }

""" + needle)
    if name == "native-wave-host":
        needle = "FFX_CLASSIFIER_SHADOW_PASS_CLASSIFIER,\n            getPipelinePermutationFlags(contextFlags, canForceWave64, supportedFP16),"
        if source.count(needle) != 1:
            raise ValueError("Unexpected FidelityFX classifier host source")
        return source.replace(needle, needle.replace("canForceWave64", "false")).replace(
            "bool canForceWave64 = false;", "[[maybe_unused]] bool canForceWave64 = false;")
    tap = "x < k_poissonDiscSampleCountHigh"
    if source.count(tap) != 1:
        raise ValueError("Unexpected FidelityFX classifier source")
    if name == "stock":
        return source
    taps = {"four-taps": 4, "eight-taps": 8, "sixteen-taps": 16, "four-taps-coverage": 4, "eight-taps-lean": 8}
    if name == "eight-taps-lean":
        # This bridge variant only supports the Cauldron call, which leaves ray bounds disabled.
        source = source.replace("normalize(FfxClassifierSampleNormal(pixelCoord))", "FfxClassifierSampleNormal(pixelCoord)")
        for comparison, reduction in ((">", "min"), ("<", "max")):
            pattern = f"""                // need to find closet point in front of the receiver
                if (pixelDepth {comparison} depthCmp)
                {{
                    closetDepth = {reduction}(closetDepth, pixelDepth);
                }}
"""
            if source.count(pattern) != 1:
                raise ValueError("Unexpected FidelityFX blocker reduction")
            source = source.replace(pattern, "")
        start = source.index("            if (bIsInActiveCascade && UseCascadesForRayT())")
        end = source.index("\n        }\n\n        bIsActiveLane", start)
        source = source[:start] + source[end:]
        source = source.replace("            FfxFloat32 closetDepth = 1;\n", "").replace("            FfxFloat32 closetDepth = 0;\n", "")
    if name == "four-taps-coverage":
        source = source.replace("FfxUInt32 cascadeIndex = 0;", "FfxUInt32 cascadeIndex = CascadeCount();")
        # Send pixels without a complete cascade footprint through the same full RT budget.
        source = source.replace("            // grow search area", """            if (cascadeIndex == CascadeCount() || shadowCoord.z <= 0.0f || shadowCoord.z >= 1.0f)
            {
                const ClassifyResults uncovered = { FFX_TRUE, FFX_FALSE, minT, maxT };
                return uncovered;
            }

            // grow search area""", 1)
        source = source.replace("            shadowCoord.xy *= CascadeSize();", """            shadowCoord.xy *= CascadeSize();
            if (any(FFX_LESS_THAN(shadowCoord.xy - radiusCoord, FfxFloat32x2(0, 0))) ||
                any(FFX_GREATER_THAN(shadowCoord.xy + radiusCoord, FfxFloat32x2(CascadeSize(), CascadeSize()))))
            {
                const ClassifyResults uncovered = { FFX_TRUE, FFX_FALSE, minT, maxT };
                return uncovered;
            }""", 1)
    if name in taps:
        return source.replace(tap, f"x < {taps[name]}u")

    start = "#if FFX_CLASSIFIER_OPTION_INVERTED_DEPTH\n            FfxFloat32 maxD"
    end = "            if (bIsInActiveCascade && UseCascadesForRayT())"
    begin_at = source.index(start)
    end_at = source.index(end, begin_at)
    stock = source[begin_at:end_at]
    comparison = """if (!UseCascadesForRayT() && RejectLitPixels() && depthCmp > 0.0f && depthCmp < 1.0f)
            {
                FfxBoolean mayBeShadow = FFX_TRUE;
                FfxBoolean mayBeLight = FFX_TRUE;
                for (FfxUInt32 x = 0; x < k_poissonDiscSampleCountHigh; ++x)
                {
                    const FfxFloat32x2 sampleUV = shadowCoord.xy + k_poissonDisc[x] * radiusCoord + 0.5f;
                    if (!(all(FFX_GREATER_THAN_EQUAL(sampleUV.xy, FfxFloat32x2(0, 0))) &&
                          all(FFX_LESS_THAN(sampleUV.xy, FfxFloat32x2(CascadeSize(), CascadeSize())))))
                        continue;
                    const FfxFloat32 pixelDepth = FfxClassifierSampleShadowMap(sampleUV, cascadeIndex);
#if FFX_CLASSIFIER_OPTION_INVERTED_DEPTH
                    mayBeShadow = mayBeShadow && pixelDepth >= depthCmp;
                    mayBeLight = mayBeLight && pixelDepth <= depthCmp;
#else
                    mayBeShadow = mayBeShadow && pixelDepth <= depthCmp;
                    mayBeLight = mayBeLight && pixelDepth >= depthCmp;
#endif
                    if (!mayBeShadow && !mayBeLight)
                        break;
                }
                bIsInLight = mayBeLight;
                bIsInActiveCascade = !mayBeShadow && !mayBeLight;
            }
            else
            {
"""
    # Keep the stock reduction for all other settings, including bounded ray intervals.
    # Its extrema are also used by the existing ray-interval calculation after this branch.
    declarations, reductions = stock.split("            // With small shadow maps", 1)
    return source[:begin_at] + declarations + "            " + comparison + "            // With small shadow maps" + reductions + "            }\n\n" + source[end_at:]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--variant", choices=("stock", "early-exit", "four-taps", "eight-taps", "sixteen-taps", "four-taps-coverage", "eight-taps-lean",
                                              "native-wave-host", "wave32-backend"), required=True)
    args = parser.parse_args()
    args.output.write_text(variant(args.source.read_text(encoding="utf-8-sig"), args.variant), encoding="utf-8")


if __name__ == "__main__":
    main()
