// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#if FO_ENABLE_3D

#include "ModelAnimation.h"
#include "ModelAnimationConverter.h"
#include "WorkScheduler.h"

FO_BEGIN_NAMESPACE

#if FO_ENABLE_3D

struct ModelAnimationRuntimeProceduralTestFixture
{
    unique_nptr<ModelAnimationRuntimeRig> Rig {};
    array<mat44, 4> RestLocals {};
    size_t RootJoint {};
    size_t BodyJoint {};
    size_t HeadJoint {};
    size_t LeafJoint {};
};

static auto MakeModelAnimationRuntimeProceduralTestMatrix(const vec3& translation, const quaternion& rotation, const vec3& scale) noexcept -> mat44
{
    return glm::translate(mat44 {1.0f}, translation) * glm::mat4_cast(rotation) * glm::scale(mat44 {1.0f}, scale);
}

static auto ComposeModelAnimationRuntimeProceduralTestTransform(const ModelAnimationRuntimeTransform& transform) noexcept -> mat44
{
    return MakeModelAnimationRuntimeProceduralTestMatrix(transform.Translation, transform.Rotation, transform.Scale);
}

static auto MakeModelAnimationRuntimeProceduralTestJoint(string_view name, initializer_list<string_view> hierarchy, const mat44& rest_local) -> ModelSkeletonJoint
{
    ModelSkeletonJoint result {};
    result.Name = name;
    result.RestLocalTransform = rest_local;

    for (string_view hierarchy_name : hierarchy) {
        result.Hierarchy.emplace_back(hierarchy_name);
    }

    return result;
}

static void CheckModelAnimationRuntimeProceduralTestMatrix(const mat44& actual, const mat44& expected, float32_t margin = 3.0e-4f)
{
    for (mat44::length_type column {0}; column < 4; column++) {
        for (mat44::length_type row {0}; row < 4; row++) {
            CAPTURE(column, row, actual[column][row], expected[column][row]);
            CHECK(actual[column][row] == Catch::Approx(expected[column][row]).margin(margin));
        }
    }
}

static void CheckModelAnimationRuntimeProceduralTestMatrixExact(const mat44& actual, const mat44& expected)
{
    for (mat44::length_type column {0}; column < 4; column++) {
        for (mat44::length_type row {0}; row < 4; row++) {
            CAPTURE(column, row, actual[column][row], expected[column][row]);
            CHECK(actual[column][row] == expected[column][row]);
        }
    }
}

