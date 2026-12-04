"""Run four matched native-4K Playground modes in opposite orders."""

import argparse
import itertools
import json
import os
from pathlib import Path
import subprocess


MODES = {
    "classic-skin": ("skin", []),
    "mlas-skin": ("skin", ["--mdlas-level", "from-leaves:0"]),
    "classic-cage": ("cage", []),
    "mlas-cage": ("cage", ["--mdlas-level", "from-leaves:0"]),
}
CAMERAS = {"near": "0,4.0,5,0,1.35,-8", "far": "0,4.0,5,0,1.35,-65",
           "mixed": "0,4.0,5,0,1.35,-19"}
MOTIONS = ("independent", "repeated")
CAPTURE_TIMES = ("0.5", "0.516666667", "1.65")


def command(args, scene, layout, mode):
    representation, extra = MODES[mode]
    return [str(args.executable), str(args.scenes / f"{scene}-{representation}.gltf"),
            "--width", "3840", "--height", "2160", "--no-vsync", "--deform", "compute",
            "--blas-level", "meshes", "--max-bounces", "0", "--camera", CAMERAS[layout], *extra]


def run(command_line, output_log, env):
    completed = subprocess.run(command_line, capture_output=True, text=True, env=env,
                               encoding="utf-8", errors="replace", timeout=90)
    output_log.write_text(completed.stdout + completed.stderr, encoding="utf-8")
    if completed.returncode:
        raise RuntimeError(f"Playground exited with {completed.returncode}. See {output_log}")
    return completed.stdout.splitlines()


def validate(run_data, count, motion, mode, geometry):
    poses = count if motion == "independent" else 10
    expected_mdlases = poses if mode.startswith("mlas") else 0
    expected_blas = geometry["tetrahedra"] if mode.endswith("cage") else poses
    expected_tlas = (count * geometry["tetrahedra"]
                     if mode == "classic-cage" else count)
    expected_animated = 0 if mode.endswith("cage") else poses
    counts = run_data["structure_counts"]
    assert counts == {"mdlas": expected_mdlases, "blas": expected_blas, "tlas_instances": expected_tlas,
                      "animated_blas": expected_animated}, counts
    assert (run_data["width"], run_data["height"]) == (3840, 2160), run_data["width"]
    assert run_data["adapter"] == "AMD Radeon RX 9070", run_data["adapter"]
    assert "26.20.25.01" in run_data["vulkan_driver"], run_data["vulkan_driver"]
    assert not run_data["fsr_upscaling"], run_data["fsr_upscaling"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--executable", type=Path, required=True)
    parser.add_argument("--scenes", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--icd", type=Path, required=True)
    parser.add_argument("--icd-extra-path", type=Path)
    parser.add_argument("--count", type=int, choices=(100, 1000), required=True)
    parser.add_argument("--frames", type=int, default=24)
    parser.add_argument("--warmup", type=int, default=12)
    parser.add_argument("--capture", action="store_true")
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    geometry = json.loads((args.scenes / "geometry.json").read_text())
    paths = [str(args.icd.resolve().parent)]
    if args.icd_extra_path:
        paths.append(str(args.icd_extra_path.resolve()))
    env = {**os.environ, "VK_DRIVER_FILES": str(args.icd.resolve()),
           "DISABLE_LAYER_AMD_SWITCHABLE_GRAPHICS_1": "1", "VK_LOADER_LAYERS_DISABLE": "~implicit~",
           "PATH": os.pathsep.join([*paths, os.environ["PATH"]])}

    for layout, motion in itertools.product(CAMERAS, MOTIONS):
        scene = f"{args.count}-{layout}-{motion}"
        if args.capture:
            for time, mode in itertools.product(CAPTURE_TIMES, MODES):
                stem = args.output / f"{scene}-{mode}-t{time}"
                run([*command(args, scene, layout, mode), "--time", time, "--out",
                     str(stem) + ".png"], Path(str(stem) + ".log"), env)
            print(f"{scene}: {len(CAPTURE_TIMES) * len(MODES)} captures", flush=True)
            continue
        for order, modes in (("forward", MODES), ("reverse", reversed(MODES))):
            for mode in modes:
                stem = args.output / f"{scene}-{mode}-{order}"
                lines = run([*command(args, scene, layout, mode), "--benchmark", str(args.frames),
                             "--warmup", str(args.warmup), "--benchmark-step", "0.016666667"],
                            stem.with_suffix(".log"), env)
                data = json.loads(lines[-1])
                validate(data, args.count, motion, mode, geometry)
                stem.with_suffix(".json").write_text(json.dumps(data, indent=2), encoding="utf-8")
                print(f"{stem.name}: {data['gpu_ms']['frame']['median']:.3f} ms", flush=True)


if __name__ == "__main__":
    main()
