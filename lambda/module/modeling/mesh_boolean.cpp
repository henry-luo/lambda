#include "mesh_boolean.hpp"

#include <math.h>
#include <manifold/manifold.h>
#include <manifold/polygon.h>

namespace scene_model {
namespace {

const char* validate(const TriangleSurface& surface) {
    if (surface.vertex_count > mesh_vertex_limit || surface.triangle_count > mesh_triangle_limit)
        return "Boolean input exceeds the mesh size limit";
    if ((surface.vertex_count && !surface.positions) || (surface.triangle_count && !surface.indices))
        return "Boolean input is missing a position or index buffer";
    for (size_t i = 0; i < 3 * surface.vertex_count; ++i)
        if (!isfinite(surface.positions[i])) return "Boolean input contains a non-finite position";
    const double* uv_layers[] = {surface.corner_uvs, surface.corner_uvs1};
    for (size_t i = 0; i < 3 * surface.triangle_count; ++i) {
        if (surface.indices[i] >= surface.vertex_count) return "Boolean vertex index is out of range";
        for (const double* layer : uv_layers)
            if (layer && (!isfinite(layer[2*i]) || !isfinite(layer[2*i+1])))
                return "Boolean input contains a non-finite UV";
        if (surface.corner_normals)
            for (unsigned d = 0; d < 3; ++d)
                if (!isfinite(surface.corner_normals[3*i+d])) return "Boolean input contains a non-finite normal";
    }
    return nullptr;
}

using manifold::vec3;

vec3 triangle_normal(const TriangleSurface& surface, size_t corner) {
    const size_t first = corner - corner%3;
    const double* a = surface.positions+3*surface.indices[first];
    const double* b = surface.positions+3*surface.indices[first+1];
    const double* c = surface.positions+3*surface.indices[first+2];
    const vec3 ab(b[0]-a[0],b[1]-a[1],b[2]-a[2]);
    const vec3 ac(c[0]-a[0],c[1]-a[1],c[2]-a[2]);
    const vec3 n = linalg::cross(ab,ac);
    const double length = linalg::length(n);
    return length > 0 ? n / length : vec3(0,0,0);
}

const char* make_input(const TriangleSurface& surface, uint32_t id,
                       unsigned uv_count, bool with_normals, manifold::MeshGL64& mesh) {
    if (!surface.triangle_count) return nullptr;
    mesh.runOriginalID.push_back(id);
    mesh.runIndex.push_back(0);
    mesh.runIndex.push_back(3 * surface.triangle_count);
    mesh.faceID.resize(surface.triangle_count);
    for (size_t i = 0; i < surface.triangle_count; ++i)
        mesh.faceID[i] = surface.faces ? surface.faces[i] : i;
    if (uv_count == 0 && !with_normals) {
        mesh.vertProperties.assign(surface.positions, surface.positions + 3 * surface.vertex_count);
        mesh.triVerts.assign(surface.indices, surface.indices + 3 * surface.triangle_count);
        return nullptr;
    }

    // Use one property vertex per corner and merge by authored position
    // index. Coincident vertices with distinct topology retain separate IDs.
    lam::ArrayList<uint64_t> first;
    if (!first.reserve(surface.vertex_count)) return "Boolean UV allocation failed";
    for (size_t i = 0; i < surface.vertex_count; ++i)
        if (!first.append(UINT64_MAX)) return "Boolean UV allocation failed";
    const double* uv_layers[] = {surface.corner_uvs, surface.corner_uvs1};
    mesh.numProp = 3 + (with_normals ? 3 : 0) + 2*uv_count;
    for (size_t i = 0; i < 3 * surface.triangle_count; ++i) {
        const uint32_t vertex = surface.indices[i];
        const double* xyz = surface.positions + 3 * vertex;
        mesh.vertProperties.insert(mesh.vertProperties.end(), xyz, xyz + 3);
        if (with_normals) {
            vec3 normal = triangle_normal(surface, i);
            if (surface.corner_normals) {
                const double* supplied = surface.corner_normals+3*i;
                const vec3 n(supplied[0], supplied[1], supplied[2]);
                const double length = linalg::length(n);
                if (length > 0) normal = n / length;
            }
            for (unsigned d = 0; d < 3; ++d) mesh.vertProperties.push_back(normal[d]);
        }
        for (unsigned layer = 0; layer < uv_count; ++layer)
            for (unsigned axis = 0; axis < 2; ++axis)
                mesh.vertProperties.push_back(uv_layers[layer] ? uv_layers[layer][2*i+axis] : 0.0);
        mesh.triVerts.push_back(i);
        if (first[vertex] == UINT64_MAX) {
            first[vertex] = i;
        } else {
            mesh.mergeFromVert.push_back(i);
            mesh.mergeToVert.push_back(first[vertex]);
        }
    }
    return nullptr;
}

uint64_t representative(uint64_t vertex, lam::ArrayList<uint64_t>& parents) {
    uint64_t root = vertex;
    while (parents[root] != root) root = parents[root];
    while (parents[vertex] != vertex) {
        const uint64_t next = parents[vertex];
        parents[vertex] = root;
        vertex = next;
    }
    return root;
}

const char* unpack(const manifold::MeshGL64& mesh, uint32_t target, uint32_t operand,
                   unsigned uv_count, bool with_normals, BooleanResult& output, uint32_t cap_face = UINT32_MAX) {
    if (mesh.NumTri() == 0) return nullptr;
    if (mesh.NumTri() > mesh_triangle_limit || mesh.NumVert() > 3 * mesh_triangle_limit)
        return "Boolean result exceeds the mesh size limit";
    if (mesh.faceID.size() != mesh.NumTri() || mesh.runIndex.size() != mesh.runOriginalID.size() + 1)
        return "Boolean result is missing face provenance";
    lam::ArrayList<uint64_t> parents;
    lam::ArrayList<uint32_t> compact;
    if (!parents.reserve(mesh.NumVert()) || !compact.reserve(mesh.NumVert()))
        return "Boolean result allocation failed";
    for (uint64_t i = 0; i < mesh.NumVert(); ++i) {
        if (!parents.append(i) || !compact.append(UINT32_MAX)) return "Boolean result allocation failed";
    }
    for (size_t i = 0; i < mesh.mergeFromVert.size(); ++i) {
        const uint64_t a = representative(mesh.mergeFromVert[i], parents);
        const uint64_t b = representative(mesh.mergeToVert[i], parents);
        parents[a] = b;
    }
    lam::ArrayList<double>* uv_layers[] = {&output.corner_uvs, &output.corner_uvs1};
    for (size_t run = 0; run < mesh.runOriginalID.size(); ++run) {
        const uint32_t id = mesh.runOriginalID[run];
        const bool cap = id != target && id != operand;
        if (cap && cap_face == UINT32_MAX) return "Boolean result has an unknown source mesh";
        for (uint64_t corner = mesh.runIndex[run]; corner < mesh.runIndex[run + 1]; ++corner) {
            const uint64_t property_vertex = mesh.triVerts[corner];
            const uint64_t vertex = representative(property_vertex, parents);
            if (compact[vertex] == UINT32_MAX) {
                const size_t count = output.positions.size() / 3;
                if (count == mesh_vertex_limit) return "Boolean result exceeds the mesh vertex limit";
                compact[vertex] = static_cast<uint32_t>(count);
                for (unsigned d = 0; d < 3; ++d)
                    if (!output.positions.append(mesh.vertProperties[mesh.numProp * vertex + d]))
                        return "Boolean result allocation failed";
            }
            if (!output.indices.append(compact[vertex])) return "Boolean result allocation failed";
            const double* properties = mesh.vertProperties.data()+mesh.numProp*property_vertex+3;
            if (with_normals) {
                for (unsigned d = 0; d < 3; ++d)
                    if (!output.corner_normals.append(properties[d])) return "Boolean normal allocation failed";
                properties += 3;
            }
            for (unsigned layer = 0; layer < uv_count; ++layer)
                for (unsigned axis = 0; axis < 2; ++axis)
                    if (!uv_layers[layer]->append(properties[2*layer+axis])) return "Boolean UV allocation failed";
            if (corner % 3 == 0 &&
                (!output.source_meshes.append(!cap && id != target) ||
                 !output.source_faces.append(cap ? cap_face : static_cast<uint32_t>(mesh.faceID[corner / 3]))))
                return "Boolean face allocation failed";
        }
    }
    return nullptr;
}

}  // namespace

const char* mesh_boolean(TriangleSurface target, TriangleSurface operand,
                         BooleanOperation operation, BooleanResult& output) {
    if (const char* error = validate(target)) return error;
    if (const char* error = validate(operand)) return error;
    try {
        const unsigned uv_count = target.corner_uvs1 || operand.corner_uvs1 ? 2 :
                                  target.corner_uvs || operand.corner_uvs ? 1 : 0;
        const bool with_normals = target.corner_normals || operand.corner_normals;
        const uint32_t first_id = manifold::Manifold::ReserveIDs(2);
        manifold::MeshGL64 target_mesh, operand_mesh;
        if (const char* error = make_input(target, first_id, uv_count, with_normals, target_mesh)) return error;
        if (const char* error = make_input(operand, first_id + 1, uv_count, with_normals, operand_mesh)) return error;
        const manifold::Manifold a(target_mesh), b(operand_mesh);
        if (a.Status() != manifold::Manifold::Error::NoError ||
            b.Status() != manifold::Manifold::Error::NoError)
            return "Boolean requires consistently wound closed manifold inputs";
        const auto op = operation == BooleanOperation::Difference ? manifold::OpType::Subtract :
                        operation == BooleanOperation::Union ? manifold::OpType::Add :
                        manifold::OpType::Intersect;
        const manifold::Manifold result = a.Boolean(b, op);
        if (result.Status() != manifold::Manifold::Error::NoError) return "Boolean evaluation failed";
        BooleanResult staged;
        if (const char* error = unpack(result.GetMeshGL64(with_normals ? 0 : -1), first_id, first_id + 1, uv_count, with_normals, staged)) return error;
        output = static_cast<BooleanResult&&>(staged);
        return nullptr;
    } catch (...) {
        return "Boolean geometry allocation or evaluation failed";
    }
}

const char* trim_convex_surface(TriangleSurface surface, const TrimPlane* planes, size_t plane_count,
                                BooleanResult& output) {
    if (const char* error = validate(surface)) return error;
    // Bevel uses bounded face indices. Keep cap identity in faceID while
    // Manifold treats each previously clipped result as a single mesh.
    // Manifold stores provenance in a signed int and reserves negative IDs.
    constexpr uint32_t generated = uint32_t{1} << 30;
    if (surface.faces)
        for (size_t i = 0; i < surface.triangle_count; ++i)
            if (surface.faces[i] >= generated) return "bevel source face index exceeds trim provenance range";
    try {
        const uint32_t id = manifold::Manifold::ReserveIDs(1);
        BooleanResult working;
        for (size_t i = 0; i < plane_count; ++i) {
            manifold::MeshGL64 triangles;
            if (const char* error = make_input(surface,id,0,false,triangles)) return error;
            const manifold::Manifold original(triangles);
            if (original.Status() != manifold::Manifold::Error::NoError)
                return "bevel requires a consistently wound closed mesh";
            const TrimPlane& plane = planes[i];
            const double* n = plane.inward_normal;
            const manifold::Manifold remaining = original.TrimByPlane({n[0],n[1],n[2]},plane.offset);
            if (remaining.Status() != manifold::Manifold::Error::NoError || remaining.IsEmpty())
                return "bevel trim removed the closed solid";
            BooleanResult staged;
            if (const char* error = unpack(remaining.GetMeshGL64(),id,id,0,false,staged,plane.cap_face | generated))
                return error;
            working = static_cast<BooleanResult&&>(staged);
            surface = {working.positions.data(), working.positions.size()/3, working.indices.data(),
                       working.indices.size()/3, working.source_faces.data(), nullptr};
        }
        for (size_t i = 0; i < working.source_faces.size(); ++i) {
            working.source_meshes[i] = (working.source_faces[i] & generated) != 0;
            working.source_faces[i] &= ~generated;
        }
        output = static_cast<BooleanResult&&>(working);
        return nullptr;
    } catch (...) {
        return "bevel trim allocation or evaluation failed";
    }
}

const char* triangulate_planar_patch(const double* positions, const uint32_t* indices,
                                     const uint32_t* loop_offsets, size_t loop_count,
                                     const double normal[3], double tolerance,
                                     lam::ArrayList<uint32_t>& output) {
    try {
        unsigned axis = 0;
        for (unsigned i = 1; i < 3; ++i)
            if (fabs(normal[i]) > fabs(normal[axis])) axis = i;
        const unsigned x = (axis+1)%3, y = (axis+2)%3;
        const double sign = normal[axis] > 0 ? 1 : -1;
        const double* origin = positions+3*indices[0];
        auto project = [&](uint32_t vertex) {
            const double* p = positions+3*vertex;
            return manifold::vec2(p[x]-origin[x],sign*(p[y]-origin[y]));
        };
        manifold::PolygonsIdx contours;
        contours.reserve(loop_count);
        double area = 0;
        double perimeter = 0;
        const auto det = [](manifold::vec2 a, manifold::vec2 b) { return a.x*b.y-a.y*b.x; };
        for (size_t i = 0; i < loop_count; ++i) {
            const uint32_t start = loop_offsets[i], stop = loop_offsets[i+1];
            auto& contour = contours.emplace_back();
            contour.reserve(stop-start);
            manifold::vec2 prev = project(indices[stop-1]);
            for (uint32_t j = start; j < stop; ++j) {
                const auto position = project(indices[j]);
                area += det(prev,position);
                perimeter += linalg::length(position-prev);
                contour.push_back({position,static_cast<int>(indices[j])});
                prev = position;
            }
        }
        const auto triangles = manifold::TriangulateIdx(contours,tolerance,false);
        if (triangles.size() != loop_offsets[loop_count]+2*loop_count-4)
            return "bevel recovered an invalid planar face";
        lam::ArrayList<uint32_t> staged;
        if (!staged.reserve(3*triangles.size())) return "bevel triangulation allocation failed";
        double area_sum = 0;
        for (const auto& tri : triangles) {
            const auto a = project(tri.x), b = project(tri.y), c = project(tri.z);
            const double triangle_area = det(b-a,c-a);
            if (triangle_area <= tolerance*tolerance) return "bevel planar triangulation has a degenerate triangle";
            area_sum += triangle_area;
            if (!staged.append(tri.x) || !staged.append(tri.y) || !staged.append(tri.z))
                return "bevel triangulation allocation failed";
        }
        if (fabs(area-area_sum) > tolerance*perimeter) return "bevel planar triangulation changed the face area";
        output = static_cast<lam::ArrayList<uint32_t>&&>(staged);
        return nullptr;
    } catch (...) {
        return "bevel planar triangulation failed";
    }
}

}  // namespace scene_model
