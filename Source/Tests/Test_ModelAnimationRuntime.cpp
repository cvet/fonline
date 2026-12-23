// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#if FO_ENABLE_3D

#include "ModelAnimation.h"
#include "ModelHierarchy.h"

FO_BEGIN_NAMESPACE

#if FO_ENABLE_3D

static void CheckModelAnimationRuntimeMatrix(const mat44& actual, const mat44& expected)
{
    for (mat44::length_type column {0}; column < actual.length(); column++) {
        for (mat44::length_type row {0}; row < actual[column].length(); row++) {
            CHECK(actual[column][row] == Catch::Approx(expected[column][row]).margin(1.0e-4f));
        }
    }
}

#endif

TEST_CASE("Direct model rest pose builds independent hierarchical world matrices")
{
#if FO_ENABLE_3D
    mat44 root_local {glm::translate(mat44 {1.0f}, vec3 {1.0f, 2.0f, 3.0f}) * glm::rotate(mat44 {1.0f}, glm::radians(90.0f), vec3 {0.0f, 0.0f, 1.0f}) * glm::scale(mat44 {1.0f}, vec3 {2.0f, 3.0f, 4.0f})};
    mat44 child_local {glm::translate(mat44 {1.0f}, vec3 {4.0f, 5.0f, 6.0f}) * glm::rotate(mat44 {1.0f}, glm::radians(90.0f), vec3 {1.0f, 0.0f, 0.0f}) * glm::scale(mat44 {1.0f}, vec3 {0.5f, 2.0f, 1.0f})};
    mat44 leaf_local {glm::translate(mat44 {1.0f}, vec3 {-2.0f, 1.0f, 0.5f})};
    vector<ModelPoseJoint> joints {
        ModelPoseJoint {-1, root_local},
        ModelPoseJoint {0, child_local},
        ModelPoseJoint {1, leaf_local},
    };
    mat44 first_root {glm::translate(mat44 {1.0f}, vec3 {100.0f, -20.0f, 5.0f}) * glm::rotate(mat44 {1.0f}, glm::radians(30.0f), vec3 {0.0f, 1.0f, 0.0f})};
    mat44 second_root {glm::translate(mat44 {1.0f}, vec3 {-50.0f, 30.0f, 9.0f}) * glm::scale(mat44 {1.0f}, vec3 {2.0f})};
    vector<mat44> first_world {vector<mat44>(joints.size())};
    vector<mat44> second_world {vector<mat44>(joints.size())};

    BuildModelRestWorldMatrices(const_span<ModelPoseJoint> {joints}, first_root, span<mat44> {first_world});
    vector<mat44> first_snapshot {first_world};
    BuildModelRestWorldMatrices(const_span<ModelPoseJoint> {joints}, second_root, span<mat44> {second_world});

    REQUIRE(first_world.data() != second_world.data());
    CheckModelAnimationRuntimeMatrix(first_world[0], first_root * root_local);
    CheckModelAnimationRuntimeMatrix(first_world[1], first_root * root_local * child_local);
    CheckModelAnimationRuntimeMatrix(first_world[2], first_root * root_local * child_local * leaf_local);
    CheckModelAnimationRuntimeMatrix(second_world[0], second_root * root_local);
    CheckModelAnimationRuntimeMatrix(second_world[1], second_root * root_local * child_local);

    for (size_t joint_index {0}; joint_index < first_world.size(); joint_index++) {
        CheckModelAnimationRuntimeMatrix(first_world[joint_index], first_snapshot[joint_index]);
    }
#endif
}

TEST_CASE("Direct model rest pose propagates linked transforms to unlinked descendants", "[model]")
{
#if FO_ENABLE_3D
    mat44 root {glm::translate(mat44 {1.0f}, vec3 {-4.0f, 0.0f, 3.0f})};
    mat44 local {glm::translate(mat44 {1.0f}, vec3 {1.0f, 2.0f, 3.0f})};
    array<ModelPoseJoint, 4> joints {ModelPoseJoint {-1, local}, ModelPoseJoint {0, local}, ModelPoseJoint {1, local}, ModelPoseJoint {0, local}};
    array<mat44, 2> parent {glm::scale(root, vec3 {2.0f}), glm::rotate(root, 1.0f, vec3 {0.0f, 0.0f, 1.0f})};
    array<ModelPoseJointLink, 2> links {ModelPoseJointLink {1, 1}, ModelPoseJointLink {0, 3}};
    array<mat44, 4> world {};

    BuildModelRestWorldMatrices(joints, root, world, links, parent);
    CheckModelAnimationRuntimeMatrix(world[0], root * local);
    CheckModelAnimationRuntimeMatrix(world[1], parent[1]);
    CheckModelAnimationRuntimeMatrix(world[2], parent[1] * local);
    CheckModelAnimationRuntimeMatrix(world[3], parent[0]);

    links[1] = {0, 1};
    CHECK_THROWS_WITH(BuildModelRestWorldMatrices(joints, root, world, links, parent), Catch::Matchers::ContainsSubstring("Invalid rest-pose joint link"));
    links[1] = {2, 3};
    CHECK_THROWS_WITH(BuildModelRestWorldMatrices(joints, root, world, links, parent), Catch::Matchers::ContainsSubstring("Invalid rest-pose joint link"));
    links[1] = {0, 4};
    CHECK_THROWS_WITH(BuildModelRestWorldMatrices(joints, root, world, links, parent), Catch::Matchers::ContainsSubstring("Invalid rest-pose joint link"));
    links[1] = {0, 3};
    parent[0][1][2] = std::numeric_limits<float32_t>::infinity();
    CHECK_THROWS_WITH(BuildModelRestWorldMatrices(joints, root, world, links, parent), Catch::Matchers::ContainsSubstring("world matrix at joint"));
#endif
}

