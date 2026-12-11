#pragma once

#include "mesh_boolean.hpp"

namespace scene_model {

constexpr unsigned max_bevel_segments = 32;
constexpr size_t max_bevel_selected_edges = 64;

struct BevelEdge {
    uint32_t a, b;
};

struct PolygonSurface {
    const double* positions;
    size_t vertex_count;
    const uint32_t* corners;
    const uint32_t* offsets;
    size_t face_count;
    size_t corner_count;
    const uint32_t* face_materials = nullptr;
    const double* corner_uvs = nullptr;
    const double* corner_uvs1 = nullptr;
};

struct TriangleEdges {
    lam::ArrayList<uint32_t> endpoints;
    lam::ArrayList<uint32_t> corner_edges;
};

// Give each undirected edge its first encounter index and retain the most
// recent orientation, matching the package's triangle-to-mesh conversion.
const char* mesh_triangle_edges(const uint32_t* indices, size_t count, size_t vertex_count,
                                TriangleEdges& result);

// Width is measured in each incident face. Three-face convex corners support
// all-edge flat and circular profiles. Right-angle solids also support concave
// junctions and circular profiles among selected edges. The result's source_meshes
// lane marks generated strips and junctions with 1 and inset faces with 0.
const char* mesh_bevel(PolygonSurface surface, double width, BooleanResult& output, unsigned segments = 1,
                       bool clamp_overlap = true, const BevelEdge* selected = nullptr, size_t selected_count = 0,
                       bool loop_slide = true);

}  // namespace scene_model
