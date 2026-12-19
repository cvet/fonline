// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "ModelCut.h"

#if FO_ENABLE_3D

FO_BEGIN_NAMESPACE

// A flat grid in the XY plane facing +Z; vertex weights blend bone 0 on the left into bone 1 on the right
static auto MakeTestCutGrid(int32_t cells, float32_t size) -> ModelCutGeometry
{
    ModelCutGeometry geometry {};

    for (int32_t y {0}; y <= cells; y++) {
        for (int32_t x {0}; x <= cells; x++) {
            float32_t u {numeric_cast<float32_t>(x) / numeric_cast<float32_t>(cells)};
            float32_t v {numeric_cast<float32_t>(y) / numeric_cast<float32_t>(cells)};
            Vertex3D& vertex {geometry.Vertices.emplace_back()};
            vertex.Position = vec3 {(u - 0.5f) * size, (v - 0.5f) * size, 0.0f};
            vertex.Normal = vec3 {0.0f, 0.0f, 1.0f};
            vertex.TexCoord[0] = u;
            vertex.TexCoord[1] = v;
            vertex.BlendIndices[0] = 0.0f;
            vertex.BlendWeights[0] = 1.0f - u;
            vertex.BlendIndices[1] = 1.0f;
            vertex.BlendWeights[1] = u;
        }
    }

    for (int32_t y {0}; y < cells; y++) {
        for (int32_t x {0}; x < cells; x++) {
            vindex_t i0 {numeric_cast<vindex_t>(y * (cells + 1) + x)};
            vindex_t i1 {numeric_cast<vindex_t>(i0 + 1)};
            vindex_t i2 {numeric_cast<vindex_t>(i0 + cells + 1)};
            vindex_t i3 {numeric_cast<vindex_t>(i2 + 1)};
            geometry.Indices.insert(geometry.Indices.end(), {i0, i1, i3, i0, i3, i2});
        }
    }

    return geometry;
}

static auto GetTestTriangleNormal(const ModelCutGeometry& geometry, size_t first_index) -> vec3
{
    const vec3& a {geometry.Vertices[numeric_cast<size_t>(geometry.Indices[first_index])].Position};
    const vec3& b {geometry.Vertices[numeric_cast<size_t>(geometry.Indices[first_index + 1])].Position};
    const vec3& c {geometry.Vertices[numeric_cast<size_t>(geometry.Indices[first_index + 2])].Position};
    return glm::cross(b - a, c - a);
}

static auto GetTestGeometryArea(const ModelCutGeometry& geometry) -> float32_t
{
    float32_t area {0.0f};

    for (size_t i {0}; i < geometry.Indices.size(); i += 3) {
        area += glm::length(GetTestTriangleNormal(geometry, i)) * 0.5f;
    }

    return area;
}

static auto GetTestSubtreeWeight(const Vertex3D& vertex, const vector<bool>& subtree_skin_bones) -> float32_t
{
    float32_t weight {0.0f};

    for (size_t b {0}; b < MODEL_BONES_PER_VERTEX; b++) {
        if (vertex.BlendWeights[b] > 0.0f && subtree_skin_bones[numeric_cast<size_t>(iround<int32_t>(vertex.BlendIndices[b]))]) {
            weight += vertex.BlendWeights[b];
        }
    }

    return weight;
}

TEST_CASE("ModelCutVolumeRemovesSphereInteriorAndStaysIndexed", "[model][cut]")
{
    ModelCutGeometry geometry {MakeTestCutGrid(20, 2.0f)};
    size_t original_vertices {geometry.Vertices.size()};
    mat44 mesh_to_unit {glm::scale(mat44 {1.0f}, vec3 {1.0f / 0.45f})};

    REQUIRE(CutModelGeometryVolume(geometry, ModelCutShapeKind::Ellipsoid, mesh_to_unit));

    // Every kept triangle lies outside the sphere, and the kept surface keeps its facing
    for (size_t i {0}; i < geometry.Indices.size(); i += 3) {
        for (size_t k {0}; k < 3; k++) {
            vec3 unit_pos {mesh_to_unit * glm::vec4 {geometry.Vertices[numeric_cast<size_t>(geometry.Indices[i + k])].Position, 1.0f}};
            CHECK(glm::length(unit_pos) >= 1.0f - 1.0e-4f);
        }

        CHECK(GetTestTriangleNormal(geometry, i).z >= 0.0f);
    }

    // A shared cut edge gets one new vertex, so the growth is bounded by the cut boundary instead of the triangle count
    CHECK(geometry.Vertices.size() > original_vertices);
    CHECK(geometry.Vertices.size() < original_vertices + 120);

    float32_t hole_area {4.0f - GetTestGeometryArea(geometry)};
    CHECK(hole_area == Catch::Approx(3.14159265f * 0.45f * 0.45f).epsilon(0.05));

    size_t vertices_before_compaction {geometry.Vertices.size()};
    CompactModelCutGeometry(geometry);
    CHECK(geometry.Vertices.size() < vertices_before_compaction);

    for (vindex_t index : geometry.Indices) {
        CHECK(numeric_cast<size_t>(index) < geometry.Vertices.size());
    }
}

