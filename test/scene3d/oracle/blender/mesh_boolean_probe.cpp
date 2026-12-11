#include "mesh_bevel.hpp"
#include "mesh_preview.hpp"
#include "lib/polygon_tessellation.hpp"
#include <assert.h>
#include <math.h>

using namespace scene_model;

struct Box {
    double positions[24];
    double uvs[72];
    static constexpr uint32_t indices[] = {
        3,2,1, 3,1,0, 4,5,6, 4,6,7, 0,1,5, 0,5,4,
        1,2,6, 1,6,5, 2,3,7, 2,7,6, 3,0,4, 3,4,7
    };
    Box(double x, double y, double z, double offset = 0) {
        const double xyz[] = {-x,-y,-z, x,-y,-z, x,y,-z, -x,y,-z, -x,-y,z, x,-y,z, x,y,z, -x,y,z};
        for (size_t i = 0; i < 24; ++i) positions[i] = xyz[i] + (i % 3 == 0 ? offset : 0);
        for (size_t i = 0; i < 36; ++i) {
            uvs[2*i] = positions[3*indices[i]];
            uvs[2*i+1] = positions[3*indices[i]+1];
        }
    }
    TriangleSurface input(bool with_uvs = true) const {
        return {positions, 8, indices, 12, nullptr, with_uvs ? uvs : nullptr};
    }
};

static double volume(const BooleanResult& result) {
    double sum = 0;
    for (size_t i = 0; i < result.indices.size(); i += 3) {
        const double* a = &result.positions[3*result.indices[i]];
        const double* b = &result.positions[3*result.indices[i+1]];
        const double* c = &result.positions[3*result.indices[i+2]];
        sum += a[0]*(b[1]*c[2]-b[2]*c[1]) + a[1]*(b[2]*c[0]-b[0]*c[2]) + a[2]*(b[0]*c[1]-b[1]*c[0]);
    }
    return sum / 6;
}