static auto BuildModelAnimationRuntimeProceduralTestFixture() -> ModelAnimationRuntimeProceduralTestFixture
{
    array<vec3, 4> translations {
        vec3 {1.0f, 2.0f, -1.0f},
        vec3 {2.0f, -1.0f, 3.0f},
        vec3 {-0.5f, 4.0f, 1.0f},
        vec3 {0.0f, 2.0f, 0.5f},
    };
    array<quaternion, 4> rotations {
        glm::angleAxis(glm::radians(17.0f), glm::normalize(vec3 {0.0f, 1.0f, 1.0f})),
        glm::angleAxis(glm::radians(23.0f), vec3 {1.0f, 0.0f, 0.0f}),
        glm::angleAxis(glm::radians(-19.0f), vec3 {0.0f, 0.0f, 1.0f}),
        glm::angleAxis(glm::radians(11.0f), glm::normalize(vec3 {1.0f, 1.0f, 0.0f})),
    };
    array<vec3, 4> scales {
        vec3 {1.25f, 0.8f, 1.1f},
        vec3 {2.0f, 0.5f, 1.5f},
        vec3 {0.75f, 1.25f, 0.6f},
        vec3 {1.0f},
    };

    array<mat44, 4> source_rest_locals {
        MakeModelAnimationRuntimeProceduralTestMatrix(translations[0], rotations[0], scales[0]),
        MakeModelAnimationRuntimeProceduralTestMatrix(translations[1], rotations[1], scales[1]),
        MakeModelAnimationRuntimeProceduralTestMatrix(translations[2], rotations[2], scales[2]),
        MakeModelAnimationRuntimeProceduralTestMatrix(translations[3], rotations[3], scales[3]),
    };
    constexpr string_view model_description {"Models/RuntimeProcedural.fo3d"};
    ModelSkeletonSource base_skeleton {};
    base_skeleton.FileName = "Models/RuntimeProcedural.fbx";
    base_skeleton.Joints = {
        MakeModelAnimationRuntimeProceduralTestJoint("Root", {"Root"}, source_rest_locals[0]),
        MakeModelAnimationRuntimeProceduralTestJoint("Body", {"Root", "Body"}, source_rest_locals[1]),
        MakeModelAnimationRuntimeProceduralTestJoint("Head", {"Root", "Body", "Head"}, source_rest_locals[2]),
        MakeModelAnimationRuntimeProceduralTestJoint("Leaf", {"Root", "Body", "Head", "Leaf"}, source_rest_locals[3]),
    };
    ModelSkeletonCompatibilityReport compatibility_report {BuildModelSkeletonCompatibilityReport(base_skeleton, {})};
    ModelAnimationRigArtifacts artifacts {BuildModelAnimationRigArtifacts(model_description, base_skeleton, compatibility_report, {}, false)};
    ModelAnimationRigData rig_data {BuildModelAnimationRigData(std::move(artifacts), {})};
    vector<uint8_t> serialized {WriteModelAnimationRigData(rig_data, "procedural runtime pose test")};

    ModelAnimationRuntimeProceduralTestFixture fixture {};
    fixture.Rig = LoadModelAnimationRuntimeRig(serialized, model_description, base_skeleton.FileName, false);
    REQUIRE(fixture.Rig);
    REQUIRE(fixture.Rig->GetJointCount() == source_rest_locals.size());
    REQUIRE(fixture.Rig->GetBaseJointMapping().size() == source_rest_locals.size());
    REQUIRE(fixture.Rig->GetBaseJointPresence().size() == source_rest_locals.size());
    fixture.RootJoint = fixture.Rig->GetBaseJointMapping()[0];
    fixture.BodyJoint = fixture.Rig->GetBaseJointMapping()[1];
    fixture.HeadJoint = fixture.Rig->GetBaseJointMapping()[2];
    fixture.LeafJoint = fixture.Rig->GetBaseJointMapping()[3];
    REQUIRE(fixture.Rig->GetJointName(fixture.RootJoint) == "Root");
    REQUIRE(fixture.Rig->GetJointName(fixture.BodyJoint) == "Body");
    REQUIRE(fixture.Rig->GetJointName(fixture.HeadJoint) == "Head");
    REQUIRE(fixture.Rig->GetJointName(fixture.LeafJoint) == "Leaf");

    for (size_t source_joint {0}; source_joint < source_rest_locals.size(); source_joint++) {
        size_t runtime_joint {fixture.Rig->GetBaseJointMapping()[source_joint]};
        REQUIRE(fixture.Rig->GetBaseJointPresence()[runtime_joint] == 1);
        fixture.RestLocals[runtime_joint] = source_rest_locals[source_joint];
    }

    return fixture;
}

#endif

