"""Generate matching skinned and tetrahedral foliage for Acceleration Structure Playground."""

import argparse
import itertools
import json
import math
from pathlib import Path

import numpy as np


HEIGHT = 3.2
PERIOD = 4.0
POSES = 10
TIMES = np.linspace(0.0, PERIOD, 65)
EPS = 1e-10
COMPONENTS = {"f": 5126, "H": 5123, "I": 5125}


def write_json(path, value):
    path.write_text(json.dumps(value, separators=(",", ":"), allow_nan=False), encoding="utf-8")


def bend(points, time):
    x, y, z = np.asarray(points).T
    phase = math.tau * time / PERIOD
    h = y / HEIGHT
    return np.stack((
        x + h**2 * (0.56 * math.sin(phase) + 0.19 * z * math.cos(2 * phase)),
        y + h**2 * 0.045 * x * math.sin(2 * phase),
        z + h**2 * (0.34 * math.cos(phase) - 0.18 * x * math.sin(2 * phase)),
    ), axis=-1)


def grid_triangles(vertices):
    for row in range(len(vertices) - 1):
        for col in range(len(vertices[row]) - 1):
            a, b = vertices[row][col:col + 2]
            d, c = vertices[row + 1][col:col + 2]
            yield a, d, b
            yield b, d, c


