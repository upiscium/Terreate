#!/usr/bin/env python3
"""Regenerates tests/draco_fixtures.hpp (the Draco test fixtures of #475).

Needs draco_encoder and draco_decoder (the devShell has them: `nix develop`). Run from the
repository root:

    nix develop --command python3 tests/tools/make_draco_fixtures.py

It writes small OBJ meshes, compresses them with draco_encoder, reads the point and face
counts back with draco_decoder, builds one GLB that uses KHR_draco_mesh_compression, and
writes everything as byte arrays. Only the generated header is committed; nothing here is a
runtime or build dependency. The output is deterministic for a given draco_encoder version
(recorded in the header comment).
"""
import json
import os
import re
import struct
import subprocess
import sys
import tempfile

TRIANGLE = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n"
QUAD = (
    "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\n"
    "vn 0 0 1\n"
    "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n"
    "f 1/1/1 2/2/1 3/3/1\nf 1/1/1 3/3/1 4/4/1\n"
)
# A cube with one normal per face and a texture coordinate per corner: 24 distinct points.
CUBE_V = [(-1, -1, -1), (1, -1, -1), (1, 1, -1), (-1, 1, -1),
          (-1, -1, 1), (1, -1, 1), (1, 1, 1), (-1, 1, 1)]
CUBE_N = [(0, 0, -1), (0, 0, 1), (0, -1, 0), (0, 1, 0), (-1, 0, 0), (1, 0, 0)]
CUBE_F = [([1, 4, 3, 2], 1), ([5, 6, 7, 8], 2), ([1, 2, 6, 5], 3),
          ([4, 8, 7, 3], 4), ([1, 5, 8, 4], 5), ([2, 3, 7, 6], 6)]


def cube_obj():
    lines = ["v %d %d %d" % v for v in CUBE_V]
    lines += ["vn %d %d %d" % n for n in CUBE_N]
    lines += ["vt 0 0", "vt 1 0", "vt 1 1", "vt 0 1"]
    for corners, normal in CUBE_F:
        c = ["%d/%d/%d" % (corners[i], i + 1, normal) for i in range(4)]
        lines.append("f %s %s %s" % (c[0], c[1], c[2]))
        lines.append("f %s %s %s" % (c[0], c[2], c[3]))
    return "\n".join(lines) + "\n"


# name, obj text, draco_encoder options
VARIANTS = [
    ("triangle_sequential", TRIANGLE, ["-cl", "0", "-qp", "0"]),
    ("quad_float", QUAD, ["-cl", "7", "-qp", "0", "-qt", "0", "-qn", "0"]),
    ("quad_quantized", QUAD, ["-cl", "7"]),
    ("cube_quantized", cube_obj(), ["-cl", "7", "-qp", "14", "-qt", "12", "-qn", "10"]),
]


def run(args):
    return subprocess.run(args, check=True, capture_output=True, text=True)


def counts(decoder, drc, work):
    ply = os.path.join(work, "decoded.ply")
    run([decoder, "-i", drc, "-o", ply])
    header = open(ply, "rb").read(2048).decode("latin-1")
    vertices = int(re.search(r"element vertex (\d+)", header).group(1))
    faces = int(re.search(r"element face (\d+)", header).group(1))
    return vertices, faces


def pad4(data, fill=b"\0"):
    return data + fill * (-len(data) % 4)


