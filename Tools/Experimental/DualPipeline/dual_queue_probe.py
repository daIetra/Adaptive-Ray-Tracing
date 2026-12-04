"""CPU correctness gate for compacted KHR/AMDX ray queues. Requires NumPy."""

import argparse
import json
import math
from pathlib import Path

import numpy as np


def ray_box(origin, directions, low, high, t_min, t_max):
    """Conservative closed interval, including endpoints, parallel rays and ±0."""
    enter = np.broadcast_to(t_min, directions.shape[:-1]).copy()
    leave = np.broadcast_to(t_max, directions.shape[:-1]).copy()
    for axis in range(3):
        direction = directions[..., axis]
        parallel = direction == 0
        negative = direction < 0
        denominator = np.where(parallel, 1, direction)
        near = np.where(negative, high[axis], low[axis]) - origin[..., axis]
        far = np.where(negative, low[axis], high[axis]) - origin[..., axis]
        near = np.nextafter(near, np.where(negative, np.inf, -np.inf))
        far = np.nextafter(far, np.where(negative, -np.inf, np.inf))
        near = np.nextafter(near / denominator, -np.inf)
        far = np.nextafter(far / denominator, np.inf)
        inside = (origin[..., axis] >= low[axis]) & (origin[..., axis] <= high[axis])
        enter = np.maximum(enter, np.where(parallel, np.where(inside, -np.inf, np.inf), near))
        leave = np.minimum(leave, np.where(parallel, np.where(inside, np.inf, -np.inf), far))
    return enter <= leave


def candidates(origins, directions, bounds, t_min, t_max):
    routes = np.zeros(len(directions), dtype=bool)
    for low, high in bounds:
        routes |= ray_box(origins, directions, low, high, t_min, t_max)
    return routes


