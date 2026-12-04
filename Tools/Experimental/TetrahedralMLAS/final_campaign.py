"""Cache and run matched Vulkan scale tests, with explicit ICD and memory gates."""

import argparse
import hashlib
import json
import os
from pathlib import Path

from benchmark import run


MODES = {
    "classic-skin": ("skin", False), "mlas-skin": ("skin", True),
    "classic-cage": ("cage", False), "mlas-cage": ("cage", True),
    "classic-uncut": ("uncut", False),
}
RESOLUTIONS = {"1080p": (1920, 1080), "1440p": (2560, 1440), "4k": (3840, 2160)}


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--executable", type=Path, required=True)
    parser.add_argument("--scenes", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--expect-driver", required=True)
    parser.add_argument("--icd", type=Path)
    parser.add_argument("--icd-extra-path", type=Path)
    parser.add_argument("--mode", choices=MODES, action="append", required=True)
    parser.add_argument("--resolution", choices=RESOLUTIONS, action="append", required=True)
    parser.add_argument("--count", type=int, action="append", required=True)
    parser.add_argument("--poses", type=int, default=128)
    parser.add_argument("--frames", type=int, default=16)
    parser.add_argument("--warmup", type=int, default=8)
    parser.add_argument("--instance-refit", action="store_true")
    parser.add_argument("--plan-only", action="store_true")
    parser.add_argument("--one-order", action="store_true")
    parser.add_argument("--max-local-gib", type=float, default=12)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    env = {**os.environ, "VK_LOADER_LAYERS_DISABLE": "~implicit~",
           "DISABLE_LAYER_AMD_SWITCHABLE_GRAPHICS_1": "1"}
    identity = {"exe": digest(args.executable), "driver": args.expect_driver,
                "shaders": {file.name: digest(file) for file in
                            sorted((args.executable.parent / "shaders").glob("*.spv"))}}
    if args.icd:
        manifest = args.icd.resolve()
        env["VK_DRIVER_FILES"] = str(manifest)
        library = json.loads(manifest.read_text())["ICD"]["library_path"].replace("\\", "/")
        identity["icd"] = [digest(manifest), digest(manifest.parent / library)]
        paths = [str(manifest.parent)]
        if args.icd_extra_path:
            paths.append(str(args.icd_extra_path.resolve()))
        env["PATH"] = os.pathsep.join([*paths, os.environ["PATH"]])
    else:
        identity["windows_rx9070_driver"] = os.environ.get("ART_WINDOWS_DISPLAY_DRIVER", "")

    orders = [("forward", args.mode)]
    if not args.one_order:
        orders.append(("reverse", list(reversed(args.mode))))
    for count in args.count:
        scene = args.scenes / f"{count}-{args.poses}-chunks"
        workload = json.loads((scene / "workload.json").read_text())
        scene_key = {file.relative_to(scene).as_posix(): digest(file) for file in
                     sorted(scene.rglob("*")) if file.is_file()}
        for resolution in args.resolution:
            width, height = RESOLUTIONS[resolution]
            for order, modes in orders:
                for mode in modes:
                    representation, mlas = MODES[mode]
                    command = [str(args.executable.resolve()), str((scene / f"{representation}.gltf").resolve()),
                               "--width", str(width), "--height", str(height), "--max-bounces", "0",
                               "--camera", ",".join(map(str, workload["camera"])), "--no-vsync",
                               "--deform", "compute", "--blas-level", "meshes"]
                    if mlas:
                        command += ["--mdlas-level", "from-root:1"]
                    if args.instance_refit:
                        command += ["--instance-refit"]
                    if args.plan_only:
                        command += ["--plan-only"]
                    else:
                        command += ["--benchmark", str(args.frames), "--warmup", str(args.warmup),
                                    "--benchmark-step", "0.016666667"]
                    suffix = "plan" if args.plan_only else ("refit" if args.instance_refit else "build")
                    stem = args.output / f"{count}-{args.poses}-{resolution}-{mode}-{order}-{suffix}"
                    key_data = [identity, scene_key, command[2:]]
                    key = hashlib.sha256(json.dumps(key_data, sort_keys=True).encode()).hexdigest()
                    result_path = stem.with_suffix(".json")
                    if result_path.exists():
                        saved = json.loads(result_path.read_text())
                        if saved.pop("cache_key", None) == key:
                            print(f"{stem.name}: cache", flush=True)
                            continue
                    lines = run(command, stem.with_suffix(".log"), env)
                    result = json.loads(next(line for line in lines if line.startswith("{")))
                    if not args.plan_only:
                        counts = result["structure_counts"]
                        expected_tlas = (workload["chunks"] if mlas else count)
                        if mode == "classic-cage":
                            expected_tlas = sum(n * workload["lod"][k]["tetrahedra"]
                                                for k, n in workload["population"].items())
                        if (result["adapter"] != "AMD Radeon RX 9070" or
                            args.expect_driver not in result["vulkan_driver"] or
                            (result["width"], result["height"]) != (width, height) or
                            result["fsr_upscaling"] or bool(counts["mdlas"]) != mlas or
                            counts["tlas_instances"] != expected_tlas):
                            raise RuntimeError(f"GPU, driver or plan mismatch: {stem}.log")
                        heap = result["device_local_memory_after_drain_bytes"]
                        if not heap or heap["usage"] >= min(heap["budget"], args.max_local_gib * 2**30):
                            raise RuntimeError(f"Memory gate reached: {stem}.log")
                    result["cache_key"] = key
                    result["workload"] = workload
                    result_path.write_text(json.dumps(result, indent=2), encoding="utf-8")
                    print(f"{stem.name}: {'plan' if args.plan_only else result['gpu_ms']['frame']['median']}",
                          flush=True)


if __name__ == "__main__":
    main()