TEST_CASE("ModelAnimationRuntimePosesEvaluateIdenticallyOnClientWorkers")
{
    // Pose evaluation is the kernel client workers run, and the claim behind it is that separate poses
    // over one shared rig are independent: the same inputs run twice must give bit-identical world matrices
    ModelAnimationRuntimeProceduralTestFixture fixture = BuildModelAnimationRuntimeProceduralTestFixture();
    constexpr size_t POSE_COUNT = 24;

    auto make_root_matrix = [](size_t index) {
        float32_t offset = numeric_cast<float32_t>(index);
        return glm::translate(mat44 {1.0f}, vec3 {offset, offset * 0.5f, -offset * 0.25f});
    };
    auto make_procedural_rotations = [&fixture](size_t index) {
        float32_t body_angle = glm::radians(numeric_cast<float32_t>(index) * 3.0f - 30.0f);
        float32_t head_angle = glm::radians(numeric_cast<float32_t>(index) * -2.0f + 15.0f);

        return array<ModelAnimationRuntimePose::ProceduralLocalRotation, 2> {
            ModelAnimationRuntimePose::ProceduralLocalRotation {.JointIndex = fixture.BodyJoint, .Rotation = glm::angleAxis(body_angle, vec3 {1.0f, 0.0f, 0.0f})},
            ModelAnimationRuntimePose::ProceduralLocalRotation {.JointIndex = fixture.HeadJoint, .Rotation = glm::angleAxis(head_angle, vec3 {1.0f, 0.0f, 0.0f})},
        };
    };

    auto evaluate_all = [&](vector<unique_ptr<ModelAnimationRuntimePose>>& poses, nptr<WorkScheduler> scheduler) {
        auto evaluate_one = [&](size_t index) {
            array<ModelAnimationRuntimePose::TrackInput, 2> body_tracks {};
            array<ModelAnimationRuntimePose::TrackInput, 2> movement_tracks {};
            array<ModelAnimationRuntimePose::ProceduralLocalRotation, 2> procedural_rotations = make_procedural_rotations(index);

            poses[index]->Evaluate(body_tracks, movement_tracks, make_root_matrix(index), const_span<ModelAnimationRuntimePose::ProceduralLocalRotation> {procedural_rotations});
        };

        if (scheduler) {
            scheduler->RunBatch("PoseEvaluate", poses.size(), 1, evaluate_one);
        }
        else {
            for (size_t index = 0; index < poses.size(); index++) {
                evaluate_one(index);
            }
        }
    };

    auto read_all = [](const vector<unique_ptr<ModelAnimationRuntimePose>>& poses) {
        vector<vector<mat44>> result;
        result.reserve(poses.size());

        for (const auto& pose : poses) {
            const_span<mat44> world_matrices = pose->GetWorldMatrices();
            result.emplace_back(world_matrices.begin(), world_matrices.end());
        }

        return result;
    };

    auto make_poses = [&fixture]() {
        vector<unique_ptr<ModelAnimationRuntimePose>> poses;
        poses.reserve(POSE_COUNT);

        for (size_t index = 0; index < POSE_COUNT; index++) {
            poses.emplace_back(safe_alloc::make_unique<ModelAnimationRuntimePose>(fixture.Rig.get()));
        }

        return poses;
    };

    vector<unique_ptr<ModelAnimationRuntimePose>> serial_poses = make_poses();
    evaluate_all(serial_poses, nullptr);
    vector<vector<mat44>> expected = read_all(serial_poses);

    WorkScheduler scheduler {"test-pose-evaluate", 4};
    vector<unique_ptr<ModelAnimationRuntimePose>> parallel_poses = make_poses();

    // Repeated so a single lucky interleaving cannot pass for independence
    for (int32_t round = 0; round < 8; round++) {
        evaluate_all(parallel_poses, &scheduler);
        vector<vector<mat44>> actual = read_all(parallel_poses);

        REQUIRE(actual.size() == expected.size());

        for (size_t index = 0; index < actual.size(); index++) {
            CAPTURE(round, index);
            REQUIRE(actual[index].size() == expected[index].size());

            for (size_t joint = 0; joint < actual[index].size(); joint++) {
                CheckModelAnimationRuntimeProceduralTestMatrixExact(actual[index][joint], expected[index][joint]);
            }
        }
    }

    CHECK(scheduler.GetDiagnostics().ParallelBatches == 8);
}

