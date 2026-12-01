"""Generate original, repeatable glTF district geometry and convert a licensed GLB character."""

import argparse
import json
import math
import struct
from pathlib import Path


def build_district(directory, grid, detail=0, additional_lights=0, reflections=False):
    blob = bytearray()
    document = {
        "asset": {"version": "2.0", "generator": "Cauldron RT district"},
        "scene": 0, "scenes": [{"nodes": []}], "nodes": [], "meshes": [],
        "accessors": [], "bufferViews": [], "materials": [], "animations": [],
        "extensionsUsed": ["KHR_lights_punctual"],
        "extensions": {"KHR_lights_punctual": {"lights": [
            {"type": "directional", "name": "Sun", "color": [1, 0.88, 0.72], "intensity": 2.8}
        ]}},
        "cameras": [{"type": "perspective", "perspective": {"yfov": 0.90, "znear": 0.15, "zfar": 550}}],
    }

    def accessor(values, kind, component, extrema=False):
        while len(blob) % 4:
            blob.append(0)
        stride = {"SCALAR": 1, "VEC3": 3, "VEC4": 4}[kind]
        code = {5123: "H", 5126: "f"}[component]
        data = struct.pack(f"<{len(values)}{code}", *values)
        view = len(document["bufferViews"])
        document["bufferViews"].append({"buffer": 0, "byteOffset": len(blob), "byteLength": len(data)})
        blob.extend(data)
        entry = {"bufferView": view, "componentType": component, "count": len(values) // stride, "type": kind}
        if extrema:
            entry["min"] = [min(values[i::stride]) for i in range(stride)]
            entry["max"] = [max(values[i::stride]) for i in range(stride)]
        document["accessors"].append(entry)
        return len(document["accessors"]) - 1

    faces = [
        ((0, 0, 1), ((-1,-1,1),(1,-1,1),(1,1,1),(-1,1,1))),
        ((0, 0,-1), ((1,-1,-1),(-1,-1,-1),(-1,1,-1),(1,1,-1))),
        ((1, 0, 0), ((1,-1,1),(1,-1,-1),(1,1,-1),(1,1,1))),
        ((-1,0, 0), ((-1,-1,-1),(-1,-1,1),(-1,1,1),(-1,1,-1))),
        ((0, 1, 0), ((-1,1,1),(1,1,1),(1,1,-1),(-1,1,-1))),
        ((0,-1, 0), ((-1,-1,-1),(1,-1,-1),(1,-1,1),(-1,-1,1))),
    ]
    positions = [0.5 * scalar for _, vertices in faces for vertex in vertices for scalar in vertex]
    normals = [scalar for normal, _ in faces for _ in range(4) for scalar in normal]
    indices = [4 * face + corner for face in range(6) for corner in [0,1,2,0,2,3]]
    attributes = {"POSITION": accessor(positions, "VEC3", 5126, True),
                  "NORMAL": accessor(normals, "VEC3", 5126)}
    index = accessor(indices, "SCALAR", 5123)

    palette = {
        "concrete": ([0.46, 0.44, 0.39], 0.72, 0.0),
        "facade": ([0.72, 0.48, 0.31], 0.58, 0.0),
        "window": ([0.09, 0.19, 0.24], 0.13, 0.85),
        "metal": ([0.33, 0.38, 0.41], 0.29, 0.75),
        "road": ([0.12, 0.13, 0.15], 0.59, 0.0),
        "plant": ([0.18, 0.33, 0.085], 0.87, 0.0),
        "bark": ([0.20, 0.12, 0.055], 0.9, 0.0),
        "paint": ([0.66, 0.12, 0.055], 0.22, 0.55),
        "markings": ([0.7, 0.69, 0.56], 0.78, 0.0),
    }
    if reflections:
        palette.update(road=([0.105, 0.125, 0.15], 0.21, 0.20),
                       puddle=([0.52, 0.62, 0.70], 0.06, 0.35),
                       chrome=([0.75, 0.79, 0.84], 0.10, 0.94),
                       neon=([0.60, 0.07, 0.20], 0.48, 0.0))
    meshes = {}
    for label, (color, roughness, metallic) in palette.items():
        material = len(document["materials"])
        document["materials"].append({"name": label, "pbrMetallicRoughness": {
            "baseColorFactor": [*color, 1], "roughnessFactor": roughness, "metallicFactor": metallic
        }})
        if label == "neon":
            document["materials"][-1]["emissiveFactor"] = [0.95, 0.06, 0.32]
        meshes[label] = len(document["meshes"])
        document["meshes"].append({"name": label, "primitives": [{
            "attributes": attributes, "indices": index, "material": material
        }]})

    def node(name, position, shape=None, scale=None, parent=None, **extra):
        entry = {"name": name, "translation": position, **extra}
        if shape:
            entry.update(mesh=meshes[shape], scale=scale)
        number = len(document["nodes"])
        document["nodes"].append(entry)
        siblings = (document["scenes"][0]["nodes"] if parent is None
                    else document["nodes"][parent].setdefault("children", []))
        siblings.append(number)
        return number

    animation = {"name": "District traffic and canopy", "samplers": [], "channels": []}
    document["animations"].append(animation)
    times = accessor([0, 2, 4, 6, 8], "SCALAR", 5126, True)

    def animate(target, path, values):
        kind = "VEC4" if path == "rotation" else "VEC3"
        sampler = len(animation["samplers"])
        animation["samplers"].append({"input": times, "output": accessor(values, kind, 5126), "interpolation": "LINEAR"})
        animation["channels"].append({"sampler": sampler, "target": {"node": target, "path": path}})

    span = 16 * grid
    node("District ground", [0, -0.5, 0], "road", [span + 32, 1, span + 32])
    if reflections:
        for lane in (-1, 0, 1):
            for step in range(8):
                node("Wet road patch", [8 + lane * 3, 0.008, 30 - step * 6], "puddle", [1.7, 0.008, 4])
        node("Chrome billboard reflector", [8, 3.2, 20], "chrome", [5, 4, 0.16])
        node("Off-camera neon billboard", [8, 8, 48], "neon", [5, 4, 0.25])
        for step in range(10):
            node("Facade luminous strip", [3 + (step % 2) * 10, 2.8, 25 - step * 7],
                 "neon", [0.14, 1.8, 1.1])
    for row in range(grid):
        z = (row - grid // 2) * 16
        for column in range(grid):
            x = (column - grid // 2) * 16
            tall = (row + column) % 3 != 0
            building = node(f"Block {row} {column}", [x, 0, z])
            node("Masonry", [0, 5, 0], "facade", [8, 10, 8], building)
            node("Foundation", [0, 0.25, 0], "concrete", [10, 0.5, 10], building)
            node("Cornice", [0, 10, 0], "concrete", [9, 0.5, 9], building)
            for floor in range(2 if tall else 1):
                y = 2 + floor * 4
                for side in (-1, 1):
                    for bay in (-2, 2):
                        node("Glazing", [bay, y, side * 4.125], "window", [2, 2, 0.25], building)
                        node("Lateral glazing", [side * 4.125, y, bay], "window", [0.25, 2, 2], building)
            if tall:
                node("Mechanical penthouse", [0, 11, 0], "metal", [4, 2, 4], building)
            for item in range(detail):
                offset = 0.75 * item
                node("Facade fin", [-3 + offset, 4.7, 4.35], "metal", [0.2, 8, 0.45], building)
                node("Street bollard", [5.4, 0.45, -5 + offset], "concrete", [0.2, 0.9, 0.2], building)
            if (row + column) % 2:
                tree = node(f"Tree {row} {column}", [x + 5.5, 0, z + 4.5])
                node("Trunk", [0, 1.5, 0], "bark", [0.5, 3, 0.5], tree)
                leaf = node("Canopy", [0, 3.5, 0], "plant", [3, 2.75, 3], tree)
                for branch in range(detail):
                    angle = branch * 2.39996323
                    node("Foliage cluster", [1.3 * math.cos(angle), 2.9 + branch * 0.21, 1.3 * math.sin(angle)],
                         "plant", [1.45, 1.2, 1.45], tree)
                if column % 2:
                    animate(leaf, "rotation", [
                        scalar for angle in [0, 0.13, 0, -0.13, 0]
                        for scalar in (math.sin(angle / 2), 0, 0, math.cos(angle / 2))
                    ])
        for lane in (-1, 1):
            car = node(f"Vehicle {row} {lane}", [lane * 8, 0, z])
            node("Body", [0, 0.6, 0], "paint", [2.4, 0.9, 4.2], car)
            node("Cabin", [0, 1.3, -0.25], "window", [2, 0.6, 2.4], car)
            node("Bumper", [0, 0.5, 2.18], "metal", [2.4, 0.3, 0.2], car)
            animate(car, "translation", [scalar for offset in (0, 2, 0, -2, 0)
                                         for scalar in (lane * 8, 0, z + offset)])
    for z in range(-span // 2, span // 2, 4):
        node("Road marking", [8, 0.012, z], "markings", [0.15, 0.024, 1.75])
    angle = -0.85
    node("Sun", [0, 15, 0], rotation=[math.sin(angle / 2), 0, 0, math.cos(angle / 2)],
         extensions={"KHR_lights_punctual": {"light": 0}})
    for light_index in range(1, additional_lights + 1):
        lights = document["extensions"]["KHR_lights_punctual"]["lights"]
        lights.append({"type": "directional", "name": f"Fill {light_index}",
                       "color": [0.71, 0.83, 1.0], "intensity": 0.75 / light_index})
        angle = -0.65 + 0.2 * light_index
        fill = node(f"Fill {light_index}", [12 * light_index, 9, 0],
                    rotation=[0, math.sin(angle / 2), 0, math.cos(angle / 2)],
                    extensions={"KHR_lights_punctual": {"light": len(lights) - 1}})
        animate(fill, "rotation", [scalar for offset in (0, 0.2, 0, -0.2, 0)
                                   for scalar in (0, math.sin((angle + offset) / 2), 0, math.cos((angle + offset) / 2))])
    pitch = -0.28
    node("DistrictCamera", [8, 8, 35], rotation=[math.sin(pitch / 2), 0, 0, math.cos(pitch / 2)], camera=0)
    document["buffers"] = [{"byteLength": len(blob), "uri": "district.bin"}]
    (directory / "district.bin").write_bytes(blob)
    (directory / "district.gltf").write_text(json.dumps(document, separators=(",", ":")), encoding="utf-8")


def unpack_character(source, directory):
    data = source.read_bytes()
    length, kind = struct.unpack_from("<I4s", data, 12)
    if data[:4] != b"glTF" or kind != b"JSON":
        raise ValueError(f"{source} is not a glTF 2.0 binary")
    document = json.loads(data[20:20 + length])
    offset = 20 + length
    binary_size, kind = struct.unpack_from("<I4s", data, offset)
    if kind != b"BIN\0" or len(document["buffers"]) != 1:
        raise ValueError("A single GLB binary buffer is required")
    blob = data[offset + 8:offset + 8 + binary_size]
    for index, image in enumerate(document.get("images", [])):
        if "bufferView" in image:
            view = document["bufferViews"][image.pop("bufferView")]
            start = view.get("byteOffset", 0)
            suffix = {"image/png": "png", "image/jpeg": "jpg"}[image.pop("mimeType")]
            image["uri"] = f"character-image-{index}.{suffix}"
            (directory / image["uri"]).write_bytes(blob[start:start + view["byteLength"]])
    document["buffers"][0]["uri"] = "character.bin"
    roots = document["scenes"][document.get("scene", 0)]["nodes"]
    roots_copy = list(roots)
    roots[:] = [len(document["nodes"])]
    document["nodes"].append({"name": "Pedestrian placement", "translation": [6.5, 0, 22], "children": roots_copy})
    (directory / "character.bin").write_bytes(blob)
    (directory / "character.gltf").write_text(json.dumps(document, separators=(",", ":")), encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--grid", type=int, default=14)
    parser.add_argument("--detail", type=int, choices=range(9), default=0)
    parser.add_argument("--additional-lights", type=int, choices=range(3), default=0)
    parser.add_argument("--reflection-stress", action="store_true")
    parser.add_argument("--character", type=Path)
    args = parser.parse_args()
    if not 4 <= args.grid <= 30:
        parser.error("--grid must be in [4, 30]")
    args.output.mkdir(parents=True, exist_ok=True)
    build_district(args.output, args.grid, args.detail, args.additional_lights, args.reflection_stress)
    if args.character:
        unpack_character(args.character, args.output)


if __name__ == "__main__":
    main()
