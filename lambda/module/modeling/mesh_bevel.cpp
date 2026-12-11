#include "mesh_bevel.hpp"

#include "lib/hashmap.h"
#include <float.h>
#include <math.h>

namespace scene_model {
namespace {

struct Vec {
    double x, y, z;
    Vec operator+(Vec b) const { return {x+b.x,y+b.y,z+b.z}; }
    Vec operator-(Vec b) const { return {x-b.x,y-b.y,z-b.z}; }
    Vec operator*(double factor) const { return {x*factor,y*factor,z*factor}; }
    double dot(Vec b) const { return x*b.x+y*b.y+z*b.z; }
    Vec cross(Vec b) const { return {y*b.z-z*b.y,z*b.x-x*b.z,x*b.y-y*b.x}; }
    double length() const { return sqrt(dot(*this)); }
};

Vec read_vec(const double* positions, uint32_t index) {
    const double* p = positions + 3*index;
    return {p[0],p[1],p[2]};
}


struct AffineUV {
    Vec origin, gradient[2];
    double base[2];

    double at(Vec point, unsigned axis) const {
        return base[axis]+gradient[axis].dot(point-origin);
    }
};

const char* read_affine_uv(PolygonSurface surface, const double* coords, double tolerance, AffineUV& uv) {
    uv.origin = read_vec(surface.positions,surface.corners[0]);
    uv.base[0] = coords[0];
    uv.base[1] = coords[1];
    uint32_t basis[3]{};
    Vec span[3]{};
    for (unsigned i = 0; i < 3; ++i) {
        double extent = 0;
        Vec direction{};
        if (i == 1) direction = span[0]*(1/span[0].length());
        if (i == 2) {
            direction = span[0].cross(span[1]);
            direction = direction*(1/direction.length());
        }
        for (uint32_t corner = 1; corner < surface.corner_count; ++corner) {
            const Vec delta = read_vec(surface.positions,surface.corners[corner])-uv.origin;
            double distance;
            if (i == 0) distance = delta.length();
            else if (i == 1) distance = direction.cross(delta).length();
            else distance = fabs(direction.dot(delta));
            if (distance > extent) {
                extent = distance;
                basis[i] = corner;
                span[i] = delta;
            }
        }
        if (extent <= tolerance) return "bevel UV coordinates require a nondegenerate solid";
    }
    const Vec dual[] = {span[1].cross(span[2]),span[2].cross(span[0]),span[0].cross(span[1])};
    const double determinant = span[0].dot(dual[0]);
    if (!isfinite(determinant) || fabs(determinant) <= tolerance*tolerance*tolerance)
        return "bevel UV coordinates require a nondegenerate solid";
    for (unsigned axis = 0; axis < 2; ++axis) {
        Vec gradient{};
        for (unsigned i = 0; i < 3; ++i)
            gradient = gradient+dual[i]*(coords[2*basis[i]+axis]-uv.base[axis]);
        uv.gradient[axis] = gradient*(1/determinant);
    }
    for (uint32_t corner = 0; corner < surface.corner_count; ++corner) {
        const Vec point = read_vec(surface.positions,surface.corners[corner]);
        for (unsigned axis = 0; axis < 2; ++axis) {
            const double authored = coords[2*corner+axis];
            const double expected = uv.at(point,axis);
            const double limit = 4*FLT_EPSILON*fmax(1,fabs(authored-uv.base[axis]));
            if (!isfinite(authored) || !isfinite(expected) || fabs(expected-authored) > limit)
                return "bevel requires a continuous affine corner UV map";
        }
    }
    return nullptr;
}

const char* write_affine_uv(const AffineUV& uv, const BooleanResult& out, lam::ArrayList<double>& coords) {
    if (!coords.reserve(2*out.indices.size())) return "bevel UV allocation failed";
    for (uint32_t vertex : out.indices) {
        const Vec point = read_vec(out.positions.data(),vertex);
        const double u = uv.at(point,0), v = uv.at(point,1);
        if (!isfinite(u) || !isfinite(v)) return "bevel produced a non-finite UV coordinate";
        if (!coords.append(u) || !coords.append(v)) return "bevel UV allocation failed";
    }
    return nullptr;
}

struct HalfEdge {
    uint32_t a, b, corner, next, face;
};

uint64_t halfedge_hash(const void* entry, uint64_t seed0, uint64_t seed1) {
    const auto* edge = static_cast<const HalfEdge*>(entry);
    const uint64_t key = (static_cast<uint64_t>(edge->a) << 32) | edge->b;
    return hashmap_sip(&key, sizeof(key), seed0, seed1);
}

int halfedge_compare(const void* a, const void* b, void*) {
    const auto* first = static_cast<const HalfEdge*>(a);
    const auto* second = static_cast<const HalfEdge*>(b);
    return first->a != second->a || first->b != second->b;
}

struct EdgeTable {
    struct hashmap* map = hashmap_new(sizeof(HalfEdge), 64, 0, 0,
                                      halfedge_hash, halfedge_compare, nullptr, nullptr);
    ~EdgeTable() { if (map) hashmap_free(map); }
    const HalfEdge* find(uint32_t a, uint32_t b) const {
        const HalfEdge key{a,b,0,0,0};
        return static_cast<const HalfEdge*>(hashmap_get(map,&key));
    }
    bool add(HalfEdge edge) {
        if (find(edge.a,edge.b)) return false;
        hashmap_set(map,&edge);
        return !hashmap_oom(map);
    }
};


bool triangle(BooleanResult& out, uint32_t a, uint32_t b, uint32_t c, uint32_t face, bool generated = false) {
    return out.indices.append(a) && out.indices.append(b) && out.indices.append(c) &&
        out.source_faces.append(face) && out.source_meshes.append(generated ? 1 : 0);
}

bool append_vertex(BooleanResult& out, Vec point, uint32_t& index) {
    index = static_cast<uint32_t>(out.positions.size()/3);
    return out.positions.append(point.x) && out.positions.append(point.y) && out.positions.append(point.z);
}

bool quad(BooleanResult& out, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t face) {
    return triangle(out,a,b,c,face,true) && triangle(out,a,c,d,face,true);
}

// The round corner uses three quadrilateral charts over a sphere octant.
// Cap endpoints are shared with the edge strips and each chart seam has one
// vertex index. Work stays bounded by the admitted segment count.
constexpr int max_half_segments = max_bevel_segments / 2;
constexpr double half_pi = 1.57079632679489661923;

struct ProfileArc {
    Vec center, from, to;

    Vec point(int step, int steps) const {
        const double angle = half_pi*step/steps;
        return center+from*cos(angle)+to*sin(angle);
    }
};

struct CornerBoundary {
    ProfileArc sides[3];
    double forward[3][max_half_segments+1]{};
    double backward[3][max_half_segments+1]{};

    Vec point(int side, bool reverse, int step, int steps) const {
        return reverse ? sides[(side+2)%3].point(steps-step,steps) : sides[side].point(step,steps);
    }

    void sample_grid(int source, int target) {
        for (int side = 0; side < 3; ++side) {
            if (source == target) {
                for (int i = 0; i <= source/2; ++i) forward[side][i] = backward[side][i] = i;
                continue;
            }
            double lengths[max_bevel_segments+1]{};
            double requested[max_bevel_segments+1]{};
            for (int i = 1; i <= source; ++i) {
                lengths[i] = lengths[i-1]+(sides[side].point(i,source)-sides[side].point(i-1,source)).length();
            }
            for (int i = 1; i <= target; ++i) {
                requested[i] = requested[i-1]+(sides[side].point(i,target)-sides[side].point(i-1,target)).length();
            }
            int search = 0;
            for (int i = 0; i <= target; ++i) {
                const double distance = requested[i]/requested[target]*lengths[source];
                while (search+1 < source && lengths[search+1] < distance) ++search;
                const double t = search+(distance-lengths[search])/(lengths[search+1]-lengths[search]);
                // A sample at the chart seam belongs to both patches.
                // Clamp roundoff before indexing the two adjacent cells.
                if (i <= target/2) forward[side][i] = fmin(source/2.0,fmax(0,t));
                if (target-i <= target/2)
                    backward[(side+1)%3][target-i] = fmin(source/2.0,fmax(0,source-t));
            }
        }
    }
};

struct CornerGrid {
    int half = 1;
    Vec chart[3][max_half_segments + 1][max_half_segments + 1]{};

