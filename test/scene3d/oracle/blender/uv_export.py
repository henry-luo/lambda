"""Read the UV GLB accessors independently of Lambda and capture Blender observations."""
import json
import struct
import sys
from pathlib import Path


def export_blender(path):
    import bpy

    bpy.ops.wm.read_factory_settings(use_empty=True)
    material = bpy.data.materials.new("UV material")
    material.use_nodes = True
    tree = material.node_tree
    surface = tree.nodes.get("Principled BSDF")
    surface.inputs["Emission Strength"].default_value = 0.25
    image = bpy.data.images.new("Shared image", 1, 1)
    image.pack()
    for role, name in [("Base Color", None), ("Emission Color", "Layout")]:
        texture = tree.nodes.new("ShaderNodeTexImage")
        texture.image = image
        tree.links.new(texture.outputs["Color"], surface.inputs[role])
        if name is not None:
            uv = tree.nodes.new("ShaderNodeUVMap")
            uv.uv_map = name
            tree.links.new(uv.outputs[0], texture.inputs["Vector"])

    values = {"Layout": [(0.11, 0.12), (0.21, 0.22), (0.31, 0.32)],
              "Detail": [(0.51, 0.52), (0.61, 0.62), (0.71, 0.72)]}
    for name, order in [("Primary", ["Layout", "Detail"]), ("Reversed", ["Detail", "Layout"])]:
        mesh = bpy.data.meshes.new(name)
        mesh.from_pydata([(0, 0, 0), (2, 0, 0), (0, 1, 0)], [], [(0, 1, 2)])
        for key in order:
            layer = mesh.uv_layers.new(name=key)
            for datum, coords in zip(layer.uv, values[key], strict=True):
                datum.vector = coords
        mesh.uv_layers["Detail"].active_render = True
        mesh.materials.append(material)
        obj = bpy.data.objects.new(name, mesh)
        bpy.context.collection.objects.link(obj)
    assert bpy.ops.export_scene.gltf(filepath=str(path), export_format="GLB",
                                    export_animations=False) == {"FINISHED"}


def read_uv_glb(path):
    buf = path.read_bytes()
    assert struct.unpack_from("<4sII", buf) == (b"glTF", 2, len(buf))
    size, kind = struct.unpack_from("<I4s", buf, 12)
    assert kind == b"JSON"
    doc = json.loads(buf[20:20 + size])
    binary_size, kind = struct.unpack_from("<I4s", buf, 20 + size)
    assert kind == b"BIN\0"
    binary = buf[28 + size:28 + size + binary_size]

    def read(index, lanes):
        attr = doc["accessors"][index]
        assert attr["componentType"] == 5126 and attr["type"] == f"VEC{lanes}"
        view = doc["bufferViews"][attr["bufferView"]]
        width = 4 * lanes
        stride = view.get("byteStride", width)
        offset = view.get("byteOffset", 0) + attr.get("byteOffset", 0)
        return [struct.unpack_from("<" + "f" * lanes, binary, offset + i * stride)
                for i in range(attr["count"])]

    result = {}
    for node in doc["nodes"]:
        name = node.get("name")
        if name not in ("Primary", "Reversed"):
            continue
        primitive, = doc["meshes"][node["mesh"]]["primitives"]
        attrs = primitive["attributes"]
        assert "TEXCOORD_2" not in attrs
        mat = doc["materials"][primitive["material"]]
        maps = [mat["pbrMetallicRoughness"]["baseColorTexture"], mat["emissiveTexture"]]
        sources = {doc["textures"][tex["index"]]["source"] for tex in maps}
        rows = zip(read(attrs["POSITION"], 3), read(attrs["TEXCOORD_0"], 2),
                   read(attrs["TEXCOORD_1"], 2), strict=True)
        result[name] = {
            "uv_sets": [tex.get("texCoord", 0) for tex in maps],
            "shared_source": len(sources) == 1,
            "vertices": sorted([round(n, 6) + 0.0 for n in (*p, *uv0, *uv1)] for p, uv0, uv1 in rows),
        }
    assert len(result) == 2 and len(doc["images"]) == 1
    return result


def capture(destination):
    temporary = Path(destination).with_suffix(".uv.glb")
    if temporary.exists():
        raise FileExistsError(temporary)
    try:
        export_blender(temporary.resolve())
        return read_uv_glb(temporary)
    finally:
        temporary.unlink(missing_ok=True)


if __name__ == "__main__":
    oracle, glb = map(Path, sys.argv[1:])
    expected = json.loads(oracle.read_text())["uv_export"]
    actual = read_uv_glb(glb)
    if actual != expected:
        raise ValueError(f"UV GLB mismatch:\nexpected {expected!r}\nactual {actual!r}")
    print("Both named UV streams, per-mesh texture bindings and shared packed image matched Blender 4.5.3")
