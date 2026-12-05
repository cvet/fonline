// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ModelCut.h"

#if FO_ENABLE_3D

FO_BEGIN_NAMESPACE

static constexpr float32_t MODEL_CUT_WEIGHT_EPSILON {0.00001f};
static constexpr float32_t MODEL_CUT_SEVER_THRESHOLD {0.5f};
static constexpr int32_t MODEL_CUT_MAX_REFINE_DEPTH {6};

// Influences of a vertex produced on a cut edge; at most two full sets meet before the strongest are kept
struct ModelCutInfluences
{
    array<float32_t, MODEL_BONES_PER_VERTEX * 2> Bones {};
    array<float32_t, MODEL_BONES_PER_VERTEX * 2> Weights {};
    size_t Count {};
};

static auto IsInsideModelCutPrimitive(ModelCutShapeKind kind, const vec3& unit_pos) -> bool;
static auto FindModelCutPrimitiveExit(ModelCutShapeKind kind, const vec3& inside_pos, const vec3& outside_pos) -> float32_t;
static auto IntersectsModelCutPrimitive(ModelCutShapeKind kind, const vec3& a, const vec3& b, const vec3& c) -> bool;
static auto GetModelCutOriginDistanceSquared(const vec3& a, const vec3& b, const vec3& c) -> float32_t;
static auto OverlapsModelCutBox(const vec3& a, const vec3& b, const vec3& c) -> bool;
static auto IsModelCutSubtreeBone(float32_t blend_index, const vector<bool>& subtree_skin_bones) -> bool;
static auto GetModelCutSubtreeWeight(const Vertex3D& vertex, const vector<bool>& subtree_skin_bones) -> float32_t;
static auto HasModelCutForeignInfluence(const Vertex3D& vertex, const vector<bool>& subtree_skin_bones, bool subtree_side) -> bool;
static void RestrictModelCutVertexSide(Vertex3D& vertex, const vector<bool>& subtree_skin_bones, bool subtree_side);
static auto LerpModelCutVertex(const Vertex3D& from, const Vertex3D& to, float32_t t) -> Vertex3D;
static void AddModelCutInfluence(ModelCutInfluences& influences, float32_t bone, float32_t weight);
static void StoreModelCutInfluences(Vertex3D& vertex, ModelCutInfluences& influences, nptr<const vector<bool>> subtree_skin_bones, bool subtree_side);
static auto NormalizeModelCutDirection(const vec3& direction, const vec3& fallback) -> vec3;
static auto MakeModelCutEdgeKey(vindex_t a, vindex_t b) -> uint64_t;
static auto AppendModelCutVertex(ModelCutGeometry& geometry, const Vertex3D& vertex) -> vindex_t;
static void AppendModelCutPolygon(vector<vindex_t>& indices, const array<vindex_t, 4>& polygon, size_t polygon_size);

