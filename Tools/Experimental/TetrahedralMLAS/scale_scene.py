"""Generate distance-LOD snapshots and spatial partitions for the vegetation benchmark."""

import argparse
import math
from pathlib import Path

import numpy as np

from generate_scene import (Gltf, HEIGHT, PERIOD, TIMES, build_assets, indexed_mesh, partition_mesh,
                            plant_mesh, tetrahedra, write_json)


CAMERA = (0, 4.0, 5, 0, 1.35, -19)
LOD = (("near", 25, 16, 6), ("mid", 65, 12, 4), ("far", math.inf, 8, 2))
COUNTS = (1000, 5000, 10000, 25000)


def uncut_skin(output, positions, controls, cells, times, interpolation):
    vertices, _, indices = indexed_mesh(positions)
    homogeneous = np.pad(vertices, ((0, 0), (0, 1)), constant_values=1)
    influences = np.zeros((len(vertices), 4), dtype=np.uint16)
    weights = np.zeros((len(vertices), 4))
    assigned = np.zeros(len(vertices), dtype=bool)
    for cell in cells:
        basis = np.pad(controls[cell], ((0, 0), (0, 1)), constant_values=1)
        coordinates = homogeneous @ np.linalg.inv(basis)
        inside = (coordinates >= -1e-8).all(axis=1) & ~assigned
        influences[inside] = cell
        weights[inside] = coordinates[inside].clip(min=0)
        assigned |= inside
    if not assigned.all():
        raise ValueError("An uncut conventional vertex lies outside the cage.")
    weights /= weights.sum(axis=-1, keepdims=True)

    skin = Gltf()
    joints = skin.animate_controls(controls, times, interpolation)
    attributes = {"JOINTS_0": skin.accessor(influences, "H", "VEC4"),
                  "WEIGHTS_0": skin.accessor(weights, "f", "VEC4")}
    inverse_binds = np.repeat(np.eye(4)[None, :, :], len(controls), axis=0)
    inverse_binds[:, 3, :3] = -controls
    skin_id = skin.add("skins", {"joints": joints,
                                "inverseBindMatrices": skin.accessor(inverse_binds, "f", "MAT4")})
    skin.add("nodes", {"mesh": skin.mesh(vertices, indices, attributes), "skin": skin_id})
    skin.save(output / "uncut.gltf")


def scene(output, count, poses, assets, layout, camera):
    columns = math.ceil(math.sqrt(count))
    chunks = {}
    population = {name: 0 for name, *_ in LOD}
    for i in range(count):
        row, col = divmod(i, columns)
        x, z = (col - (columns - 1) / 2) * 2.0, -row * 2.0
        dx, dz = x - camera[0], z - camera[2]
        distance = math.hypot(dx, dz)
        tier = next(j for j, spec in enumerate(LOD) if distance < spec[1])
        population[LOD[tier][0]] += 1
        phase = PERIOD * ((i * 193) % poses) / poses
        key = (row // 8, col // 8) if layout == "chunks" else (0, 0)
        chunks.setdefault(key, []).append({
            "translation": [x, 0, z], "externalAsset": tier,
            "extras": {"animationOffset": phase},
        })

    for mode in ("skin", "cage", "uncut"):
        maps = [{"file": index} for index in range(len(LOD))]
        lod_files = [{"mimeType": "model/gltf+json", "uri": f"{tier}/{mode}.gltf"}
                     for tier, *_ in LOD]
        if layout == "flat":
            files, nodes = lod_files, next(iter(chunks.values()))
        else:
            files, nodes = [], []
            for index, chunk in enumerate(chunks.values()):
                name = f"chunk-{index}-{mode}.gltf"
                files.append({"mimeType": "model/gltf+json", "uri": name})
                nodes.append({"externalAsset": index})
                write_json(output / name, {"asset": {"version": "2.1"}, "files": lod_files,
                                          "externalAssets": maps, "nodes": chunk})
        write_json(output / f"{mode}.gltf", {
            "asset": {"version": "2.1"}, "files": files,
            "externalAssets": [{"file": index} for index in range(len(files))],
            "nodes": nodes,
        })
    write_json(output / "workload.json", {"plants": count, "pose_cap_per_lod": poses,
               "layout": layout, "chunks": len(chunks), "population": population,
               "lod": assets, "camera": camera, "height_m": HEIGHT,
               "triangle_instances": sum(population[tier] * assets[tier]["triangles"]
                                         for tier in population)})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--count", type=int, choices=COUNTS, action="append", required=True)
    parser.add_argument("--poses", type=int, choices=(10, 128, 256, 1000), action="append", required=True)
    parser.add_argument("--layout", choices=("flat", "chunks"), default="chunks")
    parser.add_argument("--camera", type=float, nargs=6, default=CAMERA)
    parser.add_argument("--far-rate", type=int, choices=range(1, 61),
                        help="Use stepped far-LOD poses at this rate, in Hz.")
    args = parser.parse_args()
    for count in args.count:
        for poses in args.poses:
            output = args.output / f"{count}-{poses}-{args.layout}"
            assets = {}
            for name, _, detail, layers in LOD:
                target = output / name
                target.mkdir(parents=True, exist_ok=True)
                source = plant_mesh(detail)
                controls, cells = tetrahedra(layers)
                times, interpolation = TIMES, "LINEAR"
                if name == "far" and args.far_rate:
                    times = np.linspace(0, PERIOD, int(PERIOD * args.far_rate) + 1)
                    interpolation = "STEP"
                stats = build_assets(target, controls, partition_mesh(source, controls, cells), times, interpolation)
                uncut_skin(target, source, controls, cells, times, interpolation)
                assets[name] = {**stats, "uncut_triangles": len(source), "layers": layers,
                                "animation_sampler": interpolation, "keys": len(times)}
            scene(output, count, poses, assets, args.layout, args.camera)


if __name__ == "__main__":
    main()
