"""Generate the Blender 4.5.3 headless compatibility oracle.

Run Blender with --background --factory-startup --python this_file -- output.json.
"""
import json
import math
import struct
from pathlib import Path
import sys

import bmesh
import bpy

# Blender --python executes the file without adding its folder to sys.path.
sys.path.insert(0, str(Path(__file__).resolve().parent))
import uv_export
import world_export


def clean(value):
    return round(float(value), 6) + 0.0


def cube(name, location=(0.0, 0.0, 0.0), scale=(1.0, 1.0, 1.0)):
    bpy.ops.mesh.primitive_cube_add()
    obj = bpy.context.object
    obj.name = name
    for vertex in obj.data.vertices:
        for i, factor in enumerate(scale):
            vertex.co[i] *= factor
    obj.location = location
    return obj


def measure(obj):
    deps = bpy.context.evaluated_depsgraph_get()
    evaluated = obj.evaluated_get(deps)
    mesh = evaluated.to_mesh(preserve_all_data_layers=True, depsgraph=deps)
    try:
        bm = bmesh.new()
        try:
            bm.from_mesh(mesh)
            volume = bm.calc_volume(signed=True)
            manifold = all(edge.is_manifold and edge.is_contiguous for edge in bm.edges)
        finally:
            bm.free()
        points = [list(v.co) for v in mesh.vertices]
        return {
            "bounds": [[clean(extrema(p[i] for p in points)) for i in range(3)]
                       for extrema in (min, max)] if points else [],
            "volume": clean(volume),
            "manifold": manifold,
            "material_indices": sorted({polygon.material_index for polygon in mesh.polygons}),
            "nonempty": bool(points),
        }
    finally:
        evaluated.to_mesh_clear()


def measure_boolean_lifecycle():
    target = cube("Lifecycle target")
    modifier = target.modifiers.new("Lifecycle cut", "BOOLEAN")
    modifier.solver = "EXACT"
    result = {"unassigned": measure(target)}
    cutter = cube("Lifecycle cutter", scale=(0.5, 0.5, 2))
    modifier.object = cutter
    result["assigned"] = measure(target)

    offset = bpy.data.objects.new("Cutter parent", None)
    bpy.context.scene.collection.objects.link(offset)
    offset.location.x = 3
    cutter.parent = offset
    result["reparented"] = measure(target)

    bpy.data.objects.remove(cutter, do_unlink=True)
    result["removed"] = measure(target)
    result["operand_cleared"] = modifier.object is None
    result["stack_size"] = len(target.modifiers)

    replacement = cube("Replacement cutter", scale=(0.5, 0.5, 2))
    modifier.object = replacement
    result["reassigned"] = measure(target)
    bpy.data.objects.remove(replacement, do_unlink=True)
    bpy.data.objects.remove(offset, do_unlink=True)
    bpy.data.objects.remove(target, do_unlink=True)
    return result


def measure_bevel(obj):
    record = measure(obj)
    mesh = obj.evaluated_get(bpy.context.evaluated_depsgraph_get()).data
    record["vertices"] = len(mesh.vertices)
    # Sample the interior of one corner along three directions and its diagonal.
    center = (1.875, 0.875, 0.375)
    directions = ((1, 1, 1), (1, 2, 3), (2, 3, 1), (3, 1, 2))
    points = [tuple(vertex.co) for vertex in mesh.vertices]
    record["corner_samples"] = []
    for direction in directions:
        length = math.sqrt(sum(value * value for value in direction))
        query = tuple(c + 0.125 * d / length for c, d in zip(center, direction))
        record["corner_samples"].append([clean(v) for v in min(points, key=lambda p: math.dist(p, query))])
    return record