TEST_CASE("ModelAnimationRuntimePoseAppliesBoundedProceduralPreRotations")
{
#if FO_ENABLE_3D
    ModelAnimationRuntimeProceduralTestFixture fixture {BuildModelAnimationRuntimeProceduralTestFixture()};
    ModelAnimationRuntimePose pose {fixture.Rig.get()};
    mat44 root_matrix {MakeModelAnimationRuntimeProceduralTestMatrix(vec3 {100.0f, -20.0f, 7.0f}, glm::angleAxis(glm::radians(31.0f), glm::normalize(vec3 {1.0f, 2.0f, 1.0f})), vec3 {0.9f, 1.1f, 1.3f})};
    quaternion body_rotation {glm::angleAxis(glm::radians(37.0f), vec3 {0.0f, 1.0f, 0.0f})};
    quaternion head_rotation {glm::angleAxis(glm::radians(-29.0f), vec3 {1.0f, 0.0f, 0.0f})};
    array<ModelAnimationRuntimePose::ProceduralLocalRotation, 2> procedural_rotations {
        ModelAnimationRuntimePose::ProceduralLocalRotation {.JointIndex = fixture.BodyJoint, .Rotation = body_rotation},
        ModelAnimationRuntimePose::ProceduralLocalRotation {.JointIndex = fixture.HeadJoint, .Rotation = head_rotation},
    };

    pose.Evaluate({}, {}, root_matrix, procedural_rotations);

    mat44 expected_root {root_matrix * fixture.RestLocals[fixture.RootJoint]};
    mat44 expected_body {expected_root * glm::mat4_cast(body_rotation) * fixture.RestLocals[fixture.BodyJoint]};
    mat44 expected_head {expected_body * glm::mat4_cast(head_rotation) * fixture.RestLocals[fixture.HeadJoint]};
    mat44 expected_leaf {expected_head * fixture.RestLocals[fixture.LeafJoint]};
    array<mat44, 4> expected_final_locals {mat44 {1.0f}, mat44 {1.0f}, mat44 {1.0f}, mat44 {1.0f}};
    expected_final_locals[fixture.RootJoint] = fixture.RestLocals[fixture.RootJoint];
    expected_final_locals[fixture.BodyJoint] = glm::mat4_cast(body_rotation) * fixture.RestLocals[fixture.BodyJoint];
    expected_final_locals[fixture.HeadJoint] = glm::mat4_cast(head_rotation) * fixture.RestLocals[fixture.HeadJoint];
    expected_final_locals[fixture.LeafJoint] = fixture.RestLocals[fixture.LeafJoint];
    array<mat44, 4> expected_world {mat44 {1.0f}, mat44 {1.0f}, mat44 {1.0f}, mat44 {1.0f}};
    expected_world[fixture.RootJoint] = expected_root;
    expected_world[fixture.BodyJoint] = expected_body;
    expected_world[fixture.HeadJoint] = expected_head;
    expected_world[fixture.LeafJoint] = expected_leaf;
    REQUIRE(pose.GetJointCount() == expected_world.size());

    for (size_t joint {0}; joint < expected_world.size(); joint++) {
        CheckModelAnimationRuntimeProceduralTestMatrix(ComposeModelAnimationRuntimeProceduralTestTransform(pose.GetBodyLocalTransform(joint)), fixture.RestLocals[joint]);
        CheckModelAnimationRuntimeProceduralTestMatrix(ComposeModelAnimationRuntimeProceduralTestTransform(pose.GetFinalLocalTransform(joint)), expected_final_locals[joint]);
        CheckModelAnimationRuntimeProceduralTestMatrix(pose.GetWorldMatrices()[joint], expected_world[joint]);
    }

    vector<mat44> first_evaluation {pose.GetWorldMatrices().begin(), pose.GetWorldMatrices().end()};
    pose.Evaluate({}, {}, root_matrix, procedural_rotations);

    for (size_t joint {0}; joint < expected_world.size(); joint++) {
        CheckModelAnimationRuntimeProceduralTestMatrix(ComposeModelAnimationRuntimeProceduralTestTransform(pose.GetBodyLocalTransform(joint)), fixture.RestLocals[joint]);
        CheckModelAnimationRuntimeProceduralTestMatrix(ComposeModelAnimationRuntimeProceduralTestTransform(pose.GetFinalLocalTransform(joint)), expected_final_locals[joint]);
        CheckModelAnimationRuntimeProceduralTestMatrix(pose.GetWorldMatrices()[joint], first_evaluation[joint]);
        CheckModelAnimationRuntimeProceduralTestMatrix(pose.GetWorldMatrices()[joint], expected_world[joint]);
    }
#else
    SUCCEED();
#endif
}

