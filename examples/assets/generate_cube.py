#!/usr/bin/env python3
"""Regenerates gltf_cube.glb, the bundled model for the gltf_model example.

The asset is a minimal, spec-compliant glTF 2.0 binary (GLB) cube:

  * 24 vertices (4 per face), 36 indices (unsigned short),
  * per-face COLOR_0 and TEXCOORD_0 (the example blends them with the
    procedural pattern texture via shaders/triangle.slang),
  * one mesh, one node (identity transform), one scene,
  * no textures, materials, or animations.

Run from this directory to rewrite gltf_cube.glb:

    python3 generate_cube.py
"""

import json
import os
import struct

HALF = 0.5

# (outward normal, tangent U, tangent V, linear RGB) with U x V == N, so the
# quad below winds counter-clockwise when viewed from outside the cube.
FACES = [
    ((0.0, 0.0, 1.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (1.0, 0.2, 0.2)),  # +Z
    ((0.0, 0.0, -1.0), (1.0, 0.0, 0.0), (0.0, -1.0, 0.0), (0.2, 1.0, 0.2)),  # -Z
    ((1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0), (0.2, 0.2, 1.0)),  # +X
    ((-1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, -1.0), (1.0, 1.0, 0.2)),  # -X
    ((0.0, 1.0, 0.0), (0.0, 0.0, 1.0), (1.0, 0.0, 0.0), (1.0, 0.2, 1.0)),  # +Y
    ((0.0, -1.0, 0.0), (0.0, 0.0, 1.0), (-1.0, 0.0, 0.0), (0.2, 1.0, 1.0)),  # -Y
]

UVS = [(0.0, 0.0), (1.0, 0.0), (1.0, 1.0), (0.0, 1.0)]


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1],
            a[2] * b[0] - a[0] * b[2],
            a[0] * b[1] - a[1] * b[0])


def dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def build_geometry():
    positions = []
    colors = []
    uvs = []
    indices = []

    for normal, u, v, color in FACES:
        assert abs(dot(cross(u, v), normal) - 1.0) < 1e-9, "face frame is not right-handed"

        center = tuple(n * HALF for n in normal)
        quad = []
        for su, sv in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
            quad.append(tuple(center[i] + su * HALF * u[i] + sv * HALF * v[i]
                              for i in range(3)))

        # Winding check: the first triangle must face outward.
        e1 = tuple(quad[1][i] - quad[0][i] for i in range(3))
        e2 = tuple(quad[2][i] - quad[0][i] for i in range(3))
        assert dot(cross(e1, e2), normal) > 0.0, "face winding is backwards"

        base = len(positions)
        for i in range(4):
            positions.append(quad[i])
            colors.append(color)
            uvs.append(UVS[i])
        indices.extend([base + 0, base + 1, base + 2, base + 0, base + 2, base + 3])

    assert len(positions) == 24 and len(colors) == 24 and len(uvs) == 24
    assert len(indices) == 36 and max(indices) == 23
    return positions, colors, uvs, indices


def pack_buffer(positions, colors, uvs, indices):
    """Lay the binary out with glTF alignment rules (component-aligned views)."""

    def align(offset, alignment):
        return (offset + alignment - 1) // alignment * alignment

    index_blob = b"".join(struct.pack("<H", i) for i in indices)
    position_blob = b"".join(struct.pack("<3f", *p) for p in positions)
    color_blob = b"".join(struct.pack("<3f", *c) for c in colors)
    uv_blob = b"".join(struct.pack("<2f", *t) for t in uvs)

    blob = b""
    offset = 0
    views = []
    for name, data, target in (("indices", index_blob, 34963),       # ELEMENT_ARRAY_BUFFER
                               ("positions", position_blob, 34962),  # ARRAY_BUFFER
                               ("colors", color_blob, 34962),
                               ("uvs", uv_blob, 34962)):
        alignment = 4 if target == 34962 else 2
        offset = align(offset, alignment)
        blob += b"\0" * (offset - len(blob))
        views.append({"buffer": 0, "byteOffset": offset, "byteLength": len(data), "target": target})
        blob += data
        offset += len(data)

    assert len(blob) == offset
    return blob, views


def min_max(values, components):
    mins = [min(v[i] for v in values) for i in range(components)]
    maxs = [max(v[i] for v in values) for i in range(components)]
    return mins, maxs