TEST_CASE("ModelCutVolumeBoxFollowsItsTransform", "[model][cut]")
{
    ModelCutGeometry geometry {MakeTestCutGrid(10, 2.0f)};

    // Unit cube scaled to x in [0.3, 1.5] and y in [-0.3, 0.3]; the grid spans -1..1 with lines every 0.2.
    // Box faces stay off the grid lines: a triangle reached only by a box corner keeps all its vertices outside
    mat44 unit_to_mesh {glm::translate(mat44 {1.0f}, vec3 {0.9f, 0.0f, 0.0f}) * glm::scale(mat44 {1.0f}, vec3 {0.6f, 0.3f, 1.0f})};
    mat44 mesh_to_unit {glm::inverse(unit_to_mesh)};

    REQUIRE(CutModelGeometryVolume(geometry, ModelCutShapeKind::Box, mesh_to_unit));

    for (size_t i {0}; i < geometry.Indices.size(); i += 3) {
        vec3 centroid {0.0f};

        for (size_t k {0}; k < 3; k++) {
            centroid += geometry.Vertices[numeric_cast<size_t>(geometry.Indices[i + k])].Position / 3.0f;
        }

        bool centroid_inside {centroid.x > 0.32f && std::abs(centroid.y) < 0.28f};
        CHECK_FALSE(centroid_inside);
    }

    CHECK(4.0f - GetTestGeometryArea(geometry) == Catch::Approx(0.7f * 0.6f).epsilon(0.03));
}

TEST_CASE("ModelCutVolumeCutsTrianglesThatOnlyItsMiddleCrosses", "[model][cut]")
{
    // One large triangle whose three vertices lie far outside the primitive while the primitive covers its middle
    auto make_triangle {[]() {
        ModelCutGeometry geometry {};

        for (vec3 pos : {vec3 {-3.0f, -2.0f, 0.0f}, vec3 {3.0f, -2.0f, 0.0f}, vec3 {0.0f, 3.5f, 0.0f}}) {
            Vertex3D& vertex {geometry.Vertices.emplace_back()};
            vertex.Position = pos;
            vertex.Normal = vec3 {0.0f, 0.0f, 1.0f};
            vertex.BlendIndices[0] = 0.0f;
            vertex.BlendWeights[0] = 1.0f;
        }

        geometry.Indices = {0, 1, 2};
        return geometry;
    }};

    for (ModelCutShapeKind kind : {ModelCutShapeKind::Ellipsoid, ModelCutShapeKind::Box}) {
        ModelCutGeometry geometry {make_triangle()};
        float32_t original_area {GetTestGeometryArea(geometry)};
        mat44 mesh_to_unit {glm::scale(mat44 {1.0f}, vec3 {1.0f / 0.6f})};

        REQUIRE(CutModelGeometryVolume(geometry, kind, mesh_to_unit));

        // Nothing that is left lies deeper inside the primitive than a refined edge allows
        float32_t removed {original_area - GetTestGeometryArea(geometry)};
        float32_t primitive_area {kind == ModelCutShapeKind::Ellipsoid ? 3.14159265f * 0.36f : 1.44f};
        CHECK(removed > primitive_area * 0.6f);
        CHECK(removed <= primitive_area * 1.001f);

        // No kept vertex lies inside the primitive and the surviving surface keeps its facing
        for (size_t i {0}; i < geometry.Indices.size(); i += 3) {
            for (size_t k {0}; k < 3; k++) {
                vec3 unit_pos {mesh_to_unit * glm::vec4 {geometry.Vertices[numeric_cast<size_t>(geometry.Indices[i + k])].Position, 1.0f}};
                bool vertex_inside {kind == ModelCutShapeKind::Ellipsoid ? glm::length(unit_pos) < 0.999f : std::abs(unit_pos.x) < 0.999f && std::abs(unit_pos.y) < 0.999f && std::abs(unit_pos.z) < 0.999f};
                CHECK_FALSE(vertex_inside);
            }

            CHECK(GetTestTriangleNormal(geometry, i).z >= 0.0f);
        }
    }
}

TEST_CASE("ModelCutVolumeKeepsUntouchedGeometry", "[model][cut]")
{
    ModelCutGeometry geometry {MakeTestCutGrid(4, 2.0f)};
    ModelCutGeometry original {geometry};
    mat44 far_away {glm::translate(mat44 {1.0f}, vec3 {-10.0f, 0.0f, 0.0f})};

    CHECK_FALSE(CutModelGeometryVolume(geometry, ModelCutShapeKind::Ellipsoid, far_away));
    CHECK(geometry.Indices == original.Indices);
    CHECK(geometry.Vertices.size() == original.Vertices.size());

    mat44 whole_mesh {glm::scale(mat44 {1.0f}, vec3 {0.1f})};
    CHECK(CutModelGeometryVolume(geometry, ModelCutShapeKind::Box, whole_mesh));
    CHECK(geometry.Indices.empty());
}