    Vec sample(int side, int u, int v) const {
        if (u > half) return chart[(side+1)%3][2*half-u][v];
        if (v > half) return chart[(side+2)%3][u][2*half-v];
        return chart[side][v][u];
    }
};

Vec axis(int number) {
    return {number == 0 ? 1.0 : 0.0, number == 1 ? 1.0 : 0.0, number == 2 ? 1.0 : 0.0};
}

Vec quarter_circle(int from, int to, int step, int steps) {
    const double angle = half_pi*step/steps;
    return axis(from)*cos(angle)+axis(to)*sin(angle);
}

Vec face_center(const CornerGrid& grid, int side, int u, int v) {
    return (grid.sample(side,u,v)+grid.sample(side,u+1,v) +
            grid.sample(side,u,v+1)+grid.sample(side,u+1,v+1))*0.25;
}

Vec interior_sample(const CornerGrid& grid, int side, int u, int v) {
    const int x = u/2, y = v/2;
    if ((u%2) && (v%2)) return face_center(grid,side,x,y);
    if (u%2) return (grid.sample(side,x,y)+grid.sample(side,x+1,y) +
                     face_center(grid,side,x,y-1)+face_center(grid,side,x,y))*0.25;
    if (v%2) return (grid.sample(side,x,y)+grid.sample(side,x,y+1) +
                     face_center(grid,side,x-1,y)+face_center(grid,side,x,y))*0.25;
    return {};
}

void refine_corner(CornerGrid& grid, const CornerBoundary* boundary = nullptr) {
    const auto arc = [boundary](int side, bool reverse, int step, int steps) {
        const int other = (side+(reverse ? 2 : 1))%3;
        return boundary ? boundary->point(side,reverse,step,steps) : quarter_circle(side,other,step,steps);
    };
    CornerGrid corrected = grid;
    const int half = grid.half;
    const int next_half = half*2;
    // Inverse boundary smoothing compensates for shrinkage of the interior
    // stencils. The published arc is restored after the subdivision step.
    for (int side = 0; side < 3; ++side) {
        for (int i = 1; i <= half; ++i) {
            const Vec p = arc(side,false,i,2*half);
            const Vec neighbors = arc(side,false,i-1,2*half)+
                                  arc(side,false,i+1,2*half);
            corrected.chart[side][0][i] = p+(p*2-neighbors)*(1.0/6);
        }
    }
    // Each incoming half arc is the reflected outgoing half arc of its
    // neighbor. Its endpoints are the neighboring face axes and midpoint.
    for (int side = 0; side < 3; ++side) {
        for (int i = 1; i <= half; ++i) {
            const Vec p = arc(side,true,i,2*half);
            const Vec neighbors = arc(side,true,i-1,2*half)+
                                  arc(side,true,i+1,2*half);
            corrected.chart[side][i][0] = p+(p*2-neighbors)*(1.0/6);
        }
    }
    grid.half = next_half;
    for (int side = 0; side < 3; ++side) {
        for (int i = 0; i <= next_half; i += 2) {
            grid.chart[side][0][i] = corrected.chart[side][0][i/2];
            grid.chart[side][i][0] = corrected.chart[side][i/2][0];
        }
    }
    for (int side = 0; side < 3; ++side) {
        for (int i = 1; i < next_half; i += 2) {
            const Vec forward = arc(side,false,i,2*next_half);
            const Vec backward = arc(side,true,i,2*next_half);
            grid.chart[side][0][i] = forward +
                (forward*2-grid.chart[side][0][i-1]-grid.chart[side][0][i+1])*(1.0/6);
            grid.chart[side][i][0] = backward +
                (backward*2-grid.chart[side][i-1][0]-grid.chart[side][i+1][0])*(1.0/6);
        }
        for (int v = 1; v <= next_half; ++v)
            for (int u = 1; u <= next_half; ++u)
                if (u%2 || v%2) grid.chart[side][v][u] = interior_sample(corrected,side,u,v);
    }
    // Update existing regular vertices using the corrected edge and face
    // points. Next to a profile this incorporates the analytic odd samples.
    for (int side = 0; side < 3; ++side) {
        for (int v = 2; v <= next_half; v += 2) {
            for (int u = 2; u <= next_half; u += 2) {
                if (u == next_half && v == next_half) continue;
                const Vec axial = grid.sample(side,u-1,v)+grid.sample(side,u+1,v)+
                                  grid.sample(side,u,v-1)+grid.sample(side,u,v+1);
                const Vec corner = grid.sample(side,u-1,v-1)+grid.sample(side,u+1,v-1)+
                                   grid.sample(side,u-1,v+1)+grid.sample(side,u+1,v+1);
                grid.chart[side][v][u] = axial*0.25+(corrected.chart[side][v/2][u/2]-corner*0.25)*0.25;
            }
        }
    }
    // Levin–Sabin correction for the valence-three central corner. The
    // coefficient solves the cubic for cos(pi/3); its root is the golden ratio.
    const double phi = (1+sqrt(5.0))/2;
    const double gamma = (0.5*phi-0.5)/(phi*phi*(0.5*phi+1));
    Vec center{}, faces{};
    for (int side = 0; side < 3; ++side) {
        center = center+grid.chart[side][next_half-1][next_half];
        faces = faces+grid.chart[side][next_half-1][next_half-1];
    }
    center = center*(1.0/3)+(corrected.chart[0][half][half]-faces*(1.0/3))*gamma;
    for (int side = 0; side < 3; ++side) {
        grid.chart[side][next_half][next_half] = center;
        for (int i = 0; i <= next_half; ++i) {
            grid.chart[side][0][i] = arc(side,false,i,2*next_half);
            grid.chart[side][i][0] = arc(side,true,i,2*next_half);
        }
    }
}

CornerGrid make_octant(unsigned segments) {
    CornerGrid grid;
    const double seed = (segments > 2 ? 1.4 : 1.0)/sqrt(3.0);
    for (int side = 0; side < 3; ++side) {
        grid.chart[side][0][0] = axis(side);
        grid.chart[side][0][1] = quarter_circle(side,(side+1)%3,1,2);
        grid.chart[side][1][0] = quarter_circle(side,(side+2)%3,1,2);
        grid.chart[side][1][1] = {seed,seed,seed};
    }
    while (2*grid.half < static_cast<int>(segments)) refine_corner(grid);
    return grid;
}

Vec sample_corner(const CornerGrid& grid, int side, double x, double y) {
    const int ix = static_cast<int>(x), iy = static_cast<int>(y);
    const double fx = x-ix, fy = y-iy;
    const int right = fx == 0 ? ix : ix+1, lower = fy == 0 ? iy : iy+1;
    const Vec top = grid.sample(side,ix,iy)*(1-fx)+grid.sample(side,right,iy)*fx;
    const Vec bottom = grid.sample(side,ix,lower)*(1-fx)+grid.sample(side,right,lower)*fx;
    return top*(1-fy)+bottom*fy;
}

double circular_center_weight(unsigned segments) {
    // The circular profile uses a segment-dependent central control point
    // for mixed convex and concave junctions. The low counts are calibrated
    // by Blender's reference patch, with separate even and odd fits above 11.
    constexpr double weights[] = {0.559,0.642,0.551,0.646,0.624,0.646,0.619,0.647,0.639,0.647};
    if (segments <= 11) return weights[segments-2];
    return segments%2 ? 0.57575+0.000152*segments : 0.5987-0.000003*segments;
}

CornerGrid make_corner_grid(CornerBoundary& boundary, const Vec vertices[3], Vec original, unsigned segments) {
    CornerGrid grid;
    const Vec centroid = (vertices[0]+vertices[1]+vertices[2])*(1.0/3);
    const Vec seed = centroid+(original-centroid)*circular_center_weight(segments);
    for (int side = 0; side < 3; ++side) {
        grid.chart[side][0][0] = vertices[side];
        grid.chart[side][0][1] = boundary.point(side,false,1,2);
        grid.chart[side][1][0] = boundary.point(side,true,1,2);
        grid.chart[side][1][1] = seed;
    }
    do {
        refine_corner(grid,&boundary);
    } while (2*grid.half < static_cast<int>(segments));
    boundary.sample_grid(2*grid.half,segments);
    return grid;
}

bool round_corner(const CornerGrid& grid, BooleanResult& out, Vec original, const uint32_t corners[3],
                  const uint32_t faces[3], unsigned segments, lam::ArrayList<uint32_t>& strips,
                  const uint32_t* strip_keys = nullptr, const CornerBoundary* boundary = nullptr) {
    const int half = segments/2;
    const bool odd = segments%2;
    const Vec a = read_vec(out.positions.data(),corners[0]);
    const Vec b = read_vec(out.positions.data(),corners[1]);
    const Vec c = read_vec(out.positions.data(),corners[2]);
    const Vec center = (a+b+c-original)*0.5;
    const Vec basis[] = {a-center,b-center,c-center};
    uint32_t ids[3][max_half_segments+1][max_half_segments+1]{};
    for (int side = 0; side < 3; ++side) {
        ids[side][0][0] = corners[side];
        for (int v = 0; v <= half; ++v) {
            for (int u = 0; u <= half; ++u) {
                if ((u == 0 && v == 0) || (!odd && v == half && (u != half || side != 0))) continue;
                Vec point;
                if (boundary) {
                    point = sample_corner(grid,side,boundary->forward[side][u],boundary->backward[side][v]);
                } else {
                    const Vec d = sample_corner(grid,side,double(2*grid.half*u)/segments,double(2*grid.half*v)/segments);
                    const Vec n = d*(1/d.length());
                    point = center+basis[0]*n.x+basis[1]*n.y+basis[2]*n.z;
                }
                if (!append_vertex(out,point,ids[side][v][u])) return false;
            }
        }
    }
    if (!odd) {
        for (int side = 0; side < 3; ++side) {
            for (int i = 0; i < half; ++i) ids[side][half][i] = ids[(side+2)%3][i][half];
            ids[side][half][half] = ids[0][half][half];
        }
    }
    for (int side = 0; side < 3; ++side) {
        const int next = (side+1)%3;
        for (unsigned i = 0; i <= segments; ++i) {
            const uint32_t key = strip_keys ? strip_keys[side] : corners[side];
            strips[key*(segments+1)+i] =
                i <= static_cast<unsigned>(half) ? ids[side][0][i] : ids[next][segments-i][0];
        }
        for (int v = 0; v < half; ++v) {
            for (int u = 0; u < half; ++u) {
                if (!quad(out,ids[side][v][u+1],ids[side][v+1][u+1],ids[side][v+1][u],ids[side][v][u],faces[side]))
                    return false;
            }
            if (odd && !quad(out,ids[side][v+1][half],ids[side][v][half],
                             ids[next][half][v],ids[next][half][v+1],faces[side]))
                return false;
        }
    }
    return !odd || triangle(out,ids[0][half][half],ids[1][half][half],ids[2][half][half],faces[0],true);
}

struct PlanarFaces {
    lam::ArrayList<double> positions;
    lam::ArrayList<uint32_t> corners, offsets, source_faces, original_to_vertex;
    lam::ArrayList<uint32_t> patch_offsets, ring_patch;
    lam::ArrayList<Vec> normals;