def make_glb(drc, points, faces):
    def accessor(count, kind, **extra):
        return dict(componentType=5126, count=count, type=kind, **extra)

    gltf = {
        "asset": {"version": "2.0", "generator": "make_draco_fixtures.py"},
        "extensionsUsed": ["KHR_draco_mesh_compression"],
        "extensionsRequired": ["KHR_draco_mesh_compression"],
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"mesh": 0}],
        "meshes": [{"primitives": [{
            "attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2},
            "indices": 3,
            "mode": 4,
            "extensions": {"KHR_draco_mesh_compression": {
                "bufferView": 0,
                "attributes": {"POSITION": 0, "TEXCOORD_0": 1, "NORMAL": 2}}},
        }]}],
        "accessors": [
            accessor(points, "VEC3", min=[0, 0, 0], max=[1, 1, 0]),
            accessor(points, "VEC3"),
            accessor(points, "VEC2"),
            {"componentType": 5123, "count": faces * 3, "type": "SCALAR"},
        ],
        "bufferViews": [{"buffer": 0, "byteLength": len(drc)}],
        "buffers": [{"byteLength": len(pad4(drc))}],
    }
    json_chunk = pad4(json.dumps(gltf, separators=(",", ":")).encode(), b" ")
    bin_chunk = pad4(drc)
    total = 12 + 8 + len(json_chunk) + 8 + len(bin_chunk)
    return (struct.pack("<III", 0x46546C67, 2, total) +
            struct.pack("<II", len(json_chunk), 0x4E4F534A) + json_chunk +
            struct.pack("<II", len(bin_chunk), 0x004E4942) + bin_chunk)


def array(name, data):
    rows = []
    for i in range(0, len(data), 16):
        rows.append("    " + ", ".join("0x%02x" % b for b in data[i:i + 16]) + ",")
    return "inline constexpr std::array<std::uint8_t, %d> %s = {\n%s\n};\n" % (
        len(data), name, "\n".join(rows))


def main():
    encoder, decoder = "draco_encoder", "draco_decoder"
    # The devShell sets DRACO_DIR to <store path>-draco-<version>/share/cmake/draco.
    match = re.search(r"draco-([0-9.]+)", os.environ.get("DRACO_DIR", ""))
    version = "draco " + (match.group(1) if match else "(unknown version)")
    out = []
    infos = []
    with tempfile.TemporaryDirectory() as work:
        for name, obj, options in VARIANTS:
            obj_path = os.path.join(work, name + ".obj")
            drc_path = os.path.join(work, name + ".drc")
            open(obj_path, "w").write(obj)
            run([encoder, "-i", obj_path, "-o", drc_path] + options)
            data = open(drc_path, "rb").read()
            points, faces = counts(decoder, drc_path, work)
            infos.append("// %s: %d bytes, %d points, %d triangles; draco_encoder %s" % (
                name, len(data), points, faces, " ".join(options)))
            out.append(array(name, data))
            if name == "quad_float":
                out.append(array("glb_quad_float", make_glb(data, points, faces)))
    header = [
        "// Generated by tests/tools/make_draco_fixtures.py - do not edit.",
        "//",
        "// Real Draco-compressed meshes made with draco_encoder from tiny OBJ files, and one GLB",
        "// that uses KHR_draco_mesh_compression. Regenerate with:",
        "//   nix develop --command python3 tests/tools/make_draco_fixtures.py",
        "// Encoder: " + version,
        "//",
    ] + infos
    text = "#ifndef TERREATE_TESTS_DRACO_FIXTURES_HPP\n#define TERREATE_TESTS_DRACO_FIXTURES_HPP\n\n"
    text += "\n".join(header) + "\n\n#include <array>\n#include <cstdint>\n\nnamespace draco_fixtures {\n\n"
    text += "\n".join(out)
    text += "\n} // namespace draco_fixtures\n\n#endif // TERREATE_TESTS_DRACO_FIXTURES_HPP\n"
    target = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "draco_fixtures.hpp")
    open(target, "w").write(text)
    # The repository formats every C++ file with clang-format; do it here so a regenerated
    # header does not differ from the committed one by formatting alone.
    try:
        subprocess.run(["clang-format", "-i", target], check=True)
    except (OSError, subprocess.CalledProcessError):
        print("clang-format not found: format", target, "before committing", file=sys.stderr)
    print("wrote", os.path.normpath(target), file=sys.stderr)


if __name__ == "__main__":
    main()