def measure_boolean():
    target = cube("Bracket", scale=(2.0, 1.0, 0.5))
    cutter = cube("Cutter", scale=(0.5, 0.4, 2.0))
    target.data.materials.append(bpy.data.materials.new("Steel"))
    target.data.materials.append(bpy.data.materials.new("Cut"))
    cutter.data.materials.append(target.data.materials[0])
    cutter.data.materials.append(target.data.materials[1])
    for polygon in cutter.data.polygons:
        polygon.material_index = 1
    modifier = target.modifiers.new("Cut", "BOOLEAN")
    modifier.object = cutter
    modifier.solver = "EXACT"
    result = {}
    for operation in ("DIFFERENCE", "UNION", "INTERSECT"):
        modifier.operation = operation
        result[operation.lower()] = measure(target)
    modifier.operation = "DIFFERENCE"
    cutter.location.x = 1.9
    result["move_partial"] = measure(target)
    cutter.location.x = 5.0
    result["move_disjoint"] = measure(target)
    cutter.location.x = 2.5
    result["touching"] = measure(target)
    target.modifiers.remove(modifier)
    modifier = target.modifiers.new("Bevel", "BEVEL")
    modifier.width = 0.125
    modifier.limit_method = "ANGLE"
    result["bevel"] = {}
    for segments in (1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 24, 32):
        modifier.segments = segments
        result["bevel"][str(segments)] = measure_bevel(target)
    modifier.width = 1.0
    result["bevel_overlap"] = {}
    for segments in (1, 2, 3, 4):
        modifier.segments = segments
        result["bevel_overlap"][str(segments)] = measure_bevel(target)
    modifier.width = 0.125
    modifier.segments = 1
    cutter.location.x = 0.0
    cut = target.modifiers.new("Drill", "BOOLEAN")
    cut.operation = "DIFFERENCE"
    cut.solver = "EXACT"
    cut.object = cutter
    result["bevel_then_difference"] = measure(target)
    target.modifiers.remove(cut)
    modifier.limit_method = "WEIGHT"
    weight = target.data.attributes.new("bevel_weight_edge", "FLOAT", "EDGE")
    for edge in target.data.edges:
        points = [target.data.vertices[i].co for i in edge.vertices]
        if all(p.y == -1 and p.z == -0.5 for p in points):
            weight.data[edge.index].value = 1.0
    result["selected_edge_bevel"] = measure(target)
    modifier.width = 2.0
    result["selected_edge_overlap"] = measure(target)

    # These indices name the authored fixture corners, independent of the
    # order in which Blender's primitive operator creates the vertices.
    corners = [(-2, -1, -0.5), (2, -1, -0.5), (2, 1, -0.5), (-2, 1, -0.5),
               (-2, -1, 0.5), (2, -1, 0.5), (2, 1, 0.5), (-2, 1, 0.5)]
    selections = {
        "separate": [(0, 1), (6, 7)],
        "opposite_on_face": [(0, 1), (2, 3)],
        "right_angle": [(0, 1), (0, 4)],
        "corner": [(0, 1), (0, 4), (0, 3)],
        "rim": [(0, 1), (1, 2), (2, 3), (3, 0)],
    }
    result["selected_edges"] = {}
    for name, selected in selections.items():
        pairs = {frozenset((corners[a], corners[b])) for a, b in selected}
        for edge in target.data.edges:
            endpoints = frozenset(tuple(target.data.vertices[i].co) for i in edge.vertices)
            weight.data[edge.index].value = float(endpoints in pairs)
        target.data.update()
        cases = {}
        for width in (0.125, 2.0):
            modifier.width = width
            observed = measure(target)
            mesh = target.evaluated_get(bpy.context.evaluated_depsgraph_get()).data
            unique_points = sorted({tuple(clean(p) for p in vertex.co) for vertex in mesh.vertices})
            observed["positions"] = unique_points if width == 0.125 else []
            observed["vertices"] = len(mesh.vertices)
            cases[str(width)] = observed
        if name == "separate":
            rounds = {}
            for segments in (2, 8, 32):
                modifier.segments = segments
                modifier.width = 0.125
                record = measure(target)
                record["vertices"] = len(target.evaluated_get(bpy.context.evaluated_depsgraph_get()).data.vertices)
                rounds[str(segments)] = record
            cases["rounded"] = rounds
            modifier.segments = 1
        result["selected_edges"][name] = cases

    tetra_mesh = bpy.data.meshes.new("Tetrahedron")
    tetra_mesh.from_pydata([(-2, -1, -0.5), (2, -1, -0.5), (0, 1, -0.5), (0, 0, 1)],
                           [], [(0, 2, 1), (0, 1, 3), (1, 2, 3), (2, 0, 3)])
    tetra = bpy.data.objects.new("Tetrahedron", tetra_mesh)
    bpy.context.scene.collection.objects.link(tetra)
    tetra.modifiers.new("Bevel", "BEVEL").width = 1.0
    result["tetrahedron_overlap"] = measure(tetra)
    bpy.data.objects.remove(tetra, do_unlink=True)
    bpy.data.meshes.remove(tetra_mesh)
    return result


def measure_boolean_then_bevel():
    target = cube("Reverse stack", scale=(2, 1, 0.5))
    cutter = cube("Reverse cutter", scale=(0.5, 0.4, 2))
    cutter_two = cube("Second bore", scale=(0.5, 0.4, 2))
    materials = [bpy.data.materials.new("Reverse steel"), bpy.data.materials.new("Reverse cut")]
    for obj in (target, cutter, cutter_two):
        for material in materials:
            obj.data.materials.append(material)
        if obj != target:
            for polygon in obj.data.polygons:
                polygon.material_index = 1
    for name, operand in (("Drill", cutter), ("Second drill", cutter_two)):
        drill = target.modifiers.new(name, "BOOLEAN")
        drill.solver = "EXACT"
        drill.operation = "DIFFERENCE"
        drill.object = operand
        drill.show_viewport = operand == cutter
    bevel = target.modifiers.new("Bevel", "BEVEL")
    bevel.limit_method = "ANGLE"
    bevel.loop_slide = False
    result = {}
    for name, x in (("center", 0), ("near", 1.2), ("partial", 1.9), ("disjoint", 3), ("two_bores", -1)):
        cutter.location.x = x
        if name == "two_bores":
            target.modifiers["Second drill"].show_viewport = True
            cutter_two.location.x = 1
        cases = {}
        for width in (0.125, 0.75):
            bevel.width = width
            record = measure(target)
            mesh = target.evaluated_get(bpy.context.evaluated_depsgraph_get()).data
            record["vertices"] = len(mesh.vertices)
            if width == 0.125:
                record["positions"] = sorted(tuple(clean(x) for x in vertex.co) for vertex in mesh.vertices)
            cases[str(width)] = record
        if name == "center":
            rounded = {}
            bevel.width = 0.125
            for segments in (2, 3, 4, 8, 32):
                bevel.segments = segments
                record = measure(target)
                mesh = target.evaluated_get(bpy.context.evaluated_depsgraph_get()).data
                record["vertices"] = len(mesh.vertices)
                rounded[str(segments)] = record
            cases["rounded"] = rounded
            bevel.segments = 1
        result[name] = cases
    for obj in (target, cutter, cutter_two):
        mesh = obj.data
        bpy.data.objects.remove(obj, do_unlink=True)
        bpy.data.meshes.remove(mesh)
    for material in materials:
        bpy.data.materials.remove(material)
    return result