    bool empty() const { return source_faces.empty(); }

    PolygonSurface surface() const {
        return {positions.data(), positions.size()/3, corners.data(), offsets.data(), source_faces.size(), corners.size()};
    }

    bool has_holes() const { return source_faces.size() != normals.size(); }
};

uint32_t patch_root(lam::ArrayList<uint32_t>& parents, uint32_t face) {
    uint32_t root = face;
    while (parents[root] != root) root = parents[root];
    while (parents[face] != root) {
        const uint32_t child = face;
        face = parents[face];
        parents[child] = root;
    }
    return root;
}

const char* recover_planar_faces(PolygonSurface surface, double tolerance, PlanarFaces& planar) {
    EdgeTable edges;
    lam::ArrayList<HalfEdge> halfedges;
    lam::ArrayList<Vec> normals;
    lam::ArrayList<uint32_t> parents, opposite;
    if (!edges.map || !halfedges.reserve(surface.corner_count) || !normals.reserve(surface.face_count) ||
        !parents.reserve(surface.face_count) || !opposite.reserve(surface.corner_count))
        return "bevel allocation failed";
    for (uint32_t face = 0; face < surface.face_count; ++face) {
        const uint32_t start = surface.offsets[face], stop = surface.offsets[face+1];
        if (start > stop || stop > surface.corner_count || stop-start < 3 || stop-start > 256)
            return "bevel has an invalid polygon boundary";
        const Vec origin = read_vec(surface.positions,surface.corners[start]);
        Vec area{};
        for (uint32_t i = start+1; i+1 < stop; ++i) {
            const Vec a = read_vec(surface.positions,surface.corners[i])-origin;
            const Vec b = read_vec(surface.positions,surface.corners[i+1])-origin;
            area = area+a.cross(b);
        }
        const double length = area.length();
        if (!isfinite(length) || length <= tolerance*tolerance) return "bevel has a degenerate polygon";
        const Vec n = area*(1/length);
        if (!normals.append(n) || !parents.append(face)) return "bevel allocation failed";
        for (uint32_t i = start; i < stop; ++i) {
            const uint32_t next = i+1 == stop ? start : i+1;
            const uint32_t a = surface.corners[i], b = surface.corners[next];
            if (fabs(n.dot(read_vec(surface.positions,a)-origin)) > tolerance)
                return "bevel requires planar polygons";
            if (a == b || !edges.add({a,b,i,next,face}) || !halfedges.append({a,b,i,next,face}))
                return "bevel requires unique directed edges";
        }
    }
    bool merge = false;
    for (const auto& edge : halfedges) {
        const HalfEdge* other = edges.find(edge.b,edge.a);
        if (!other) return "bevel requires closed edges";
        if (!opposite.append(other->corner)) return "bevel allocation failed";
        if (edge.a > edge.b) continue;
        const Vec a = normals[edge.face], b = normals[other->face];
        if (a.dot(b) <= 0 || a.cross(b).length() > 1e-10) continue;
        if (surface.face_materials && surface.face_materials[edge.face] != surface.face_materials[other->face])
            return "fixed-offset bevel requires one material per connected planar face";
        const uint32_t first = patch_root(parents,edge.face), second = patch_root(parents,other->face);
        if (first == second) continue;
        parents[first > second ? first : second] = first > second ? second : first;
        merge = true;
    }
    if (!merge) return nullptr;

    lam::ArrayList<uint32_t> counts, neighbors[2];
    lam::ArrayList<uint32_t> patch_edges, next_in_patch;
    lam::ArrayList<uint8_t> visited, boundary;
    for (size_t i = 0; i < surface.vertex_count; ++i)
        if (!counts.append(0) || !neighbors[0].append(UINT32_MAX) || !neighbors[1].append(UINT32_MAX) ||
            !planar.original_to_vertex.append(UINT32_MAX)) return "bevel allocation failed";
    for (size_t i = 0; i < surface.face_count; ++i)
        if (!patch_edges.append(UINT32_MAX)) return "bevel allocation failed";
    for (const auto& edge : halfedges) {
        const HalfEdge& other = halfedges[opposite[edge.corner]];
        const uint32_t patch = patch_root(parents,edge.face);
        const bool retained = patch != patch_root(parents,other.face);
        if (!boundary.append(retained) || !visited.append(false) ||
            !next_in_patch.append(retained ? patch_edges[patch] : UINT32_MAX)) return "bevel allocation failed";
        if (!retained) continue;
        patch_edges[patch] = edge.corner;
        if (counts[edge.a] < 2) neighbors[counts[edge.a]][edge.a] = edge.b;
        ++counts[edge.a];
    }
    for (uint32_t v = 0; v < surface.vertex_count; ++v) {
        if (counts[v] == 0) continue;
        const Vec p = read_vec(surface.positions,v);
        if (counts[v] == 2) {
            const Vec a = read_vec(surface.positions,neighbors[0][v])-p;
            const Vec b = read_vec(surface.positions,neighbors[1][v])-p;
            if (a.dot(b) < 0 && a.cross(b).length() <= tolerance*(a.length()+b.length())) continue;
        }
        planar.original_to_vertex[v] = planar.positions.size()/3;
        if (!planar.positions.append(p.x) || !planar.positions.append(p.y) || !planar.positions.append(p.z))
            return "bevel allocation failed";
    }

    // Walk only the boundary of each connected planar patch. An internal edge
    // leads to the next triangle in the same patch, never to the bevel kernel.
    for (uint32_t patch = 0; patch < surface.face_count; ++patch) {
        if (patch_root(parents,patch) != patch) continue;
        if (patch_edges[patch] == UINT32_MAX) return "bevel encountered a planar component without a boundary";
        if (!planar.patch_offsets.append(planar.source_faces.size()) || !planar.normals.append(normals[patch]))
            return "bevel allocation failed";
        for (uint32_t start = patch_edges[patch]; start != UINT32_MAX; start = next_in_patch[start]) {
            if (visited[start]) continue;
            const uint32_t offset = planar.corners.size();
            uint32_t edge = start;
            do {
                if (visited[edge]) return "bevel recovered an invalid planar boundary";
                visited[edge] = true;
                const uint32_t vertex = planar.original_to_vertex[halfedges[edge].a];
                if (vertex != UINT32_MAX && !planar.corners.append(vertex)) return "bevel allocation failed";
                edge = halfedges[edge].next;
                size_t traversed = 0;
                while (!boundary[edge]) {
                    edge = halfedges[opposite[edge]].next;
                    if (++traversed > halfedges.size()) return "bevel recovered a disconnected planar corner";
                }
            } while (edge != start);
            const size_t count = planar.corners.size()-offset;
            if (count < 3 || count > 256) return "bevel planar boundary exceeds the polygon limits";
            if (!planar.offsets.append(offset) || !planar.source_faces.append(patch) ||
                !planar.ring_patch.append(planar.normals.size()-1)) return "bevel allocation failed";
        }
    }
    if (!planar.offsets.append(planar.corners.size()) || !planar.patch_offsets.append(planar.source_faces.size()))
        return "bevel allocation failed";
    return nullptr;
}

bool bevels_edge(const EdgeTable* selection, uint32_t a, uint32_t b) {
    return !selection || selection->find(a < b ? a : b,a < b ? b : a);
}

const char* inset_faces(PolygonSurface s, double& width, double tolerance, bool clamp_overlap,
                        const EdgeTable* selection, const PlanarFaces* planar, EdgeTable& edges,
                        lam::ArrayList<HalfEdge>& halfedges, lam::ArrayList<Vec>& normals,
                        lam::ArrayList<uint32_t>& counts, lam::ArrayList<uint32_t>& first,
                        BooleanResult& out, lam::ArrayList<Vec>& motion, bool& concave) {
    if (!motion.reserve(s.corner_count)) return "bevel allocation failed";
    double overlap = INFINITY;
    for (uint32_t face = 0; face < s.face_count; ++face) {
        const uint32_t start = s.offsets[face], stop = s.offsets[face+1];
        if (start > stop || stop > s.corner_count || stop-start < 3 || stop-start > 256)
            return "bevel has an invalid polygon boundary";
        const Vec origin = read_vec(s.positions,s.corners[start]);
        Vec normal{};
        for (uint32_t i = start+1; i+1 < stop; ++i)
            normal = normal + (read_vec(s.positions,s.corners[i])-origin).cross(
                              read_vec(s.positions,s.corners[i+1])-origin);
        const double area = normal.length();
        if (area <= tolerance*tolerance) return "bevel has a degenerate polygon";
        normal = planar ? planar->normals[planar->ring_patch[face]] : normal*(1.0/area);
        if (!normals.append(normal)) return "bevel allocation failed";
        for (uint32_t vertex = 0; vertex < s.vertex_count && !concave; ++vertex) {
            if (normal.dot(read_vec(s.positions,vertex)-origin) > tolerance) concave = true;
        }
        double offset_rate[256];
        for (uint32_t i = start; i < stop; ++i) {
            const uint32_t next = i+1 == stop ? start : i+1;
            offset_rate[i-start] = bevels_edge(selection,s.corners[i],s.corners[next]) ? 1.0 : 0.0;
        }
        for (uint32_t i = start; i < stop; ++i) {
            const uint32_t before = i == start ? stop-1 : i-1;
            const uint32_t after = i+1 == stop ? start : i+1;
            const uint32_t vertex = s.corners[i];
            const Vec p = read_vec(s.positions,vertex);
            const Vec incoming = p-read_vec(s.positions,s.corners[before]);
            const Vec outgoing = read_vec(s.positions,s.corners[after])-p;
            const double first_length = incoming.length(), second_length = outgoing.length();
            const double turn = incoming.cross(outgoing).dot(normal);
            if (fabs(normal.dot(p-origin)) > tolerance || first_length <= tolerance ||
                second_length <= tolerance || fabs(turn) <= tolerance*tolerance)
                return "bevel requires planar polygons without straight boundary corners";
            if (turn < 0) concave = true;
            const Vec n0 = normal.cross(incoming)*(1.0/first_length);
            const Vec n1 = normal.cross(outgoing)*(1.0/second_length);
            const double rate0 = offset_rate[before-start], rate1 = offset_rate[i-start];
            const double cosine = n0.dot(n1);
            const double determinant = 1-cosine*cosine;
            if (1+cosine <= 1e-12 || (rate0 != rate1 && determinant <= 1e-12))
                return "bevel encountered a degenerate vertex miter";
            const Vec velocity = rate0 == rate1 ? (n0+n1)*(rate0/(1+cosine)) :
                (n0*(rate0-rate1*cosine)+n1*(rate1-rate0*cosine))*(1/determinant);
            if (!motion.append(velocity)) return "bevel allocation failed";
            // The corner must stay on the inside of every other moving inset line.
            for (uint32_t j = start; j < stop && !concave; ++j) {
                if (j == before || j == i) continue;
                const uint32_t next = j+1 == stop ? start : j+1;
                const Vec a = read_vec(s.positions,s.corners[j]);
                const Vec direction = read_vec(s.positions,s.corners[next])-a;
                const double length = direction.length();
                if (length <= tolerance) return "bevel requires nonzero polygon edges";
                const Vec inward = normal.cross(direction)*(1.0/length);
                const double closing = offset_rate[j-start]-inward.dot(velocity);
                if (closing <= 1e-12) continue;
                const double limit = inward.dot(p-a)/closing;
                if (limit < overlap) overlap = limit;
            }
            const HalfEdge edge{vertex,s.corners[after],i,after,face};
            if (!edges.add(edge) || !halfedges.append(edge))
                return "bevel requires unique directed edges";
            if (counts[vertex]++ == 0) first[vertex] = i;
        }
    }
    if (concave) return nullptr;
    if (width >= overlap) {
        if (!clamp_overlap || overlap <= tolerance) return "bevel width collapses an inset face";
        // Retain distinct corners and nonzero triangles at the collapse boundary.
        width = overlap*(1.0-FLT_EPSILON);
    }
    if (!selection) {
        if (!out.positions.reserve(s.corner_count*3)) return "bevel allocation failed";
        for (uint32_t i = 0; i < s.corner_count; ++i) {
            uint32_t index;
            if (!append_vertex(out,read_vec(s.positions,s.corners[i])+motion[i]*width,index))
                return "bevel allocation failed";
        }
    }
    for (uint32_t face = 0; face < s.face_count; ++face) {
        const uint32_t start = s.offsets[face], stop = s.offsets[face+1];
        for (uint32_t i = start+1; i+1 < stop; ++i) {
            if (selection) {
                if (!triangle(out,s.corners[start],s.corners[i],s.corners[i+1],face))
                    return "bevel allocation failed";
            } else {
                const Vec origin = read_vec(out.positions.data(),start);
                const Vec a = read_vec(out.positions.data(),i)-origin;
                const Vec b = read_vec(out.positions.data(),i+1)-origin;
                if (a.cross(b).dot(normals[face]) <= tolerance*tolerance)
                    return "bevel width collapses an inset face";
                if (!triangle(out,start,i,i+1,face)) return "bevel allocation failed";
            }
        }
    }
    return nullptr;
}

struct MovingCorner {
    Vec position, velocity;
    uint32_t index;

