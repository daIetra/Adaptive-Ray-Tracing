"""Select the highest measured 4K native shadow tier within the classical GPU budget."""

import argparse
import json
from pathlib import Path

from summarize_rt_results import PASS_LABELS, load_run, performance


def read_candidate(folder):
    settings = json.loads((folder / "settings.json").read_text(encoding="utf-8-sig"))
    options = settings["FidelityFX FSR FFXAPI"]
    lighting = options["RenderModuleOverrides"]["LightingRenderModule"]
    data = load_run(folder)
    if data["DisplayResolution"] != [3840, 2160] or data["RenderResolution"] != [3840, 2160]:
        raise ValueError(f"{folder} is not a native 4K run")
    if any(PASS_LABELS["fsr"] in frame["gpu_pass_ms"] for frame in data["FrameTimings"]):
        raise ValueError(f"{folder} used FSR")
    return {
        "run": folder.name,
        "layout": options["RayTracingLayout"],
        "shadow_rays": lighting["ShadowRays"],
        "reflection_range": lighting["ReflectionRange"],
        "scene": options["Content"]["Scenes"],
        "camera": options["Content"]["Camera"],
        "fixed_delta": options["BenchmarkFixedDelta"],
        **performance(data["FrameTimings"]),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference", type=Path, required=True)
    parser.add_argument("--margin", type=float, default=0.01)
    parser.add_argument("candidates", type=Path, nargs="+")
    args = parser.parse_args()
    if not 0 <= args.margin < 1:
        parser.error("--margin must be in [0, 1)")
    baseline = read_candidate(args.reference)
    if baseline["layout"] != "classic":
        parser.error("The reference must use classic BLAS/TLAS")
    candidates = [baseline, *(read_candidate(folder) for folder in args.candidates)]
    limit = (1 + args.margin) * baseline["gpu_span_median_ms"]
    winners = {}
    for candidate in candidates:
        for key in ("scene", "camera", "reflection_range", "fixed_delta", "frames"):
            if candidate[key] != baseline[key]:
                parser.error(f"{candidate['run']} changes {key} relative to the reference")
        kind = candidate["layout"]
        score = (candidate["shadow_rays"], -candidate["gpu_span_median_ms"])
        if candidate["gpu_span_median_ms"] <= limit and (kind not in winners or score > winners[kind][0]):
            winners[kind] = (score, candidate)
    result = {
        "reference_gpu_median_ms": baseline["gpu_span_median_ms"],
        "budget_limit_ms": limit,
        "eligible_best_by_layout": {kind: value[1] for kind, value in winners.items()},
        "candidates": candidates,
    }
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