def measure_bevel_uv():
    obj = cube("Mapped bracket", scale=(2, 1, 0.5))
    layer = obj.data.uv_layers.active
    for loop in obj.data.loops:
        x, y, z = obj.data.vertices[loop.vertex_index].co
        layer.data[loop.index].uv = (0.5+(x+y+2*z)/4, 0.25+(x-2*y+z)/5)
    modifier = obj.modifiers.new("Bevel", "BEVEL")
    modifier.width = 0.125
    weight = obj.data.attributes.new("bevel_weight_edge", "FLOAT", "EDGE")
    for edge in obj.data.edges:
        points = [obj.data.vertices[v].co for v in edge.vertices]
        weight.data[edge.index].value = float(all(p.y == -1 and p.z == -0.5 for p in points))
    result = {}
    for name, method in (("all", "ANGLE"), ("selected", "WEIGHT")):
        modifier.limit_method = method
        mesh = obj.evaluated_get(bpy.context.evaluated_depsgraph_get()).data
        uv = mesh.uv_layers.active.data
        result[name] = sorted({
            tuple(clean(x) for x in (*mesh.vertices[loop.vertex_index].co, *uv[loop.index].uv))
            for loop in mesh.loops
        })
    mesh = obj.data
    bpy.data.objects.remove(obj, do_unlink=True)
    bpy.data.meshes.remove(mesh)
    return result


def measure_concave_bevel():
    profile = [(0, 0), (3, 0), (3, 1), (1, 1), (1, 3), (0, 3)]
    vertices = [(x, y, z) for z in (0, 2) for x, y in profile]
    n = len(profile)
    faces = [list(reversed(range(n))), list(range(n, 2*n))]
    faces += [(i, (i+1) % n, (i+1) % n+n, i+n) for i in range(n)]
    original = bpy.data.meshes.new("Notched prism")
    original.from_pydata(vertices, [], faces)
    obj = bpy.data.objects.new("Notched prism", original)
    bpy.context.scene.collection.objects.link(obj)
    modifier = obj.modifiers.new("Bevel", "BEVEL")
    weight = original.attributes.new("bevel_weight_edge", "FLOAT", "EDGE")
    selections = {
        "all": None,
        "notch": [(3, 9)],
        "mixed": [(3, 9), (1, 7)],
        "corner": [(3, 9), (2, 3), (3, 4)],
        "mixed_pair": [(3, 9), (8, 9)],
        "convex_pair": [(0, 1), (0, 5)],
    }
    result = {}
    for key, selected in selections.items():
        modifier.limit_method = "NONE" if selected is None else "WEIGHT"
        pairs = {frozenset(p) for p in (selected or [])}
        for edge in original.edges:
            weight.data[edge.index].value = float(frozenset(edge.vertices) in pairs)
        original.update()
        cases = {}
        for width in (0.125, 4.0):
            modifier.width = width
            record = measure(obj)
            evaluated = obj.evaluated_get(bpy.context.evaluated_depsgraph_get()).data
            record["vertices"] = len(evaluated.vertices)
            if width == 0.125:
                record["positions"] = sorted(tuple(clean(x) for x in v.co) for v in evaluated.vertices)
            cases[str(width)] = record
        rounds = {}
        counts = (2, 8, 32) if key in ("notch", "mixed") else (2, 3, 4, 8, 16, 32)
        for segments in counts:
            modifier.segments = segments
            modifier.width = 0.125
            record = measure(obj)
            evaluated = obj.evaluated_get(bpy.context.evaluated_depsgraph_get()).data
            record["vertices"] = len(evaluated.vertices)
            if key == "all" and segments in (2, 3, 4, 8):
                record["corner"] = sorted(tuple(clean(x) for x in v.co) for v in evaluated.vertices
                                          if abs(v.co.x-1) < 0.14 and abs(v.co.y-1) < 0.14 and v.co.z > 1.85)
            rounds[str(segments)] = record
        cases["rounded"] = rounds
        modifier.segments = 1
        result[key] = cases
    bpy.data.objects.remove(obj, do_unlink=True)
    bpy.data.meshes.remove(original)
    return result


def measure_oblique_bevel():
    cases = {
        "skew": [(-2, -1, -0.5), (2, -1, -0.5), (0, 1, -0.5), (0, 0, 1)],
        "right": [(0, 0, 0), (3, 0, 0), (0, 2, 0), (0, 0, 1)],
        "regular": [(1, 1, 1), (-1, -1, 1), (-1, 1, -1), (1, -1, -1)],
    }
    result = {}
    for name, points in cases.items():
        mesh = bpy.data.meshes.new(name)
        mesh.from_pydata(points, [], [(0, 2, 1), (0, 1, 3), (1, 2, 3), (2, 0, 3)])
        obj = bpy.data.objects.new(name, mesh)
        bpy.context.scene.collection.objects.link(obj)
        modifier = obj.modifiers.new("Bevel", "BEVEL")
        modifier.limit_method = "NONE"
        modifier.width = 0.125
        profiles = {}
        for segments in (2, 3, 4, 8, 32):
            modifier.segments = segments
            record = measure(obj)
            evaluated = obj.evaluated_get(bpy.context.evaluated_depsgraph_get()).data
            record["vertices"] = len(evaluated.vertices)
            if segments == 2:
                record["positions"] = sorted(tuple(clean(x) for x in v.co) for v in evaluated.vertices)
            profiles[str(segments)] = record
        result[name] = profiles
        bpy.data.objects.remove(obj, do_unlink=True)
        bpy.data.meshes.remove(mesh)
    return result


