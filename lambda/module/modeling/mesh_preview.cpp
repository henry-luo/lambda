#include "mesh_preview.hpp"

#include <cmath>

namespace scene_model {
namespace {

struct Vec3 {
    double x, y, z;

    Vec3 operator*(double scale) const { return {x * scale, y * scale, z * scale}; }
    void operator+=(Vec3 other) { x += other.x; y += other.y; z += other.z; }
    Vec3 operator-(Vec3 other) const { return {x - other.x, y - other.y, z - other.z}; }
    Vec3 cross(Vec3 other) const {
        return {y * other.z - z * other.y, z * other.x - x * other.z, x * other.y - y * other.x};
    }
    double dot(Vec3 other) const { return x * other.x + y * other.y + z * other.z; }
};

Vec3 load(const double* values) {
    return {values[0], values[1], values[2]};
}

Vec3 point(TriangleSurface surface, size_t corner) {
    return load(surface.positions + 3 * surface.indices[corner]);
}

Vec3 basis(Vec3 v) {
    return {v.x, v.z, 0.0 - v.y};
}

Vec3 unit_or(Vec3 v, Vec3 fallback) {
    const double length = std::sqrt(v.dot(v));
    return length > 0.0 ? Vec3{v.x / length, v.y / length, v.z / length} : fallback;
}

bool push_vec(lam::ArrayList<double>& output, Vec3 value) {
    return output.append(value.x) && output.append(value.y) && output.append(value.z);
}

bool valid_indices(TriangleSurface surface) {
    if (surface.vertex_count > mesh_vertex_limit || surface.triangle_count > mesh_triangle_limit ||
        (surface.triangle_count && (!surface.positions || !surface.indices))) return false;
    for (size_t i = 0; i < 3 * surface.triangle_count; ++i)
        if (surface.indices[i] >= surface.vertex_count) return false;
    return true;
}

Vec3 newell_edge(Vec3 a, Vec3 b) {
    return {(a.y-b.y)*(a.z+b.z), (a.z-b.z)*(a.x+b.x), (a.x-b.x)*(a.y+b.y)};
}

Vec3 flat_normal(Vec3 a, Vec3 b, Vec3 c) {
    Vec3 normal = newell_edge(a, b);
    normal += newell_edge(b, c);
    normal += newell_edge(c, a);
    return normal;
}

struct FanCorner {
    uint32_t face, next, parent, rank;
};

struct ShadingEdge {
    uint32_t first = UINT32_MAX, second = UINT32_MAX;
    unsigned uses = 0;
};

uint32_t fan_root(lam::ArrayList<FanCorner>& corners, uint32_t corner) {
    while (corners[corner].parent != corner) {
        corners[corner].parent = corners[corners[corner].parent].parent;
        corner = corners[corner].parent;
    }
    return corner;
}

void connect_fans(lam::ArrayList<FanCorner>& corners, uint32_t a, uint32_t b) {
    a = fan_root(corners, a);
    b = fan_root(corners, b);
    if (a == b) return;
    if (corners[a].rank < corners[b].rank) { const uint32_t t = a; a = b; b = t; }
    corners[b].parent = a;
    if (corners[a].rank == corners[b].rank) ++corners[a].rank;
}

Vec3 polygon_point(PolygonShading mesh, uint32_t corner) {
    return load(mesh.positions + 3 * mesh.corner_vertices[corner]);
}

}  // namespace

const char* polygon_normals(PolygonShading mesh, SurfaceNormals& output) {
    constexpr size_t max_corners = 3 * mesh_triangle_limit;
    if (mesh.vertex_count > mesh_vertex_limit || mesh.corner_count > max_corners ||
        mesh.face_count > mesh_triangle_limit || (mesh.vertex_count && !mesh.positions) ||
        (mesh.corner_count && (!mesh.corner_vertices || !mesh.corner_edges)) ||
        !mesh.offsets || mesh.offsets[0] != 0 || mesh.offsets[mesh.face_count] != mesh.corner_count ||
        (mesh.face_count && !mesh.smooth_faces)) return "mesh normals: invalid polygon buffers";

    uint32_t edge_count = 0;
    for (size_t i = 0; i < mesh.corner_count; ++i) {
        if (mesh.corner_vertices[i] >= mesh.vertex_count || mesh.corner_edges[i] >= 2 * max_corners)
            return "mesh normals: invalid corner index";
        if (mesh.corner_edges[i] >= edge_count) edge_count = mesh.corner_edges[i] + 1;
    }
    size_t smooth_count = 0;
    for (size_t face = 0; face < mesh.face_count; ++face) {
        const uint32_t first = mesh.offsets[face], end = mesh.offsets[face + 1];
        if (end > mesh.corner_count || end < first || end - first < 3 || end - first > 256 ||
            mesh.smooth_faces[face] > 1) return "mesh normals: invalid face range or smoothing flag";
        smooth_count += mesh.smooth_faces[face];
    }

    const bool points = smooth_count && smooth_count == mesh.face_count;
    const bool mixed = smooth_count && !points;
    lam::ArrayList<FanCorner> fans;
    if (mixed) {
        lam::ArrayList<ShadingEdge> edges;
        if (!edges.reserve(edge_count) || !fans.reserve(mesh.corner_count))
            return "mesh normals: allocation failed";
        for (uint32_t edge = 0; edge < edge_count; ++edge) edges.append({});
        for (uint32_t face = 0; face < mesh.face_count; ++face) {
            const uint32_t first = mesh.offsets[face], end = mesh.offsets[face + 1];
            for (uint32_t c = first; c < end; ++c) {
                fans.append({face, c + 1 == end ? first : c + 1, c, 0});
                ShadingEdge& edge = edges[mesh.corner_edges[c]];
                if (edge.uses == 0) edge.first = c;
                if (edge.uses == 1) edge.second = c;
                if (edge.uses < 3) ++edge.uses;
            }
        }
        for (const ShadingEdge& edge : edges) {
            if (edge.uses != 2) continue;
            const uint32_t a = edge.first, b = edge.second;
            const uint32_t next_a = fans[a].next, next_b = fans[b].next;
            if (mesh.smooth_faces[fans[a].face] && mesh.smooth_faces[fans[b].face] &&
                mesh.corner_vertices[a] == mesh.corner_vertices[next_b] &&
                mesh.corner_vertices[b] == mesh.corner_vertices[next_a]) {
                connect_fans(fans, a, next_b);
                connect_fans(fans, b, next_a);
            }
        }
    }

    lam::ArrayList<Vec3> sum, face_normals;
    const size_t groups = points ? mesh.vertex_count : mixed ? mesh.corner_count : 0;
    if (!sum.reserve(groups) || !face_normals.reserve(mesh.face_count)) return "mesh normals: allocation failed";
    for (size_t i = 0; i < groups; ++i)
        sum.append(points ? unit_or(load(mesh.positions + 3 * i), {}) : Vec3{});
    if (points) for (size_t i = 0; i < mesh.corner_count; ++i) sum[mesh.corner_vertices[i]] = {};

    for (size_t face = 0; face < mesh.face_count; ++face) {
        const uint32_t first = mesh.offsets[face], end = mesh.offsets[face + 1];
        Vec3 face_normal{};
        for (uint32_t c = first; c < end; ++c)
            face_normal += newell_edge(polygon_point(mesh, c), polygon_point(mesh, c + 1 == end ? first : c + 1));
        face_normal = unit_or(face_normal, {});
        face_normals.append(face_normal);
        if (!mesh.smooth_faces[face]) continue;
        for (uint32_t c = first; c < end; ++c) {
            const Vec3 center = polygon_point(mesh, c);
            const Vec3 a = polygon_point(mesh, c == first ? end - 1 : c - 1) - center;
            const Vec3 b = polygon_point(mesh, c + 1 == end ? first : c + 1) - center;
            const Vec3 cross = a.cross(b);
            const double angle = std::atan2(std::sqrt(cross.dot(cross)), a.dot(b));
            const uint32_t group = points ? mesh.corner_vertices[c] : fan_root(fans, c);
            sum[group] += face_normal * angle;
        }
    }

    for (Vec3& normal : sum) normal = unit_or(normal, {});
    SurfaceNormals staged;
    if (!staged.corners.reserve(mesh.corner_count * 3) || (points && !staged.points.reserve(mesh.vertex_count * 3)))
        return "mesh normals: allocation failed";
    if (points) for (const Vec3& normal : sum) push_vec(staged.points, normal);
    for (size_t face = 0; face < mesh.face_count; ++face) {
        for (uint32_t c = mesh.offsets[face]; c < mesh.offsets[face + 1]; ++c) {
            const Vec3 normal = !mesh.smooth_faces[face] ? face_normals[face]
                : points ? sum[mesh.corner_vertices[c]] : sum[fan_root(fans, c)];
            push_vec(staged.corners, normal);
        }
    }
    output = static_cast<SurfaceNormals&&>(staged);
    return nullptr;
}

const char* draw_triangles(TriangleSurface surface, uint32_t slot, TriangleDraw& output) {
    if (!valid_indices(surface)) return "mesh triangle draw: invalid position index";
    size_t triangles = 0;
    for (size_t i = 0; i < surface.triangle_count; ++i)
        if (!surface.faces || surface.faces[i] == slot) ++triangles;
    if (3 * triangles > mesh_vertex_limit) return "blender: expanded mesh exceeds the render vertex limit";

    TriangleDraw staged;
    if (!staged.positions.reserve(9 * triangles) || !staged.normals.reserve(9 * triangles) ||
        (surface.corner_uvs && !staged.uvs.reserve(6 * triangles)) ||
        (surface.corner_uvs1 && !staged.uvs1.reserve(6 * triangles)))
        return "mesh triangle draw: allocation failed";
    for (size_t face = 0; face < surface.triangle_count; ++face) {
        if (surface.faces && surface.faces[face] != slot) continue;
        const size_t start = face * 3;
        const Vec3 points[] = {point(surface, start), point(surface, start+1), point(surface, start+2)};
        const Vec3 normal = unit_or(basis(flat_normal(points[0], points[1], points[2])), {0.0, 1.0, 0.0});
        for (size_t i = 0; i < 3; ++i) {
            const size_t corner = start + i;
            const Vec3 n = surface.corner_normals
                ? unit_or(basis(load(surface.corner_normals + 3 * corner)), normal) : normal;
            if (!push_vec(staged.positions, basis(points[i])) || !push_vec(staged.normals, n) ||
                (surface.corner_uvs && (!staged.uvs.append(surface.corner_uvs[2 * corner]) ||
                                       !staged.uvs.append(surface.corner_uvs[2 * corner + 1]))) ||
                (surface.corner_uvs1 && (!staged.uvs1.append(surface.corner_uvs1[2 * corner]) ||
                                        !staged.uvs1.append(surface.corner_uvs1[2 * corner + 1]))))
                return "mesh triangle draw: allocation failed";
        }
    }
    output = static_cast<TriangleDraw&&>(staged);
    return nullptr;
}

const char* ray_cast_triangles(TriangleSurface surface, const double origin[3],
                               const double direction[3], double limit, MeshRayHit& output) {
    if (!valid_indices(surface)) return "mesh triangle ray: invalid position index";
    const Vec3 ray_origin = load(origin);
    const Vec3 ray_direction = load(direction);
    MeshRayHit nearest;
    nearest.distance = limit;
    for (size_t face = 0; face < surface.triangle_count; ++face) {
        const size_t corner = face * 3;
        const Vec3 a = point(surface, corner);
        const Vec3 edge1 = point(surface, corner + 1) - a;
        const Vec3 edge2 = point(surface, corner + 2) - a;
        const Vec3 h = ray_direction.cross(edge2);
        const double det = edge1.dot(h);
        if (det == 0.0) continue;
        const Vec3 s = ray_origin - a;
        const double u = s.dot(h) / det;
        if (u < 0.0 || u > 1.0) continue;
        const Vec3 q = s.cross(edge1);
        const double v = ray_direction.dot(q) / det;
        const double distance = edge2.dot(q) / det;
        if (v < 0.0 || u + v > 1.0 || distance < 0.0 || distance > nearest.distance ||
            (nearest.hit && distance == nearest.distance)) continue;
        const Vec3 normal = edge1.cross(edge2);
        nearest = {true, face, distance, {normal.x, normal.y, normal.z}, {1.0-u-v, u, v}};
    }
    output = nearest;
    return nullptr;
}

}  // namespace scene_model
