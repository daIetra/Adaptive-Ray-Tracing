"""Aligned HSR measurements using the existing Cauldron telemetry and RGB gate."""

import argparse
import json
import re
import statistics
from pathlib import Path

from PIL import Image, ImageChops

from summarize_rt_results import STRUCTURE_LINE, load_run, temporal_residual
from summarize_shadow_denoiser import image_path, image_quality, run_key, stats


SURVEY = re.compile(
    r"HSR survey frame=(\d+) active=(\d+) screenHits=(\d+) hardwareRays=(\d+) "
    r"hardwareHits=(\d+) offscreenHits=(\d+) denoiseTiles=(\d+)(?: shadedHits=(\d+))?"
)
SURVEY_FIELDS = ("frame", "active", "screen_hits", "hardware_rays", "hardware_hits", "offscreen_hits", "denoise_tiles", "shaded_hits")


def describe(folder, data):
    result = stats(data)
    labels = set().union(*(frame["gpu_pass_ms"].keys() for frame in data["FrameTimings"]))
    result["reflection_pass_ms"] = {
        label: statistics.median(
            frame["gpu_pass_ms"][label] for frame in data["FrameTimings"] if label in frame["gpu_pass_ms"]
        )
        for label in sorted(labels)
        if label.startswith(("HSR ", "DENOISER-REFLECTIONS", "Copy to output", "FidelityFX reflection"))
    }
    log = (folder / "Cauldron.log").read_text(encoding="utf-8-sig")
    result["mdlas_extension_missing"] = "Extension VK_AMDX_multi_level_acceleration_structure not found" in log
    layouts = STRUCTURE_LINE.findall(log)
    if layouts:
        layout, frame, leaves, tlas, mdlas, cached, mdlas_bytes, tlas_bytes = layouts[-1]
        result["layout"] = dict(
            requested=layout, frame=int(frame), blas_leaves=int(leaves), tlas_instances=int(tlas),
            mdlas_instances=int(mdlas), cached_mdlas=int(cached), mdlas_bytes=int(mdlas_bytes), tlas_bytes=int(tlas_bytes),
        )
    matches = SURVEY.findall(log)
    if matches:
        result["survey"] = {key: int(value) for key, value in zip(SURVEY_FIELDS, matches[-1], strict=True) if value}
    return result


def crop_error(reference, candidate, box):
    with Image.open(image_path(reference)) as a, Image.open(image_path(candidate)) as b:
        left, top, right, bottom = box
        if not (0 <= left < right <= a.width and 0 <= top < bottom <= a.height):
            raise ValueError(f"ROI outside image: {box}")
        delta = ImageChops.difference(a.crop(box).convert("RGB"), b.crop(box).convert("RGB"))
    r, g, b = delta.split()
    histogram = ImageChops.lighter(ImageChops.lighter(r, g), b).histogram()
    pixels = (right - left) * (bottom - top)
    return {"box": box, "pixels_gt2_fraction": sum(histogram[3:]) / pixels}


def settings_key(folder, data, compare_layouts=False):
    settings = json.loads((folder / "settings.json").read_text(encoding="utf-8-sig"))
    options = settings["FidelityFX FSR FFXAPI"]
    lighting = options["RenderModuleOverrides"]["LightingRenderModule"]
    key = run_key(folder, data)
    if compare_layouts:
        # Keep the simulation key and compare every graphics option except the selected AS layout.
        del options["RayTracingLayout"]
        return (data["GPU"], data["DriverVersion"], data["API"], data["DisplayResolution"],
                options, key[:3] + key[4:])
    return (
        data["GPU"], data["DriverVersion"], data["API"], data["DisplayResolution"],
        options["Presentation"], options.get("BenchmarkCameraMotion"),
        lighting.get("ShadowRays"), lighting.get("FidelityFXShadowClassifier"),
        lighting.get("FidelityFXShadowClassifierInline"), lighting.get("FidelityFXShadowClassifierGuard"),
        lighting.get("FidelityFXCustomShadowDenoiser"),
        lighting.get("FidelityFXReflectionAnimateSamples", False),
        key,
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference", type=Path, required=True)
    parser.add_argument("--case", type=Path, nargs="+", required=True)
    parser.add_argument("--roi", nargs=4, type=int, action="append", default=[])
    parser.add_argument("--compare-layouts", action="store_true", help="Allow the AS layout to differ")
    parser.add_argument("--driver", default="26.20.25.01", help="Required driver version in every run")
    parser.add_argument("--previous-reference", type=Path)
    parser.add_argument("--previous-case", type=Path, nargs="+")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    reference = load_run(args.reference, args.driver)
    previous_reference = None
    if args.previous_reference or args.previous_case:
        if not (args.previous_reference and args.previous_case and len(args.previous_case) == len(args.case)):
            parser.error("Provide the preceding reference and one preceding capture per case.")
        previous_reference = load_run(args.previous_reference, args.driver)

    def preceding(current, previous):
        return (current[:-1] == previous[:-1] and current[-1][0] == previous[-1][0]
                and current[-1][1] == previous[-1][1] + 1 and current[-1][2:] == previous[-1][2:])

    baseline = describe(args.reference, reference)
    cases = []
    key = settings_key(args.reference, reference, args.compare_layouts)
    for index, folder in enumerate(args.case):
        data = load_run(folder, args.driver)
        if key != settings_key(folder, data, args.compare_layouts):
            raise ValueError(f"Unmatched HSR comparison in {folder}")
        row = {"path": str(folder), "performance": describe(folder, data)}
        if list(folder.glob("*.png")) and list(args.reference.glob("*.png")):
            row["quality"] = image_quality(args.reference, folder)
            row["rois"] = [crop_error(args.reference, folder, roi) for roi in args.roi]
            if previous_reference is not None:
                previous = args.previous_case[index]
                previous_key = settings_key(previous, load_run(previous, args.driver), args.compare_layouts)
                if previous_key != settings_key(args.previous_reference, previous_reference, args.compare_layouts) or not preceding(key, previous_key):
                    raise ValueError(f"Unmatched preceding HSR capture in {previous}")
                row["temporal_luma_residual_8bit"] = temporal_residual(
                    image_path(args.reference), image_path(folder),
                    image_path(args.previous_reference), image_path(previous),
                )
        cases.append(row)
    args.output.write_text(json.dumps({"reference": str(args.reference), "driver": reference["DriverVersion"],
                                     "baseline": baseline, "cases": cases},
                                     indent=2), encoding="utf-8")
    for row in cases:
        q = row.get("quality")
        gpu = row["performance"]["gpu_span_median_ms"]
        quality = f"{100 * q['pixels_gt2_fraction']:.5f}%" if q else "no capture"
        print(f"{Path(row['path']).name} GPU {gpu:.3f} ms · {quality}")


if __name__ == "__main__":
    main()