def indirect_groups(ray_count, max_groups=(65535, 65535)):
    groups = (ray_count + 63) // 64
    rows = max(1, (groups + max_groups[0] - 1) // max_groups[0])
    if rows > max_groups[1]:
        raise ValueError("Queue needs multiple indirect dispatches on this device.")
    columns = (groups + rows - 1) // rows
    return columns, rows, 1


def compact(mask):
    # Each domain gets a ray at most once even when several of its boxes overlap.
    # uint32 IDs index the original ray grid. An indirect compute pass uses group
    # counts (not ray counts), with a bounds guard on the final group.
    ids = np.flatnonzero(mask).astype(np.uint32)
    return ids, indirect_groups(len(ids))


def closer(left, right):
    return left if left is not None and (right is None or left <= right) else right


def triangle_hit(origin, direction, triangle, t_min, t_max):
    """Independent Möller–Trumbore oracle used only to test routing."""
    a, b, c = triangle
    edge1, edge2 = b - a, c - a
    p = np.cross(direction, edge2)
    det = float(np.dot(edge1, p))
    if abs(det) < 1e-12:
        return None
    offset = origin - a
    u = float(np.dot(offset, p)) / det
    q = np.cross(offset, edge1)
    v = float(np.dot(direction, q)) / det
    t = float(np.dot(edge2, q)) / det
    return t if 0 <= u and 0 <= v and u + v <= 1 and t_min <= t <= t_max else None


def verify_routing():
    rng = np.random.default_rng(7639)
    triangles = []
    for depth in (1, 3, 5, 7):
        for offset in (-1, 0, 1):
            triangles.append(np.array([[-1 + offset, -1, depth], [1 + offset, -1, depth],
                                       [offset, 1, depth]], dtype=np.float64))
    # A coincident triangle in the other domain tests nearest-hit ties.
    triangles.append(triangles[0].copy())
    owners = np.arange(len(triangles)) % 2
    owners[-1] = 1
    directions = np.column_stack((rng.uniform(-1, 1, (4_096, 2)), rng.choice([-1., 1.], 4_096)))
    directions = np.vstack((directions, [[-0., +0., 1.], [1., 0., 0.],
                                         [-1., -0., 0.], [0., 0., -1.]]))
    origins = rng.normal(0, 1, directions.shape)
    origins[-4:] = [[-1, 0, 0], [0, 0, 1], [1, 0, 3], [0, 0, 7]]
    t_min = np.zeros(len(directions))
    t_max = np.full(len(directions), 8.)
    bounds = [[(t.min(axis=0), t.max(axis=0)) for i, t in enumerate(triangles) if owners[i] == domain]
              for domain in (0, 1)]
    first_visits, first_dispatch = compact(candidates(origins, directions, bounds[0], t_min, t_max))
    unrestricted, _ = compact(candidates(origins, directions, bounds[1], t_min, t_max))

    def trace(i, domain, limit):
        result = None
        for j, t in enumerate(triangles):
            if domain is None or owners[j] == domain:
                hit = triangle_hit(origins[i], directions[i], t, t_min[i], limit)
                if hit is not None:
                    result = closer(result, (hit, j))
        return result

    hits = [None] * len(directions)
    for i in first_visits:
        hits[i] = trace(i, 0, t_max[i])
    shadow_hits = np.array([hit is not None for hit in hits])
    shadow_visits, _ = compact(candidates(origins, directions, bounds[1], t_min, t_max) & ~shadow_hits)
    for i in shadow_visits:
        shadow_hits[i] = trace(i, 1, t_max[i]) is not None
    limit = np.array([hit[0] if hit is not None else t_max[i] for i, hit in enumerate(hits)])
    second_visits, second_dispatch = compact(candidates(origins, directions, bounds[1], t_min, limit))
    for i in second_visits:
        hits[i] = closer(hits[i], trace(i, 1, limit[i]))
    full_trace = [trace(i, None, t_max[i]) for i in range(len(directions))]
    assert hits == full_trace
    assert np.array_equal(shadow_hits, [hit is not None for hit in full_trace])
    assert len(second_visits) < len(unrestricted)
    assert len(np.unique(first_visits)) == len(first_visits)
    assert len(np.unique(second_visits)) == len(second_visits)
    assert compact(np.zeros(0, dtype=bool))[1] == (0, 1, 1)
    assert first_dispatch[0] * 64 - len(first_visits) in range(64)
    assert second_dispatch[0] * 64 - len(second_visits) in range(64)
    assert indirect_groups(3840 * 2160) == (64800, 2, 1)
    return {
        "rays": len(directions),
        "hits": sum(hit is not None for hit in hits),
        "nearest_hit_mismatches": 0,
        "opaque_shadow_mismatches": 0,
        "first_queue": len(first_visits),
        "second_queue_without_known_hit": len(unrestricted),
        "second_queue_with_known_hit": len(second_visits),
        "opaque_shadow_second_queue": len(shadow_visits),
        "first_indirect_groups": first_dispatch,
        "second_indirect_groups": second_dispatch,
    }


def scene_envelopes(archived_scene):
    """Recreate the archived near fixture placements without redistributing the asset."""
    coordinates = np.round(np.linspace(-310., 310., 64), 6)
    x, z = np.meshgrid(coordinates, coordinates)
    placements = np.column_stack((x.ravel(), np.zeros(x.size), z.ravel()))
    if archived_scene:
        document = json.loads(archived_scene.read_text(encoding="utf-8"))
        nodes = document["nodes"]
        if (len(document["externalAssets"]) != 1
                or not document["files"][0]["uri"].endswith("/objects/newtons_cradle.gltf")
                or any({"children", "matrix", "scale"} & n.keys() or n.get("externalAsset") != 0 for n in nodes)):
            raise ValueError("The bound is valid only for the archived unscaled Newton cradle placements.")
        stored_placements = np.array([n["translation"] for n in nodes], dtype=np.float64)
        if not np.array_equal(placements, stored_placements):
            raise ValueError("The archived scene does not match the analytical grid.")
    # Archived verified maximum Euclidean displacement 26.36564. Enlarge to
    # 26.37 to cover rounding of the archived certificate and CPU math.
    radius = 26.37
    khr = placements[placements[:, 0] < 0]
    amdx = placements[placements[:, 0] >= 0]
    return [(partition.min(axis=0) - radius, partition.max(axis=0) + radius) for partition in (khr, amdx)]


def replay_near(scene, dimensions):
    width, height = dimensions
    position = np.array([22., 9., 27.])
    target = np.array([10., 4., 10.])
    forward = (target - position) / np.linalg.norm(target - position)
    right = np.cross([0., 1., 0.], forward)
    right /= np.linalg.norm(right)
    up = np.cross(forward, right)
    half_height = math.tan(math.pi / 8)
    xs = ((np.arange(width) + 0.5) * 2 / width - 1) * width / height * half_height
    ys = (1 - (np.arange(height) + 0.5) * 2 / height) * half_height
    bounds = scene_envelopes(scene)
    counts = np.zeros(3, dtype=np.int64)
    for y in range(0, height, 32):
        rays = forward + xs[None, :, None] * right + ys[y:y + 32, None, None] * up
        rays /= np.linalg.norm(rays, axis=-1)[..., None]
        khr = ray_box(position, rays, *bounds[0], 0., 1e30)
        amdx = ray_box(position, rays, *bounds[1], 0., 1e30)
        counts += [np.count_nonzero(khr), np.count_nonzero(amdx), np.count_nonzero(khr & amdx)]
    return {
        "dimensions": [width, height],
        "total_rays": width * height,
        "khr_candidate_rays": int(counts[0]),
        "amdx_candidate_rays": int(counts[1]),
        "both_candidates": int(counts[2]),
        "khr_indirect_groups": indirect_groups(int(counts[0])),
        "amdx_indirect_groups": indirect_groups(int(counts[1])),
        "logical_queue_id_read_write_bytes": 8 * int(counts[0] + counts[1]),
        "origin_inside_amdx_envelope": bool(np.all((position >= bounds[1][0]) & (position <= bounds[1][1]))),
        "khr_bounds": np.stack(bounds[0]).tolist(),
        "amdx_bounds": np.stack(bounds[1]).tolist(),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archived-near-scene", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    report = {"synthetic": verify_routing(),
              "archived_near_aabb_replay": replay_near(args.archived_near_scene, (3840, 2160))}
    serialized = json.dumps(report, indent=2)
    if args.output:
        args.output.write_text(serialized + "\n", encoding="utf-8")
    print(serialized)


if __name__ == "__main__":
    main()