    Vec at(double width) const { return position+velocity*width; }
};

// During a linear offset an edge can vanish or a moving corner can reach
// a nonincident edge. The first such event bounds the original topology.
double polygon_overlap(const MovingCorner* polygon, const uint32_t* rings, size_t ring_count,
                       Vec normal, double tolerance) {
    double limit = INFINITY;
    for (size_t ring = 0; ring < ring_count; ++ring) {
        const uint32_t start = rings[ring], stop = rings[ring+1];
        for (uint32_t i = start; i < stop; ++i) {
            const uint32_t j = i+1 == stop ? start : i+1;
            const auto& a = polygon[i];
            const auto& b = polygon[j];
            const Vec edge = b.position-a.position, rate = b.velocity-a.velocity;
            const double length = edge.length();
            const double rate_length = rate.length();
            if (length <= tolerance && rate_length <= 1e-10) return 0;
            const Vec along = length > tolerance ? edge*(1/length) : rate*(1/rate_length);
            const Vec side = normal.cross(along);
            const double change = along.dot(rate);
            if (length > tolerance && change < -1e-10) {
                const double collapse = -length/change;
                if (collapse < limit) limit = collapse;
            }
            for (uint32_t k = rings[0]; k < rings[ring_count]; ++k) {
                if (k == i || k == j) continue;
                const Vec relative = polygon[k].position-a.position;
                const Vec relative_rate = polygon[k].velocity-a.velocity;
                const double normal_rate = side.dot(relative_rate);
                if (fabs(normal_rate) <= 1e-10) continue;
                const double collision = -side.dot(relative)/normal_rate;
                if (collision <= tolerance || collision >= limit) continue;
                const double distance = along.dot(relative+relative_rate*collision);
                const double span = length+change*collision;
                if (distance >= -tolerance && distance <= span+tolerance) limit = collision;
            }
        }
    }
    return limit;
}

bool triangulate_face(BooleanResult& out, const MovingCorner* polygon, size_t count,
                      Vec normal, double area_tolerance, uint32_t face) {
    lam::ArrayList<uint32_t> remaining;
    if (!remaining.reserve(count)) return false;
    for (size_t i = 0; i < count; ++i)
        if (!remaining.append(polygon[i].index)) return false;
    while (remaining.size() > 3) {
        bool found = false;
        for (size_t i = 0; i < remaining.size(); ++i) {
            const uint32_t a = remaining[(i+remaining.size()-1)%remaining.size()];
            const uint32_t b = remaining[i];
            const uint32_t c = remaining[(i+1)%remaining.size()];
            const Vec p = read_vec(out.positions.data(),a), q = read_vec(out.positions.data(),b);
            const Vec r = read_vec(out.positions.data(),c);
            if ((q-p).cross(r-p).dot(normal) <= area_tolerance) continue;
            bool inside = false;
            for (uint32_t v : remaining) {
                if (v == a || v == b || v == c) continue;
                const Vec t = read_vec(out.positions.data(),v);
                if ((q-p).cross(t-p).dot(normal) >= -area_tolerance &&
                    (r-q).cross(t-q).dot(normal) >= -area_tolerance &&
                    (p-r).cross(t-r).dot(normal) >= -area_tolerance) {
                    inside = true;
                    break;
                }
            }
            if (inside) continue;
            if (!triangle(out,a,b,c,face)) return false;
            remaining.remove(i);
            found = true;
            break;
        }
        if (!found) return false;
    }
    const Vec a = read_vec(out.positions.data(),remaining[0]);
    const Vec b = read_vec(out.positions.data(),remaining[1]);
    const Vec c = read_vec(out.positions.data(),remaining[2]);
    return (b-a).cross(c-a).dot(normal) > area_tolerance &&
        triangle(out,remaining[0],remaining[1],remaining[2],face);
}

const char* validate_component_winding(PolygonSurface surface, const EdgeTable& edges,
                                       const lam::ArrayList<HalfEdge>& halfedges, const PlanarFaces* planar,
                                       double tolerance) {
    lam::ArrayList<uint8_t> visited;
    lam::ArrayList<uint32_t> queue;
    if (!visited.reserve(surface.face_count) || !queue.reserve(surface.face_count)) return "bevel allocation failed";
    for (size_t i = 0; i < surface.face_count; ++i)
        if (!visited.append(0)) return "bevel allocation failed";
    for (uint32_t first = 0; first < surface.face_count; ++first) {
        if (visited[first]) continue;
        visited[first] = true;
        queue.clear();
        if (!queue.append(first)) return "bevel allocation failed";
        const Vec origin = read_vec(surface.positions,surface.corners[surface.offsets[first]]);
        double volume = 0;
        for (size_t j = 0; j < queue.size(); ++j) {
            const uint32_t face = queue[j];
            const uint32_t start = surface.offsets[face], stop = surface.offsets[face+1];
            const Vec a = read_vec(surface.positions,surface.corners[start])-origin;
            for (uint32_t i = start+1; i+1 < stop; ++i) {
                const Vec b = read_vec(surface.positions,surface.corners[i])-origin;
                const Vec c = read_vec(surface.positions,surface.corners[i+1])-origin;
                volume += a.dot(b.cross(c));
            }
            if (planar) {
                const uint32_t patch = planar->ring_patch[face];
                for (uint32_t other = planar->patch_offsets[patch]; other < planar->patch_offsets[patch+1]; ++other) {
                    if (visited[other]) continue;
                    visited[other] = true;
                    if (!queue.append(other)) return "bevel allocation failed";
                }
            }
            for (uint32_t i = start; i < stop; ++i) {
                const auto& edge = halfedges[i];
                const uint32_t neighbor = edges.find(edge.b,edge.a)->face;
                if (visited[neighbor]) continue;
                visited[neighbor] = true;
                if (!queue.append(neighbor)) return "bevel allocation failed";
            }
        }
        if (volume <= tolerance*tolerance*tolerance) return "bevel requires outward-wound closed components";
    }
    return nullptr;
}

const char* bevel_junctions(PolygonSurface surface, double width, double tolerance, bool clamp_overlap,
                            unsigned segments, const PlanarFaces* planar, bool right_angle_only,
                            const EdgeTable* selection, size_t selected_count, const EdgeTable& edges,
                            const lam::ArrayList<HalfEdge>& halfedges, const lam::ArrayList<Vec>& normals,
                            const lam::ArrayList<uint32_t>& counts, const lam::ArrayList<uint32_t>& first,
                            const lam::ArrayList<Vec>& motion, BooleanResult& output) {
    lam::ArrayList<uint32_t> degree, adjacent, point_index, rings, arc_offset, arc_indices, strips;
    lam::ArrayList<uint8_t> straight_junction;
    lam::ArrayList<MovingCorner> points, polygons;
    for (size_t i = 0; i < surface.vertex_count; ++i) {
        if (counts[i] != 3) return "this bevel profile requires three incident faces per vertex";
        if (!degree.append(0) || !straight_junction.append(false)) return "bevel allocation failed";
    }
    for (size_t i = 0; i < surface.corner_count; ++i) {
        if (!adjacent.append(UINT32_MAX) || !point_index.append(UINT32_MAX))
            return "bevel allocation failed";
    }
    size_t found = 0;
    for (const auto& edge : halfedges) {
        const HalfEdge* opposite = edges.find(edge.b,edge.a);
        if (!opposite) return "bevel requires closed edges";
        const double cosine = fabs(normals[edge.face].dot(normals[opposite->face]));
        if (cosine > 1.0-1e-10) return "bevel requires distinct non-coplanar faces";
        if (right_angle_only && cosine > 1e-10) return "this bevel profile requires right-angle edges";
        adjacent[edge.next] = opposite->corner;
        if (edge.a < edge.b && bevels_edge(selection,edge.a,edge.b)) {
            ++degree[edge.a];
            ++degree[edge.b];
            ++found;
        }
    }
    if (selection && found != selected_count) return "bevel selected edge does not exist";
    if (const char* error = validate_component_winding(surface,edges,halfedges,planar,tolerance)) return error;

    if (segments > 1) {
        const size_t width = segments/2+1;
        const size_t cap_vertices = 3*width*width;
        const size_t cap_triangles = 6*width*width+1;
        size_t vertex_bound = 0, triangle_bound = surface.corner_count+2*found*segments;
        for (uint32_t count : degree) {
            if (count == 3) {
                vertex_bound += cap_vertices;
                triangle_bound += cap_triangles;
            } else {
                vertex_bound += count ? segments+1 : 1;
                if (count == 1) triangle_bound += segments-1;
            }
        }
        if (vertex_bound > mesh_vertex_limit || triangle_bound > mesh_triangle_limit)
            return "rounded bevel exceeds the mesh size limit";
        if (!strips.reserve(surface.corner_count*(segments+1))) return "bevel allocation failed";
        for (size_t i = 0; i < surface.corner_count*(segments+1); ++i)
            if (!strips.append(UINT32_MAX)) return "bevel allocation failed";
    }
    for (uint32_t vertex = 0; vertex < surface.vertex_count; ++vertex) {
        if (segments > 1 && !arc_offset.append(arc_indices.size())) return "bevel allocation failed";
        const uint32_t a = first[vertex], b = adjacent[a], c = adjacent[b];
        if (a == b || a == c || b == c || adjacent[c] != a) return "bevel corner is disconnected";
        const uint32_t local[] = {a,b,c};
        const Vec position = read_vec(surface.positions,vertex);
        // Coincident corners on an unselected edge share a single point.
        const uint32_t start = points.size();
        uint32_t clipped = UINT32_MAX;
        uint32_t unselected = UINT32_MAX;
        Vec miter_velocity{};
        if (degree[vertex] == 2) {
            for (uint32_t corner : local) {
                const auto& across = halfedges[adjacent[corner]];
                if (bevels_edge(selection,across.a,across.b)) continue;
                unselected = corner;
                miter_velocity = (motion[corner]+motion[adjacent[corner]])*0.5;
                break;
            }
            if (unselected == UINT32_MAX) return "bevel encountered an inconsistent corner junction";
            straight_junction[vertex] = miter_velocity.length() <= 1e-10;
        }
        for (uint32_t corner : local) {
            const Vec velocity = unselected != UINT32_MAX && (corner == unselected || corner == adjacent[unselected])
                ? miter_velocity : motion[corner];
            // The third face at a single selected edge receives a clipped corner.
            if (degree[vertex] == 1 && velocity.length() <= 1e-10) {
                clipped = corner;
                continue;
            }
            uint32_t index = start;
            while (index < points.size() && (points[index].velocity-velocity).length() > 1e-10) ++index;
            if (index == points.size() && !points.append({position,velocity,index})) return "bevel allocation failed";
            point_index[corner] = index;
        }
        const uint32_t count = degree[vertex];
        const uint32_t expected = count ? (count == 3 ? 3 : 2) : 1;
        if (points.size()-start != expected) return "bevel encountered an inconsistent corner junction";
        if (segments == 1 || count == 0 || count == 3) continue;
        const uint32_t skipped = count == 1 ? clipped : unselected;
        if (skipped == UINT32_MAX) return "bevel encountered an inconsistent profile endpoint";
        const uint32_t first_side = adjacent[skipped], second_side = adjacent[first_side];
        const uint32_t begin = point_index[first_side], end = point_index[second_side];
        const Vec u = points[begin].velocity, v = points[end].velocity;
        const ProfileArc arc{u+v,v*(-1),u*(-1)};
        // Opposite bends meet on the unselected edge at the original corner.
        // Their common transition follows a chord instead of an elliptical arc.
        const bool straight = straight_junction[vertex];
        if (!arc_indices.append(begin)) return "bevel allocation failed";
        for (unsigned i = 1; i < segments; ++i) {
            const Vec velocity = straight ? u+(v-u)*(double(i)/segments) : arc.point(i,segments);
            const uint32_t index = points.size();
            if (!points.append({position,velocity,index}) || !arc_indices.append(index))
                return "bevel allocation failed";
        }
        if (!arc_indices.append(end)) return "bevel allocation failed";
        const uint32_t offset = arc_offset[vertex];
        for (unsigned i = 0; i <= segments; ++i) {
            strips[first_side*(segments+1)+i] = arc_indices[offset+i];
            if (count == 2) strips[second_side*(segments+1)+i] = arc_indices[offset+segments-i];
        }
    }

    for (uint32_t face = 0; face < surface.face_count; ++face) {
        const uint32_t start = polygons.size();
        if (!rings.append(start)) return "bevel allocation failed";
        for (uint32_t i = surface.offsets[face]; i < surface.offsets[face+1]; ++i) {
            if (point_index[i] != UINT32_MAX) {
                if (!polygons.append(points[point_index[i]])) return "bevel allocation failed";
            } else if (segments == 1) {
                const uint32_t first_side = adjacent[i], second_side = adjacent[first_side];
                if (!polygons.append(points[point_index[first_side]]) ||
                    !polygons.append(points[point_index[second_side]])) return "bevel allocation failed";
            } else {
                const uint32_t arc = arc_offset[surface.corners[i]];
                for (unsigned j = 0; j <= segments; ++j)
                    if (!polygons.append(points[arc_indices[arc+j]])) return "bevel allocation failed";
            }
        }
    }
    if (!rings.append(polygons.size())) return "bevel allocation failed";
    const uint32_t patch_count = planar ? planar->normals.size() : surface.face_count;
    double overlap = INFINITY;
    for (uint32_t patch = 0; patch < patch_count; ++patch) {
        const uint32_t start = planar ? planar->patch_offsets[patch] : patch;
        const uint32_t stop = planar ? planar->patch_offsets[patch+1] : patch+1;
        const double limit = polygon_overlap(polygons.data(),rings.data()+start,stop-start,normals[start],tolerance);
        if (limit < overlap) overlap = limit;
    }
    if (width >= overlap) {
        if (!clamp_overlap || overlap <= tolerance) return "bevel width collapses an inset face";
        width = overlap*(1.0-FLT_EPSILON);
    }

    BooleanResult out;
    for (const auto& point : points) {
        uint32_t index;
        if (!append_vertex(out,point.at(width),index)) return "bevel allocation failed";
    }
    for (uint32_t patch = 0; patch < patch_count; ++patch) {
        const uint32_t start = planar ? planar->patch_offsets[patch] : patch;
        const uint32_t stop = planar ? planar->patch_offsets[patch+1] : patch+1;
        if (stop == start+1) {
            if (!triangulate_face(out,polygons.data()+rings[start],rings[stop]-rings[start],normals[start],
                                  tolerance*tolerance,start))
                return "bevel produced an invalid inset polygon";
            continue;
        }
        lam::ArrayList<uint32_t> indices, offsets, triangles;
        if (!indices.reserve(rings[stop]-rings[start]) || !offsets.reserve(stop-start+1))
            return "bevel allocation failed";
        for (uint32_t ring = start; ring <= stop; ++ring)
            if (!offsets.append(rings[ring]-rings[start])) return "bevel allocation failed";
        for (uint32_t i = rings[start]; i < rings[stop]; ++i)
            if (!indices.append(polygons[i].index)) return "bevel allocation failed";
        const Vec n = normals[start];
        const double normal[] = {n.x,n.y,n.z};
        if (const char* error = triangulate_planar_patch(out.positions.data(),indices.data(),offsets.data(),
                                                        stop-start,normal,tolerance,triangles)) return error;
        for (size_t i = 0; i < triangles.size(); i += 3)
            if (!triangle(out,triangles[i],triangles[i+1],triangles[i+2],start)) return "bevel allocation failed";
    }
    const CornerGrid octant = make_octant(segments);
    for (uint32_t vertex = 0; vertex < surface.vertex_count; ++vertex) {
        if (degree[vertex] != 3) continue;
        const uint32_t a = first[vertex], b = adjacent[a], c = adjacent[b];
        const uint32_t keys[3] = {a,b,c};
        const uint32_t points[3] = {point_index[a],point_index[b],point_index[c]};
        const uint32_t faces[3] = {halfedges[a].face,halfedges[b].face,halfedges[c].face};
        if (segments == 1) {
            if (!triangle(out,points[0],points[1],points[2],faces[0],true)) return "bevel allocation failed";
            continue;
        }
        const Vec original = read_vec(surface.positions,vertex);
        Vec vertices[3];
        for (int i = 0; i < 3; ++i) vertices[i] = read_vec(out.positions.data(),points[i]);
        double angles = 0;
        bool patch_octant = true;
        for (int side = 0; side < 3; ++side) {
            const Vec n = normals[faces[side]], m = normals[faces[(side+1)%3]];
            const double angle = atan2(n.cross(m).length(),n.dot(m));
            const Vec edge = read_vec(surface.positions,halfedges[keys[(side+1)%3]].b)-original;
            angles += n.cross(m).dot(edge) > 0 ? angle : -angle;
            if (angle <= half_pi/2 || angle >= 3*half_pi/2) patch_octant = false;
        }
        if (patch_octant && fabs(fabs(angles)-3*half_pi) <= half_pi/2) {
            if (!round_corner(octant,out,original,points,faces,segments,strips,keys)) return "bevel allocation failed";
        } else {
            CornerBoundary boundary;
            for (int side = 0; side < 3; ++side) {
                const int next = (side+1)%3;
                const Vec u = vertices[side]-original, v = vertices[next]-original;
                const Vec edge = read_vec(surface.positions,halfedges[keys[next]].b)-original;
                const Vec along = edge*(1/edge.length());
                // Fit a circular profile in the cross section and lift it into
                // the miter plane determined by the two face endpoints.
                const Vec arc_center = original+u+v-along*(0.5*(u+v).dot(along));
                boundary.sides[side] = {arc_center,vertices[side]-arc_center,vertices[next]-arc_center};
            }
            const CornerGrid grid = make_corner_grid(boundary,vertices,original,segments);
            if (!round_corner(grid,out,original,points,faces,segments,strips,keys,&boundary))
                return "bevel allocation failed";
        }
    }
    for (const auto& edge : halfedges) {
        if (edge.a > edge.b || !bevels_edge(selection,edge.a,edge.b)) continue;
        const HalfEdge* opposite = edges.find(edge.b,edge.a);
        // A strip ending at the chord between opposite bends is twisted. Use
        // the other diagonal so its triangulation follows the junction.
        const bool alternate = straight_junction[edge.a] != straight_junction[edge.b];
        const auto strip_quad = [&](uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
            return alternate ? quad(out,b,c,d,a,edge.face) : quad(out,a,b,c,d,edge.face);
        };
        if (segments == 1) {
            if (!strip_quad(point_index[edge.next],point_index[edge.corner],
                            point_index[opposite->next],point_index[opposite->corner]))
                return "bevel allocation failed";
        } else {
            const uint32_t* at_a = strips.data()+opposite->next*(segments+1);
            const uint32_t* at_b = strips.data()+edge.next*(segments+1);
            if (at_a[0] == UINT32_MAX || at_b[0] == UINT32_MAX)
                return "bevel encountered an incomplete edge profile";
            for (unsigned i = 0; i < segments; ++i)
                if (!strip_quad(at_b[i],at_a[segments-i],at_a[segments-i-1],at_b[i+1]))
                    return "bevel allocation failed";
        }
    }
    output = static_cast<BooleanResult&&>(out);
    return nullptr;
}

struct SelectedCorner {
    Vec normal;
    uint32_t degree;
    uint32_t face;
};

const char* bevel_selected(PolygonSurface surface, double width, const EdgeTable& selection,
                           size_t selected_count, const EdgeTable& edges, const lam::ArrayList<HalfEdge>& halfedges,
                           const lam::ArrayList<Vec>& normals, const lam::ArrayList<uint32_t>& incident_counts,
                           const BooleanResult& authored, BooleanResult& out) {
    lam::ArrayList<TrimPlane> planes;
    lam::ArrayList<SelectedCorner> corners;
    if (!planes.reserve(selected_count*2) || !corners.reserve(surface.vertex_count)) return "bevel allocation failed";
    for (size_t i = 0; i < surface.vertex_count; ++i)
        if (!corners.append({{},0,UINT32_MAX})) return "bevel allocation failed";
    for (const auto& edge : halfedges) {
        if (edge.a > edge.b || !selection.find(edge.a,edge.b)) continue;
        const HalfEdge* opposite = edges.find(edge.b,edge.a);
        if (!opposite) return "bevel selected edge must belong to two faces";
        const Vec a = normals[edge.face], b = normals[opposite->face];
        if (fabs(a.dot(b)) > 1e-10) return "selected-edge bevel requires perpendicular incident faces";
        const Vec face_sum = (a+b)*(-1);
        const Vec n = face_sum*(1/sqrt(2.0));
        const Vec point = read_vec(surface.positions,edge.a);
        const uint32_t face = edge.face < opposite->face ? edge.face : opposite->face;
        if (!planes.append({{n.x,n.y,n.z},n.dot(point)+width/sqrt(2.0),face}))
            return "bevel allocation failed";
        const uint32_t endpoints[] = {edge.a,edge.b};
        for (uint32_t v : endpoints) {
            SelectedCorner& corner = corners[v];
            corner.normal = corner.normal+face_sum;
            ++corner.degree;
            if (face < corner.face) corner.face = face;
        }
    }
    if (planes.size() != selected_count) return "bevel selected edge does not exist";
    for (uint32_t v = 0; v < surface.vertex_count; ++v) {
        const auto& corner = corners[v];
        if (corner.degree <= 2) continue;
        if (corner.degree != 3 || incident_counts[v] != 3)
            return "bevel requires a three-face junction where more than two selected edges meet";
        // Three strips meet a planar triangular miter through the inset corner
        // of each incident face. Their inward normals sum to the miter normal.
        const Vec n = corner.normal*(1/corner.normal.length());
        const Vec point = read_vec(surface.positions,v);
        if (!planes.append({{n.x,n.y,n.z},n.dot(point)+2*width/sqrt(3.0),corner.face}))
            return "bevel allocation failed";
    }
    const TriangleSurface input{surface.positions,surface.vertex_count,authored.indices.data(),
        authored.indices.size()/3,authored.source_faces.data(),nullptr};
    return trim_convex_surface(input,planes.data(),planes.size(),out);
}

const char* bevel_surface(PolygonSurface surface, double width, double tolerance, BooleanResult& output,
                          unsigned segments, bool clamp_overlap, const BevelEdge* selected, size_t selected_count,
                          const PlanarFaces* planar) {
    EdgeTable edges;
    lam::ArrayList<HalfEdge> halfedges;
    lam::ArrayList<Vec> normals;
    lam::ArrayList<uint32_t> counts, first;
    if (!edges.map) return "bevel allocation failed";
    for (size_t i = 0; i < surface.vertex_count; ++i)
        if (!counts.append(0) || !first.append(UINT32_MAX)) return "bevel allocation failed";
    EdgeTable selection;
    const EdgeTable* selection_ptr = nullptr;
    if (selected_count) {
        if (!selection.map) return "bevel allocation failed";
        for (size_t i = 0; i < selected_count; ++i) {
            const auto edge = selected[i];
            if (edge.a == edge.b || edge.a >= surface.vertex_count || edge.b >= surface.vertex_count)
                return "bevel has invalid selected edge endpoints";
            const uint32_t a = edge.a < edge.b ? edge.a : edge.b;
            const uint32_t b = edge.a < edge.b ? edge.b : edge.a;
            if (!selection.add({a,b,0,0,0})) return "bevel selected edges are repeated";
        }
        selection_ptr = &selection;
    }
    BooleanResult out;
    lam::ArrayList<Vec> motion;
    bool concave = planar && planar->has_holes();
    if (const char* error = inset_faces(surface,width,tolerance,clamp_overlap,selection_ptr,planar,edges,halfedges,normals,counts,first,out,motion,concave))
        return error;
    bool oblique = false;
    if (!concave && !selection_ptr && segments > 1) {
        for (const auto& edge : halfedges) {
            const HalfEdge* opposite = edges.find(edge.b,edge.a);
            if (!opposite) return "bevel requires closed edges";
            if (fabs(normals[edge.face].dot(normals[opposite->face])) > 1e-10) {
                oblique = true;
                break;
            }
        }
    }
    if (oblique || concave || (selected_count && segments > 1)) {
        return bevel_junctions(surface,width,tolerance,clamp_overlap,segments,planar,!oblique,
                               selection_ptr,selected_count,edges,halfedges,normals,counts,first,motion,output);
    }
    if (selection_ptr)
        return bevel_selected(surface,width,selection,selected_count,edges,halfedges,normals,counts,out,output);
    lam::ArrayList<uint32_t> successor, corner_face, strips;
    for (size_t i = 0; i < surface.corner_count; ++i)
        if (!successor.append(UINT32_MAX) || !corner_face.append(UINT32_MAX))
            return "bevel allocation failed";
    for (const auto& edge : halfedges) {
        const HalfEdge* opposite = edges.find(edge.b,edge.a);
        if (!opposite || normals[edge.face].dot(normals[opposite->face]) > 1.0-1e-10)
            return "bevel needs distinct non-coplanar faces at each closed edge";
        corner_face[edge.corner] = edge.face;
        if (edge.a > edge.b) continue;
        successor[opposite->next] = edge.corner;
        successor[edge.next] = opposite->corner;
    }
    if (segments > 1) {
        const size_t cap_vertices = 3 * (segments/2+1) * (segments/2+1);
        const size_t cap_triangles = 6 * (segments/2+1) * (segments/2+1) + 1;
        if (surface.vertex_count*cap_vertices > mesh_vertex_limit ||
            surface.vertex_count*cap_triangles+surface.corner_count*segments > mesh_triangle_limit)
            return "rounded bevel exceeds the mesh size limit";
        if (!strips.reserve(surface.corner_count*(segments+1))) return "bevel allocation failed";
        for (size_t i = 0; i < surface.corner_count*(segments+1); ++i)
            if (!strips.append(UINT32_MAX)) return "bevel allocation failed";
    }
    const CornerGrid grid = make_octant(segments);
    for (uint32_t i = 0; i < surface.vertex_count; ++i) {
        if (counts[i] != 3) return "bevel requires three incident faces per vertex";
        const uint32_t a = first[i], b = successor[a];
        if (b == UINT32_MAX || b == a) return "bevel corner is disconnected";
        const uint32_t c = successor[b];
        if (c == UINT32_MAX || c == a || c == b || successor[c] != a)
            return "bevel corner is disconnected";
        if (segments == 1) {
            if (!triangle(out,a,b,c,corner_face[a],true)) return "bevel allocation failed";
            continue;
        }
        const uint32_t corners[] = {a,b,c}, faces[] = {corner_face[a],corner_face[b],corner_face[c]};
        if (!round_corner(grid,out,read_vec(surface.positions,i),corners,faces,segments,strips))
            return "bevel allocation failed";
    }
    for (const auto& edge : halfedges) {
        if (edge.a > edge.b) continue;
        const HalfEdge* opposite = edges.find(edge.b,edge.a);
        if (segments == 1) {
            if (!quad(out,edge.next,edge.corner,opposite->next,opposite->corner,edge.face))
                return "bevel allocation failed";
        } else {
            const uint32_t* at_a = strips.data()+opposite->next*(segments+1);
            const uint32_t* at_b = strips.data()+edge.next*(segments+1);
            for (unsigned i = 0; i < segments; ++i)
                if (!quad(out,at_b[i],at_a[segments-i],at_a[segments-i-1],at_b[i+1],edge.face))
                    return "bevel allocation failed";
        }
    }
    output = static_cast<BooleanResult&&>(out);
    return nullptr;
}

}  // namespace

const char* mesh_triangle_edges(const uint32_t* indices, size_t count, size_t vertex_count,
                                TriangleEdges& result) {
    if (vertex_count > mesh_vertex_limit || count > 3 * mesh_triangle_limit || count % 3 ||
        (count && !indices)) return "mesh triangle edges: invalid buffer size";
    TriangleEdges staged;
    if (count) {
        EdgeTable edge_ids;
        if (!edge_ids.map || !staged.corner_edges.reserve(count))
            return "mesh triangle edges: allocation failed";
        for (size_t corner = 0; corner < count; ++corner) {
            const uint32_t a = indices[corner], b = indices[corner % 3 == 2 ? corner - 2 : corner + 1];
            if (a >= vertex_count || b >= vertex_count)
                return "mesh triangle edges: vertex index is out of range";
            const uint32_t low = a < b ? a : b, high = a < b ? b : a;
            const HalfEdge* existing = edge_ids.find(low, high);
            const uint32_t id = existing ? existing->corner : static_cast<uint32_t>(staged.endpoints.size() / 2);
            if (existing) {
                staged.endpoints[2 * id] = a;
                staged.endpoints[2 * id + 1] = b;
            } else if (!edge_ids.add({low, high, id, 0, 0}) ||
                       !staged.endpoints.append(a) || !staged.endpoints.append(b)) {
                return "mesh triangle edges: allocation failed";
            }
            if (!staged.corner_edges.append(id)) return "mesh triangle edges: allocation failed";
        }
    }
    result = static_cast<TriangleEdges&&>(staged);
    return nullptr;
}

const char* mesh_bevel(PolygonSurface surface, double width, BooleanResult& output, unsigned segments,
                       bool clamp_overlap, const BevelEdge* selected, size_t selected_count, bool loop_slide) {
    if (selected_count > max_bevel_selected_edges || (selected_count && !selected))
        return "bevel expects at most 64 selected edges";
    if (segments < 1 || segments > max_bevel_segments) return "bevel supports one to 32 segments";
    if (!isfinite(width) || width <= 0) return "bevel width must be finite and positive";
    if (surface.vertex_count < 4 || surface.face_count < 4 ||
        surface.vertex_count > 4096 || surface.face_count > 4096 || surface.corner_count > 12288)
        return "bevel expects a bounded polygonal solid";
    if (!surface.positions || !surface.corners || !surface.offsets || surface.corner_count < 3 ||
        surface.offsets[0] != 0 || surface.offsets[surface.face_count] != surface.corner_count)
        return "bevel input is missing polygon buffers";
    double scale = 0.0;
    const Vec origin = read_vec(surface.positions,0);
    for (uint32_t i = 0; i < surface.vertex_count; ++i) {
        const double length = (read_vec(surface.positions,i)-origin).length();
        if (!isfinite(length)) return "bevel has a non-finite vertex";
        if (length > scale) scale = length;
    }
    for (size_t i = 0; i < surface.corner_count; ++i)
        if (surface.corners[i] >= surface.vertex_count) return "bevel vertex index is out of range";
    const double tolerance = scale*1e-10;
    if (width <= tolerance) return "bevel width is below the mesh precision limit";
    AffineUV uv[2]{};
    const double* uv_layers[] = {surface.corner_uvs, surface.corner_uvs1};
    for (unsigned layer = 0; layer < 2; ++layer) {
        if (!uv_layers[layer]) continue;
        if (segments != 1) return "bevel corner UV transfer supports one segment";
        if (const char* error = read_affine_uv(surface,uv_layers[layer],tolerance,uv[layer])) return error;
    }
    PlanarFaces planar;
    if (!loop_slide) {
        if (const char* error = recover_planar_faces(surface,tolerance,planar)) return error;
    }
    PolygonSurface geometry = surface;
    BevelEdge remapped[max_bevel_selected_edges];
    if (!planar.empty()) {
        for (size_t i = 0; i < selected_count; ++i) {
            const auto edge = selected[i];
            if (edge.a >= surface.vertex_count || edge.b >= surface.vertex_count)
                return "bevel has invalid selected edge endpoints";
            remapped[i] = {planar.original_to_vertex[edge.a], planar.original_to_vertex[edge.b]};
            if (remapped[i].a == UINT32_MAX || remapped[i].b == UINT32_MAX)
                return "selected edge has no endpoint on the recovered planar boundary";
        }
        selected = remapped;
        geometry = planar.surface();
    }
    BooleanResult staged;
    if (const char* error = bevel_surface(geometry,width,tolerance,staged,segments,clamp_overlap,
                                          selected,selected_count,planar.empty() ? nullptr : &planar)) return error;
    if (!planar.empty())
        for (uint32_t& face : staged.source_faces) face = planar.source_faces[face];
    lam::ArrayList<double>* output_layers[] = {&staged.corner_uvs, &staged.corner_uvs1};
    for (unsigned layer = 0; layer < 2; ++layer) {
        if (!uv_layers[layer]) continue;
        if (const char* error = write_affine_uv(uv[layer],staged,*output_layers[layer])) return error;
    }
    output = static_cast<BooleanResult&&>(staged);
    return nullptr;
}

}  // namespace scene_model