static void concave_bevel_probe() {
    double positions[] = {
        0,0,0, 3,0,0, 3,1,0, 1,1,0, 1,3,0, 0,3,0,
        0,0,2, 3,0,2, 3,1,2, 1,1,2, 1,3,2, 0,3,2
    };
    uint32_t corners[] = {
        5,4,3,2,1,0, 6,7,8,9,10,11, 0,1,7,6, 1,2,8,7,
        2,3,9,8, 3,4,10,9, 4,5,11,10, 5,0,6,11
    };
    const uint32_t offsets[] = {0,6,12,16,20,24,28,32,36};
    const PolygonSurface prism{positions,12,corners,offsets,8,36};
    const struct {
        size_t count, vertices;
        BevelEdge edges[3];
        double volume, clamped;
    } profiles[] = {
        {0,36,{},9.760417,6.666667},
        {1,14,{{3,9}},10.015625,14.0},
        {2,16,{{3,9},{1,7}},10.0,10.0},
        {3,17,{{3,9},{2,3},{3,4}},9.983073,8.333333},
    };
    // Rotate and translate the authored geometry while preserving right angles.
    for (size_t i = 0; i < 12; ++i) {
        const double x = positions[3*i], y = positions[3*i+1];
        positions[3*i] = 7+0.6*x-0.8*y;
        positions[3*i+1] = 2+0.8*x+0.6*y;
        positions[3*i+2] -= 3;
    }
    BooleanResult out, validated;
    for (const auto& profile : profiles) {
        assert(!mesh_bevel(prism,.125,out,1,true,profile.edges,profile.count));
        assert(out.positions.size()/3 == profile.vertices);
        assert(fabs(volume(out)-profile.volume)<2e-6);
        assert(!mesh_bevel(prism,4,out,1,true,profile.edges,profile.count));
        assert(out.positions.size()/3 == profile.vertices);
        assert(fabs(volume(out)-profile.clamped)<2e-6);
        const TriangleSurface surface{out.positions.data(),out.positions.size()/3,out.indices.data(),out.indices.size()/3,
            out.source_faces.data(),nullptr};
        assert(!mesh_boolean(surface,{},BooleanOperation::Union,validated));
        assert(!validated.indices.empty());
    }
    assert(mesh_bevel(prism,4,out,1,false));
    const BevelEdge notch[] = {{3,9}};
    assert(!mesh_bevel(prism,.125,out,32,true,notch,1));
    assert(out.positions.size()/3 == 76);
    assert(fabs(volume(out)-10.006716)<2e-6);
    const TriangleSurface rounded{out.positions.data(),out.positions.size()/3,out.indices.data(),out.indices.size()/3,
        out.source_faces.data(),nullptr};
    assert(!mesh_boolean(rounded,{},BooleanOperation::Union,validated));
    const BevelEdge mixed[] = {{3,9},{1,7}};
    assert(!mesh_bevel(prism,.125,out,8,true,mixed,2));
    assert(out.positions.size()/3 == 44 && fabs(volume(out)-10)<2e-6);
    const struct {
        size_t count;
        BevelEdge edges[3];
        size_t vertices[3];
        double volume[3];
    } junctions[] = {
        {0,{}, {84,732,9804}, {9.857559,9.892667,9.894925}},
        {3,{{3,9},{8,9},{9,10}}, {24,96,924}, {9.990184,9.992684,9.992837}},
        {2,{{3,9},{8,9}}, {18,36,108}, {9.997491,9.999367,9.999842}},
        {2,{{0,1},{0,5}}, {18,36,108}, {9.972844,9.979603,9.980039}},
    };
    const unsigned segments[] = {2,8,32};
    for (const auto& junction : junctions) {
        for (size_t i = 0; i < 3; ++i) {
            assert(!mesh_bevel(prism,.125,out,segments[i],true,junction.edges,junction.count));
            assert(out.positions.size()/3 == junction.vertices[i]);
            assert(fabs(volume(out)-junction.volume[i])<2e-6);
            const TriangleSurface surface{out.positions.data(),out.positions.size()/3,out.indices.data(),
                out.indices.size()/3,out.source_faces.data(),nullptr};
            assert(!mesh_boolean(surface,{},BooleanOperation::Union,validated));
            assert(!validated.indices.empty());
        }
    }
    assert(!mesh_bevel(prism,.75,out,4,true));
    assert(fabs(volume(out)-8.300674)<2e-6);
    assert(!mesh_bevel(prism,4,out,1,true,profiles[3].edges,profiles[3].count));
    for (size_t f = 0; f < 8; ++f) {
        for (uint32_t i = offsets[f], j = offsets[f+1]-1; i < j; ++i, --j) {
            const uint32_t saved = corners[i];
            corners[i] = corners[j];
            corners[j] = saved;
        }
    }
    assert(mesh_bevel(prism,.125,out));
    assert(fabs(volume(out)-8.333333)<2e-6);
}

static TriangleSurface triangles(const BooleanResult& mesh) {
    return {mesh.positions.data(),mesh.positions.size()/3,mesh.indices.data(),mesh.indices.size()/3,
        mesh.source_faces.data(),nullptr};
}