auto CutModelGeometryVolume(ModelCutGeometry& geometry, ModelCutShapeKind kind, const mat44& mesh_to_unit) -> bool
{
    FO_TRACE_ZONE(Model);

    FO_VERIFY_AND_THROW(geometry.Indices.size() % 3 == 0, "Cut geometry is not a triangle list", geometry.Indices.size());

    vector<vec3> unit_positions {};
    vector<bool> inside {};
    unit_positions.reserve(geometry.Vertices.size());
    inside.reserve(geometry.Vertices.size());

    auto track_vertex {[&](const Vertex3D& vertex) {
        vec3 unit_pos {vec3 {mesh_to_unit * glm::vec4 {vertex.Position, 1.0f}}};

        unit_positions.emplace_back(unit_pos);
        inside.emplace_back(IsInsideModelCutPrimitive(kind, unit_pos));
    }};

    for (const Vertex3D& vertex : geometry.Vertices) {
        track_vertex(vertex);
    }

    // A triangle that the primitive crosses without covering a vertex is halved by its edges until a vertex falls inside
    unordered_map<uint64_t, vindex_t> midpoints {};
    auto get_midpoint {[&](vindex_t a, vindex_t b) -> vindex_t {
        uint64_t key {MakeModelCutEdgeKey(a, b)};

        if (auto it {midpoints.find(key)}; it != midpoints.end()) {
            return it->second;
        }

        size_t lo {numeric_cast<size_t>(std::min(a, b))};
        size_t hi {numeric_cast<size_t>(std::max(a, b))};
        vindex_t index {AppendModelCutVertex(geometry, LerpModelCutVertex(geometry.Vertices[lo], geometry.Vertices[hi], 0.5f))};

        track_vertex(geometry.Vertices[numeric_cast<size_t>(index)]);
        midpoints.emplace(key, index);
        return index;
    }};

    vector<vindex_t> source_indices {};
    source_indices.reserve(geometry.Indices.size());
    vector<pair<array<vindex_t, 3>, int32_t>> pending {};

    for (size_t i {0}; i < geometry.Indices.size(); i += 3) {
        pending.emplace_back(array<vindex_t, 3> {geometry.Indices[i], geometry.Indices[i + 1], geometry.Indices[i + 2]}, 0);

        while (!pending.empty()) {
            auto [triangle, depth] {pending.back()};
            pending.pop_back();

            size_t a {numeric_cast<size_t>(triangle[0])};
            size_t b {numeric_cast<size_t>(triangle[1])};
            size_t c {numeric_cast<size_t>(triangle[2])};
            bool any_inside {inside[a] || inside[b] || inside[c]};

            if (any_inside || depth >= MODEL_CUT_MAX_REFINE_DEPTH || !IntersectsModelCutPrimitive(kind, unit_positions[a], unit_positions[b], unit_positions[c])) {
                source_indices.insert(source_indices.end(), triangle.begin(), triangle.end());
                continue;
            }

            vindex_t ab {get_midpoint(triangle[0], triangle[1])};
            vindex_t bc {get_midpoint(triangle[1], triangle[2])};
            vindex_t ca {get_midpoint(triangle[2], triangle[0])};

            pending.emplace_back(array<vindex_t, 3> {triangle[0], ab, ca}, depth + 1);
            pending.emplace_back(array<vindex_t, 3> {ab, triangle[1], bc}, depth + 1);
            pending.emplace_back(array<vindex_t, 3> {ca, bc, triangle[2]}, depth + 1);
            pending.emplace_back(array<vindex_t, 3> {ab, bc, ca}, depth + 1);
        }
    }

    // A cut edge gets one vertex shared by both triangles around it, so the mesh stays indexed
    unordered_map<uint64_t, vindex_t> edge_vertices {};
    auto get_edge_vertex {[&](vindex_t a, vindex_t b) -> vindex_t {
        uint64_t key {MakeModelCutEdgeKey(a, b)};

        if (auto it {edge_vertices.find(key)}; it != edge_vertices.end()) {
            return it->second;
        }

        size_t lo {numeric_cast<size_t>(std::min(a, b))};
        size_t hi {numeric_cast<size_t>(std::max(a, b))};
        bool lo_inside {inside[lo]};
        float32_t exit {lo_inside ? FindModelCutPrimitiveExit(kind, unit_positions[lo], unit_positions[hi]) : FindModelCutPrimitiveExit(kind, unit_positions[hi], unit_positions[lo])};
        Vertex3D vertex {LerpModelCutVertex(geometry.Vertices[lo], geometry.Vertices[hi], lo_inside ? exit : 1.0f - exit)};
        vindex_t index {AppendModelCutVertex(geometry, vertex)};

        edge_vertices.emplace(key, index);
        return index;
    }};

    vector<vindex_t> result_indices {};
    result_indices.reserve(source_indices.size());
    bool changed {false};

    for (size_t i {0}; i < source_indices.size(); i += 3) {
        array<vindex_t, 3> triangle {source_indices[i], source_indices[i + 1], source_indices[i + 2]};
        int32_t inside_count {0};

        for (vindex_t index : triangle) {
            inside_count += inside[numeric_cast<size_t>(index)] ? 1 : 0;
        }

        if (inside_count == 0) {
            result_indices.insert(result_indices.end(), triangle.begin(), triangle.end());
            continue;
        }

        changed = true;

        if (inside_count == 3) {
            continue;
        }

        // Walking the edges in order keeps the outside polygon and its winding
        array<vindex_t, 4> polygon {};
        size_t polygon_size {0};

        for (size_t k {0}; k < 3; k++) {
            vindex_t a {triangle[k]};
            vindex_t b {triangle[(k + 1) % 3]};
            bool a_inside {inside[numeric_cast<size_t>(a)]};

            if (!a_inside) {
                polygon[polygon_size++] = a;
            }
            if (a_inside != inside[numeric_cast<size_t>(b)]) {
                polygon[polygon_size++] = get_edge_vertex(a, b);
            }
        }

        AppendModelCutPolygon(result_indices, polygon, polygon_size);
    }

    // Subdivision that cut nothing leaves the original triangles in place
    if (changed) {
        geometry.Indices = std::move(result_indices);
    }

    return changed;
}

