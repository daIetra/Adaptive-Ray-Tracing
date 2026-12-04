"""Compare affine cage and uncut mesh deformation on identical rest-surface samples."""

import argparse
import json

import numpy as np

from generate_scene import PERIOD, TIMES, bend, plant_mesh, tetrahedra
from scale_scene import LOD


SURFACE_WEIGHTS = np.array([
    [1, 0, 0], [0, 1, 0], [0, 0, 1],
    [0.5, 0.5, 0], [0, 0.5, 0.5], [0.5, 0, 0.5],
    [1 / 3, 1 / 3, 1 / 3],
])


def weights_for(positions, controls, cells):
    homogeneous = np.pad(positions, ((0, 0), (0, 1)), constant_values=1)
    weights = np.zeros((len(positions), 4))
    influences = np.zeros((len(positions), 4), dtype=int)
    assigned = np.zeros(len(positions), dtype=bool)
    for cell in cells:
        basis = np.pad(controls[cell], ((0, 0), (0, 1)), constant_values=1)
        coordinates = homogeneous @ np.linalg.inv(basis)
        inside = (coordinates >= -1e-8).all(axis=1) & ~assigned
        influences[inside] = cell
        weights[inside] = coordinates[inside].clip(min=0)
        assigned |= inside
    if not assigned.all():
        raise ValueError(f"{np.count_nonzero(~assigned)} sample points lie outside the cage")
    weights /= weights.sum(axis=-1, keepdims=True)
    return influences, weights


def world_positions(controls, influences, weights):
    return np.einsum("ni,nij->nj", weights, controls[influences])


def check(detail, layers):
    rest_triangles = plant_mesh(detail)
    positions = np.einsum("si,nij->nsj", SURFACE_WEIGHTS, rest_triangles).reshape(-1, 3)
    controls, cells = tetrahedra(layers)
    sample_influences, sample_weights = weights_for(positions, controls, cells)
    tri_influences, tri_weights = weights_for(rest_triangles.reshape(-1, 3), controls, cells)
    sum_squared = 0.0
    max_squared = 0.0
    poses = np.linspace(0, PERIOD, 129)
    for time in poses:
        frame = time * (len(TIMES) - 1) / PERIOD
        lo = min(int(frame), len(TIMES) - 2)
        alpha = frame - lo
        pose = (1 - alpha) * bend(controls, TIMES[lo]) + alpha * bend(controls, TIMES[lo + 1])
        exact = world_positions(pose, sample_influences, sample_weights)
        vertices = world_positions(pose, tri_influences, tri_weights).reshape(-1, 3, 3)
        uncut = np.einsum("si,nij->nsj", SURFACE_WEIGHTS, vertices).reshape(-1, 3)
        error = exact - uncut
        squared = np.einsum("ni,ni->n", error, error)
        sum_squared += np.sum(squared)
        max_squared = max(max_squared, np.max(squared))
    samples = len(positions) * len(poses)
    return {"samples": samples, "rms_mm": 1e3 * np.sqrt(sum_squared / samples),
            "max_mm": 1e3 * np.sqrt(max_squared)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True)
    args = parser.parse_args()
    result = {name: check(detail, layers) for name, _, detail, layers in LOD}
    with open(args.output, "w", encoding="utf-8") as file:
        json.dump(result, file, indent=2)
        file.write("\n")


if __name__ == "__main__":
    main()