static void reverse_stack_probe() {
    const Box bracket(2,1,.5);
    const struct {
        double shift, expected, clamped;
        size_t vertices;
        bool second;
    } cases[] = {
        {0,6.956250,5.796001,48,false},
        {1.2,6.956250,6.849000,48,false},
        {1.9,7.292917,6.296000,48,false},
        {3.0,7.791667,5.166667,24,false},
        {-1.0,6.120833,5.241666,72,true},
    };
    for (const auto& c : cases) {
        const Box cutter(.5,.4,2,c.shift), second(.5,.4,2,1);
        BooleanResult cut, bevel, validated, next;
        assert(!mesh_boolean(bracket.input(false),cutter.input(false),BooleanOperation::Difference,cut));
        if (c.second) {
            assert(!mesh_boolean(triangles(cut),second.input(false),BooleanOperation::Difference,next));
            cut = static_cast<BooleanResult&&>(next);
        }
        lam::ArrayList<uint32_t> offsets;
        for (uint32_t i = 0; i <= cut.indices.size(); i += 3) assert(offsets.append(i));
        const PolygonSurface drilled{cut.positions.data(),cut.positions.size()/3,cut.indices.data(),offsets.data(),
            cut.indices.size()/3,cut.indices.size()};
        assert(!mesh_bevel(drilled,.125,bevel,1,true,nullptr,0,false));
        assert(fabs(volume(bevel)-c.expected)<2e-6 && bevel.positions.size()/3 == c.vertices);
        assert(!mesh_boolean(triangles(bevel),{},BooleanOperation::Union,validated));
        assert(!mesh_bevel(drilled,.75,bevel,1,true,nullptr,0,false));
        assert(fabs(volume(bevel)-c.clamped)<2e-6);
        assert(mesh_bevel(drilled,.75,bevel,1,false,nullptr,0,false));
        assert(fabs(volume(bevel)-c.clamped)<2e-6);
        if (c.shift != 0) continue;
        const unsigned counts[] = {2,3,4,8,32};
        const size_t vertices[] = {112,192,304,976,13072};
        const double volumes[] = {7.056174,7.074387,7.084653,7.091930,7.094127};
        for (size_t i = 0; i < 5; ++i) {
            assert(!mesh_bevel(drilled,.125,bevel,counts[i],true,nullptr,0,false));
            assert(fabs(volume(bevel)-volumes[i])<.0018 && bevel.positions.size()/3 == vertices[i]);
            assert(!mesh_boolean(triangles(bevel),{},BooleanOperation::Union,validated));
        }
    }
    // Coplanar groups with different material names require an explicit
    // transfer rule before they can participate in fixed-offset bevel.
    const uint32_t triangle_offsets[] = {0,3,6,9,12,15,18,21,24,27,30,33,36};
    const uint32_t materials[] = {0,1,0,0,0,0,0,0,0,0,0,0};
    const PolygonSurface mixed{bracket.positions,8,Box::indices,triangle_offsets,12,36,materials};
    BooleanResult out;
    assert(mesh_bevel(mixed,.125,out,1,true,nullptr,0,false));
}

static void oblique_bevel_probe() {
    const uint32_t corners[] = {0,2,1,0,1,3,1,2,3,2,0,3};
    const uint32_t offsets[] = {0,3,6,9,12};
    const struct { double points[12]; double volumes[3]; } tetrahedra[] = {
        {{-2,-1,-.5, 2,-1,-.5, 0,1,-.5, 0,0,1}, {1.933788,1.949656,1.950568}},
        {{0,0,0, 3,0,0, 0,2,0, 0,0,1}, {.946089,.958720,.959416}},
        {{1,1,1, -1,-1,1, -1,1,-1, 1,-1,-1}, {2.596984,2.613608,2.614522}}
    };
    const unsigned segments[] = {2,8,32};
    const size_t vertices[] = {28,244,3268};
    for (const auto& shape : tetrahedra) {
        const PolygonSurface surface{shape.points,4,corners,offsets,4,12};
        for (size_t i = 0; i < 3; ++i) {
            BooleanResult out, validated;
            assert(!mesh_bevel(surface,.125,out,segments[i]));
            assert(out.positions.size()/3 == vertices[i]);
            assert(fabs(volume(out)-shape.volumes[i])<.00008);
            assert(!mesh_boolean(triangles(out),{},BooleanOperation::Union,validated));
            assert(!validated.indices.empty());
        }
    }
}

static void triangle_edges_probe() {
    const uint32_t triangles[] = {0,1,2, 1,0,3};
    const uint32_t endpoints[] = {1,0, 1,2, 2,0, 0,3, 3,1};
    const uint32_t corner_edges[] = {0,1,2, 0,3,4};
    TriangleEdges topology;
    assert(!mesh_triangle_edges(triangles,6,4,topology));
    assert(topology.endpoints.size() == 10 && topology.corner_edges.size() == 6);
    for (size_t i = 0; i < 10; ++i) assert(topology.endpoints[i] == endpoints[i]);
    for (size_t i = 0; i < 6; ++i) assert(topology.corner_edges[i] == corner_edges[i]);
    assert(mesh_triangle_edges(triangles,5,4,topology));
    assert(mesh_triangle_edges(triangles,6,3,topology));
    assert(topology.endpoints.size() == 10 && topology.corner_edges.size() == 6);
    assert(!mesh_triangle_edges(nullptr,0,0,topology));
    assert(topology.endpoints.empty() && topology.corner_edges.empty());
}