auto SeverModelGeometry(ModelCutGeometry& geometry, const vector<bool>& subtree_skin_bones) -> bool
{
    FO_TRACE_ZONE(Model);

    FO_VERIFY_AND_THROW(geometry.Indices.size() % 3 == 0, "Severed geometry is not a triangle list", geometry.Indices.size());

    size_t original_vertex_count {geometry.Vertices.size()};
    vector<float32_t> subtree_weights {};
    vector<bool> subtree_side {};
    subtree_weights.reserve(original_vertex_count);
    subtree_side.reserve(original_vertex_count);
    bool any_subtree_influence {false};

    for (const Vertex3D& vertex : geometry.Vertices) {
        float32_t subtree_weight {GetModelCutSubtreeWeight(vertex, subtree_skin_bones)};

        subtree_weights.emplace_back(subtree_weight);
        subtree_side.emplace_back(subtree_weight >= MODEL_CUT_SEVER_THRESHOLD);
        any_subtree_influence = any_subtree_influence || subtree_weight > MODEL_CUT_WEIGHT_EPSILON;
    }

    if (!any_subtree_influence) {
        return false;
    }

    // Each split edge gets two coincident vertices, one bound to every side, so the sides can move apart
    unordered_map<uint64_t, pair<vindex_t, vindex_t>> edge_vertices {};
    auto get_edge_vertex {[&](vindex_t a, vindex_t b, bool side) -> vindex_t {
        uint64_t key {MakeModelCutEdgeKey(a, b)};
        auto it {edge_vertices.find(key)};

        if (it == edge_vertices.end()) {
            size_t lo {numeric_cast<size_t>(std::min(a, b))};
            size_t hi {numeric_cast<size_t>(std::max(a, b))};
            float32_t t {std::clamp((MODEL_CUT_SEVER_THRESHOLD - subtree_weights[lo]) / (subtree_weights[hi] - subtree_weights[lo]), 0.0f, 1.0f)};
            Vertex3D subtree_vertex {LerpModelCutVertex(geometry.Vertices[lo], geometry.Vertices[hi], t)};
            Vertex3D remaining_vertex {subtree_vertex};

            RestrictModelCutVertexSide(subtree_vertex, subtree_skin_bones, true);
            RestrictModelCutVertexSide(remaining_vertex, subtree_skin_bones, false);

            vindex_t subtree_index {AppendModelCutVertex(geometry, subtree_vertex)};
            vindex_t remaining_index {AppendModelCutVertex(geometry, remaining_vertex)};
            it = edge_vertices.emplace(key, pair<vindex_t, vindex_t> {subtree_index, remaining_index}).first;
        }

        return side ? it->second.first : it->second.second;
    }};

    vector<vindex_t> result_indices {};
    result_indices.reserve(geometry.Indices.size());
    bool changed {false};

    for (size_t i {0}; i < geometry.Indices.size(); i += 3) {
        array<vindex_t, 3> triangle {geometry.Indices[i], geometry.Indices[i + 1], geometry.Indices[i + 2]};
        bool first_side {subtree_side[numeric_cast<size_t>(triangle[0])]};

        if (subtree_side[numeric_cast<size_t>(triangle[1])] == first_side && subtree_side[numeric_cast<size_t>(triangle[2])] == first_side) {
            result_indices.insert(result_indices.end(), triangle.begin(), triangle.end());
            continue;
        }

        changed = true;

        for (bool side : {true, false}) {
            array<vindex_t, 4> polygon {};
            size_t polygon_size {0};

            for (size_t k {0}; k < 3; k++) {
                vindex_t a {triangle[k]};
                vindex_t b {triangle[(k + 1) % 3]};
                bool a_side {subtree_side[numeric_cast<size_t>(a)]};

                if (a_side == side) {
                    polygon[polygon_size++] = a;
                }
                if (a_side != subtree_side[numeric_cast<size_t>(b)]) {
                    polygon[polygon_size++] = get_edge_vertex(a, b, side);
                }
            }

            AppendModelCutPolygon(result_indices, polygon, polygon_size);
        }
    }

    geometry.Indices = std::move(result_indices);

    for (size_t i {0}; i < original_vertex_count; i++) {
        Vertex3D& vertex {geometry.Vertices[i]};

        if (HasModelCutForeignInfluence(vertex, subtree_skin_bones, subtree_side[i])) {
            RestrictModelCutVertexSide(vertex, subtree_skin_bones, subtree_side[i]);
            changed = true;
        }
    }

    return changed;
}

