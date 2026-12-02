"""Summarize Cauldron RT frame telemetry and compare aligned lossless captures."""

import argparse
import csv
import json
import math
import re
import statistics
from pathlib import Path


PASS_LABELS = {
    "blas": "BLAS Build",
    "mdlas": "MDLAS::Build",
    "tlas": "TLAS::Build",
    "lighting": "RT lighting dispatch",
    "fsr": "FSR Upscaling Dispatch",
    "transition": "RT layout transition",
}
STRUCTURE_LINE = re.compile(
    r"RT layout=([\w-]+) frame=(\d+) BLAS leaves=(\d+) TLAS instances=(\d+) "
    r"MDLAS instances=(\d+) cached=(\d+) MDLAS_result_bytes=(\d+) TLAS_reserved_bytes=(\d+)")


def load_run(folder, driver="26.20.25.01"):
    files = list(folder.glob("*perf*.json"))
    if len(files) != 1:
        raise ValueError(f"{folder} has {len(files)} benchmark exports")
    data = json.loads(files[0].read_text(encoding="utf-8-sig"))
    frames = data["FrameTimings"]
    if (data["GPU"] != "AMD Radeon RX 9070" or driver not in data["DriverVersion"]
            or not frames or any(not math.isfinite(f["wall_ms"]) or f["wall_ms"] <= 0 for f in frames)):
        raise ValueError(f"Unexpected adapter, driver or frametimes in {folder}")
    if any("FFX API FSR Frame Generation Prepare" in f["gpu_pass_ms"] for f in frames):
        raise ValueError(f"Unexpected Frame Generation in {folder}")
    return data


def performance(frames):
    wall = [f["wall_ms"] for f in frames]
    worst_first = sorted(wall, reverse=True)
    median = statistics.median
    result = {
        "frames": len(wall),
        "fps_mean": 1000 / statistics.mean(wall),
        "fps_1pct_low": 1000 / statistics.mean(worst_first[:math.ceil(len(wall) * 0.01)]),
        "fps_0_1pct_low": 1000 / statistics.mean(worst_first[:math.ceil(len(wall) * 0.001)]),
        "cpu_span_median_ms": median(f["cpu_span_ms"] for f in frames),
        "wall_median_ms": median(wall),
        "gpu_span_median_ms": median(f["gpu_span_ms"] for f in frames),
        "selection_cpu_median_ms": median(f["layout_cpu_ms"] for f in frames),
        "vram_median_mib": median(f["vram_bytes"] for f in frames) / 2**20,
        "vram_peak_mib": max(f["vram_bytes"] for f in frames) / 2**20,
    }
    for key, label in PASS_LABELS.items():
        present = [f["gpu_pass_ms"][label] for f in frames if label in f["gpu_pass_ms"]]
        result[f"{key}_events"] = len(present)
        result[f"{key}_event_median_ms"] = median(present) if present else None
        result[f"{key}_event_max_ms"] = max(present) if present else None
    return result


def snapshots(quality, resolution, name):
    prefix = f"{resolution}p-{name}-"
    return {folder.name.removeprefix(prefix): next(folder.glob("*.png"))
            for folder in sorted(quality.glob(f"{prefix}*"))
            if folder.name.removeprefix(prefix).isdigit() and any(folder.glob("*.png"))}


def compare_images(reference, candidate):
    from PIL import Image, ImageChops

    with Image.open(reference) as a, Image.open(candidate) as b:
        if a.size != b.size:
            raise ValueError(f"Different sizes for {reference} and {candidate}")
        delta = ImageChops.difference(a.convert("RGB"), b.convert("RGB"))
        r, g, bl = delta.split()
        max_rgb = ImageChops.lighter(ImageChops.lighter(r, g), bl)
        hist = max_rgb.histogram()
        pixels = a.width * a.height
        changed = max_rgb.point([0, 0, 0] + [255] * 253)
        mse = sum((i % 256)**2 * n for i, n in enumerate(delta.histogram())) / (3 * pixels)
        return {
            "exact": hist[0] == pixels,
            "pixels_gt2_fraction": sum(hist[3:]) / pixels,
            "mean_max_rgb_delta": sum(i * n for i, n in enumerate(hist)) / pixels,
            "psnr_db": 10 * math.log10(255**2 / mse) if mse else None,
            "bbox_gt2": changed.getbbox(),
        }