def measure_ray_cast():
    faces = [(3, 2, 1, 0), (4, 5, 6, 7), (0, 1, 5, 4), (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7)]

    def box_object(name, x, y, z):
        mesh = bpy.data.meshes.new(name)
        mesh.from_pydata([(-x, -y, -z), (x, -y, -z), (x, y, -z), (-x, y, -z),
                          (-x, -y, z), (x, -y, z), (x, y, z), (-x, y, z)], [], faces)
        obj = bpy.data.objects.new(name, mesh)
        bpy.context.scene.collection.objects.link(obj)
        return obj

    previous_scene = bpy.context.window.scene
    scene = bpy.data.scenes.new("Ray oracle")
    bpy.context.window.scene = scene
    bracket = box_object("Ray bracket", 2, 1, 0.5)
    cutter = box_object("Ray cutter", 0.5, 0.4, 2)
    copy = bpy.data.objects.new("Shared user", bracket.data)
    scene.collection.objects.link(copy)
    copy.location.x = 7
    cutter.hide_viewport = True
    cutter.hide_render = True
    result = {}

    def cast(name, origin, direction, distance=100):
        hit, location, normal, index, obj, matrix = scene.ray_cast(
            bpy.context.evaluated_depsgraph_get(), origin, direction, distance=distance)
        result[name] = {"hit": hit, "object": obj.name if obj else None,
                        "location": [clean(v) for v in location], "normal": [clean(v) for v in normal]}
        if hit:
            result[name]["matrix"] = [clean(value) for col in matrix.col for value in col]
        if name in ("original", "shared", "reflected", "visible_cutter"):
            result[name]["index"] = index

    cast("original", (1.5, 0.2, 3), (0, 0, -4))
    cast("shared", (8.5, 0.2, 3), (0, 0, -4))
    bracket.scale.x = -1
    cast("reflected", (1.5, 0.2, 3), (0, 0, -1))
    bracket.scale.x = 1
    bracket.scale.z = 0
    cast("collapsed", (1.5, 0.2, 3), (0, 0, -1))
    cast("past_collapsed", (8.5, 0.2, 3), (0, 0, -1))
    bracket.scale.z = 1
    drill = bracket.modifiers.new("Ray drill", "BOOLEAN")
    drill.object = cutter
    drill.operation = "DIFFERENCE"
    drill.solver = "EXACT"
    cast("center_hole", (0, 0, 3), (0, 0, -4))
    cast("wall", (0, 0, 0), (4, 0, 0))
    cast("short", (1.5, 0.2, 3), (0, 0, -4), 2.4)
    cutter.location.x = 1.2
    cast("old_hole_closed", (0, 0, 3), (0, 0, -1))
    cast("new_hole", (1.2, 0, 3), (0, 0, -1))
    cutter.hide_viewport = False
    cast("visible_cutter", (1.2, 0, 3), (0, 0, -1))
    owned = [bracket.data, cutter.data]
    for obj in (copy, bracket, cutter):
        bpy.data.objects.remove(obj, do_unlink=True)
    for mesh in owned:
        bpy.data.meshes.remove(mesh)
    bpy.context.window.scene = previous_scene
    bpy.data.scenes.remove(scene)
    return result


def measure_authoring():
    main = bpy.context.scene.collection
    mesh = bpy.data.meshes.new("Oracle Panel")
    other_mesh = bpy.data.meshes.new("Oracle Panel")
    mesh.from_pydata([(0, 0, 0), (1, 0, 0), (0, 1, 0)], [], [[0, 1, 2]])
    one = bpy.data.objects.new("Oracle Panel", mesh)
    two = bpy.data.objects.new("Oracle Panel", mesh)
    main.objects.link(one)
    collection = bpy.data.collections.new("Oracle Copy")
    main.children.link(collection)
    collection.objects.link(two)
    main.objects.link(two)
    main.objects.unlink(two)
    source_modifier = one.modifiers.new("Oracle triangulation", "TRIANGULATE")
    source_modifier.quad_method = "FIXED_ALTERNATE"
    duplicate = one.copy()
    copy_modifier = duplicate.modifiers[0]
    copy_modifier.show_viewport = False
    object_copy = {
        "shared_mesh": duplicate.data == one.data,
        "memberships": len(duplicate.users_collection),
        "independent_modifier": copy_modifier.as_pointer() != source_modifier.as_pointer(),
        "preserved_settings": copy_modifier.quad_method == source_modifier.quad_method,
        "source_enabled": source_modifier.show_viewport,
    }
    bpy.data.objects.remove(duplicate)
    one.modifiers.remove(source_modifier)
    return {
        "object_copy": object_copy,
        "mesh_names": [mesh.name, other_mesh.name],
        "object_names": [one.name, two.name],
        "shared_users": mesh.users,
        "remaining_memberships": len(two.users_collection),
        "faces": [list(p.vertices) for p in mesh.polygons],
        "edges": sorted(sorted(e.vertices) for e in mesh.edges),
    }


