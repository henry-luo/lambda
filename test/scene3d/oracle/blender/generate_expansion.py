"""Capture Blender 4.5.3 mesh, modifier, and GLB observations."""
import argparse
import json
import math
import struct
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

import bmesh
import bpy
from mathutils import Vector


def mesh_object(name, vertices, edges, faces):
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(vertices, edges, faces)
    return link(name, mesh)


def link(name, data):
    obj = bpy.data.objects.new(name, data)
    bpy.context.collection.objects.link(obj)
    return obj


def evaluated(obj):
    return obj.evaluated_get(bpy.context.evaluated_depsgraph_get()).data


def mesh_snapshot(mesh):
    return {
        "positions": [[round(x, 8) for x in v.co] for v in mesh.vertices],
        "faces": [list(p.vertices) for p in mesh.polygons],
        "edges": len(mesh.edges),
        "uvs": [[list(loop.uv) for loop in layer.data] for layer in mesh.uv_layers],
    }


def capture_edits():
    panel = mesh_object("Panel", [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0),
                                 (0.0008, 2, 0), (0.0004, 3, 0)], [(4, 5)], [(0, 1, 2, 3)])
    for name, axis in (("UVMap", 0), ("Detail", 1)):
        layer = panel.data.uv_layers.new(name=name)
        for i, loop in enumerate(layer.data):
            loop.uv = (i/4, 0.25) if axis == 0 else (0.25, i/4)
    bm = bmesh.new()
    try:
        bm.from_mesh(panel.data)
        bmesh.ops.translate(bm, verts=[v for v in bm.verts if v.index in (1, 2)], vec=Vector((0.5, 0, 0)))
        bmesh.ops.reverse_faces(bm, faces=list(bm.faces))
        bm.to_mesh(panel.data)
    finally:
        bm.free()
    edits = mesh_snapshot(panel.data)
    mirror = panel.modifiers.new("Mirror", "MIRROR")
    mirror.use_mirror_u = True
    mirror.use_mirror_v = True
    first = mesh_snapshot(evaluated(panel))
    mirror.use_axis = (True, True, False)
    second = mesh_snapshot(evaluated(panel))
    mirror.use_axis = (True, False, False)
    mirror.use_mirror_merge = False
    loose = mesh_snapshot(evaluated(panel))
    return {"edited": edits, "mirror": first, "xy": second, "unwelded": loose}


def capture_deletion():
    result = {}
    for mode in ("FACES_ONLY", "FACES"):
        panel = mesh_object("Deletion", [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0),
                                        (2, 0, 0), (2, 1, 0), (3, 0, 0), (4, 0, 0)],
                            [(4, 6)], [(0, 1, 2, 3), (1, 4, 5, 2)])
        layer = panel.data.uv_layers.new()
        for i, loop in enumerate(layer.data):
            loop.uv = (i / 8, 0.25)
        bm = bmesh.new()
        try:
            bm.from_mesh(panel.data)
            bmesh.ops.delete(bm, geom=[f for f in bm.faces if f.index == 1], context=mode)
            bm.to_mesh(panel.data)
        finally:
            bm.free()
        result[mode.lower()] = mesh_snapshot(panel.data)
        bpy.data.objects.remove(panel, do_unlink=True)
    return result


def capture_seam():
    obj = mesh_object("Plane", [(0, 0, 0), (0, 1, 0), (0, 1, 1), (0, 0, 1),
                               (0.125, 0, 2), (0.0625, 0, 3)], [], [(0, 1, 2, 3)])
    mirror = obj.modifiers.new("Mirror", "MIRROR")
    result = []
    for distance in (0.0, 0.125, 0.126):
        mirror.merge_threshold = distance
        mesh = evaluated(obj)
        result.append([len(mesh.vertices),len(mesh.polygons)])
    bpy.data.objects.remove(obj,do_unlink=True)
    return result