TEST_CASE("ModelCutVolumeInterpolatesEdgeAttributes", "[model][cut]")
{
    ModelCutGeometry geometry {};
    Vertex3D& inside {geometry.Vertices.emplace_back()};
    inside.Position = vec3 {0.0f, 0.0f, 0.0f};
    inside.Normal = vec3 {0.0f, 0.0f, 1.0f};
    inside.BlendIndices[0] = 2.0f;
    inside.BlendWeights[0] = 1.0f;
    Vertex3D& outside_a {geometry.Vertices.emplace_back()};
    outside_a.Position = vec3 {2.0f, 0.0f, 0.0f};
    outside_a.Normal = vec3 {1.0f, 0.0f, 0.0f};
    outside_a.TexCoord[0] = 1.0f;
    outside_a.BlendIndices[0] = 3.0f;
    outside_a.BlendWeights[0] = 1.0f;
    Vertex3D& outside_b {geometry.Vertices.emplace_back()};
    outside_b.Position = vec3 {0.0f, 2.0f, 0.0f};
    outside_b.Normal = vec3 {0.0f, 0.0f, 1.0f};
    outside_b.BlendIndices[0] = 2.0f;
    outside_b.BlendWeights[0] = 1.0f;
    geometry.Indices = {0, 1, 2};

    REQUIRE(CutModelGeometryVolume(geometry, ModelCutShapeKind::Ellipsoid, mat44 {1.0f}));
    REQUIRE(geometry.Indices.size() == 6);
    REQUIRE(geometry.Vertices.size() == 5);

    // The crossing on the edge toward outside_a lies at half of its length
    const Vertex3D& crossing {geometry.Vertices[3]};
    CHECK(crossing.Position.x == Catch::Approx(1.0f));
    CHECK(crossing.TexCoord[0] == Catch::Approx(0.5f));
    CHECK(glm::length(crossing.Normal) == Catch::Approx(1.0f));
    CHECK(crossing.Normal.x == Catch::Approx(std::sqrt(0.5f)));
    CHECK(crossing.BlendWeights[0] + crossing.BlendWeights[1] == Catch::Approx(1.0f));
    CHECK(crossing.BlendWeights[0] == Catch::Approx(0.5f));
    CHECK(crossing.BlendWeights[2] == 0.0f);
}

TEST_CASE("ModelSeverSplitsSkinIntoSeparateSides", "[model][cut]")
{
    ModelCutGeometry geometry {MakeTestCutGrid(5, 2.0f)};
    float32_t original_area {GetTestGeometryArea(geometry)};
    vector<bool> subtree_skin_bones {false, true};

    REQUIRE(SeverModelGeometry(geometry, subtree_skin_bones));

    // Every vertex is bound to one side only and every triangle belongs to one side
    for (const Vertex3D& vertex : geometry.Vertices) {
        float32_t subtree_weight {GetTestSubtreeWeight(vertex, subtree_skin_bones)};
        CHECK((subtree_weight == Catch::Approx(0.0f) || subtree_weight == Catch::Approx(1.0f)));
    }

    for (size_t i {0}; i < geometry.Indices.size(); i += 3) {
        float32_t first {GetTestSubtreeWeight(geometry.Vertices[numeric_cast<size_t>(geometry.Indices[i])], subtree_skin_bones)};

        for (size_t k {1}; k < 3; k++) {
            CHECK(GetTestSubtreeWeight(geometry.Vertices[numeric_cast<size_t>(geometry.Indices[i + k])], subtree_skin_bones) == Catch::Approx(first));
        }

        CHECK(GetTestTriangleNormal(geometry, i).z >= 0.0f);
    }

    // The split leaves no gap: the sides together still cover the whole surface
    CHECK(GetTestGeometryArea(geometry) == Catch::Approx(original_area));

    // The seam lies where the subtree carries half of the weight, the middle of the grid
    size_t seam_vertices {0};

    for (const Vertex3D& vertex : geometry.Vertices) {
        if (std::abs(vertex.Position.x) < 1.0e-5f) {
            seam_vertices++;
        }
    }

    CHECK(seam_vertices == 22);
}

TEST_CASE("ModelSeverIgnoresMeshesOutsideTheSubtree", "[model][cut]")
{
    ModelCutGeometry geometry {MakeTestCutGrid(3, 2.0f)};
    vector<bool> subtree_skin_bones {false, false};

    CHECK_FALSE(SeverModelGeometry(geometry, subtree_skin_bones));

    vector<bool> wrong_size {false};
    CHECK_THROWS(SeverModelGeometry(geometry, wrong_size));
}

FO_END_NAMESPACE

#endif