def measure_triangulation():
    obj = cube("Triangulation")
    original = len(obj.data.polygons)
    modifier = obj.modifiers.new("Triangulate", "TRIANGULATE")
    modifier.quad_method = "FIXED"
    modifier.ngon_method = "CLIP"
    evaluated = obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
    return {
        "original_faces": original,
        "evaluated_faces": len(evaluated.data.polygons),
        "first_face": list(obj.data.polygons[0].vertices),
        "first_triangles": [list(p.vertices) for p in evaluated.data.polygons[:2]],
    }


def measure_authored_polygons():
    boundary = [(0, 0), (1, 0), (3, 0), (3, 2), (2, 1), (0, 2)]
    positions = [(x, y, 0.25*x + 0.5*y) for x, y in boundary]
    positions += [(0, 0, 0), (1e-7, 0, 0), (0, 1e-7, 0)]
    faces = [list(range(6)), list(reversed(range(6))), [6, 7, 8]]
    mesh = bpy.data.meshes.new("Authored polygon oracle")
    mesh.from_pydata(positions, [], faces)
    mesh.calc_loop_triangles()
    areas = [0.0] * len(faces)
    for tri in mesh.loop_triangles:
        a, b, c = [mesh.vertices[i].co for i in tri.vertices]
        areas[tri.polygon_index] += ((b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x))/2.0
    result = {"positions": positions, "faces": faces,
              "edges": sorted(sorted(edge.vertices) for edge in mesh.edges),
              "triangle_count": len(mesh.loop_triangles), "signed_xy_areas": areas}
    bpy.data.meshes.remove(mesh)

    malformed = {
        "crossed": [(0, 0, 0), (3, 2, 0), (0, 2, 0), (2, 0, 0)],
        "collapsed": [(0, 0, 0), (1, 0, 0), (2, 0, 0)],
    }
    for kind, vertices in malformed.items():
        mesh = bpy.data.meshes.new(f"Malformed polygon oracle {kind}")
        mesh.from_pydata(vertices, [], [list(range(len(vertices)))])
        result[kind] = {"positions": vertices, "faces": [list(p.vertices) for p in mesh.polygons]}
        bpy.data.meshes.remove(mesh)
    return result


def measure_temporary_mesh():
    mesh = bpy.data.meshes.new("Temporary mesh oracle")
    mesh.from_pydata([(0, 0, 0), (2, 0, 0), (2, 2, 0), (0, 2, 0)], [], [[0, 1, 2, 3]])
    obj = bpy.data.objects.new("Temporary mesh oracle", mesh)
    bpy.context.scene.collection.objects.link(obj)
    modifier = obj.modifiers.new("Temporary triangulation", "TRIANGULATE")
    modifier.quad_method = "FIXED"
    evaluated = obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
    original_temp = obj.to_mesh()
    evaluated_temp = evaluated.to_mesh()
    separate = original_temp != evaluated_temp
    original_faces = len(original_temp.polygons)
    obj.to_mesh_clear()
    evaluated_faces_after_clear = len(evaluated_temp.polygons)
    evaluated.to_mesh_clear()
    bpy.data.objects.remove(obj, do_unlink=True)
    bpy.data.meshes.remove(mesh)
    return {"separate": separate, "original_faces": original_faces,
            "evaluated_faces_after_clear": evaluated_faces_after_clear}


def measure_extrude():
    mesh = bpy.data.meshes.new("Extrude oracle")
    mesh.from_pydata([(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)], [], [[0, 1, 2, 3]])
    bm = bmesh.new()
    try:
        bm.from_mesh(mesh)
        source = list(bm.faces) + list(bm.edges) + list(bm.verts)
        result = bmesh.ops.extrude_face_region(bm, geom=source)
        verts = [v for v in result["geom"] if isinstance(v, bmesh.types.BMVert)]
        bmesh.ops.translate(bm, verts=verts, vec=(0, 0, 2))
        first = [len(bm.verts), len(bm.edges), len(bm.faces)]
        cap = [f for f in bm.faces if all(abs(v.co.z-2) < 1e-6 for v in f.verts)]
        result = bmesh.ops.extrude_face_region(bm, geom=cap + list(cap[0].edges))
        verts = [v for v in result["geom"] if isinstance(v, bmesh.types.BMVert)]
        bmesh.ops.translate(bm, verts=verts, vec=(0, 0, 1))
        return {"free": first, "attached": [len(bm.verts), len(bm.edges), len(bm.faces)]}
    finally:
        bm.free()


def measure_solidify():
    mesh = bpy.data.meshes.new("Solidify oracle")
    mesh.from_pydata([(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)], [], [[0, 1, 2, 3]])
    obj = bpy.data.objects.new("Solidify oracle", mesh)
    bpy.context.scene.collection.objects.link(obj)
    modifier = obj.modifiers.new("Solidify", "SOLIDIFY")
    modifier.thickness = 0.25
    modifier.offset = 0.0
    return measure(obj)