def plant_mesh(detail):
    # Stem and tessellated opaque leaves, using deterministic golden-angle placement.
    stem = [[(0.11 * math.cos(theta), y, 0.11 * math.sin(theta))
             for theta in np.linspace(0, math.tau, 13)]
            for y in np.linspace(0, HEIGHT - 0.15, 33)]
    triangles = list(grid_triangles(stem))
    for index in range(28):
        theta = index * math.pi * (3 - math.sqrt(5))
        along = np.array([math.cos(theta), 0, math.sin(theta)])
        across = np.array([-math.sin(theta), 0, math.cos(theta)])
        base_height = 0.35 + index / 28 * 2.45
        length = 1.06 - 0.36 * index / 28
        vertices = []
        for u in np.linspace(0, 1, detail + 1):
            width = 0.015 + 0.23 * math.sin(math.pi * u)
            center = along * (0.07 + u * length)
            center[1] = base_height + 0.50 * u - 0.21 * u**2
            vertices.append([
                center + across * (v * width) + [0, -0.12 * v**2 * math.sin(math.pi * u), 0]
                for v in np.linspace(-1, 1, detail // 2 + 1)
            ])
        triangles.extend(grid_triangles(vertices))
    return np.asarray(triangles)


def tetrahedra(layers):
    # Freudenthal triangulation, with the same triangulation on shared box faces.
    controls = np.array([(x, y, z) for y in np.linspace(0, HEIGHT, layers + 1)
                         for x, z in itertools.product((-1.4, 1.4), repeat=2)])
    cells = []
    for layer in range(layers):
        for ordering in itertools.permutations((1, 2, 4)):
            corners = [0, ordering[0], ordering[0] + ordering[1], 7]
            cells.append([4 * layer + corner for corner in corners])
    return controls, np.array(cells)


def clip_polygon(poly, component):
    result = []
    for start, end in zip(poly[-1:] + poly[:-1], poly):
        d0 = start[component]
        d1 = end[component]
        inside0, inside1 = d0 >= -EPS, d1 >= -EPS
        if inside0 != inside1:
            result.append(start + (end - start) * (d0 / (d0 - d1)))
        if inside1:
            result.append(end)
    return result


def triangle_area(triangles):
    return np.linalg.norm(np.cross(triangles[:, 1] - triangles[:, 0],
                                   triangles[:, 2] - triangles[:, 0]), axis=-1) / 2


def partition_mesh(source, controls, cells):
    homogeneous = np.pad(source, ((0, 0), (0, 0), (0, 1)), constant_values=1)
    pieces = []
    source_coverage = np.zeros(len(source))
    for cell in cells:
        corners = controls[cell]
        basis = np.pad(corners, ((0, 0), (0, 1)), constant_values=1)
        coordinates = homogeneous @ np.linalg.inv(basis)
        outside = (coordinates < -EPS).all(axis=1).any(axis=1)
        inside = (coordinates >= -EPS).all(axis=(1, 2))
        face_triangles = [(i, tri) for i, tri in zip(np.flatnonzero(inside), coordinates[inside])]
        for i in np.flatnonzero(~(inside | outside)):
            polygon = list(coordinates[i])
            for plane in range(4):
                if not polygon:
                    break
                polygon = clip_polygon(polygon, plane)
            for index in range(1, len(polygon) - 1):
                face_triangles.append((i, [polygon[0], polygon[index], polygon[index + 1]]))
        if face_triangles:
            origins, barycentric = zip(*face_triangles)
            barycentric = np.asarray(barycentric)
            positions = barycentric @ corners
            areas = triangle_area(positions)
            keep = areas > EPS
            np.add.at(source_coverage, np.asarray(origins)[keep], areas[keep])
            if keep.any():
                pieces.append((cell, positions[keep], barycentric[keep]))
    if not np.allclose(source_coverage, triangle_area(source), atol=1e-8, rtol=1e-5):
        raise ValueError("Tetrahedral clipping lost or duplicated triangle area.")
    return pieces


def indexed_mesh(positions):
    # Weld intersections shared by adjacent triangles or partitions.
    rounded = np.rint(positions.reshape(-1, 3) * 1e8).astype(np.int64)
    _, first, indices = np.unique(rounded, axis=0, return_index=True, return_inverse=True)
    return positions.reshape(-1, 3)[first], first, indices.reshape(-1)


class Gltf:
    def __init__(self):
        self.data = {"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": []}],
                     "nodes": [], "meshes": [], "skins": [], "animations": [],
                     "bufferViews": [], "accessors": [], "materials": [{
                         "doubleSided": True, "pbrMetallicRoughness": {
                             "baseColorFactor": [0.13, 0.43, 0.06, 1], "metallicFactor": 0,
                             "roughnessFactor": 1.0,
                         },
                     }]}
        self.binary = bytearray()

    def add(self, name, value):
        index = len(self.data[name])
        self.data[name].append(value)
        return index

    def accessor(self, values, dtype, shape, bounds=False):
        values = np.asarray(values, dtype="<" + dtype)
        self.binary.extend(bytes(-len(self.binary) % 4))
        raw = values.tobytes()
        view = self.add("bufferViews", {"buffer": 0, "byteOffset": len(self.binary),
                                        "byteLength": len(raw)})
        self.binary.extend(raw)
        entry = {"bufferView": view, "componentType": COMPONENTS[dtype], "count": len(values),
                 "type": shape}
        if bounds:
            entry["min"] = np.atleast_1d(values.min(axis=0)).tolist()
            entry["max"] = np.atleast_1d(values.max(axis=0)).tolist()
        return self.add("accessors", entry)

    def mesh(self, positions, indices, extra_attributes=None):
        attrs = {"POSITION": self.accessor(positions, "f", "VEC3", bounds=True)}
        attrs.update(extra_attributes or {})
        primitive = {"attributes": attrs, "indices": self.accessor(indices, "I", "SCALAR"),
                     "material": 0}
        return self.add("meshes", {"primitives": [primitive]})

    def animate_controls(self, controls, times=TIMES, interpolation="LINEAR"):
        time_accessor = self.accessor(times, "f", "SCALAR", bounds=True)
        tracks = np.stack([bend(controls, time) for time in times], axis=1)
        samplers, channels = [], []
        for control, track in zip(controls, tracks):
            node = self.add("nodes", {"translation": control.tolist()})
            samplers.append({"input": time_accessor, "output": self.accessor(track, "f", "VEC3"),
                             "interpolation": interpolation})
            channels.append({"sampler": node, "target": {"node": node, "path": "translation"}})
        self.add("animations", {"samplers": samplers, "channels": channels})
        return list(range(len(controls)))

    def save(self, path):
        self.data["scenes"][0]["nodes"] = list(range(len(self.data["nodes"])))
        self.data["buffers"] = [{"uri": path.with_suffix(".bin").name, "byteLength": len(self.binary)}]
        path.with_suffix(".bin").write_bytes(self.binary)
        write_json(path, self.data)