static void triangle_preview_probe() {
    const double positions[] = {0,0,0, 1,0,0, 1,1,0, 0,1,0};
    const uint32_t indices[] = {0,1,2, 0,2,3};
    const uint32_t materials[] = {0,1};
    const double uvs[] = {0,0, 1,0, 1,1, 0.2,0.3, 0.8,0.9, 0,1};
    const double normals[] = {0,0,1, 0,0,1, 0,0,1, 2,0,0, 0,0,0, 0,0,3};
    const double uvs1[] = {.1,.2, .3,.4, .5,.6, .7,.8, .1,.3, .5,.7};
    TriangleSurface surface{positions,4,indices,2,materials,uvs,normals,uvs1};
    TriangleDraw draw;
    assert(!draw_triangles(surface,1,draw));
    assert(draw.positions.size() == 9 && draw.normals.size() == 9 && draw.uvs.size() == 6);
    const double expected[] = {0,0,0, 1,0,-1, 0,0,-1};
    for (size_t i = 0; i < 9; ++i) assert(draw.positions[i] == expected[i]);
    assert(draw.uvs1.size() == 6);
    for (size_t i = 0; i < 6; ++i) {
        assert(draw.uvs[i] == uvs[i+6]);
        assert(draw.uvs1[i] == uvs1[i+6]);
    }
    assert(draw.normals[0] == 1 && draw.normals[1] == 0 && draw.normals[4] == 1 && draw.normals[7] == 1);
    assert(!draw_triangles(surface,2,draw));
    assert(draw.positions.empty() && draw.normals.empty() && draw.uvs.empty() && draw.uvs1.empty());

    MeshRayHit hit;
    const double origin[] = {.5,.5,6};
    const double direction[] = {0,0,-3};
    assert(!ray_cast_triangles(surface,origin,direction,2,hit));
    assert(hit.hit && hit.triangle == 0 && hit.distance == 2 && hit.normal[2] == 1);
    assert(!ray_cast_triangles(surface,origin,direction,1.99,hit));
    assert(!hit.hit);
    const uint32_t invalid[] = {0,1,4};
    surface.indices = invalid;
    surface.triangle_count = 1;
    assert(ray_cast_triangles(surface,origin,direction,2,hit));
    assert(draw_triangles(surface,0,draw));
}

static void polygon_tessellation_probe() {
    const auto exact = [](const double* p, int, int, bool, int* sign) {
        const long double ax = p[0], ay = p[1], bx = p[2], by = p[3], cx = p[4], cy = p[5];
        const long double det = (ax-cx)*(by-cy) - (ay-cy)*(bx-cx);
        *sign = (det > 0) - (det < 0);
        return true;
    };
    const double polygon[] = {0,0,0, 1,0,0, 3,0,0, 3,2,0, 2,1,0, 0,2,0};
    lam::ArrayList<unsigned> clipped;
    assert(!lam::tessellate_simple_polygon(polygon,6,clipped,exact));
    assert(clipped.size() == 12 && clipped[0] == 5 && clipped[1] == 0 && clipped[2] == 1);
    const double crossed[] = {0,0,0, 3,2,0, 0,2,0, 2,0,0};
    assert(lam::tessellate_simple_polygon(crossed,4,clipped,exact));
    assert(clipped.size() == 12);
    const double tiny[] = {0,0,0, 1e-7,0,0, 0,1e-7,0};
    double normal[3] = {};
    assert(lam::tessellate_import_polygon(tiny,3,clipped,normal));
    assert(!lam::tessellate_simple_polygon(tiny,3,clipped,exact));
    assert(clipped.size() == 15);
    const double repeated[] = {0,0,0, 1,0,0, 1,0,0, 1,1,0, 0,1,0};
    clipped.clear();
    assert(!lam::tessellate_import_polygon(repeated,5,clipped,normal));
    assert(clipped.size() == 6 && normal[0] == 0 && normal[1] == 0 && normal[2] == 1);
    assert(lam::tessellate_simple_polygon(repeated,5,clipped,exact));
    assert(clipped.size() == 6);
}

