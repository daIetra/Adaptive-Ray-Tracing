"""Compare saved workflow cases and write a compact stage report."""

import argparse
import json
from functools import cache
from pathlib import Path

from summarize_rt_results import load_run
from summarize_shadow_denoiser import image_quality, run_key, stats


def evaluate(root, stage):
    @cache
    def case(path):
        data = load_run(path)
        if data["DisplayResolution"] != [3840, 2160] or data["RenderResolution"] != [3840, 2160]:
            raise ValueError(f"{path} is outside the native 4K protocol")
        return run_key(path, data), stats(data)

    forward = {}
    if stage["name"] == "Final":
        prior = json.loads((root / "Long.json").read_text(encoding="utf-8"))
        forward = {row["id"]: row["gpu_gain_ms"] for row in prior["results"] if row["passes"]}
    results = []
    for pair in stage["pairs"]:
        baseline, candidate = [root / pair[key] for key in ("reference", "candidate")]
        key_a, a = case(baseline)
        key_b, b = case(candidate)
        if key_a != key_b:
            raise ValueError(f"Unmatched workflow cases in {candidate}")
        row = dict(pair)
        if stage["capture"]:
            row["quality"] = image_quality(baseline, candidate)
        row["reference_performance"], row["candidate_performance"] = a, b
        row["gpu_gain_ms"] = a["gpu_span_median_ms"] - b["gpu_span_median_ms"]
        if stage["name"] == "Final":
            row["forward_gpu_gain_ms"] = forward[row["id"]]
        row["passes"] = (not stage["capture"] or row["quality"]["passes_rgb_gate"]) and (
            stage["min_gain_ms"] is None or
            min(row["gpu_gain_ms"], row["forward_gpu_gain_ms"]) >= stage["min_gain_ms"])
        results.append(row)
    passing = sorted({row["id"] for row in results} - {row["id"] for row in results if not row["passes"]})
    return {**stage, "results": results, "passing": passing}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("plan", type=Path)
    args = parser.parse_args()
    root = args.plan.parent
    stage = json.loads(args.plan.read_text(encoding="utf-8-sig"))
    result = evaluate(root, stage)
    (root / f"{stage['name']}.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    (root / f"{stage['name']}.md").write_text(markdown(result), encoding="utf-8")
    print(json.dumps({"passing": result["passing"], "pairs": len(result["results"])}))


def markdown(stage):
    criterion = ("RGB tolerance 0.10% above two levels." if stage["capture"] else
                 f"Minimum GPU gain {stage['min_gain_ms']:.2f} ms in both orders.")
    lines = [
        f"# {stage['name']} · {stage['frames']} frames",
        "",
        criterion,
        "",
        "| Case | GPU ms direct → test | CPU ms direct → test | FPS direct → test | 1% low direct → test | VRAM MiB direct → test | RGB >2 | Gate |",
        "|---|---:|---:|---:|---:|---:|---:|---|",
    ]
    for row in stage["results"]:
        a, b = row["reference_performance"], row["candidate_performance"]
        quality = f"{100 * row['quality']['pixels_gt2_fraction']:.5f}%" if "quality" in row else "—"
        measures = " | ".join(f"{a[key]:.2f} → {b[key]:.2f}" for key in (
            "gpu_span_median_ms", "cpu_span_median_ms", "fps_mean", "fps_1pct_low", "vram_median_mib"))
        gate = "pass" if row["passes"] else "reject"
        if "forward_gpu_gain_ms" in row:
            gate += f" ({row['forward_gpu_gain_ms']:+.2f}/{row['gpu_gain_ms']:+.2f} ms)"
        lines.append(f"| {row['candidate']} | {measures} | {quality} | {gate} |")
    return "\n".join(lines) + "\n"


if __name__ == "__main__":
    main()