void CompactModelCutGeometry(ModelCutGeometry& geometry)
{
    FO_TRACE_ZONE(Model);

    constexpr vindex_t unused {std::numeric_limits<vindex_t>::max()};
    vector<vindex_t> remap {vector<vindex_t>(geometry.Vertices.size(), unused)};
    vector<Vertex3D> vertices {};
    vertices.reserve(geometry.Vertices.size());

    for (vindex_t& index : geometry.Indices) {
        size_t old_index {numeric_cast<size_t>(index)};
        FO_VERIFY_AND_THROW(old_index < remap.size(), "Cut geometry index is out of range", old_index, remap.size());

        if (remap[old_index] == unused) {
            remap[old_index] = numeric_cast<vindex_t>(vertices.size());
            vertices.emplace_back(geometry.Vertices[old_index]);
        }

        index = remap[old_index];
    }

    geometry.Vertices = std::move(vertices);
}

static auto IsInsideModelCutPrimitive(ModelCutShapeKind kind, const vec3& unit_pos) -> bool
{
    switch (kind) {
    case ModelCutShapeKind::Ellipsoid:
        return glm::dot(unit_pos, unit_pos) < 1.0f;
    case ModelCutShapeKind::Box:
        return std::abs(unit_pos.x) < 1.0f && std::abs(unit_pos.y) < 1.0f && std::abs(unit_pos.z) < 1.0f;
    }

    FO_UNREACHABLE_PLACE();
}

