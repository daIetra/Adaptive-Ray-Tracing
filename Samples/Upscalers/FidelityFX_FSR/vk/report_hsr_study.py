"""Aligned HSR measurements using the existing Cauldron telemetry and RGB gate."""

import argparse
import json
import re
import statistics
from pathlib import Path

from PIL import Image, ImageChops

from summarize_rt_results import load_run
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
    matches = SURVEY.findall((folder / "Cauldron.log").read_text(encoding="utf-8-sig"))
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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference", type=Path, required=True)
    parser.add_argument("--case", type=Path, nargs="+", required=True)
    parser.add_argument("--roi", nargs=4, type=int, action="append", default=[])
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    reference = load_run(args.reference)
    baseline = describe(args.reference, reference)
    cases = []
    for folder in args.case:
        data = load_run(folder)
        if run_key(args.reference, reference) != run_key(folder, data):
            raise ValueError(f"Unmatched HSR comparison in {folder}")
        row = {"path": str(folder), "performance": describe(folder, data)}
        if list(folder.glob("*.png")) and list(args.reference.glob("*.png")):
            row["quality"] = image_quality(args.reference, folder)
            row["rois"] = [crop_error(args.reference, folder, roi) for roi in args.roi]
        cases.append(row)
    args.output.write_text(json.dumps({"reference": str(args.reference), "baseline": baseline, "cases": cases},
                                     indent=2), encoding="utf-8")
    for row in cases:
        q = row.get("quality")
        gpu = row["performance"]["gpu_span_median_ms"]
        quality = f"{100 * q['pixels_gt2_fraction']:.5f}%" if q else "no capture"
        print(f"{Path(row['path']).name} GPU {gpu:.3f} ms · {quality}")


if __name__ == "__main__":
    main()