TEST_CASE("ModelAnimationRuntimePoseRejectsInvalidProceduralRotationsBeforeMutation")
{
#if FO_ENABLE_3D
    ModelAnimationRuntimeProceduralTestFixture fixture {BuildModelAnimationRuntimeProceduralTestFixture()};
    ModelAnimationRuntimePose pose {fixture.Rig.get()};
    mat44 root_matrix {glm::translate(mat44 {1.0f}, vec3 {10.0f, 20.0f, 30.0f})};
    pose.Evaluate({}, {}, root_matrix);
    vector<mat44> before_world {pose.GetWorldMatrices().begin(), pose.GetWorldMatrices().end()};
    vector<mat44> before_body_locals {};
    vector<mat44> before_final_locals {};
    before_body_locals.reserve(pose.GetJointCount());
    before_final_locals.reserve(pose.GetJointCount());

    for (size_t joint {0}; joint < pose.GetJointCount(); joint++) {
        before_body_locals.emplace_back(ComposeModelAnimationRuntimeProceduralTestTransform(pose.GetBodyLocalTransform(joint)));
        before_final_locals.emplace_back(ComposeModelAnimationRuntimeProceduralTestTransform(pose.GetFinalLocalTransform(joint)));
    }

    SECTION("bounded count")
    {
        array<ModelAnimationRuntimePose::ProceduralLocalRotation, ModelAnimationRuntimePose::MAX_PROCEDURAL_ROTATIONS + 1> rotations {};
        CHECK_THROWS_WITH(pose.Evaluate({}, {}, root_matrix, rotations), Catch::Matchers::ContainsSubstring("too many procedural rotations"));
    }

    SECTION("joint index")
    {
        array<ModelAnimationRuntimePose::ProceduralLocalRotation, 1> rotations {
            ModelAnimationRuntimePose::ProceduralLocalRotation {.JointIndex = pose.GetJointCount()},
        };
        CHECK_THROWS_WITH(pose.Evaluate({}, {}, root_matrix, rotations), Catch::Matchers::ContainsSubstring("outside"));
    }

    SECTION("finite quaternion")
    {
        array<ModelAnimationRuntimePose::ProceduralLocalRotation, 1> rotations {
            ModelAnimationRuntimePose::ProceduralLocalRotation {
                .JointIndex = fixture.BodyJoint,
                .Rotation = quaternion {std::numeric_limits<float32_t>::quiet_NaN(), 0.0f, 0.0f, 0.0f},
            },
        };
        CHECK_THROWS_WITH(pose.Evaluate({}, {}, root_matrix, rotations), Catch::Matchers::ContainsSubstring("non-finite"));
    }

    SECTION("normalized quaternion")
    {
        array<ModelAnimationRuntimePose::ProceduralLocalRotation, 1> rotations {
            ModelAnimationRuntimePose::ProceduralLocalRotation {.JointIndex = fixture.BodyJoint, .Rotation = quaternion {2.0f, 0.0f, 0.0f, 0.0f}},
        };
        CHECK_THROWS_WITH(pose.Evaluate({}, {}, root_matrix, rotations), Catch::Matchers::ContainsSubstring("not normalized"));
    }

    SECTION("duplicate joint")
    {
        array<ModelAnimationRuntimePose::ProceduralLocalRotation, 2> rotations {
            ModelAnimationRuntimePose::ProceduralLocalRotation {.JointIndex = fixture.HeadJoint},
            ModelAnimationRuntimePose::ProceduralLocalRotation {.JointIndex = fixture.HeadJoint},
        };
        CHECK_THROWS_WITH(pose.Evaluate({}, {}, root_matrix, rotations), Catch::Matchers::ContainsSubstring("duplicate"));
    }

    for (size_t joint {0}; joint < before_world.size(); joint++) {
        CheckModelAnimationRuntimeProceduralTestMatrixExact(ComposeModelAnimationRuntimeProceduralTestTransform(pose.GetBodyLocalTransform(joint)), before_body_locals[joint]);
        CheckModelAnimationRuntimeProceduralTestMatrixExact(ComposeModelAnimationRuntimeProceduralTestTransform(pose.GetFinalLocalTransform(joint)), before_final_locals[joint]);
        CheckModelAnimationRuntimeProceduralTestMatrixExact(pose.GetWorldMatrices()[joint], before_world[joint]);
    }
#else
    SUCCEED();
#endif
}

