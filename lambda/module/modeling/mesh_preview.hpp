#pragma once

#include "mesh_boolean.hpp"

namespace scene_model {

struct TriangleDraw {
    lam::ArrayList<double> positions;
    lam::ArrayList<double> normals;
    lam::ArrayList<double> uvs;
    lam::ArrayList<double> uvs1;
};

struct PolygonShading {
    const double* positions;
    size_t vertex_count;
    const uint32_t* corner_vertices;
    const uint32_t* corner_edges;
    size_t corner_count;
    const uint32_t* offsets;
    const uint32_t* smooth_faces;
    size_t face_count;
};

struct SurfaceNormals {
    lam::ArrayList<double> corners;
    lam::ArrayList<double> points;
};

// Use point normals for all-smooth meshes, and separate connected smooth
// corner fans around each vertex when flat and smooth faces coexist.
const char* polygon_normals(PolygonShading mesh, SurfaceNormals& output);

struct MeshRayHit {
    bool hit = false;
    size_t triangle = 0;
    double distance = 0.0;
    double normal[3] = {};
    double weights[3] = {};  // in triangle corner order
};

// Expand triangles in source order. The faces buffer holds material slots
// for drawing. Positions and normals cross from Blender Z-up to Scene Y-up.
const char* draw_triangles(TriangleSurface surface, uint32_t slot, TriangleDraw& output);

// Cast in local coordinates without renormalizing the direction. This
// preserves the caller's distance parameter through an affine transform.
const char* ray_cast_triangles(TriangleSurface surface, const double origin[3],
                               const double direction[3], double limit, MeshRayHit& output);

}  // namespace scene_model