static void polygon_shading_probe() {
    const double positions[] = {0,0,0, 2,0,0, 0,1,0, 0,0,3, -1,0,0};
    const uint32_t vertices[] = {0,1,2, 1,0,3};
    const uint32_t edges[] = {0,1,2, 0,3,4};
    const uint32_t offsets[] = {0,3,6};
    uint32_t smooth[] = {1,1};
    PolygonShading mesh{positions,5,vertices,edges,6,offsets,smooth,2};
    SurfaceNormals out;
    assert(!polygon_normals(mesh,out));
    assert(out.corners.size() == 18 && out.points.size() == 15);
    assert(fabs(out.corners[1]-sqrt(0.5)) < 1e-12 && fabs(out.corners[2]-sqrt(0.5)) < 1e-12);
    assert(out.corners[4] > out.corners[1] && out.corners[5] < out.corners[2]);
    assert(out.points[12] == -1.0 && out.points[13] == 0.0 && out.points[14] == 0.0);

    smooth[1] = 0;
    assert(!polygon_normals(mesh,out));
    assert(out.points.empty() && out.corners[2] == 1.0 && out.corners[10] == 1.0);
    smooth[1] = 2;
    assert(polygon_normals(mesh,out));
    assert(out.corners.size() == 18 && out.corners[2] == 1.0 && out.corners[10] == 1.0);
}