TEST_CASE("ModelAnimationRuntimePoseWorldOverrideDoesNotRecomputeDescendants")
{
#if FO_ENABLE_3D
    ModelAnimationRuntimeProceduralTestFixture fixture {BuildModelAnimationRuntimeProceduralTestFixture()};
    ModelAnimationRuntimePose pose {fixture.Rig.get()};
    mat44 root_matrix {glm::translate(mat44 {1.0f}, vec3 {10.0f, 20.0f, 30.0f})};
    array<ModelAnimationRuntimePose::ProceduralLocalRotation, 1> procedural_rotations {
        ModelAnimationRuntimePose::ProceduralLocalRotation {
            .JointIndex = fixture.HeadJoint,
            .Rotation = glm::angleAxis(glm::radians(27.0f), vec3 {0.0f, 1.0f, 0.0f}),
        },
    };
    pose.Evaluate({}, {}, root_matrix, procedural_rotations);
    vector<mat44> before_world {pose.GetWorldMatrices().begin(), pose.GetWorldMatrices().end()};
    vector<mat44> before_body_locals {};
    vector<mat44> before_final_locals {};
    before_body_locals.reserve(pose.GetJointCount());
    before_final_locals.reserve(pose.GetJointCount());

    for (size_t joint {0}; joint < pose.GetJointCount(); joint++) {
        before_body_locals.emplace_back(ComposeModelAnimationRuntimeProceduralTestTransform(pose.GetBodyLocalTransform(joint)));
        before_final_locals.emplace_back(ComposeModelAnimationRuntimeProceduralTestTransform(pose.GetFinalLocalTransform(joint)));
    }

    mat44 override_matrix {MakeModelAnimationRuntimeProceduralTestMatrix(vec3 {-50.0f, 80.0f, 12.0f}, glm::angleAxis(glm::radians(61.0f), glm::normalize(vec3 {1.0f, 1.0f, 2.0f})), vec3 {1.7f, 0.6f, 2.2f})};
    pose.OverrideWorldMatrix(fixture.BodyJoint, override_matrix);
    CheckModelAnimationRuntimeProceduralTestMatrixExact(pose.GetWorldMatrices()[fixture.BodyJoint], override_matrix);

    for (size_t joint : {fixture.RootJoint, fixture.HeadJoint, fixture.LeafJoint}) {
        CheckModelAnimationRuntimeProceduralTestMatrixExact(pose.GetWorldMatrices()[joint], before_world[joint]);
    }

    for (size_t joint {0}; joint < pose.GetJointCount(); joint++) {
        CheckModelAnimationRuntimeProceduralTestMatrixExact(ComposeModelAnimationRuntimeProceduralTestTransform(pose.GetBodyLocalTransform(joint)), before_body_locals[joint]);
        CheckModelAnimationRuntimeProceduralTestMatrixExact(ComposeModelAnimationRuntimeProceduralTestTransform(pose.GetFinalLocalTransform(joint)), before_final_locals[joint]);
    }

    mat44 invalid_matrix {override_matrix};
    invalid_matrix[2][1] = std::numeric_limits<float32_t>::infinity();
    CHECK_THROWS_WITH(pose.OverrideWorldMatrix(fixture.BodyJoint, invalid_matrix), Catch::Matchers::ContainsSubstring("world override matrix"));
    CHECK_THROWS_WITH(pose.OverrideWorldMatrix(pose.GetJointCount(), override_matrix), Catch::Matchers::ContainsSubstring("outside"));
    CheckModelAnimationRuntimeProceduralTestMatrixExact(pose.GetWorldMatrices()[fixture.BodyJoint], override_matrix);

    for (size_t joint {0}; joint < pose.GetJointCount(); joint++) {
        CheckModelAnimationRuntimeProceduralTestMatrixExact(ComposeModelAnimationRuntimeProceduralTestTransform(pose.GetBodyLocalTransform(joint)), before_body_locals[joint]);
        CheckModelAnimationRuntimeProceduralTestMatrixExact(ComposeModelAnimationRuntimeProceduralTestTransform(pose.GetFinalLocalTransform(joint)), before_final_locals[joint]);
    }
#else
    SUCCEED();
#endif
}

#if FO_ENABLE_3D

struct ModelAnimationRuntimeIkTestFixture
{
    unique_nptr<ModelAnimationRuntimeRig> Rig {};
    size_t Shoulder {};
    size_t Elbow {};
    size_t Hand {};
};