def measure_weld():
    mesh = bpy.data.meshes.new("Weld oracle")
    vertices = [(0, 0, 0), (0.00005, 0, 0), (1, 0, 0), (0, 1, 0), (2, 2, 0)]
    mesh.from_pydata(vertices, [(1, 4)], [[0, 2, 3], [1, 2, 3], [0, 1, 3]])
    bm = bmesh.new()
    try:
        bm.from_mesh(mesh)
        bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=0.0001)
        bm.to_mesh(mesh)
        return {
            "vertices": len(mesh.vertices),
            "edges": len(mesh.edges),
            "polygons": len(mesh.polygons),
        }
    finally:
        bm.free()


def measure_smoothing():
    points = [(0,0,0), (2,0,0), (0,1,0), (0,0,3), (0,-1,0), (-1,0,0), (0,-1,2)]
    cases = {
        "points": ([[0,1,2],[1,0,3],[0,4,5]], [True,True,True]),
        "mixed": ([[0,1,2],[1,0,3],[0,4,5],[0,5,6]], [True,True,True,False]),
        "same_winding": ([[0,1,2],[0,1,3],[0,5,6]], [True,True,False]),
        "nonmanifold": ([[0,1,2],[1,0,3],[0,1,4],[0,5,6]], [True,True,True,False]),
        "cancelled": ([[0,1,2],[0,2,1]], [True,True]),
    }

    def make_mesh(vertices, faces, flags):
        mesh = bpy.data.meshes.new("Smoothing oracle")
        mesh.from_pydata(vertices, [], faces)
        for polygon, flag in zip(mesh.polygons, flags):
            polygon.use_smooth = flag
        return mesh

    def make_object(mesh):
        obj = bpy.data.objects.new("Smoothing oracle", mesh)
        bpy.context.scene.collection.objects.link(obj)
        return obj

    def area(mesh):
        return [clean(sum(p.area for p in mesh.polygons if p.use_smooth == flag)) for flag in (False, True)]

    def evaluated_area(obj):
        graph = bpy.context.evaluated_depsgraph_get()
        return area(obj.evaluated_get(graph).data)

    result = {"cases": {}}
    for label, (faces, flags) in cases.items():
        mesh = make_mesh(points, faces, flags)
        result["cases"][label] = {"positions": points, "faces": faces, "flags": flags,
            "normals": [[clean(x) for x in n.vector] for n in mesh.corner_normals]}
        if label == "mixed":
            override = [(1,0,0)] + [(0,0,0)]*(len(mesh.loops)-1)
            mesh.normals_split_custom_set(override)
            result["cases"][label]["custom_normals"] = [
                [clean(x) for x in n.vector] for n in mesh.corner_normals]
        bpy.data.meshes.remove(mesh)

    sheet = [(0,0,0), (1,0,0), (1,1,0), (0,1,0), (2,0,0), (2,1,0)]
    polygons = [[0,1,2,3], [1,4,5,2]]
    flags = [True, False]
    for kind in ("TRIANGULATE", "SOLIDIFY"):
        mesh = make_mesh(sheet, polygons, flags)
        obj = make_object(mesh)
        mod = obj.modifiers.new("Shading oracle", kind)
        if kind == "TRIANGULATE":
            mod.quad_method = "FIXED"
        else:
            mod.thickness = 1
        result[kind.lower()] = evaluated_area(obj)
        bpy.data.objects.remove(obj, do_unlink=True)
        bpy.data.meshes.remove(mesh)

    for edit in ("extrude", "weld"):
        disjoint = [(x+2,y,z) for x,y,z in sheet[:4]]
        vertices = sheet[:4] + disjoint if edit == "extrude" else sheet + [sheet[1]]
        faces = [polygons[0], [4,5,6,7]] if edit == "extrude" else [polygons[0], [6,4,5,2]]
        mesh = make_mesh(vertices, faces, flags)
        bm = bmesh.new()
        try:
            bm.from_mesh(mesh)
            if edit == "extrude":
                face = list(bm.faces)[0]
                new = bmesh.ops.extrude_face_region(bm, geom=[face]+list(face.edges))
                bmesh.ops.translate(bm, verts=[e for e in new["geom"] if isinstance(e,bmesh.types.BMVert)], vec=(0,0,1))
            else:
                bmesh.ops.remove_doubles(bm, verts=list(bm.verts), dist=0.0001)
            bm.to_mesh(mesh)
        finally:
            bm.free()
        result[edit] = area(mesh)
        bpy.data.meshes.remove(mesh)

    attached = cube("Smoothing attachment")
    for p in attached.data.polygons:
        p.use_smooth = p.normal.z > 0.5 or p.normal.y < -0.5
    bm = bmesh.new()
    try:
        bm.from_mesh(attached.data)
        top = next(face for face in bm.faces if face.normal.z > 0.5)
        new = bmesh.ops.extrude_face_region(bm, geom=[top]+list(top.edges))
        bmesh.ops.translate(bm, verts=[e for e in new["geom"] if isinstance(e,bmesh.types.BMVert)], vec=(0,0,1))
        bm.to_mesh(attached.data)
    finally:
        bm.free()
    result["attached"] = area(attached.data)
    mesh = attached.data
    bpy.data.objects.remove(attached, do_unlink=True)
    bpy.data.meshes.remove(mesh)

    target = cube("Smoothing target")
    cutter = cube("Smoothing cutter", scale=(0.5,0.5,2))
    for polygon in cutter.data.polygons:
        polygon.use_smooth = True
    mod = target.modifiers.new("Smoothing difference", "BOOLEAN")
    mod.object = cutter
    mod.solver = "EXACT"
    result["boolean"] = evaluated_area(target)
    for obj in (target, cutter):
        mesh = obj.data
        bpy.data.objects.remove(obj, do_unlink=True)
        bpy.data.meshes.remove(mesh)
    return result


