"""Decode the paired world-space GLB fixture independently of Lambda."""
import json
import math
import struct
import sys
from pathlib import Path

import bpy
from mathutils import Matrix, Quaternion, Vector


def export_blender(path):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    collection = bpy.context.scene.collection

    def obj(name, data, location, rotation, scale=(1, 1, 1), parent=None):
        result = bpy.data.objects.new(name, data)
        collection.objects.link(result)
        result.parent = parent
        result.location = location
        result.rotation_euler = rotation
        result.scale = scale
        return result

    base = obj("Basis parent", None, (3, -2, 1), (0.2, -0.4, 0.3), (-2, 1.5, 0.75))
    mesh = bpy.data.meshes.new("Asymmetric surface")
    mesh.from_pydata([(0, 0, 0), (2, 0.3, 0.5), (0.2, 1.4, 1.1)], [], [[0, 1, 2]])
    layer = mesh.uv_layers.new()
    for corner, uv in zip(layer.data, [(0.1, 0.2), (0.9, 0.15), (0.35, 0.8)]):
        corner.uv = uv
    obj("Basis surface", mesh, (0.6, 0.5, 0.4), (0.1, 0.2, -0.35), (1, 0.9, 1.2), base)
    camera = bpy.data.cameras.new("Basis camera data")
    camera.sensor_fit = "VERTICAL"
    camera.lens = camera.sensor_height / (2 * math.tan(0.25))
    obj("Basis camera", camera, (3, 4, 5), (0.15, -0.3, 0.4), parent=base)
    result = bpy.ops.export_scene.gltf(filepath=str(path), export_format="GLB",
                                      export_cameras=True, export_animations=False)
    assert result == {"FINISHED"}


def read_world(path):
    buf = path.read_bytes()
    magic, version, total = struct.unpack_from("<4sII", buf)
    assert (magic, version, total) == (b"glTF", 2, len(buf))
    size, kind = struct.unpack_from("<I4s", buf, 12)
    assert kind == b"JSON"
    doc = json.loads(buf[20 : 20 + size])
    binary_size, kind = struct.unpack_from("<I4s", buf, 20 + size)
    assert kind == b"BIN\0"
    binary = buf[28 + size : 28 + size + binary_size]
    nodes = doc["nodes"]
    parents = {child: i for i, node in enumerate(nodes) for child in node.get("children", [])}

    def read(index):
        a = doc["accessors"][index]
        view = doc["bufferViews"][a["bufferView"]]
        fmt = "<" + {"VEC3": "fff", "VEC2": "ff"}[a["type"]]
        assert a["componentType"] == 5126
        stride = view.get("byteStride", struct.calcsize(fmt))
        offset = view.get("byteOffset", 0) + a.get("byteOffset", 0)
        return [Vector(struct.unpack_from(fmt, binary, offset + i * stride)) for i in range(a["count"])]

    def matrix(index):
        node = nodes[index]
        if "matrix" in node:
            local = Matrix([node["matrix"][i : i + 4] for i in range(0, 16, 4)]).transposed()
        else:
            x, y, z, w = node.get("rotation", [0, 0, 0, 1])
            local = Matrix.LocRotScale(
                Vector(node.get("translation", [0, 0, 0])),
                Quaternion((w, x, y, z)),
                Vector(node.get("scale", [1, 1, 1])),
            )
        return local if index not in parents else matrix(parents[index]) @ local

    def nodename(name):
        return next(i for i, node in enumerate(nodes) if node.get("name") == name)

    surface = nodename("Basis surface")
    primitive, = doc["meshes"][nodes[surface]["mesh"]]["primitives"]
    draw = primitive["attributes"]
    world = matrix(surface)
    normal = world.to_3x3().inverted().transposed()
    vertices = zip(read(draw["TEXCOORD_0"]), read(draw["POSITION"]), read(draw["NORMAL"]), strict=True)
    rows = sorted(tuple(uv) + tuple(world @ p) + tuple((normal @ n).normalized()) for uv, p, n in vertices)
    eye = matrix(nodename("Basis camera"))
    return {
        "surface": rows,
        "camera_origin": tuple(eye.translation),
        "camera_forward": tuple((eye.to_3x3() @ Vector((0, 0, -1))).normalized()),
    }


def capture(destination):
    temporary = Path(destination).with_suffix(".world.glb")
    if temporary.exists():
        raise FileExistsError(temporary)
    try:
        export_blender(temporary.resolve())
        data = read_world(temporary)
        return {
            "surface": [[round(v, 8) for v in row] for row in data["surface"]],
            "camera_origin": [round(v, 8) for v in data["camera_origin"]],
            "camera_forward": [round(v, 8) for v in data["camera_forward"]],
        }
    finally:
        temporary.unlink(missing_ok=True)


def compare(reference, candidate):
    expected = json.loads(reference.read_text())["world_export"]
    actual = read_world(candidate)
    if len(expected["surface"]) != len(actual["surface"]):
        raise ValueError("wrong surface vertex count")
    checks = [
        ("UV", [row[:2] for row in expected["surface"]], [row[:2] for row in actual["surface"]], 1e-6),
        ("world positions", [row[2:5] for row in expected["surface"]], [row[2:5] for row in actual["surface"]], 2e-6),
        ("world normals", [row[5:] for row in expected["surface"]], [row[5:] for row in actual["surface"]], 1e-4),
        ("camera origin", [expected["camera_origin"]], [actual["camera_origin"]], 2e-6),
        ("camera forward", [expected["camera_forward"]], [actual["camera_forward"]], 1e-6),
    ]
    for name, target, output, tolerance in checks:
        error = max(abs(a - b) for x, y in zip(target, output, strict=True) for a, b in zip(x, y, strict=True))
        if not math.isfinite(error) or error > tolerance:
            raise ValueError(f"{name} differs by {error:.9g}, expected at most {tolerance:.9g}")
        print(f"{name} passed, maximum component error {error:.9g}")


if __name__ == "__main__":
    compare(*map(Path, sys.argv[sys.argv.index("--") + 1:]))
