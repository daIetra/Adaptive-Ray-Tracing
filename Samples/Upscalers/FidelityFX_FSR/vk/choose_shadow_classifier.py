"""Calibrate the FidelityFX shadow classifier from matched Vulkan captures."""

import argparse
import json
import statistics
from pathlib import Path

from summarize_rt_results import compare_images, load_run

TRACE = "FidelityFX shadow mask ray queries"
CLASSIFY = "FidelityFX Shadow Classifier dispatch"
INDIRECT = "FidelityFX classifier indirect arguments"
SCATTER = "FidelityFX classifier tile scatter"
LIGHTING = "RT lighting dispatch"


def read_run(folder, classified, inline=False):
    settings = json.loads((folder / "settings.json").read_text(encoding="utf-8-sig"))
    options = settings["FidelityFX FSR FFXAPI"]
    lighting = options["RenderModuleOverrides"]["LightingRenderModule"]
    if lighting.pop("FidelityFXShadowDenoiser", False) == inline:
        raise ValueError(f"{folder} has the wrong denoiser state")
    if lighting.pop("FidelityFXShadowClassifier", False) != classified:
        raise ValueError(f"{folder} has the wrong classifier state")
    if lighting.pop("FidelityFXShadowClassifierInline", False) != (inline and classified):
        raise ValueError(f"{folder} has the wrong inline classifier state")
    lighting.pop("FidelityFXShadowClassifierGuard", 0)
    data = load_run(folder)
    if lighting.get("FidelityFXShadowSurveyFrame"):
        raise ValueError(f"{folder} has diagnostic instrumentation enabled")
    if data["DisplayResolution"] != data["RenderResolution"]:
        raise ValueError(f"{folder} must render natively")
    frames = data["FrameTimings"]
    timed_pass = LIGHTING if inline else TRACE
    required = [timed_pass]
    if classified:
        required.append(CLASSIFY)
        if inline:
            required.extend((INDIRECT, SCATTER))
    if any(not all(pass_name in frame["gpu_pass_ms"] for pass_name in required) for frame in frames):
        raise ValueError(f"{folder} is missing GPU profiling labels")
    settings_key = (options["Content"], options.get("Allocations"), options.get("Presentation"),
                    options.get("BenchmarkCameraMotion"), lighting, options["RayTracingLayout"],
                    options["BenchmarkFixedDelta"], data["DisplayResolution"],
                    [frame["simulation_frame"] for frame in frames])
    return settings_key, frames


def select_classifier(reference, candidate, quality_reference, max_changed, inline=False):
    reference_key, reference_frames = read_run(reference, False, inline)
    candidate_key, candidate_frames = read_run(candidate, True, inline)
    if reference_key != candidate_key:
        raise ValueError("Runs must use a matched scene, layout, simulation and render configuration")
    timed_pass = LIGHTING if inline else TRACE
    pass_savings = statistics.median(f["gpu_pass_ms"][timed_pass] for f in reference_frames) - statistics.median(
        f["gpu_pass_ms"][timed_pass] for f in candidate_frames)
    classifier_cost = statistics.median(
        f["gpu_pass_ms"][CLASSIFY] + f["gpu_pass_ms"].get(INDIRECT, 0) + f["gpu_pass_ms"].get(SCATTER, 0)
        for f in candidate_frames)
    gpu_savings = statistics.median(f["gpu_span_ms"] for f in reference_frames) - statistics.median(
        f["gpu_span_ms"] for f in candidate_frames)
    target_capture = next(candidate.glob("*.png"))
    relative_quality = compare_images(next(reference.glob("*.png")), target_capture)
    absolute_quality = compare_images(quality_reference, target_capture)
    return {
        "timed_pass": timed_pass,
        "lighting_savings_ms" if inline else "ray_savings_ms": pass_savings,
        "classifier_cost_ms": classifier_cost,
        "gpu_savings_ms": gpu_savings,
        "max_changed_fraction": max_changed,
        "vs_unclassified": relative_quality,
        "vs_quality_reference": absolute_quality,
        "enable_classifier": pass_savings > classifier_cost and gpu_savings > 0 and
        all(q["pixels_gt2_fraction"] <= max_changed for q in (relative_quality, absolute_quality)),
    }


def compare_matched_capture(reference, candidate, inline):
    reference_key, _ = read_run(reference, False, inline)
    candidate_key, _ = read_run(candidate, True, inline)
    if reference_key != candidate_key:
        raise ValueError(f"Unmatched captures in {reference} and {candidate}")
    return compare_images(next(reference.glob("*.png")), next(candidate.glob("*.png")))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--unclassified", type=Path, required=True)
    parser.add_argument("--classified", type=Path, required=True)
    parser.add_argument("--quality-reference", type=Path, required=True)
    parser.add_argument("--max-changed", type=float, default=0.001)
    parser.add_argument("--matched-capture", nargs=2, type=Path, action="append", default=[],
                        metavar=("DIRECT", "CLASSIFIED"), help="Require additional aligned runs to pass the quality gate")
    parser.add_argument("--inline", action="store_true", help="Compare native multisample lighting without denoising")
    args = parser.parse_args()
    if not 0 <= args.max_changed <= 1:
        parser.error("--max-changed is a fraction between 0 and 1")
    result = select_classifier(args.unclassified, args.classified, args.quality_reference, args.max_changed, args.inline)
    if args.matched_capture:
        quality = [compare_matched_capture(ref, candidate, args.inline) for ref, candidate in args.matched_capture]
        result["additional_quality"] = quality
        result["enable_classifier"] &= all(q["pixels_gt2_fraction"] <= args.max_changed for q in quality)
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