// A unit two-bone arm bent at a right angle: shoulder at the origin, elbow at +X, hand at +X+Y
static auto BuildModelAnimationRuntimeIkTestFixture() -> ModelAnimationRuntimeIkTestFixture
{
    constexpr string_view model_description {"Models/RuntimeIk.fo3d"};
    ModelSkeletonSource base_skeleton {};
    base_skeleton.FileName = "Models/RuntimeIk.fbx";
    base_skeleton.Joints = {
        MakeModelAnimationRuntimeProceduralTestJoint("Shoulder", {"Shoulder"}, mat44 {1.0f}),
        MakeModelAnimationRuntimeProceduralTestJoint("Elbow", {"Shoulder", "Elbow"}, MakeModelAnimationRuntimeProceduralTestMatrix(vec3 {1.0f, 0.0f, 0.0f}, glm::angleAxis(glm::radians(90.0f), vec3 {0.0f, 0.0f, 1.0f}), vec3 {1.0f})),
        MakeModelAnimationRuntimeProceduralTestJoint("Hand", {"Shoulder", "Elbow", "Hand"}, MakeModelAnimationRuntimeProceduralTestMatrix(vec3 {1.0f, 0.0f, 0.0f}, quaternion {1.0f, 0.0f, 0.0f, 0.0f}, vec3 {1.0f})),
    };
    ModelSkeletonCompatibilityReport compatibility_report {BuildModelSkeletonCompatibilityReport(base_skeleton, {})};
    ModelAnimationRigArtifacts artifacts {BuildModelAnimationRigArtifacts(model_description, base_skeleton, compatibility_report, {}, false)};
    ModelAnimationRigData rig_data {BuildModelAnimationRigData(std::move(artifacts), {})};
    vector<uint8_t> serialized {WriteModelAnimationRigData(rig_data, "two-bone IK runtime pose test")};

    ModelAnimationRuntimeIkTestFixture fixture {};
    fixture.Rig = LoadModelAnimationRuntimeRig(serialized, model_description, base_skeleton.FileName, false);
    REQUIRE(fixture.Rig);
    REQUIRE(fixture.Rig->GetJointCount() == 3);
    fixture.Shoulder = fixture.Rig->GetBaseJointMapping()[0];
    fixture.Elbow = fixture.Rig->GetBaseJointMapping()[1];
    fixture.Hand = fixture.Rig->GetBaseJointMapping()[2];

    return fixture;
}

static auto GetModelAnimationRuntimeIkTestPosition(const ModelAnimationRuntimePose& pose, size_t joint) -> vec3
{
    return vec3 {pose.GetWorldMatrices()[joint][3]};
}

#endif

TEST_CASE("ModelAnimationRuntimePoseAppliesJointSpaceProceduralRotations")
{
#if FO_ENABLE_3D
    ModelAnimationRuntimeProceduralTestFixture fixture {BuildModelAnimationRuntimeProceduralTestFixture()};
    ModelAnimationRuntimePose pose {fixture.Rig.get()};
    mat44 root_matrix {glm::translate(mat44 {1.0f}, vec3 {3.0f, -4.0f, 5.0f})};
    quaternion steer_rotation {glm::angleAxis(glm::radians(25.0f), vec3 {0.0f, 1.0f, 0.0f})};
    array<ModelAnimationRuntimePose::ProceduralLocalRotation, 1> procedural_rotations {
        ModelAnimationRuntimePose::ProceduralLocalRotation {.JointIndex = fixture.HeadJoint, .Rotation = steer_rotation, .JointSpace = true},
    };

    pose.Evaluate({}, {}, root_matrix, procedural_rotations);

    // The joint turns about its own axes: its translation stays, its rotation gains the steer on the right
    ModelAnimationRuntimeTransform rest {pose.GetBodyLocalTransform(fixture.HeadJoint)};
    ModelAnimationRuntimeTransform steered {pose.GetFinalLocalTransform(fixture.HeadJoint)};
    CheckModelAnimationRuntimeProceduralTestMatrix(ComposeModelAnimationRuntimeProceduralTestTransform(steered), MakeModelAnimationRuntimeProceduralTestMatrix(rest.Translation, rest.Rotation * steer_rotation, rest.Scale));

    mat44 expected_head {pose.GetWorldMatrices()[fixture.BodyJoint] * MakeModelAnimationRuntimeProceduralTestMatrix(rest.Translation, rest.Rotation * steer_rotation, rest.Scale)};
    CheckModelAnimationRuntimeProceduralTestMatrix(pose.GetWorldMatrices()[fixture.HeadJoint], expected_head);
#else
    SUCCEED();
#endif
}