int main() {
    polygon_shading_probe();
    polygon_tessellation_probe();
    triangle_preview_probe();
    triangle_edges_probe();
    oblique_bevel_probe();
    concave_bevel_probe();
    reverse_stack_probe();
    const Box mapped(2,1,.5);
    const uint32_t uv_corners[] = {3,2,1,0, 4,5,6,7, 0,1,5,4, 1,2,6,5, 2,3,7,6, 3,0,4,7};
    const uint32_t uv_offsets[] = {0,4,8,12,16,20,24};
    double uv[48], uv1[48];
    const auto u = [](const double* p) { return .5+(p[0]+p[1]+2*p[2])/4; };
    const auto v = [](const double* p) { return .25+(p[0]-2*p[1]+p[2])/5; };
    for (size_t i = 0; i < 24; ++i) {
        uv[2*i] = u(mapped.positions+3*uv_corners[i]);
        uv[2*i+1] = v(mapped.positions+3*uv_corners[i]);
        uv1[2*i] = 2*uv[2*i+1]+1;
        uv1[2*i+1] = 1-uv[2*i];
    }
    const PolygonSurface attributed_box{mapped.positions,8,uv_corners,uv_offsets,6,24,nullptr,uv,uv1};
    BooleanResult mapped_bevel;
    assert(!mesh_bevel(attributed_box,.125,mapped_bevel));
    assert(mapped_bevel.corner_uvs.size() == 2*mapped_bevel.indices.size());
    assert(mapped_bevel.corner_uvs1.size() == 2*mapped_bevel.indices.size());
    for (size_t i = 0; i < mapped_bevel.indices.size(); ++i) {
        const double* point = mapped_bevel.positions.data()+3*mapped_bevel.indices[i];
        assert(fabs(mapped_bevel.corner_uvs[2*i]-u(point))<1e-10);
        assert(fabs(mapped_bevel.corner_uvs[2*i+1]-v(point))<1e-10);
        assert(fabs(mapped_bevel.corner_uvs1[2*i]-2*v(point)-1)<1e-10);
        assert(fabs(mapped_bevel.corner_uvs1[2*i+1]-1+u(point))<1e-10);
    }
    assert(mesh_bevel(attributed_box,.125,mapped_bevel,2));
    uv1[0] = 42;
    assert(mesh_bevel(attributed_box,.125,mapped_bevel));
    assert(fabs(volume(mapped_bevel)-7.791666666666666)<1e-10);
    Box bracket(2,1,.5), cutter(.5,.4,2), partial(.5,.4,2,1.9), disjoint(.5,.4,2,5), tangent(.5,.4,2,2.5);
    BooleanResult out;
    const bool uv_modes[] = {false, true};
    for (bool with_uvs : uv_modes) {
        assert(!mesh_boolean(bracket.input(with_uvs), cutter.input(with_uvs), BooleanOperation::Difference, out));
        assert(fabs(volume(out)-7.2)<1e-10);
        assert(out.source_faces.size()*3 == out.indices.size());
        bool from_operand = false;
        for (auto source : out.source_meshes) from_operand |= source == 1;
        assert(from_operand);
        assert(out.corner_uvs.size() == (with_uvs ? out.indices.size()*2 : 0));
        for (size_t i=0; with_uvs && i<out.indices.size(); ++i)
            for (size_t j=0; j<2; ++j)
                assert(fabs(out.positions[out.indices[i]*3+j]-out.corner_uvs[i*2+j])<1e-10);
    }
    const double face_directions[6][3] = {{0,0,-1},{0,0,1},{0,-1,0},{1,0,0},{0,1,0},{-1,0,0}};
    double custom_normals[108];
    for (size_t i = 0; i < 36; ++i)
        for (size_t axis = 0; axis < 3; ++axis)
            custom_normals[3*i+axis] = face_directions[i/6][axis];
    auto attributed = cutter.input();
    attributed.corner_normals = custom_normals;
    double cutter_uv1[72];
    for (size_t i = 0; i < 36; ++i) {
        cutter_uv1[2*i] = 1+cutter.positions[3*Box::indices[i]+2];
        cutter_uv1[2*i+1] = .5-cutter.uvs[2*i];
    }
    attributed.corner_uvs1 = cutter_uv1;
    assert(!mesh_boolean(bracket.input(),attributed,BooleanOperation::Difference,out));
    assert(out.corner_normals.size() == 3*out.indices.size());
    assert(out.corner_uvs1.size() == 2*out.indices.size());
    for (size_t i = 0; i < out.indices.size(); ++i) {
        const double* point = out.positions.data()+3*out.indices[i];
        const bool from_cutter = out.source_meshes[i/3] == 1;
        assert(fabs(out.corner_uvs1[2*i]-(from_cutter ? 1+point[2] : 0))<1e-10);
        assert(fabs(out.corner_uvs1[2*i+1]-(from_cutter ? .5-point[0] : 0))<1e-10);
    }
    for (size_t i = 0; i < out.indices.size(); i += 3) {
        if (out.source_meshes[i/3] != 1) continue;
        const size_t source_face = out.source_faces[i/3]/2;
        for (size_t axis = 0; axis < 3; ++axis)
            assert(fabs(out.corner_normals[i*3+axis]+face_directions[source_face][axis])<1e-10);
    }
    assert(!mesh_boolean(bracket.input(), cutter.input(), BooleanOperation::Union, out));
    assert(fabs(volume(out)-10.4)<1e-10);
    assert(!mesh_boolean(bracket.input(), cutter.input(), BooleanOperation::Intersect, out));
    assert(fabs(volume(out)-.8)<1e-10);
    assert(!mesh_boolean(bracket.input(), partial.input(), BooleanOperation::Difference, out));
    assert(fabs(volume(out)-7.52)<1e-10);
    assert(!mesh_boolean(bracket.input(), tangent.input(), BooleanOperation::Difference, out));
    assert(fabs(volume(out)-8)<1e-10);
    auto invalid = bracket.input();
    invalid.triangle_count--;
    assert(mesh_boolean(bracket.input(), invalid, BooleanOperation::Difference, out));
    assert(fabs(volume(out)-8)<1e-10);
    const uint32_t corners[] = {3,2,1,0, 4,5,6,7, 0,1,5,4, 1,2,6,5, 2,3,7,6, 3,0,4,7};
    const uint32_t offsets[] = {0,4,8,12,16,20,24};
    const PolygonSurface box{bracket.positions,8,corners,offsets,6,24};
    assert(!mesh_bevel(box,.125,out));
    assert(fabs(volume(out)-7.791666666666666)<1e-10);
    assert(mesh_bevel(box,.5,out,1,false));
    assert(fabs(volume(out)-7.791666666666666)<1e-10);
    const double clamped_volumes[] = {5.166667, 6.222765, 6.462823, 6.550022};
    for (unsigned segments = 1; segments <= 4; ++segments) {
        assert(!mesh_bevel(box,1,out,segments));
        assert(fabs(volume(out)-clamped_volumes[segments-1])<2e-6);
        const TriangleSurface surface{out.positions.data(),out.positions.size()/3,out.indices.data(),
            out.indices.size()/3,out.source_faces.data(),nullptr};
        BooleanResult validated;
        assert(!mesh_boolean(surface,{},BooleanOperation::Union,validated));
        assert(!validated.indices.empty());
    }
    const double tetra_positions[] = {-2,-1,-.5, 2,-1,-.5, 0,1,-.5, 0,0,1};
    const uint32_t tetra_corners[] = {0,2,1, 0,1,3, 1,2,3, 2,0,3};
    const uint32_t tetra_offsets[] = {0,3,6,9,12};
    const PolygonSurface tetra{tetra_positions,4,tetra_corners,tetra_offsets,4,12};
    assert(!mesh_bevel(tetra,1.0,out));
    assert(fabs(volume(out)-.313169)<2e-6);
    const BevelEdge selected[] = {{0,1}};
    assert(!mesh_bevel(box,.125,out,1,true,selected,1));
    assert(fabs(volume(out)-7.96875)<1e-10);
    assert(mesh_bevel(box,2,out,1,false,selected,1));
    assert(fabs(volume(out)-7.96875)<1e-10);
    assert(!mesh_bevel(box,2,out,1,true,selected,1));
    assert(fabs(volume(out)-6.0)<2e-6);
    const struct {
        size_t count;
        BevelEdge edges[4];
        double volume, clamped;
    } selections[] = {
        {2, {{0,1},{6,7}}, 7.937500, 4.000000},
        {2, {{0,1},{2,3}}, 7.937500, 4.000000},
        {2, {{0,1},{0,4}}, 7.961589, 5.833334},
        {3, {{0,1},{0,4},{0,3}}, 7.946615, 5.166668},
        {4, {{0,1},{1,2},{2,3},{3,0}}, 7.908854, 3.333334},
    };
    for (const auto& profile : selections) {
        assert(!mesh_bevel(box,.125,out,1,true,profile.edges,profile.count));
        assert(fabs(volume(out)-profile.volume)<2e-6);
        assert(!mesh_bevel(box,2,out,1,true,profile.edges,profile.count));
        assert(fabs(volume(out)-profile.clamped)<2e-6);
        assert(mesh_bevel(box,2,out,1,false,profile.edges,profile.count));
        assert(fabs(volume(out)-profile.clamped)<2e-6);
        const TriangleSurface surface{out.positions.data(),out.positions.size()/3,out.indices.data(),
            out.indices.size()/3,out.source_faces.data(),nullptr};
        BooleanResult validated;
        assert(!mesh_boolean(surface,{},BooleanOperation::Union,validated));
        assert(!validated.indices.empty());
    }
    const BevelEdge separate[] = {{0,1},{6,7}};
    assert(!mesh_bevel(box,.125,out,2,true,separate,2));
    assert(out.positions.size()/3 == 16 && fabs(volume(out)-7.9633883476)<2e-6);
    const BevelEdge connected[] = {{0,1},{0,4}};
    assert(!mesh_bevel(box,.125,out,2,true,connected,2));
    assert(out.positions.size()/3 == 14);
    const BevelEdge missing[] = {{0,6}};
    const BevelEdge repeated[] = {{0,1},{1,0}};
    assert(mesh_bevel(box,.125,out,1,true,missing,1));
    assert(mesh_bevel(box,.125,out,1,true,repeated,2));
    // Volumes and vertex counts from the pinned Blender bracket reference.
    const struct { unsigned segments; size_t vertices; double volume; } rounded[] = {
        {2, 56, 7.876125}, {3, 96, 7.893950}, {4, 152, 7.900355}, {5, 216, 7.903354},
        {6, 296, 7.904989}, {7, 384, 7.905978}, {8, 488, 7.906621}, {12, 1016, 7.907790},
        {16, 1736, 7.908200}, {24, 3752, 7.908493}, {32, 6536, 7.908596}
    };
    for (const auto& profile : rounded) {
        assert(!mesh_bevel(box,.125,out,profile.segments));
        assert(out.positions.size()/3 == profile.vertices);
        assert(fabs(volume(out)-profile.volume)<2e-6);
        const TriangleSurface surface{out.positions.data(),out.positions.size()/3,out.indices.data(),
            out.indices.size()/3,out.source_faces.data(),nullptr};
        BooleanResult validated;
        assert(!mesh_boolean(surface,{},BooleanOperation::Union,validated));
        assert(validated.indices.size() == out.indices.size());
    }
    assert(!mesh_bevel(box,.125,out));
    const TriangleSurface beveled{out.positions.data(),out.positions.size()/3,out.indices.data(),
        out.indices.size()/3,out.source_faces.data(),nullptr};
    BooleanResult drilled;
    assert(!mesh_boolean(beveled,cutter.input(),BooleanOperation::Difference,drilled));
    assert(fabs(volume(drilled)-(7.791666666666666-.8))<1e-10);
    assert(!mesh_boolean(bracket.input(), disjoint.input(), BooleanOperation::Intersect, out));
    assert(out.indices.empty());
}
