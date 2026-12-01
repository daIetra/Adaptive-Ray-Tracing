"""Measure matched captures and the Vulkan Shadow Denoiser passes."""

import argparse
import json
import math
import statistics
from pathlib import Path

from PIL import Image

from summarize_rt_results import compare_images, load_run, performance, temporal_residual

SHADOW_PASSES = (
    "FidelityFX shadow mask ray queries",
    "FidelityFX Shadow Denoiser dispatch",
    "AMD denoiser prepare mask",
    "AMD denoiser reproject and classify",
    "Copy current depth -> previous depth",
    "AMD denoiser filter 0",
    "AMD denoiser filter 1",
    "AMD denoiser filter 2",
    "Multisample shadow ray queries",
    "Custom shadow reconstruction",
    "FidelityFX Shadow Classifier dispatch",
    "FidelityFX classifier indirect arguments",
    "FidelityFX classifier tile scatter",
    "RT lighting dispatch",
)


def image_path(folder):
    images = list(folder.glob("*.png"))
    if len(images) != 1:
        raise ValueError(f"{folder} has {len(images)} captures")
    return images[0]


def run_key(folder, data):
    settings = json.loads((folder / "settings.json").read_text(encoding="utf-8-sig"))
    options = settings["FidelityFX FSR FFXAPI"]
    lighting = options["RenderModuleOverrides"]["LightingRenderModule"]
    return (
        data["RenderResolution"], data["FrameTimings"][-1]["simulation_frame"],
        options["Content"], options["RayTracingLayout"], options.get("BenchmarkFixedDelta"),
        lighting.get("SecondaryShadowRays", lighting["ShadowRays"]),
        lighting["ReflectionRange"],
    )


def luminance_metrics(reference, candidate):
    width, height, block = 384, 216, 8
    with Image.open(reference) as a, Image.open(candidate) as b:
        ref, test = [im.convert("L").resize((width, height), Image.Resampling.BOX).tobytes() for im in (a, b)]
    ssim = []
    c1, c2 = (0.01 * 255) ** 2, (0.03 * 255) ** 2
    for y in range(0, height, block):
        for x in range(0, width, block):
            indices = [row * width + col for row in range(y, y + block) for col in range(x, x + block)]
            a, b = [ref[i] for i in indices], [test[i] for i in indices]
            mx, my = statistics.mean(a), statistics.mean(b)
            vx, vy = statistics.pvariance(a, mx), statistics.pvariance(b, my)
            covariance = statistics.mean((p - mx) * (q - my) for p, q in zip(a, b, strict=True))
            ssim.append((2 * mx * my + c1) * (2 * covariance + c2) /
                        ((mx * mx + my * my + c1) * (vx + vy + c2)))
    return {
        "luma_mae_8bit": statistics.mean(abs(a - b) for a, b in zip(ref, test, strict=True)),
        "luma_rms_8bit": math.sqrt(statistics.mean((a - b) ** 2 for a, b in zip(ref, test, strict=True))),
        "luma_ssim": statistics.mean(ssim),
    }


def stats(data):
    frames = data["FrameTimings"]
    result = performance(frames)
    result["simulation_end"] = frames[-1]["simulation_frame"]
    result["shadow_pass_median_ms"] = {}
    for key in SHADOW_PASSES:
        values = [frame["gpu_pass_ms"][key] for frame in frames if key in frame["gpu_pass_ms"]]
        if values:
            result["shadow_pass_median_ms"][key] = statistics.median(values)
    return result


def image_quality(reference, candidate):
    baseline, output = image_path(reference), image_path(candidate)
    quality = compare_images(baseline, output)
    quality.update(luminance_metrics(baseline, output))
    quality["passes_rgb_gate"] = quality["pixels_gt2_fraction"] <= 0.001
    return quality


def compare(reference, candidate):
    ref, test = load_run(reference), load_run(candidate)
    if run_key(reference, ref) != run_key(candidate, test):
        raise ValueError(f"Unmatched capture pair: {reference}, {candidate}")
    return {
        "reference": str(reference), "candidate": str(candidate), "quality": image_quality(reference, candidate),
        "reference_performance": stats(ref), "candidate_performance": stats(test),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pair", metavar=("DIRECT", "CANDIDATE"), nargs=2, type=Path, action="append", required=True)
    parser.add_argument("--temporal", action="store_true", help="Compare temporal change between successive pairs")
    args = parser.parse_args()
    result = [compare(a, b) for a, b in args.pair]
    if args.temporal:
        for i in range(1, len(result)):
            previous = result[i - 1]["reference_performance"]["simulation_end"]
            current = result[i]["reference_performance"]["simulation_end"]
            if current != previous + 1:
                parser.error("--temporal pairs must be adjacent frames in increasing order")
            images = map(image_path, (*args.pair[i], *args.pair[i - 1]))
            result[i]["temporal_luma_residual_8bit"] = temporal_residual(*images)
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