def capture_glb(destination):
    stage = Path(destination).with_suffix(".glb")
    if stage.exists():
        raise FileExistsError(stage)
    try:
        result = bpy.ops.export_scene.gltf(
            filepath=str(stage.resolve()), export_format="GLB",
            export_cameras=True, export_lights=True, export_animations=False,
            export_import_convert_lighting_mode="SPEC",
        )
        if result != {"FINISHED"}:
            raise RuntimeError(f"glTF export did not finish: {result}")
        source = stage.read_bytes()
        size, kind = struct.unpack_from("<I4s", source, 12)
        if kind != b"JSON":
            raise ValueError("invalid reference GLB JSON chunk")
        document = json.loads(source[20:20 + size])
    finally:
        if stage.exists():
            stage.unlink()
    return document


def measure_camera_and_light(destination):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.render.resolution_x = 512
    scene.render.resolution_y = 512
    camera = bpy.data.cameras.new("Oracle camera data")
    camera.sensor_fit = "VERTICAL"
    camera.lens = camera.sensor_height / (2 * math.tan(0.5 / 2))
    camera.clip_start = 0.25
    camera.clip_end = 50.0
    eye = bpy.data.objects.new("Oracle camera", camera)
    eye.location = (3.0, 4.0, 5.0)
    scene.collection.objects.link(eye)
    scene.camera = eye

    light_data = bpy.data.lights.new("Oracle light data", "POINT")
    light_data.energy = 25.0
    lamp = bpy.data.objects.new("Oracle light", light_data)
    scene.collection.objects.link(lamp)
    document = capture_glb(destination)
    camera = document["cameras"][0]["perspective"]
    light = document["extensions"]["KHR_lights_punctual"]["lights"][0]
    return {
        "yfov": clean(camera["yfov"]), "znear": clean(camera["znear"]), "zfar": clean(camera["zfar"]),
        "point_intensity": clean(light["intensity"]),
    }


def measure_texture(destination):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    mesh = bpy.data.meshes.new("Texture panel")
    mesh.from_pydata([(0, 0, 0), (1, 0, 0), (0, 1, 0)], [], [[0, 1, 2]])
    layer = mesh.uv_layers.new()
    for loop, uv in zip(layer.data, [(0, 0), (1, 0), (0, 1)]):
        loop.uv = uv
    panel = bpy.data.objects.new("Texture panel", mesh)
    bpy.context.scene.collection.objects.link(panel)
    material = bpy.data.materials.new("Oracle textured material")
    material.use_nodes = True
    panel.data.materials.append(material)
    nodes = material.node_tree.nodes
    bsdf = nodes.get("Principled BSDF")
    bsdf.inputs["Emission Strength"].default_value = 0.25
    picture = bpy.data.images.new("Oracle texture", 2, 2, alpha=True)
    picture.pixels = [1, 0, 0, 1, 0, 1, 0, 1, 0, 0, 1, 1, 1, 1, 1, 1]
    picture.pack()
    node = nodes.new("ShaderNodeTexImage")
    node.image = picture
    material.node_tree.links.new(node.outputs["Color"],bsdf.inputs["Base Color"])
    material.node_tree.links.new(node.outputs["Color"],bsdf.inputs["Emission Color"])
    document = capture_glb(destination)
    material = document["materials"][0]
    base = material["pbrMetallicRoughness"]["baseColorTexture"]["index"]
    emission = material["emissiveTexture"]["index"]
    textures = document["textures"]
    images = document["images"]
    return {
        "shared_source": textures[base]["source"] == textures[emission]["source"],
        "mime_type": images[textures[base]["source"]]["mimeType"],
        "emissive_factor": [clean(factor) for factor in material["emissiveFactor"]],
    }


def measure_uv_layers():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    pattern = bpy.data.meshes.new("Default UV polygons")
    pattern.from_pydata(
        [(0, 0, 0), (1, 0, 0), (0, 1, 0),
         (2, 0, 0), (3, 0, 0), (3, 1, 0), (2, 1, 0),
         (4, 0, 0), (5, 0, 0), (6, 1, 0), (5, 2, 0), (4, 1, 0)],
        [], [(0, 1, 2), (3, 4, 5, 6), (7, 8, 9, 10, 11)],
    )
    seeded = [tuple(clean(n) for n in datum.vector) for datum in pattern.uv_layers.new().uv]
    obj = cube("UV target")
    cutter = cube("UV cutter", (0.8, 0.1, 0.2))
    layers = obj.data.uv_layers
    layers.remove(layers[0])
    active = layers.new(name="Layout")
    for uv in active.uv:
        uv.vector = (0.1, 0.11)
    duplicate = layers.new(name="Layout")
    duplicate_name = duplicate.name
    copied = all(tuple(a.vector) == tuple(b.vector) for a, b in zip(layers[0].uv, duplicate.uv, strict=True))
    duplicate.name = "Detail"
    for uv in duplicate.uv:
        uv.vector = (0.2, 0.21)
    duplicate.active_render = True
    layers.active_index = 1
    cutter_layers = cutter.data.uv_layers
    cutter_layers.remove(cutter_layers[0])
    detail = cutter_layers.new(name="Detail")
    for uv in detail.uv:
        uv.vector = (0.5, 0.51)
    modifier = obj.modifiers.new("UV difference", "BOOLEAN")
    modifier.object = cutter
    modifier.solver = "EXACT"
    evaluated = obj.evaluated_get(bpy.context.evaluated_depsgraph_get()).data.uv_layers
    values = {layer.name: sorted({tuple(clean(n) for n in uv.vector) for uv in layer.uv})
              for layer in evaluated}
    selected = [evaluated.active.name, next(layer.name for layer in evaluated if layer.active_render)]
    layers.remove(layers["Detail"])
    after_remove = [layers.active.name, next(layer.name for layer in layers if layer.active_render)]
    return {"seeded": seeded, "duplicate": duplicate_name, "copied": copied, "boolean_uvs": values,
            "boolean_selected": selected, "removed_selected": after_remove}


