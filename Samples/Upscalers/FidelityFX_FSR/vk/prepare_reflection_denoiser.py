"""Adapt the pinned FidelityFX v1.1.4 Vulkan reflection shaders to 2D tile dispatch."""

import argparse
from pathlib import Path


PASSES = {
    "reproject": "Reproject",
    "prefilter": "Prefilter",
    "resolve_temporal": "ResolveTemporal",
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sdk_checkout", type=Path)
    args = parser.parse_args()
    root = args.sdk_checkout / "sdk/src/backends/vk/shaders/denoiser"
    changes = {}
    for pass_name, function in PASSES.items():
        path = root / f"ffx_denoiser_{pass_name}_reflections_pass.glsl"
        source = path.read_text(encoding="utf-8")
        original = f"    {function}(gl_LocalInvocationIndex, gl_WorkGroupID.x,"
        replacement = (
            "    const uint tile = gl_WorkGroupID.x + gl_WorkGroupID.y * gl_NumWorkGroups.x;\n"
            "    if (tile >= GetDenoiserTile(0u)) return;\n"
            f"    {function}(gl_LocalInvocationIndex, tile + 1u,"
        )
        if source.count(replacement) == 1:
            continue
        if source.count(original) != 1:
            raise ValueError(f"Unexpected shader entry point in {path}")
        changes[path] = source.replace(original, replacement)
    for path, source in changes.items():
        path.write_text(source, encoding="utf-8")
    print(f"Reflection dispatch adapted in {len(changes)} Vulkan shaders.")


if __name__ == "__main__":
    main()