TEST_CASE("ModelAnimationRuntimePoseSolvesTwoBoneIk")
{
#if FO_ENABLE_3D
    ModelAnimationRuntimeIkTestFixture fixture {BuildModelAnimationRuntimeIkTestFixture()};
    ModelAnimationRuntimePose pose {fixture.Rig.get()};
    ModelAnimationRuntimePose::TwoBoneIkChain chain {.StartJoint = fixture.Shoulder, .MidJoint = fixture.Elbow, .EndJoint = fixture.Hand};

    // A sprite root scales and tilts the skeleton; the solve still lands in the root's space
    float32_t root_scale {3.0f};
    mat44 root_matrix {glm::translate(mat44 {1.0f}, vec3 {50.0f, 20.0f, -7.0f}) * glm::rotate(mat44 {1.0f}, glm::radians(30.0f), vec3 {1.0f, 0.0f, 0.0f}) * glm::scale(mat44 {1.0f}, vec3 {root_scale})};
    auto to_world {[&root_matrix](vec3 local) { return vec3 {root_matrix * glm::vec4 {local, 1.0f}}; }};

    SECTION("reachable target")
    {
        pose.Evaluate({}, {}, root_matrix);
        vec3 original_elbow {GetModelAnimationRuntimeIkTestPosition(pose, fixture.Elbow)};
        vec3 target {to_world(vec3 {1.2f, 0.9f, 0.4f})};

        CHECK(pose.SolveTwoBoneIk(chain, target));

        vec3 shoulder {GetModelAnimationRuntimeIkTestPosition(pose, fixture.Shoulder)};
        vec3 elbow {GetModelAnimationRuntimeIkTestPosition(pose, fixture.Elbow)};
        vec3 hand {GetModelAnimationRuntimeIkTestPosition(pose, fixture.Hand)};
        CHECK(glm::distance(hand, target) == Catch::Approx(0.0f).margin(1.0e-3f * root_scale));
        CHECK(glm::distance(shoulder, elbow) == Catch::Approx(root_scale).margin(1.0e-3f));
        CHECK(glm::distance(elbow, hand) == Catch::Approx(root_scale).margin(1.0e-3f));

        // The elbow keeps the side of the evaluated bend
        vec3 axis {glm::normalize(target - shoulder)};
        vec3 original_side {original_elbow - shoulder - axis * glm::dot(original_elbow - shoulder, axis)};
        vec3 solved_side {elbow - shoulder - axis * glm::dot(elbow - shoulder, axis)};
        CHECK(glm::dot(original_side, solved_side) > 0.0f);
    }

    SECTION("unreachable target stretches toward it")
    {
        pose.Evaluate({}, {}, root_matrix);
        vec3 target {to_world(vec3 {5.0f, 1.0f, 0.0f})};

        CHECK_FALSE(pose.SolveTwoBoneIk(chain, target));

        vec3 shoulder {GetModelAnimationRuntimeIkTestPosition(pose, fixture.Shoulder)};
        vec3 hand {GetModelAnimationRuntimeIkTestPosition(pose, fixture.Hand)};
        vec3 direction {glm::normalize(hand - shoulder)};
        CHECK(glm::dot(direction, glm::normalize(target - shoulder)) == Catch::Approx(1.0f).margin(1.0e-3f));
        CHECK(glm::distance(shoulder, hand) == Catch::Approx(2.0f * root_scale).margin(1.0e-2f));
    }

    SECTION("rejects invalid chains and targets")
    {
        pose.Evaluate({}, {}, root_matrix);

        CHECK_THROWS_WITH(pose.SolveTwoBoneIk({.StartJoint = fixture.Shoulder, .MidJoint = fixture.Elbow, .EndJoint = pose.GetJointCount()}, vec3 {}), Catch::Matchers::ContainsSubstring("outside joint range"));
        CHECK_THROWS_WITH(pose.SolveTwoBoneIk(chain, vec3 {std::numeric_limits<float32_t>::quiet_NaN(), 0.0f, 0.0f}), Catch::Matchers::ContainsSubstring("not finite"));
    }
#else
    SUCCEED();
#endif
}

FO_END_NAMESPACE

#endif
