"""Export benchmark timings and spatial/temporal RGB errors."""

import argparse
import csv
import json
from pathlib import Path

import numpy as np
from PIL import Image

from benchmark import CAMERAS, CAPTURE_TIMES, MODES, MOTIONS


def write_rows(path, rows):
    with path.open("w", newline="", encoding="utf-8") as stream:
        writer = csv.DictWriter(stream, fieldnames=rows[0].keys())
        writer.writeheader()
        writer.writerows(rows)


def stats(diff):
    absolute = np.abs(diff)
    return {
        "rgb_mae": float(absolute.mean()),
        "max_channel": int(absolute.max()),
        "pixels_gt_2_pct": float(np.count_nonzero((absolute > 2).any(axis=-1)) / diff.shape[0]
                                  / diff.shape[1] * 100),
    }


def image(path):
    with Image.open(path) as source:
        return np.asarray(source.convert("RGB"), dtype=np.int16)


def timings(root, count, layout, motion, mode, order):
    stem = f"{count}-{layout}-{motion}-{mode}-{order}"
    data = json.loads((root / (stem + ".json")).read_text(encoding="utf-8"))
    gpu = data["gpu_ms"]
    row = {"count": count, "layout": layout, "motion": motion, "mode": mode, "order": order}
    for metric, series in gpu.items():
        row["gpu_" + metric + "_ms"] = series["median"]
    row["gpu_frame_p95_ms"] = float(np.percentile(gpu["frame"]["all"], 95))
    for kind in ("blas", "mdlas", "tlas"):
        row[f"initial_{kind}_ms"] = data["initial_as_build_gpu_ms"][kind]
    for kind, amounts in data["acceleration_structure_memory_bytes"].items():
        for field, allocated in amounts.items():
            row[f"as_{kind}_{field}_bytes"] = allocated
    for key, value in data["device_local_memory_after_drain_bytes"].items():
        row["device_local_" + key + "_bytes"] = value
    row["device_local_usage_bytes"] = row.get("device_local_usage_bytes")
    row["device_local_budget_bytes"] = row.get("device_local_budget_bytes")
    row["cpu_frame_wall_ms"] = data["cpu_submit_wall_ms"]["median"]
    row["cpu_pose_wall_ms"] = data["cpu_pose_wall_ms"]["median"]
    row.update(data["structure_counts"])
    return row


def quality(root, count, layout, motion):
    scene = f"{count}-{layout}-{motion}"
    rows = []

    def frame(mode, time):
        return image(root / f"{scene}-{mode}-t{time}.png")

    for time in CAPTURE_TIMES:
        reference = frame("classic-skin", time)
        for mode in list(MODES)[1:]:
            rows.append({"count": count, "layout": layout, "motion": motion, "mode": mode,
                         "metric": "spatial", "time": time,
                         **stats(frame(mode, time) - reference)})
    before, after = CAPTURE_TIMES[:2]
    reference_delta = frame("classic-skin", after) - frame("classic-skin", before)
    for mode in list(MODES)[1:]:
        mode_delta = frame(mode, after) - frame(mode, before)
        rows.append({"count": count, "layout": layout, "motion": motion, "mode": mode,
                     "metric": "frame_to_frame_error", "time": before,
                     **stats(mode_delta - reference_delta)})
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--count", type=int, required=True)
    parser.add_argument("--results", type=Path, required=True)
    parser.add_argument("--captures", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    write_rows(args.output / f"timings-{args.count}.csv", [
        timings(args.results, args.count, layout, motion, mode, order)
        for layout in CAMERAS for motion in MOTIONS for mode in MODES
        for order in ("forward", "reverse")
    ])
    if args.captures:
        write_rows(args.output / f"quality-{args.count}.csv", [
            row for layout in CAMERAS for motion in MOTIONS
            for row in quality(args.captures, args.count, layout, motion)
        ])


if __name__ == "__main__":
    main()