def build_assets(output, controls, pieces, times=TIMES, interpolation="LINEAR"):
    cage, skin = Gltf(), Gltf()
    cage.animate_controls(controls, times, interpolation)
    joints = skin.animate_controls(controls, times, interpolation)
    for cell, positions, _ in pieces:
        vertices, _, indices = indexed_mesh(positions)
        cage.add("nodes", {"mesh": cage.mesh(vertices, indices),
                           "extras": {"tetrahedralControls": cell.tolist()}})

    # One indexed mesh and one GPU-deformed BLAS per distinct pose in the conventional control.
    vertices, first, indices = indexed_mesh(np.concatenate([part[1] for part in pieces]))
    weights = np.concatenate([part[2].reshape(-1, 4) for part in pieces])[first]
    weights = np.maximum(weights, 0)
    weights /= weights.sum(axis=-1, keepdims=True)
    influences = np.concatenate([
        np.tile(cell, (triangles.shape[0] * 3, 1)) for cell, triangles, _ in pieces
    ])[first]
    attributes = {"JOINTS_0": skin.accessor(influences, "H", "VEC4"),
                  "WEIGHTS_0": skin.accessor(weights, "f", "VEC4")}
    inverse_binds = np.repeat(np.eye(4)[None, :, :], len(controls), axis=0)
    inverse_binds[:, 3, :3] = -controls  # glTF stores matrices in column-major order.
    skin_id = skin.add("skins", {"joints": joints,
                                  "inverseBindMatrices": skin.accessor(inverse_binds, "f", "MAT4")})
    skin.add("nodes", {"mesh": skin.mesh(vertices, indices, attributes), "skin": skin_id})
    cage.save(output / "cage.gltf")
    skin.save(output / "skin.gltf")

    # Compare the affine field to the underlying smooth wind at vertices and triangle centroids.
    triangles = vertices[indices].reshape(-1, 3, 3)
    peak_error, squared_error, samples = 0.0, 0.0, 0
    for time in np.linspace(0, PERIOD, 129):
        time_index = time * (len(times) - 1) / PERIOD
        lo = min(int(time_index), len(times) - 2)
        alpha = time_index - lo if interpolation == "LINEAR" else 0
        control_pose = (1 - alpha) * bend(controls, times[lo]) + alpha * bend(controls, times[lo + 1])
        if time == PERIOD:
            control_pose = bend(controls, 0)
        pose = vertices + np.einsum("ni,nij->nj", weights, (control_pose - controls)[influences])
        centroid_poses = pose[indices].reshape(-1, 3, 3).mean(axis=1)
        errors = np.concatenate((pose - bend(vertices, time),
                                 centroid_poses - bend(triangles.mean(axis=1), time)))
        squared = np.einsum("ni,ni->n", errors, errors)
        peak_error = max(peak_error, float(squared.max()))
        squared_error += float(squared.sum())
        samples += len(squared)
    return {"tetrahedra": len(pieces), "triangles": len(indices) // 3,
            "indexed_skin_vertices": len(vertices), "smooth_wind_samples": samples,
            "smooth_wind_rms_m": math.sqrt(squared_error / samples),
            "smooth_wind_max_m": math.sqrt(peak_error)}


def write_scenes(output, count):
    columns = math.ceil(math.sqrt(count))
    for layout in ("near", "far", "mixed"):
        for motion in ("independent", "repeated"):
            nodes = []
            for i in range(count):
                row, col = divmod(i, columns)
                distance = 55.0 if layout == "far" or (layout == "mixed" and row >= 3) else 0.0
                phase = (PERIOD * (i % POSES) / POSES if motion == "repeated"
                         else PERIOD * ((i * 0.618033988749895) % 1))
                nodes.append({"externalAsset": 0, "translation": [
                    (col - (columns - 1) / 2) * 2.0, 0, -row * 2.0 - distance,
                ], "extras": {"animationOffset": phase}})
            for mode in ("skin", "cage"):
                write_json(output / f"{count}-{layout}-{motion}-{mode}.gltf", {
                    "asset": {"version": "2.1"},
                    "files": [{"mimeType": "model/gltf+json", "uri": f"{mode}.gltf"}],
                    "externalAssets": [{"file": 0}], "nodes": nodes,
                    "scene": 0, "scenes": [{"nodes": list(range(count))}],
                })


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--count", type=int, choices=(100, 1000), action="append", required=True)
    parser.add_argument("--layers", type=int, choices=range(2, 13), default=6)
    parser.add_argument("--detail", type=int, choices=(8, 12, 16, 24), default=16)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    source = plant_mesh(args.detail)
    controls, cells = tetrahedra(args.layers)
    pieces = partition_mesh(source, controls, cells)
    quality = build_assets(args.output, controls, pieces)
    write_json(args.output / "geometry.json", {
        **quality, "source_triangles": len(source), "layers": args.layers,
        "cage_controls": len(controls), "height_m": HEIGHT, "loop_period_s": PERIOD,
    })
    for count in args.count:
        write_scenes(args.output, count)


if __name__ == "__main__":
    main()