def temporal_residual(reference, candidate, previous_reference, previous_candidate):
    from PIL import Image

    values = []
    for path in (reference, candidate, previous_reference, previous_candidate):
        with Image.open(path) as image:
            values.append(image.convert("L").resize((384, 216), Image.Resampling.BOX).tobytes())
    return math.sqrt(statistics.mean(
        ((a - old_a) - (b - old_b))**2 for a, b, old_a, old_b in zip(*values, strict=True)))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--runs", type=Path, required=True)
    p.add_argument("--quality", type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    args = p.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    groups, rows, structures, transitions = {}, [], [], []
    for folder in sorted(args.runs.iterdir()):
        parsed = re.fullmatch(r"(1440|2160)p-(classic|native|adaptive|adaptive-fsr|switch)(?:-(\d+))?", folder.name)
        if not parsed:
            continue
        resolution, mode, trial = parsed.groups()
        if mode == "switch" and not any(folder.glob("*perf*.json")):
            continue
        data = load_run(folder)
        frames = data["FrameTimings"]
        width, height = {"1440": (2560, 1440), "2160": (3840, 2160)}[resolution]
        if data["DisplayResolution"] != [width, height] or (trial and len(frames) != 480):
            raise ValueError(f"Unexpected resolution or frame count in {folder}")
        fsr_expected = mode.endswith("-fsr")
        if any((PASS_LABELS["fsr"] in frame["gpu_pass_ms"]) != fsr_expected for frame in frames):
            raise ValueError(f"Unexpected FSR dispatch in {folder}")
        if any((frame["display_width"], frame["display_height"]) != (width, height) or
               [frame["render_width"], frame["render_height"]] != data["RenderResolution"] for frame in frames):
            raise ValueError(f"Resolution changed within {folder}")
        rows.append({"resolution": resolution, "mode": mode, "trial": trial or "switch", **performance(frames)})
        log = (folder / "Cauldron.log").read_text(encoding="utf-8-sig", errors="replace")
        for marker in STRUCTURE_LINE.finditer(log):
            layout, *values = marker.groups()
            keys = ("as_frame", "blas_leaves", "tlas_instances", "mdlas_instances",
                    "cached_mdlas", "mdlas_result_bytes", "tlas_reserved_bytes")
            structures.append({"run": folder.name, "layout": layout, **dict(zip(keys, map(int, values), strict=True))})
        if mode == "switch":
            for index, frame in enumerate(frames):
                passes = frame["gpu_pass_ms"]
                if PASS_LABELS["transition"] not in passes:
                    continue
                nearby = frames[max(0, index - 4):index + 5]
                transitions.append({
                    "resolution": resolution,
                    **frame,
                    "tlas_and_mdlas_gpu_ms": passes[PASS_LABELS["transition"]] + passes.get(PASS_LABELS["mdlas"], 0),
                    "nearby_selection_cpu_max_ms": max(f["layout_cpu_ms"] for f in nearby),
                    "nearby_wall_max_ms": max(f["wall_ms"] for f in nearby),
                })
        if trial:
            groups.setdefault((resolution, mode), []).extend(frames)
    summaries = [{"resolution": resolution, "mode": mode, "trial": "pooled", **performance(frames)}
                 for (resolution, mode), frames in sorted(groups.items())]
    if len(summaries) != 8 or any(summary["frames"] != 1440 for summary in summaries):
        raise ValueError("Incomplete Cauldron benchmark matrix")
    for name, dataset in [("trials.csv", rows), ("performance.csv", summaries), ("structures.csv", structures)]:
        with (args.output / name).open("w", encoding="utf-8", newline="") as stream:
            writer = csv.DictWriter(stream, fieldnames=dataset[0].keys())
            writer.writeheader()
            writer.writerows(dataset)
    (args.output / "transitions.json").write_text(json.dumps(transitions, indent=2), encoding="utf-8")

    quality = []
    for resolution in ("1440", "2160"):
        for reference, candidate in (
            ("classic", "native"), ("classic", "adaptive"), ("classic", "adaptive-fsr"),
            ("classic-fsr", "adaptive-fsr"), ("classic-fsr", "classic-fsr-repeat"),
            ("adaptive-fsr", "adaptive-fsr-rcas-off"),
            ("adaptive", "adaptive-fsr-native-aa"), ("adaptive-fsr-native-aa", "adaptive-fsr-rcas-off"),
        ):
            refs = snapshots(args.quality, resolution, reference)
            targets = snapshots(args.quality, resolution, candidate)
            previous = None
            for frame in sorted(refs.keys() & targets.keys(), key=int):
                result = compare_images(refs[frame], targets[frame])
                if previous is not None and int(frame) == int(previous) + 1:
                    result["temporal_luma_residual_rms_384x216"] = temporal_residual(
                        refs[frame], targets[frame], refs[previous], targets[previous])
                quality.append({"resolution": resolution, "reference": reference, "candidate": candidate,
                                "frame": int(frame), **result})
                previous = frame
    (args.output / "quality.json").write_text(json.dumps(quality, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