TEST_CASE("Direct model rest pose rejects invalid hierarchy and matrices")
{
#if FO_ENABLE_3D
    mat44 identity {1.0f};

    SECTION("Empty hierarchy")
    {
        vector<ModelPoseJoint> joints {};
        vector<mat44> world_matrices {};
        CHECK_THROWS_WITH(BuildModelRestWorldMatrices(const_span<ModelPoseJoint> {joints}, identity, span<mat44> {world_matrices}), Catch::Matchers::ContainsSubstring("has no joints"));
    }

    SECTION("Output count")
    {
        vector<ModelPoseJoint> joints {ModelPoseJoint {-1, identity}};
        vector<mat44> world_matrices {vector<mat44>(2)};
        CHECK_THROWS_WITH(BuildModelRestWorldMatrices(const_span<ModelPoseJoint> {joints}, identity, span<mat44> {world_matrices}), Catch::Matchers::ContainsSubstring("output matrix count does not match joint count"));
    }

    SECTION("Root parent")
    {
        vector<ModelPoseJoint> joints {ModelPoseJoint {0, identity}};
        vector<mat44> world_matrices {vector<mat44>(1)};
        CHECK_THROWS_WITH(BuildModelRestWorldMatrices(const_span<ModelPoseJoint> {joints}, identity, span<mat44> {world_matrices}), Catch::Matchers::ContainsSubstring("invalid parent"));
    }

    SECTION("Parent order")
    {
        vector<ModelPoseJoint> joints {
            ModelPoseJoint {-1, identity},
            ModelPoseJoint {1, identity},
        };
        vector<mat44> world_matrices {vector<mat44>(joints.size())};
        CHECK_THROWS_WITH(BuildModelRestWorldMatrices(const_span<ModelPoseJoint> {joints}, identity, span<mat44> {world_matrices}), Catch::Matchers::ContainsSubstring("parent-before-child"));
    }

    SECTION("Root matrix")
    {
        vector<ModelPoseJoint> joints {ModelPoseJoint {-1, identity}};
        vector<mat44> world_matrices {vector<mat44>(1)};
        mat44 invalid_root {identity};
        invalid_root[0][0] = std::numeric_limits<float32_t>::infinity();
        CHECK_THROWS_WITH(BuildModelRestWorldMatrices(const_span<ModelPoseJoint> {joints}, invalid_root, span<mat44> {world_matrices}), Catch::Matchers::ContainsSubstring("root matrix"));
    }

    SECTION("Rest local matrix")
    {
        mat44 invalid_rest {identity};
        invalid_rest[2][1] = std::numeric_limits<float32_t>::quiet_NaN();
        vector<ModelPoseJoint> joints {ModelPoseJoint {-1, invalid_rest}};
        vector<mat44> world_matrices {vector<mat44>(1)};
        CHECK_THROWS_WITH(BuildModelRestWorldMatrices(const_span<ModelPoseJoint> {joints}, identity, span<mat44> {world_matrices}), Catch::Matchers::ContainsSubstring("local matrix"));
    }

    SECTION("Computed world matrix")
    {
        mat44 large_root {identity};
        large_root[0][0] = std::numeric_limits<float32_t>::max();
        mat44 expanding_rest {identity};
        expanding_rest[0][0] = 2.0f;
        vector<ModelPoseJoint> joints {ModelPoseJoint {-1, expanding_rest}};
        vector<mat44> world_matrices {vector<mat44>(1)};
        CHECK_THROWS_WITH(BuildModelRestWorldMatrices(const_span<ModelPoseJoint> {joints}, large_root, span<mat44> {world_matrices}), Catch::Matchers::ContainsSubstring("world matrix"));
    }
#endif
}

TEST_CASE("Model pose canonical names resolve contributed joints without physical bones")
{
#if FO_ENABLE_3D
    hash_storage hashes {};
    hstring source_root {hashes.to_hashed_string("SourceRoot")};
    hstring runtime_root {hashes.to_hashed_string("ModelFile.fbx")};
    hstring spine {hashes.to_hashed_string("Spine")};
    hstring contributed {hashes.to_hashed_string("ContributedSocket")};
    vector<hstring> runtime_names {runtime_root, spine, contributed};
    ModelBone root_bone {};
    ModelBone spine_bone {};
    vector<nptr<const ModelBone>> physical_bones {&root_bone, &spine_bone, nullptr};

    unordered_map<hstring, uint32_t> joint_indexes {BuildModelPoseJointNameIndex(runtime_names, "canonical-test")};
    REQUIRE(joint_indexes.at(contributed) == 2);
    CHECK_FALSE(physical_bones[joint_indexes.at(contributed)]);
    CHECK(joint_indexes.count(runtime_root) == 1);
    CHECK(joint_indexes.count(source_root) == 0);

    hstring child_root {hashes.to_hashed_string("ChildFile.fbx")};
    hstring child_only {hashes.to_hashed_string("ChildOnly")};
    vector<hstring> child_runtime_names {child_root, contributed, spine, child_only};
    vector<ModelPoseJointLink> links {ResolveModelPoseJointLinks(joint_indexes, child_runtime_names)};
    REQUIRE(links.size() == 2);
    CHECK(links[0].ParentJointIndex == 2);
    CHECK(links[0].ChildJointIndex == 1);
    CHECK(links[1].ParentJointIndex == 1);
    CHECK(links[1].ChildJointIndex == 2);

    vector<hstring> duplicate_names {spine, spine};
    CHECK_THROWS_WITH(BuildModelPoseJointNameIndex(duplicate_names, "duplicate-test"), Catch::Matchers::ContainsSubstring("duplicate runtime lookup name"));
#endif
}

FO_END_NAMESPACE

#endif
