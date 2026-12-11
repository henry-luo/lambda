#pragma once

#include <stddef.h>
#include <stdint.h>
#include "lib/arraylist.hpp"

namespace scene_model {

constexpr size_t mesh_vertex_limit = 262144;
constexpr size_t mesh_triangle_limit = 524288;

enum class BooleanOperation { Difference, Union, Intersect };

struct TriangleSurface {
    const double* positions;
    size_t vertex_count;
    const uint32_t* indices;
    size_t triangle_count;
    const uint32_t* faces;
    const double* corner_uvs;
    const double* corner_normals = nullptr;
    const double* corner_uvs1 = nullptr;
};

struct BooleanResult {
    lam::ArrayList<double> positions;
    lam::ArrayList<uint32_t> indices;
    lam::ArrayList<uint32_t> source_faces;
    lam::ArrayList<uint8_t> source_meshes;
    lam::ArrayList<double> corner_uvs;
    lam::ArrayList<double> corner_normals;
    lam::ArrayList<double> corner_uvs1;
};

// Input surfaces use target-local coordinates, outward winding and welded
// position indices. Optional UVs are packed in triangle-corner order.
const char* mesh_boolean(TriangleSurface target, TriangleSurface operand,
                         BooleanOperation operation, BooleanResult& output);

struct TrimPlane {
    double inward_normal[3];
    double offset;
    uint32_t cap_face;
};

const char* trim_convex_surface(TriangleSurface surface, const TrimPlane* planes, size_t plane_count,
                                BooleanResult& output);

// Loop offsets are relative to indices. The outer loop follows normal, and
// hole loops have the opposite winding. Returned indices reference positions.
const char* triangulate_planar_patch(const double* positions, const uint32_t* indices,
                                     const uint32_t* loop_offsets, size_t loop_count,
                                     const double normal[3], double tolerance,
                                     lam::ArrayList<uint32_t>& output);

}  // namespace scene_model
