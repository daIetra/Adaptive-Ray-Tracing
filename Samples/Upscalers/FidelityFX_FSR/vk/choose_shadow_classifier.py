"""Calibrate the FidelityFX shadow classifier from matched Vulkan captures."""

import argparse
import json
import statistics
from pathlib import Path

from summarize_rt_results import compare_images, load_run

TRACE = "FidelityFX shadow mask ray queries"
CLASSIFY = "FidelityFX Shadow Classifier dispatch"
INDIRECT = "FidelityFX classifier indirect arguments"


def read_run(folder, classified):
    settings = json.loads((folder / "settings.json").read_text(encoding="utf-8-sig"))
    options = settings["FidelityFX FSR FFXAPI"]
    lighting = options["RenderModuleOverrides"]["LightingRenderModule"]
    if not lighting.pop("FidelityFXShadowDenoiser", False):
        raise ValueError(f"{folder} must enable the denoiser")
    if lighting.pop("FidelityFXShadowClassifier", False) != classified:
        raise ValueError(f"{folder} has the wrong classifier state")
    data = load_run(folder)
    if data["DisplayResolution"] != data["RenderResolution"]:
        raise ValueError(f"{folder} must render natively")
    frames = data["FrameTimings"]
    required = (TRACE, CLASSIFY) if classified else (TRACE,)
    if any(not all(pass_name in frame["gpu_pass_ms"] for pass_name in required) for frame in frames):
        raise ValueError(f"{folder} is missing GPU profiling labels")
    settings_key = (options["Content"], lighting, options["RayTracingLayout"],
                    options["BenchmarkFixedDelta"], data["DisplayResolution"],
                    [frame["simulation_frame"] for frame in frames])
    return settings_key, frames


def select_classifier(reference, candidate, quality_reference, max_changed):
    reference_key, reference_frames = read_run(reference, False)
    candidate_key, candidate_frames = read_run(candidate, True)
    if reference_key != candidate_key:
        raise ValueError("Runs must use a matched scene, layout, simulation and render configuration")
    ray_savings = statistics.median(f["gpu_pass_ms"][TRACE] for f in reference_frames) - statistics.median(
        f["gpu_pass_ms"][TRACE] for f in candidate_frames)
    classifier_cost = statistics.median(
        f["gpu_pass_ms"][CLASSIFY] + f["gpu_pass_ms"].get(INDIRECT, 0) for f in candidate_frames)
    gpu_savings = statistics.median(f["gpu_span_ms"] for f in reference_frames) - statistics.median(
        f["gpu_span_ms"] for f in candidate_frames)
    target_capture = next(candidate.glob("*.png"))
    relative_quality = compare_images(next(reference.glob("*.png")), target_capture)
    absolute_quality = compare_images(quality_reference, target_capture)
    return {
        "ray_savings_ms": ray_savings,
        "classifier_cost_ms": classifier_cost,
        "gpu_savings_ms": gpu_savings,
        "max_changed_fraction": max_changed,
        "vs_unclassified": relative_quality,
        "vs_quality_reference": absolute_quality,
        "enable_classifier": ray_savings > classifier_cost and gpu_savings > 0 and
        all(q["pixels_gt2_fraction"] <= max_changed for q in (relative_quality, absolute_quality)),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--unclassified", type=Path, required=True)
    parser.add_argument("--classified", type=Path, required=True)
    parser.add_argument("--quality-reference", type=Path, required=True)
    parser.add_argument("--max-changed", type=float, default=0.001)
    args = parser.parse_args()
    if not 0 <= args.max_changed <= 1:
        parser.error("--max-changed is a fraction between 0 and 1")
    print(json.dumps(select_classifier(args.unclassified, args.classified, args.quality_reference, args.max_changed), indent=2))


if __name__ == "__main__":
    main()