def measure_wall_uvs():
    bpy.ops.wm.read_factory_settings(use_empty=True)

    def mesh_with_attributes(name, points, faces):
        data = bpy.data.meshes.new(name)
        data.from_pydata(points, [], faces)
        data.uv_layers.new(name="Layout")
        data.uv_layers.new(name="Detail")
        for polygon in data.polygons:
            data.materials.append(bpy.data.materials.new(f"Slot {polygon.index}"))
            polygon.material_index = polygon.index
            for index in polygon.loop_indices:
                data.uv_layers[0].uv[index].vector = (index + 1, polygon.index + 0.25)
                data.uv_layers[1].uv[index].vector = (index + 101, polygon.index + 0.5)
        return data

    def extrude(data, face, depth):
        bm = bmesh.new()
        try:
            bm.from_mesh(data)
            bm.faces.ensure_lookup_table()
            selected = bm.faces[face]
            result = bmesh.ops.extrude_face_region(bm, geom=[selected, *selected.edges])
            verts = [v for v in result["geom"] if isinstance(v, bmesh.types.BMVert)]
            bmesh.ops.translate(bm, verts=verts, vec=(0, 0, depth))
            bm.to_mesh(data)
        finally:
            bm.free()

    def walls(data, bottom, top):
        result = []
        for polygon in data.polygons:
            points = [data.vertices[i].co for i in polygon.vertices]
            if {point.z for point in points} != {bottom, top}:
                continue
            axis = next(axis for axis in (0, 1) if len({point[axis] for point in points}) == 1)
            for point, index in zip(points, polygon.loop_indices, strict=True):
                a, b = (layer.uv[index].vector for layer in data.uv_layers)
                result.append([axis, *point, *a, *b, polygon.material_index])
        return sorted(result)

    panel = [(0, 0, 0), (2, 0, 0), (2, 2, 0), (0, 2, 0)]
    free = mesh_with_attributes("Free", panel, [(0, 1, 2, 3)])
    extrude(free, 0, 1)
    box = [(-1, -1, -1), (1, -1, -1), (1, 1, -1), (-1, 1, -1),
           (-1, -1, 1), (1, -1, 1), (1, 1, 1), (-1, 1, 1)]
    box_faces = [(3, 2, 1, 0), (4, 5, 6, 7), (0, 1, 5, 4), (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7)]
    attached = mesh_with_attributes("Attached", box, box_faces)
    extrude(attached, 1, 1)
    shell = bpy.data.objects.new("Rim", mesh_with_attributes("Rim", panel, [(0, 1, 2, 3)]))
    bpy.context.collection.objects.link(shell)
    modifier = shell.modifiers.new("Rim", "SOLIDIFY")
    modifier.thickness = 1
    modifier.offset = 0
    shell_mesh = shell.evaluated_get(bpy.context.evaluated_depsgraph_get()).data
    return {"free": walls(free, 0, 1), "attached": walls(attached, 1, 2),
            "solidify": walls(shell_mesh, -0.5, 0.5)}


def main(destination):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    result = {
        "blender_version": bpy.app.version_string,
        "blender_build": bpy.app.build_hash.decode(),
        "authoring": measure_authoring(),
        "triangulation": measure_triangulation(),
        "authored_polygons": measure_authored_polygons(),
        "smoothing": measure_smoothing(),
        "temporary_mesh": measure_temporary_mesh(),
        "weld": measure_weld(),
        "extrude": measure_extrude(),
        "solidify": measure_solidify(),
        "modifier_meshes": measure_boolean(),
        "boolean_lifecycle": measure_boolean_lifecycle(),
        "boolean_then_bevel": measure_boolean_then_bevel(),
        "bevel_uv": measure_bevel_uv(),
        "concave_bevel": measure_concave_bevel(),
        "oblique_bevel": measure_oblique_bevel(),
        "ray_cast": measure_ray_cast(),
        "camera_light_export": measure_camera_and_light(destination),
        "texture_export": measure_texture(destination),
        "uv_layers": measure_uv_layers(),
        "uv_export": uv_export.capture(destination),
        "wall_uvs": measure_wall_uvs(),
        "world_export": world_export.capture(destination),
    }
    Path(destination).write_text(json.dumps(result, sort_keys=True, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main(sys.argv[sys.argv.index("--") + 1])