// Parameter from the inside point toward the outside one where the segment leaves the primitive
static auto FindModelCutPrimitiveExit(ModelCutShapeKind kind, const vec3& inside_pos, const vec3& outside_pos) -> float32_t
{
    dvec3 from {inside_pos};
    dvec3 dir {dvec3 {outside_pos} - from};
    float64_t exit {1.0};

    switch (kind) {
    case ModelCutShapeKind::Ellipsoid: {
        float64_t a {glm::dot(dir, dir)};
        float64_t b {2.0 * glm::dot(from, dir)};
        float64_t c {glm::dot(from, from) - 1.0};
        float64_t discriminant {b * b - 4.0 * a * c};

        if (a > 0.0 && discriminant >= 0.0) {
            exit = (-b + std::sqrt(discriminant)) / (2.0 * a);
        }
    } break;
    case ModelCutShapeKind::Box:
        for (int32_t axis {0}; axis < 3; axis++) {
            if (dir[axis] > 0.0) {
                exit = std::min(exit, (1.0 - from[axis]) / dir[axis]);
            }
            else if (dir[axis] < 0.0) {
                exit = std::min(exit, (-1.0 - from[axis]) / dir[axis]);
            }
        }
        break;
    }

    return numeric_cast<float32_t>(std::clamp(exit, 0.0, 1.0));
}

static auto IntersectsModelCutPrimitive(ModelCutShapeKind kind, const vec3& a, const vec3& b, const vec3& c) -> bool
{
    for (int32_t axis {0}; axis < 3; axis++) {
        float32_t lowest {std::min({a[axis], b[axis], c[axis]})};
        float32_t highest {std::max({a[axis], b[axis], c[axis]})};

        if (lowest > 1.0f || highest < -1.0f) {
            return false;
        }
    }

    switch (kind) {
    case ModelCutShapeKind::Ellipsoid:
        return GetModelCutOriginDistanceSquared(a, b, c) < 1.0f;
    case ModelCutShapeKind::Box:
        return OverlapsModelCutBox(a, b, c);
    }

    FO_UNREACHABLE_PLACE();
}

// Closest point of the triangle to the origin by Voronoi regions
static auto GetModelCutOriginDistanceSquared(const vec3& a, const vec3& b, const vec3& c) -> float32_t
{
    vec3 ab {b - a};
    vec3 ac {c - a};
    float32_t d1 {glm::dot(ab, -a)};
    float32_t d2 {glm::dot(ac, -a)};

    if (d1 <= 0.0f && d2 <= 0.0f) {
        return glm::dot(a, a);
    }

    float32_t d3 {glm::dot(ab, -b)};
    float32_t d4 {glm::dot(ac, -b)};

    if (d3 >= 0.0f && d4 <= d3) {
        return glm::dot(b, b);
    }

    float32_t vc {d1 * d4 - d3 * d2};

    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
        vec3 point {a + ab * (d1 / (d1 - d3))};
        return glm::dot(point, point);
    }

    float32_t d5 {glm::dot(ab, -c)};
    float32_t d6 {glm::dot(ac, -c)};

    if (d6 >= 0.0f && d5 <= d6) {
        return glm::dot(c, c);
    }

    float32_t vb {d5 * d2 - d1 * d6};

    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
        vec3 point {a + ac * (d2 / (d2 - d6))};
        return glm::dot(point, point);
    }

    float32_t va {d3 * d6 - d5 * d4};

    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
        vec3 point {b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)))};
        return glm::dot(point, point);
    }

    float32_t denominator {va + vb + vc};

    if (std::abs(denominator) < std::numeric_limits<float32_t>::epsilon()) {
        return glm::dot(a, a);
    }

    vec3 point {a + ab * (vb / denominator) + ac * (vc / denominator)};
    return glm::dot(point, point);
}