def build_glb(positions, colors, uvs, indices):
    blob, views = pack_buffer(positions, colors, uvs, indices)

    def accessor(view, component_type, type_name, count, values):
        mins, maxs = min_max(values, {"SCALAR": 1, "VEC2": 2, "VEC3": 3}[type_name])
        return {"bufferView": view, "componentType": component_type, "count": count,
                "type": type_name, "min": mins, "max": maxs}

    document = {
        "asset": {"version": "2.0", "generator": "arhi examples/assets/generate_cube.py"},
        "scene": 0,
        "scenes": [{"name": "Cube scene", "nodes": [0]}],
        "nodes": [{"name": "Cube", "mesh": 0}],
        "meshes": [{
            "name": "Cube",
            "primitives": [{
                "attributes": {"POSITION": 0, "COLOR_0": 1, "TEXCOORD_0": 2},
                "indices": 3,
            }],
        }],
        "buffers": [{"byteLength": len(blob)}],
        "bufferViews": views,
        # Accessor order must match the primitive's attribute/indices refs:
        # POSITION=0, COLOR_0=1, TEXCOORD_0=2, indices=3.
        "accessors": [
            accessor(1, 5126, "VEC3", len(positions), positions),
            accessor(2, 5126, "VEC3", len(colors), colors),
            accessor(3, 5126, "VEC2", len(uvs), uvs),
            accessor(0, 5123, "SCALAR", len(indices), [[i] for i in indices]),
        ],
    }

    json_bytes = json.dumps(document, separators=(",", ":")).encode("utf-8")
    json_bytes += b" " * ((4 - len(json_bytes) % 4) % 4)  # JSON chunks pad with spaces
    bin_bytes = blob + b"\0" * ((4 - len(blob) % 4) % 4)  # BIN chunks pad with zeros

    total = 12 + 8 + len(json_bytes) + 8 + len(bin_bytes)
    out = bytearray()
    out += struct.pack("<4sII", b"glTF", 2, total)
    out += struct.pack("<II", len(json_bytes), 0x4E4F534A)  # "JSON"
    out += json_bytes
    out += struct.pack("<II", len(bin_bytes), 0x004E4942)  # "BIN\0"
    out += bin_bytes
    assert len(out) == total
    return bytes(out)


def main():
    positions, colors, uvs, indices = build_geometry()
    data = build_glb(positions, colors, uvs, indices)

    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "gltf_cube.glb")
    with open(path, "wb") as handle:
        handle.write(data)

    # Re-read and sanity-check the written file.
    with open(path, "rb") as handle:
        written = handle.read()
    magic, version, length = struct.unpack("<4sII", written[:12])
    assert magic == b"glTF" and version == 2 and length == len(written)
    json_len, json_type = struct.unpack("<II", written[12:20])
    assert json_type == 0x4E4F534A and 12 + 8 + json_len + 8 <= length
    parsed = json.loads(written[20:20 + json_len].decode("utf-8"))

    # Cross-check the document's internal references: the primitive's
    # attribute/indices accessor indices must point at accessors with the
    # matching layout, and every index must be in range.
    accessors = parsed["accessors"]
    prim = parsed["meshes"][0]["primitives"][0]
    position_accessor = accessors[prim["attributes"]["POSITION"]]
    assert position_accessor["type"] == "VEC3" and position_accessor["componentType"] == 5126
    vertex_count = position_accessor["count"]
    assert vertex_count == len(positions)
    for name in ("COLOR_0", "TEXCOORD_0"):
        ref = accessors[prim["attributes"][name]]
        assert ref["count"] == vertex_count, f"{name} count != POSITION count"
    assert accessors[prim["attributes"]["COLOR_0"]]["type"] == "VEC3"
    assert accessors[prim["attributes"]["TEXCOORD_0"]]["type"] == "VEC2"
    index_accessor = accessors[prim["indices"]]
    assert index_accessor["type"] == "SCALAR" and index_accessor["componentType"] == 5123
    assert index_accessor["count"] == len(indices)
    assert max(indices) < vertex_count

    print(f"wrote {path}: {len(written)} bytes, "
          f"{len(positions)} vertices, {len(indices)} indices")


if __name__ == "__main__":
    main()