def capture_bevel():
    bpy.ops.mesh.primitive_cube_add()
    cube = bpy.context.object
    for name in ("Inset", "Generated"):
        cube.data.materials.append(bpy.data.materials.new(name))
    bevel = cube.modifiers.new("Edge", "BEVEL")
    bevel.width = 0.2
    bevel.segments = 1
    bevel.limit_method = "ANGLE"
    bevel.angle_limit = 0.5
    bevel.material = 5
    mesh = evaluated(cube)
    mesh.calc_loop_triangles()
    result = {
        "positions": len(mesh.vertices),
        "face_material_counts": [sum(p.material_index == i for p in mesh.loop_triangles) for i in range(2)],
    }
    bevel.angle_limit = math.pi / 2
    result["threshold_faces"] = len(evaluated(cube).polygons)
    bevel.angle_limit = 2.0
    result["rejected_faces"] = len(evaluated(cube).polygons)
    return result


def capture_output(path):
    scene = bpy.context.scene
    scene.render.resolution_x = 1600
    scene.render.resolution_y = 800
    projection = {}
    for label, kind, fit in (("Auto", "ORTHO", "AUTO"), ("Vertical", "ORTHO", "VERTICAL"),
                             ("Lens", "PERSP", "HORIZONTAL")):
        camera = bpy.data.cameras.new(label)
        camera.type = kind
        camera.sensor_fit = fit
        camera.ortho_scale = 8
        camera.lens = 40
        camera.sensor_width = 36
        camera.sensor_height = 24
        camera.clip_start = 0.25
        camera.clip_end = 50
        link(label, camera)
        frame = camera.view_frame(scene=scene)
        projection[label] = [max(abs(v[i]) for v in frame) for i in (0, 1)]
    panel = mesh_object("Output", [(0, 0, 0), (1, 0, 0), (0, 1, 0)], [], [(0, 1, 2)])
    material = bpy.data.materials.new("Physical surface")
    material.use_nodes = True
    material.surface_render_method = "BLENDED"
    material.use_backface_culling = False
    node = material.node_tree.nodes.get("Principled BSDF")
    for name, value in (("Alpha", 0.5), ("IOR", 1.4), ("Transmission Weight", 0.4),
                        ("Coat Weight", 0.8), ("Coat Roughness", 0.2)):
        node.inputs[name].default_value = value
    panel.data.materials.append(material)
    assert bpy.ops.export_scene.gltf(filepath=str(path), export_format="GLB", export_cameras=True,
                                     export_animations=False) == {"FINISHED"}
    raw = path.read_bytes()
    size, kind = struct.unpack_from("<I4s", raw, 12)
    assert raw[:4] == b"glTF" and kind == b"JSON"
    doc = json.loads(raw[20:20+size])
    materials = next(m for m in doc["materials"] if m["name"] == material.name)
    return {
        "view_frame": projection,
        "cameras": {cam["name"]: cam.get("perspective", cam.get("orthographic")) for cam in doc["cameras"]},
        "material": {"alpha": materials["pbrMetallicRoughness"]["baseColorFactor"][3],
                     "alpha_mode": materials["alphaMode"], "double_sided": materials["doubleSided"],
                     "extensions": materials["extensions"]},
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path)
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    assert bpy.app.version == (4, 5, 3)
    bpy.ops.wm.read_factory_settings(use_empty=True)
    temp = Path(__file__).resolve().parents[4] / "temp"
    temp.mkdir(exist_ok=True)
    with TemporaryDirectory(dir=temp) as scratch:
        result = {"blender": bpy.app.version_string, "editing": capture_edits(), "deletion": capture_deletion(),
                  "seam": capture_seam(), "bevel": capture_bevel(),
                  "export": capture_output(Path(scratch) / "expansion.glb")}
    args.reference.write_text(json.dumps(result, indent=2, sort_keys=True) + "\n")


if __name__ == "__main__":
    main()