// Separating-axis test of a triangle against the cube from -1 to 1
static auto OverlapsModelCutBox(const vec3& a, const vec3& b, const vec3& c) -> bool
{
    array<vec3, 3> points {a, b, c};
    array<vec3, 3> edges {b - a, c - b, a - c};
    vec3 normal {glm::cross(edges[0], edges[1])};

    if (std::abs(glm::dot(normal, a)) > std::abs(normal.x) + std::abs(normal.y) + std::abs(normal.z)) {
        return false;
    }

    for (const vec3& edge : edges) {
        for (int32_t axis {0}; axis < 3; axis++) {
            vec3 unit_axis {};
            unit_axis[axis] = 1.0f;
            vec3 separating {glm::cross(unit_axis, edge)};
            float32_t radius {std::abs(separating.x) + std::abs(separating.y) + std::abs(separating.z)};
            float32_t lowest {std::min({glm::dot(separating, points[0]), glm::dot(separating, points[1]), glm::dot(separating, points[2])})};
            float32_t highest {std::max({glm::dot(separating, points[0]), glm::dot(separating, points[1]), glm::dot(separating, points[2])})};

            if (lowest > radius || highest < -radius) {
                return false;
            }
        }
    }

    return true;
}

static auto IsModelCutSubtreeBone(float32_t blend_index, const vector<bool>& subtree_skin_bones) -> bool
{
    int32_t index {iround<int32_t>(blend_index)};
    FO_VERIFY_AND_THROW(index >= 0 && numeric_cast<size_t>(index) < subtree_skin_bones.size(), "Severed vertex references a skin bone outside its mesh", index, subtree_skin_bones.size());

    return subtree_skin_bones[numeric_cast<size_t>(index)];
}

static auto GetModelCutSubtreeWeight(const Vertex3D& vertex, const vector<bool>& subtree_skin_bones) -> float32_t
{
    float32_t weight {0.0f};

    for (size_t b {0}; b < MODEL_BONES_PER_VERTEX; b++) {
        if (vertex.BlendWeights[b] > MODEL_CUT_WEIGHT_EPSILON && IsModelCutSubtreeBone(vertex.BlendIndices[b], subtree_skin_bones)) {
            weight += vertex.BlendWeights[b];
        }
    }

    return weight;
}

static auto HasModelCutForeignInfluence(const Vertex3D& vertex, const vector<bool>& subtree_skin_bones, bool subtree_side) -> bool
{
    for (size_t b {0}; b < MODEL_BONES_PER_VERTEX; b++) {
        if (vertex.BlendWeights[b] > MODEL_CUT_WEIGHT_EPSILON && IsModelCutSubtreeBone(vertex.BlendIndices[b], subtree_skin_bones) != subtree_side) {
            return true;
        }
    }

    return false;
}

static void RestrictModelCutVertexSide(Vertex3D& vertex, const vector<bool>& subtree_skin_bones, bool subtree_side)
{
    ModelCutInfluences influences {};

    for (size_t b {0}; b < MODEL_BONES_PER_VERTEX; b++) {
        AddModelCutInfluence(influences, vertex.BlendIndices[b], vertex.BlendWeights[b]);
    }

    StoreModelCutInfluences(vertex, influences, &subtree_skin_bones, subtree_side);
}

static auto LerpModelCutVertex(const Vertex3D& from, const Vertex3D& to, float32_t t) -> Vertex3D
{
    Vertex3D result {from};
    result.Position = glm::mix(from.Position, to.Position, t);
    result.Normal = NormalizeModelCutDirection(glm::mix(from.Normal, to.Normal, t), from.Normal);
    result.Tangent = NormalizeModelCutDirection(glm::mix(from.Tangent, to.Tangent, t), from.Tangent);
    result.Bitangent = NormalizeModelCutDirection(glm::mix(from.Bitangent, to.Bitangent, t), from.Bitangent);
    result.Color = t < 0.5f ? from.Color : to.Color;

    for (size_t i {0}; i < 2; i++) {
        result.TexCoord[i] = from.TexCoord[i] + (to.TexCoord[i] - from.TexCoord[i]) * t;
        result.TexCoordBase[i] = from.TexCoordBase[i] + (to.TexCoordBase[i] - from.TexCoordBase[i]) * t;
    }

    ModelCutInfluences influences {};

    for (size_t b {0}; b < MODEL_BONES_PER_VERTEX; b++) {
        AddModelCutInfluence(influences, from.BlendIndices[b], from.BlendWeights[b] * (1.0f - t));
        AddModelCutInfluence(influences, to.BlendIndices[b], to.BlendWeights[b] * t);
    }

    StoreModelCutInfluences(result, influences, nullptr, false);
    return result;
}

static void AddModelCutInfluence(ModelCutInfluences& influences, float32_t bone, float32_t weight)
{
    if (weight <= MODEL_CUT_WEIGHT_EPSILON) {
        return;
    }

    for (size_t i {0}; i < influences.Count; i++) {
        if (influences.Bones[i] == bone) {
            influences.Weights[i] += weight;
            return;
        }
    }

    FO_STRONG_ASSERT(influences.Count < influences.Bones.size(), "Cut vertex merges more influences than two vertices carry", influences.Count);

    influences.Bones[influences.Count] = bone;
    influences.Weights[influences.Count] = weight;
    influences.Count++;
}

// Keeps the strongest influences, optionally of one sever side only, and renormalizes them to one
static void StoreModelCutInfluences(Vertex3D& vertex, ModelCutInfluences& influences, nptr<const vector<bool>> subtree_skin_bones, bool subtree_side)
{
    array<size_t, MODEL_BONES_PER_VERTEX * 2> order {};
    size_t order_count {0};

    for (size_t i {0}; i < influences.Count; i++) {
        if (!subtree_skin_bones || IsModelCutSubtreeBone(influences.Bones[i], *subtree_skin_bones) == subtree_side) {
            order[order_count++] = i;
        }
    }

    FO_VERIFY_AND_THROW(order_count != 0, "Cut vertex keeps no skin influence", influences.Count, subtree_side);

    std::stable_sort(order.begin(), order.begin() + numeric_cast<ptrdiff_t>(order_count), [&](size_t a, size_t b) { return influences.Weights[a] > influences.Weights[b]; });

    size_t kept {std::min(order_count, MODEL_BONES_PER_VERTEX)};
    float32_t total {0.0f};

    for (size_t i {0}; i < kept; i++) {
        total += influences.Weights[order[i]];
    }

    for (size_t b {0}; b < MODEL_BONES_PER_VERTEX; b++) {
        if (b < kept) {
            vertex.BlendIndices[b] = influences.Bones[order[b]];
            vertex.BlendWeights[b] = influences.Weights[order[b]] / total;
        }
        else {
            vertex.BlendIndices[b] = 0.0f;
            vertex.BlendWeights[b] = 0.0f;
        }
    }
}

static auto NormalizeModelCutDirection(const vec3& direction, const vec3& fallback) -> vec3
{
    float32_t length {glm::length(direction)};
    return length > MODEL_CUT_WEIGHT_EPSILON ? direction / length : fallback;
}

static auto MakeModelCutEdgeKey(vindex_t a, vindex_t b) -> uint64_t
{
    uint64_t lo {numeric_cast<uint64_t>(std::min(a, b))};
    uint64_t hi {numeric_cast<uint64_t>(std::max(a, b))};
    return (lo << 32) | hi;
}

static auto AppendModelCutVertex(ModelCutGeometry& geometry, const Vertex3D& vertex) -> vindex_t
{
    vindex_t index {numeric_cast<vindex_t>(geometry.Vertices.size())};
    geometry.Vertices.emplace_back(vertex);
    return index;
}

static void AppendModelCutPolygon(vector<vindex_t>& indices, const array<vindex_t, 4>& polygon, size_t polygon_size)
{
    FO_STRONG_ASSERT(polygon_size == 3 || polygon_size == 4, "Clipped triangle is neither a triangle nor a quad", polygon_size);

    indices.insert(indices.end(), {polygon[0], polygon[1], polygon[2]});

    if (polygon_size == 4) {
        indices.insert(indices.end(), {polygon[0], polygon[2], polygon[3]});
    }
}

FO_END_NAMESPACE

#endif
