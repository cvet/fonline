// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "ModelSpriteLayout.h"

#if FO_ENABLE_3D

FO_BEGIN_NAMESPACE

TEST_CASE("ModelSpriteAdaptiveQuality", "[model]")
{
    ModelSpriteBudget budget {};
    CHECK(ResolveModelSpriteLevel(budget, MODEL_QUALITY_AUTOMATIC, 2, false, 16.0f, 0.0f) == MODEL_SPRITE_LEVEL_DETAIL);
    CHECK(ResolveModelSpriteLevel(budget, MODEL_QUALITY_AUTOMATIC, 100, false, 1000.0f, 0.0f) == MODEL_SPRITE_LEVEL_DETAIL);

    for (int32_t i {0}; i < 30; i++) {
        (void)ResolveModelSpriteLevel(budget, MODEL_QUALITY_AUTOMATIC, 100, false, 16.0f, 0.0f);
    }

    CHECK(budget.Level == MODEL_SPRITE_LEVEL_LOW);
    CHECK(ResolveModelSpriteLevel(budget, MODEL_QUALITY_AUTOMATIC, 1, false, 16.0f, 0.0f) == MODEL_SPRITE_LEVEL_LOW);

    for (int32_t i {0}; i < 60; i++) {
        (void)ResolveModelSpriteLevel(budget, MODEL_QUALITY_AUTOMATIC, 1, false, 16.0f, 0.0f);
    }

    CHECK(budget.Level == MODEL_SPRITE_LEVEL_DETAIL);
    CHECK(ResolveModelSpriteLevel(budget, MODEL_QUALITY_MAXIMUM, 200, false, 80.0f, 0.0f) == MODEL_SPRITE_LEVEL_DETAIL);
    CHECK(ResolveModelSpriteLevel(budget, MODEL_QUALITY_PERFORMANCE, 1, false, 16.0f, 0.0f) == MODEL_SPRITE_LEVEL_LOW);

    ModelSpriteBudget balanced {};
    CHECK(ResolveModelSpriteLevel(balanced, MODEL_QUALITY_BALANCED, 1, false, 16.0f, 0.0f) == MODEL_SPRITE_LEVEL_FULL);

    CHECK_FALSE(UsesModelDetail(MODEL_QUALITY_FIXED));
    CHECK(UsesModelDetail(MODEL_QUALITY_AUTOMATIC));
    CHECK(UsesModelDetail(MODEL_QUALITY_MAXIMUM));
    CHECK(UsesModelDetail(MODEL_QUALITY_BALANCED));
    CHECK_FALSE(UsesModelDetail(MODEL_QUALITY_PERFORMANCE));
}

TEST_CASE("ModelSpriteLevelFollowsLoadAndNotTheFrameCap", "[model]")
{
    // A frame cap adds a known wait, so the same interval is load without the cap and an idle client with it
    auto settle {[](ModelSpriteBudget& budget, int32_t count, float32_t frame_ms, float32_t cap_ms) -> int32_t {
        for (float32_t elapsed {0.0f}; elapsed < 5000.0f; elapsed += frame_ms) {
            (void)ResolveModelSpriteLevel(budget, MODEL_QUALITY_AUTOMATIC, count, false, frame_ms, cap_ms);
        }

        return budget.Level;
    }};

    for (float32_t fps : {30.0f, 40.0f, 50.0f}) {
        INFO("cap " << fps << " FPS");
        float32_t frame_ms {1000.0f / fps};

        ModelSpriteBudget capped {};
        CHECK(settle(capped, 2, frame_ms, frame_ms) == MODEL_SPRITE_LEVEL_DETAIL);
        CHECK(settle(capped, 10, frame_ms, frame_ms) == MODEL_SPRITE_LEVEL_FULL);

        // One hitch may lower the level for a moment, and the capped interval alone must let it recover
        CHECK(settle(capped, 10, 80.0f, 0.0f) == MODEL_SPRITE_LEVEL_LOW);
        CHECK(settle(capped, 10, frame_ms, frame_ms) == MODEL_SPRITE_LEVEL_FULL);
    }

    ModelSpriteBudget loaded {};
    CHECK(settle(loaded, 10, 1000.0f / 30.0f, 0.0f) == MODEL_SPRITE_LEVEL_LOW);

    // The client misses its own cap by far, which is load again
    ModelSpriteBudget overloaded {};
    CHECK(settle(overloaded, 10, 78.0f, 1000.0f / 30.0f) == MODEL_SPRITE_LEVEL_LOW);
}

TEST_CASE("ModelSpriteLevelIsStableWhileThePopulationCrossesABandEdge", "[model]")
{
    // The population alternates every half a second. Returns how many times the level changed over the last ten seconds
    auto alternate {[](ModelSpriteBudget& budget, int32_t mode, bool close_zoom, int32_t first, int32_t second) -> int32_t {
        constexpr int32_t frames_per_side {31};
        constexpr int32_t sides {24};
        constexpr int32_t settling_sides {4};
        int32_t changes {0};

        for (int32_t side {0}; side < sides; side++) {
            for (int32_t frame {0}; frame < frames_per_side; frame++) {
                int32_t previous {budget.Level};
                int32_t level {ResolveModelSpriteLevel(budget, mode, side % 2 == 0 ? first : second, close_zoom, 16.0f, 0.0f)};

                if (side >= settling_sides && level != previous) {
                    changes++;
                }
            }
        }

        return changes;
    }};

    auto crowd {[]() -> ModelSpriteBudget {
        ModelSpriteBudget budget {};
        CHECK(ResolveModelSpriteLevel(budget, MODEL_QUALITY_AUTOMATIC, 100, false, 16.0f, 0.0f) == MODEL_SPRITE_LEVEL_LOW);
        return budget;
    }};

    SECTION("ARecoveringCrowdLeavesTheLowestLevel")
    {
        ModelSpriteBudget budget {crowd()};
        int32_t frames {0};

        for (; budget.Level == MODEL_SPRITE_LEVEL_LOW && frames < 200; frames++) {
            (void)ResolveModelSpriteLevel(budget, MODEL_QUALITY_AUTOMATIC, (frames / 20) % 2 == 0 ? 25 : 26, false, 16.0f, 0.0f);
        }

        CHECK(numeric_cast<float32_t>(frames) * 16.0f < 1000.0f);
        CHECK(alternate(budget, MODEL_QUALITY_AUTOMATIC, false, 25, 26) == 0);
        CHECK(budget.Level == MODEL_SPRITE_LEVEL_MEDIUM);
    }

    SECTION("TheCloseZoomDiscountIsSmoothed")
    {
        ModelSpriteBudget budget {};
        CHECK(alternate(budget, MODEL_QUALITY_AUTOMATIC, true, 25, 26) == 0);
        CHECK(budget.Level == MODEL_SPRITE_LEVEL_MEDIUM);
    }

    SECTION("TheBalancedModeIsSmoothed")
    {
        ModelSpriteBudget budget {};
        CHECK(alternate(budget, MODEL_QUALITY_BALANCED, false, 60, 61) == 0);
        CHECK(budget.Level == MODEL_SPRITE_LEVEL_LOW);
    }

    SECTION("TheCloseZoomDiscountKeepsTheLoadThreshold")
    {
        // The lower level itself shortens the frame, which must not count as recovery until the ordinary threshold
        ModelSpriteBudget budget {};
        int32_t changes {0};

        for (int32_t frame {0}; frame < 1000; frame++) {
            int32_t previous {budget.Level};
            int32_t level {ResolveModelSpriteLevel(budget, MODEL_QUALITY_AUTOMATIC, 8, true, previous == MODEL_SPRITE_LEVEL_DETAIL ? 26.0f : 21.0f, 0.0f)};
            changes += level != previous ? 1 : 0;
        }

        CHECK(changes == 1);
        CHECK(budget.Level == MODEL_SPRITE_LEVEL_FULL);
    }
}

TEST_CASE("ModelSpriteRotatingBudget", "[model]")
{
    ModelSpriteRotation rotation {};
    array<int32_t, 200> visits {};

    for (int32_t frame {0}; frame < 100; frame++) {
        auto [first, count] {AllocateModelSpriteUpdates(rotation, visits.size(), 12, 10.0f, ModelSpriteBatch::Background)};
        CHECK(count == 24);

        for (size_t i {0}; i < count; i++) {
            visits[(first + i) % visits.size()]++;
        }
    }

    CHECK(std::ranges::all_of(visits, [](int32_t n) { return n == 12; }));
    CHECK(AllocateModelSpriteUpdates(rotation, 200, 12, 140.0f, ModelSpriteBatch::Background).second == 50);
    CHECK(AllocateModelSpriteUpdates(rotation, 0, 12, 10.0f, ModelSpriteBatch::Background).second == 0);
    CHECK(AllocateModelSpriteUpdates(rotation, 1, 60, 10.0f, ModelSpriteBatch::Full).second == 0);
    CHECK(AllocateModelSpriteUpdates(rotation, 1, 60, 10.0f, ModelSpriteBatch::Full).second == 1);
}

TEST_CASE("ModelSpriteMovingCrowdRotatesWithoutDelayingActions", "[model]")
{
    ModelSpriteRotation moving {};
    ModelSpriteRotation actions {};
    array<int32_t, 199> visits {};

    for (size_t frame {0}; frame < 2; frame++) {
        auto [first, count] {AllocateModelSpriteUpdates(moving, visits.size(), 24, 80.0f, ModelSpriteBatch::Moving)};
        CHECK(count == 100);
        CHECK(AllocateModelSpriteUpdates(actions, visits.size(), 24, 80.0f, ModelSpriteBatch::Full).second == visits.size());

        for (size_t i {0}; i < count; i++) {
            visits[(first + i) % visits.size()]++;
        }
    }

    CHECK(std::ranges::all_of(visits, [](int32_t n) { return n >= 1; }));
    CHECK(AllocateModelSpriteUpdates(moving, 200, 24, 10.0f, ModelSpriteBatch::Moving).second == 48);
    CHECK(AllocateModelSpriteUpdates(moving, 40, 24, 80.0f, ModelSpriteBatch::Moving).second == 32);
    CHECK(AllocateModelSpriteUpdates(moving, 15, 24, 80.0f, ModelSpriteBatch::Moving).second == 15);
}

TEST_CASE("ModelSpriteParticleFrameExpansionMovesPivotWithEnvelope", "[model][particle]")
{
    // Regression: a full-frame particle crop used to keep (16,65) while growing to 118x160, appending all new
    // space to the right and bottom and leaving the critter in the upper-left of the advertised particle frame
    optional<ModelSpriteFramePlacement> placement {CalculateModelSpriteFramePlacement(-40.0f, -71.0f, 74.0f, 85.0f, {16, 65}, 2.0f, {32, 74})};

    REQUIRE(placement);
    // 118 tight pixels quantize up to the frame grid; the height is already a multiple of it
    CHECK(placement->Size.width == 128);
    CHECK(placement->Size.height == 160);
    CHECK(placement->Pivot.x == 58);
    CHECK(placement->Pivot.y == 138);
}

TEST_CASE("ModelSpriteParticleFramePlacementPreservesLargerExistingSize", "[model][particle]")
{
    optional<ModelSpriteFramePlacement> placement {CalculateModelSpriteFramePlacement(-40.0f, -71.0f, 74.0f, 85.0f, {16, 65}, 2.0f, {140, 180})};

    REQUIRE(placement);
    CHECK(placement->Size.width == 140);
    CHECK(placement->Size.height == 180);
    CHECK(placement->Pivot.x == 58);
    CHECK(placement->Pivot.y == 138);
}

TEST_CASE("ModelSpriteParticleFramePlacementClampsExtremeFiniteBounds", "[model][particle]")
{
    optional<ModelSpriteFramePlacement> placement {CalculateModelSpriteFramePlacement(-std::numeric_limits<float32_t>::max(), -std::numeric_limits<float32_t>::max(), -std::numeric_limits<float32_t>::max(), -std::numeric_limits<float32_t>::max(), {16, 65}, 2.0f, {32, 74})};

    REQUIRE(placement);
    CHECK(placement->Size.width == 32);
    CHECK(placement->Size.height == 74);
    CHECK(placement->Pivot.x == 32);
    CHECK(placement->Pivot.y == 74);
}

TEST_CASE("ModelSpriteFramePlacementMergeContainsAlternatingEqualSizePivots", "[model][particle]")
{
    // Regression: a live attack-frame envelope alternated between adjacent pivots while retaining its 58x86 size.
    // Replacing the placement never converged; their root-relative union is only one pixel larger on each affected axis
    optional<ModelSpriteFramePlacement> merged {MergeModelSpriteFramePlacements(ModelSpriteFramePlacement {.Size = {58, 86}, .Pivot = {16, 65}}, ModelSpriteFramePlacement {.Size = {58, 86}, .Pivot = {17, 64}})};

    REQUIRE(merged);
    CHECK(merged->Size.width == 80);
    CHECK(merged->Size.height == 112);
    CHECK(merged->Pivot.x == 32);
    CHECK(merged->Pivot.y == 80);

    optional<ModelSpriteFramePlacement> contains_first {MergeModelSpriteFramePlacements(*merged, ModelSpriteFramePlacement {.Size = {58, 86}, .Pivot = {16, 65}})};
    optional<ModelSpriteFramePlacement> contains_second {MergeModelSpriteFramePlacements(*merged, ModelSpriteFramePlacement {.Size = {58, 86}, .Pivot = {17, 64}})};

    REQUIRE(contains_first);
    REQUIRE(contains_second);
    CHECK(contains_first->Size == merged->Size);
    CHECK(contains_first->Pivot == merged->Pivot);
    CHECK(contains_second->Size == merged->Size);
    CHECK(contains_second->Pivot == merged->Pivot);
}

TEST_CASE("ModelSpriteFramePlacementMergeAllowsRootOutsideTightFrame", "[model][particle]")
{
    // Regression: a preview model's tight envelope was entirely left of its root, so the current X pivot was five
    // pixels beyond the frame. That is a valid placement and must merge with a wider particle/animation envelope
    optional<ModelSpriteFramePlacement> merged {MergeModelSpriteFramePlacements(ModelSpriteFramePlacement {.Size = {130, 266}, .Pivot = {135, 210}}, ModelSpriteFramePlacement {.Size = {270, 274}, .Pivot = {98, 191}})};

    REQUIRE(merged);
    CHECK(merged->Size.width == 320);
    CHECK(merged->Size.height == 320);
    CHECK(merged->Pivot.x == 144);
    CHECK(merged->Pivot.y == 224);

    optional<ModelSpriteFramePlacement> contains_current {MergeModelSpriteFramePlacements(*merged, ModelSpriteFramePlacement {.Size = {130, 266}, .Pivot = {135, 210}})};
    optional<ModelSpriteFramePlacement> contains_required {MergeModelSpriteFramePlacements(*merged, ModelSpriteFramePlacement {.Size = {270, 274}, .Pivot = {98, 191}})};

    REQUIRE(contains_current);
    REQUIRE(contains_required);
    CHECK(contains_current->Size == merged->Size);
    CHECK(contains_current->Pivot == merged->Pivot);
    CHECK(contains_required->Size == merged->Size);
    CHECK(contains_required->Pivot == merged->Pivot);
}

TEST_CASE("ModelSpriteFrameSizesQuantizeSoAnimatedPosesReuseOneFrame", "[model][particle]")
{
    // A breathing pose missed the render-target cache and created a GPU texture per frame, so neighbouring
    // envelopes must share one frame and that frame must still contain the envelope
    optional<isize32> small {CalculateModelSpriteFrameSize(0.0f, 0.0f, 57.0f, 85.0f)};
    optional<isize32> grown {CalculateModelSpriteFrameSize(0.0f, 0.0f, 58.0f, 86.0f)};

    REQUIRE(small);
    REQUIRE(grown);
    CHECK(small->width == grown->width);
    CHECK(small->height == grown->height);
    CHECK(small->width % MODEL_SPRITE_FRAME_ALIGNMENT == 0);
    CHECK(small->height % MODEL_SPRITE_FRAME_ALIGNMENT == 0);
    CHECK(grown->width >= 58);
    CHECK(grown->height >= 86);

    // Crossing a grid step still grows the frame, so a pose that needs more room is never clipped
    optional<isize32> beyond_step {CalculateModelSpriteFrameSize(0.0f, 0.0f, 65.0f, 86.0f)};

    REQUIRE(beyond_step);
    CHECK(beyond_step->width > grown->width);
    CHECK(beyond_step->width >= 65);
}

TEST_CASE("ModelSpriteFramePlacementMergeStaysOnTheFrameGrid", "[model][particle]")
{
    // The atlas draw loop converges on the merge, so its output must be quantized too
    optional<ModelSpriteFramePlacement> merged {MergeModelSpriteFramePlacements(ModelSpriteFramePlacement {.Size = {58, 86}, .Pivot = {16, 65}}, ModelSpriteFramePlacement {.Size = {58, 86}, .Pivot = {17, 64}})};

    REQUIRE(merged);
    CHECK(merged->Size.width % MODEL_SPRITE_FRAME_ALIGNMENT == 0);
    CHECK(merged->Size.height % MODEL_SPRITE_FRAME_ALIGNMENT == 0);
    CHECK(merged->Pivot.x % MODEL_SPRITE_FRAME_ALIGNMENT == 0);
    CHECK(merged->Pivot.y % MODEL_SPRITE_FRAME_ALIGNMENT == 0);

    // Idempotent, otherwise the draw loop never settles and allocates a frame every pass
    optional<ModelSpriteFramePlacement> remerged {MergeModelSpriteFramePlacements(*merged, *merged)};

    REQUIRE(remerged);
    CHECK(remerged->Size == merged->Size);
    CHECK(remerged->Pivot == merged->Pivot);
}

TEST_CASE("ModelSpriteLightingLayoutRejectsACentimetreScaleEnvelopeWhileAPoseFits", "[model]")
{
    // Draw layout uses the current clip; lighting uses the aggregate model envelope. A centimetre-space rest pose
    // exceeds MIN_ATLAS_SIZE/FRAME_SCALE while the posed clip still fits; without clamp that must stay a rejected layout
    ModelBounds3D pose_bounds {.Min = {-0.2f, -0.05f, -0.35f}, .Max = {0.22f, 0.20f, 0.19f}};
    ModelBounds3D centimetre_bounds {.Min = pose_bounds.Min * 100.0f, .Max = pose_bounds.Max * 100.0f};
    mat44 identity {1.0f};
    constexpr float32_t projection_factor {32.0f};

    optional<ModelSpriteLayout> pose_layout {CalculateModelSpriteLayout(pose_bounds, identity, identity, projection_factor, false)};
    optional<ModelSpriteLayout> lighting_layout {CalculateModelSpriteLayout(centimetre_bounds, identity, identity, projection_factor, false)};

    REQUIRE(pose_layout);
    CHECK_FALSE(lighting_layout.has_value());
}

TEST_CASE("ModelSpriteMaxLogicalFrameFollowsTheTextureSettingAndTheDeviceAtlas", "[model]")
{
    isize32 setting_limited {ResolveModelSpriteMaxLogicalFrame(4096, 8192, 8192)};

    CHECK(setting_limited.width == 4096 / MODEL_SPRITE_FRAME_SCALE);
    CHECK(setting_limited.height == 4096 / MODEL_SPRITE_FRAME_SCALE);

    isize32 device_limited {ResolveModelSpriteMaxLogicalFrame(4096, 2048, 2048)};

    CHECK(device_limited.width == 2048 / MODEL_SPRITE_FRAME_SCALE);
    CHECK(device_limited.height == 2048 / MODEL_SPRITE_FRAME_SCALE);

    // The setting is one size for both axes, while the device atlas still limits each axis on its own
    isize32 narrow_device {ResolveModelSpriteMaxLogicalFrame(4096, 256, 8192)};

    CHECK(narrow_device.width == 256 / MODEL_SPRITE_FRAME_SCALE);
    CHECK(narrow_device.height == 4096 / MODEL_SPRITE_FRAME_SCALE);
}

TEST_CASE("ModelSpriteLayoutClampsAPreviewScaledEnvelopeToTheTextureCap", "[model]")
{
    // A small in-band model authored at Scale 3.6 and zoomed to 24 by a GUI preview: the yaw-union lighting envelope
    // misses the texture cap while the shorter clip can still fit, so clamping must keep both frames
    ModelBounds3D model_envelope {.Min = {-0.20386614f, -0.056669444f, -0.35195586f}, .Max = {0.2201885f, 0.20369606f, 0.19110201f}};
    ModelBounds3D clip_envelope {.Min = {-0.20386614f, -0.056669444f, -0.35195586f}, .Max = {0.2201885f, 0.1736367f, 0.14640921f}};
    mat44 post_direction {glm::rotate(mat44 {1.0f}, 25.6589f * DEG_TO_RAD_FLOAT, vec3 {1.0f, 0.0f, 0.0f})};
    mat44 pre_direction {glm::scale(mat44 {1.0f}, vec3 {3.6f * 24.0f})};
    constexpr float32_t projection_factor {32.0f};
    isize32 max_logical {ResolveModelSpriteMaxLogicalFrame(4096, 4096, 4096)};

    optional<ModelSpriteLayout> lighting {CalculateModelSpriteLayout(model_envelope, post_direction, pre_direction, projection_factor, false, false, max_logical)};

    CHECK_FALSE(lighting.has_value());

    optional<ModelSpriteLayout> clip_clamped {CalculateModelSpriteLayout(clip_envelope, post_direction, pre_direction, projection_factor, false, true, max_logical)};
    optional<ModelSpriteLayout> lighting_clamped {CalculateModelSpriteLayout(model_envelope, post_direction, pre_direction, projection_factor, false, true, max_logical)};

    REQUIRE(clip_clamped);
    REQUIRE(lighting_clamped);
    CHECK(clip_clamped->DrawSize.width <= max_logical.width);
    CHECK(clip_clamped->DrawSize.height <= max_logical.height);
    CHECK(lighting_clamped->DrawSize.width <= max_logical.width);
    CHECK(lighting_clamped->DrawSize.height <= max_logical.height);
}

TEST_CASE("ModelSpriteLayoutClampsEachAxisToAnAuthoredTextureCap", "[model]")
{
    ModelBounds3D huge {.Min = {-40.0f, 0.0f, -40.0f}, .Max = {40.0f, 20.0f, 40.0f}};
    mat44 identity {1.0f};
    isize32 max_logical {64, 128};

    optional<ModelSpriteLayout> rejected {CalculateModelSpriteLayout(huge, identity, identity, 32.0f, false, false, max_logical)};
    optional<ModelSpriteLayout> clamped {CalculateModelSpriteLayout(huge, identity, identity, 32.0f, false, true, max_logical)};

    CHECK_FALSE(rejected.has_value());
    REQUIRE(clamped);
    CHECK(clamped->DrawSize.width <= max_logical.width);
    CHECK(clamped->DrawSize.height <= max_logical.height);
}

TEST_CASE("ModelSpriteFramePlacementClampCropsWithoutMovingAFittingPivot", "[model]")
{
    ModelSpriteFramePlacement oversize {.Size = {4096, 64}, .Pivot = {16, 32}};
    ModelSpriteFramePlacement cropped {ClampModelSpriteFramePlacement(oversize, {256, 256})};

    CHECK(cropped.Size.width == 256);
    CHECK(cropped.Size.height == 64);
    CHECK(cropped.Pivot.x == 16);
    CHECK(cropped.Pivot.y == 32);
}

TEST_CASE("ModelSpriteViewRectStaysInsideTheDrawRectOfWiderBounds", "[model]")
{
    // The view rect anchors the critter name, so it must stay the idle-pose subset of the model bounds; a box grown
    // from live poses and attachments dwarfs the frame and drifts the name up
    ModelBounds3D model_bounds {.Min = {-0.9f, 0.0f, -0.7f}, .Max = {0.9f, 2.4f, 0.7f}};
    ModelBounds3D view_bounds {.Min = {-0.3f, 0.0f, -0.25f}, .Max = {0.3f, 1.8f, 0.25f}};
    mat44 identity {1.0f};

    optional<ModelSpriteLayout> model_layout {CalculateModelSpriteLayout(model_bounds, identity, identity, 32.0f, false)};
    optional<ModelSpriteLayout> view_layout {CalculateModelSpriteLayout(view_bounds, identity, identity, 32.0f, false)};

    REQUIRE(model_layout);
    REQUIRE(view_layout);
    CHECK(view_layout->ViewRect.width <= model_layout->DrawRect.width);
    CHECK(view_layout->ViewRect.height <= model_layout->DrawRect.height);
    CHECK(view_layout->ViewRect.x >= model_layout->DrawRect.x);
    CHECK(view_layout->ViewRect.y >= model_layout->DrawRect.y);
    CHECK(view_layout->ViewRect.x + view_layout->ViewRect.width <= model_layout->DrawRect.x + model_layout->DrawRect.width);
    CHECK(view_layout->ViewRect.y + view_layout->ViewRect.height <= model_layout->DrawRect.y + model_layout->DrawRect.height);
}

TEST_CASE("ModelSpriteViewBoundsFollowALowerPoseButNeverAHigherOne", "[model]")
{
    // A corpse or a prone body must wear its name at its own height, not at standing height, so a lower animation box
    // replaces the idle one. The opposite must not happen: a raised weapon or an overhead swing may not lift the name
    ModelBounds3D idle_bounds {.Min = {-0.3f, 0.0f, -0.25f}, .Max = {0.3f, 1.8f, 0.25f}};
    ModelBounds3D lying_bounds {.Min = {-0.9f, 0.0f, -0.3f}, .Max = {0.9f, 0.4f, 0.3f}};
    ModelBounds3D overhead_bounds {.Min = {-0.6f, 0.0f, -0.4f}, .Max = {0.6f, 2.6f, 0.4f}};
    mat44 identity {1.0f};
    constexpr float32_t projection_factor {32.0f};

    CHECK(SelectModelViewBounds(idle_bounds, lying_bounds, identity, identity, projection_factor).Max.y == lying_bounds.Max.y);
    CHECK(SelectModelViewBounds(idle_bounds, overhead_bounds, identity, identity, projection_factor).Max.y == idle_bounds.Max.y);
    CHECK(SelectModelViewBounds(idle_bounds, std::nullopt, identity, identity, projection_factor).Max.y == idle_bounds.Max.y);

    // The lying pose is wider than the standing one, so the whole box - not just its top - has to come from it
    CHECK(SelectModelViewBounds(idle_bounds, lying_bounds, identity, identity, projection_factor).Min.x == lying_bounds.Min.x);
}

TEST_CASE("ModelSpriteViewBoundsCompareHeightAfterTheModelBaseRotation", "[model]")
{
    // Several production models import with RotX +/-90, making source Z - not source Y - the screen-up axis. The
    // active box deliberately has a taller raw Y than idle, so a raw Max.y comparison would keep idle in both cases
    mat44 identity {1.0f};
    constexpr float32_t projection_factor {32.0f};

    SECTION("Positive quarter turn")
    {
        ModelBounds3D idle_bounds {.Min = {-0.3f, -0.25f, -1.8f}, .Max = {0.3f, 0.25f, 0.0f}};
        ModelBounds3D lying_bounds {.Min = {-0.9f, -0.3f, -0.4f}, .Max = {0.9f, 0.3f, 0.0f}};
        mat44 base_rotation {glm::rotate(mat44 {1.0f}, 90.0f * DEG_TO_RAD_FLOAT, vec3 {1.0f, 0.0f, 0.0f})};

        CHECK(SelectModelViewBounds(idle_bounds, lying_bounds, identity, base_rotation, projection_factor).Min.x == lying_bounds.Min.x);
    }

    SECTION("Negative quarter turn")
    {
        ModelBounds3D idle_bounds {.Min = {-0.3f, -0.25f, 0.0f}, .Max = {0.3f, 0.25f, 1.8f}};
        ModelBounds3D lying_bounds {.Min = {-0.9f, -0.3f, 0.0f}, .Max = {0.9f, 0.3f, 0.4f}};
        mat44 base_rotation {glm::rotate(mat44 {1.0f}, -90.0f * DEG_TO_RAD_FLOAT, vec3 {1.0f, 0.0f, 0.0f})};

        CHECK(SelectModelViewBounds(idle_bounds, lying_bounds, identity, base_rotation, projection_factor).Min.x == lying_bounds.Min.x);
    }
}

TEST_CASE("ModelShadowBlurResolvesItsRadiusMarginMaskAndKernel")
{
    // A negative or non-finite radius is the hard-edged shadow, and the radius is bounded so the frame margin and
    // the mask downscale stay finite
    CHECK(ResolveModelShadowBlur(-1.0f) == 0.0f);
    CHECK(ResolveModelShadowBlur(std::numeric_limits<float32_t>::quiet_NaN()) == 0.0f);
    CHECK(ResolveModelShadowBlur(std::numeric_limits<float32_t>::infinity()) == 0.0f);
    CHECK(ResolveModelShadowBlur(3.5f) == 3.5f);
    CHECK(ResolveModelShadowBlur(100.0f) == MODEL_SHADOW_BLUR_MAX);
    CHECK(GetModelShadowBlurMargin(4.0f) == 5.0f);
    CHECK(GetModelShadowBlurMargin(-4.0f) == 0.0f);

    // The mask keeps one texel per logical pixel up to a radius of 4, then coarsens so the kernel sigma stays in reach
    CHECK(GetModelShadowMaskDownscale(0.0f) == 1);
    CHECK(GetModelShadowMaskDownscale(4.0f) == 1);
    CHECK(GetModelShadowMaskDownscale(4.5f) == 2);
    CHECK(GetModelShadowMaskDownscale(8.0f) == 2);
    CHECK(GetModelShadowMaskDownscale(10.0f) == 3);
    CHECK(GetModelShadowMaskDownscale(100.0f) == 4);
    CHECK(CalculateModelShadowMaskSize({96, 128}, 4.0f) == isize32 {96, 128});
    CHECK(CalculateModelShadowMaskSize({96, 128}, 16.0f) == isize32 {24, 32});
    CHECK(CalculateModelShadowMaskSize({96, 128}, 10.0f) == isize32 {32, 43});
    CHECK(CalculateModelShadowMaskSize({1, 1}, 16.0f) == isize32 {1, 1});

    // The centre and both sides of each pair cover the whole kernel, and each fetch stays inside the pair it reads
    auto check_kernel {[](const ModelShadowBlurKernel& kernel) {
        CHECK(kernel.Weights[0] + 2.0f * (kernel.Weights[1] + kernel.Weights[2]) == Catch::Approx(1.0f));
        CHECK(kernel.PairOffsets[0] >= 1.0f);
        CHECK(kernel.PairOffsets[0] <= 2.0f);
        CHECK(kernel.PairOffsets[1] >= 3.0f);
        CHECK(kernel.PairOffsets[1] <= 4.0f);
    }};

    ModelShadowBlurKernel kernel_4 {CalculateModelShadowBlurKernel(4.0f)};
    check_kernel(kernel_4);
    check_kernel(CalculateModelShadowBlurKernel(0.01f));
    check_kernel(CalculateModelShadowBlurKernel(10.0f));

    // A radius of 4 is a sigma of two mask texels, so each pair weighs its nearer texel more
    CHECK(kernel_4.Weights[0] == Catch::Approx(0.2042f).epsilon(0.001f));
    CHECK(kernel_4.PairOffsets[0] == Catch::Approx(1.4074f).epsilon(0.001f));
    CHECK(kernel_4.PairOffsets[1] == Catch::Approx(3.2943f).epsilon(0.001f));

    // A radius of 16 renders a mask four times coarser, so it reuses the texel kernel of a radius of 4
    ModelShadowBlurKernel kernel_16 {CalculateModelShadowBlurKernel(16.0f)};
    CHECK(kernel_16.PairOffsets == kernel_4.PairOffsets);
    CHECK(kernel_16.Weights == kernel_4.Weights);

    // Without a blur the centre texel alone is read
    ModelShadowBlurKernel kernel_0 {CalculateModelShadowBlurKernel(0.0f)};
    CHECK(kernel_0.Weights == array<float32_t, 3> {1.0f, 0.0f, 0.0f});
}

TEST_CASE("ModelSpriteLayoutWidensOnlyTheShadowRangeByTheBlurMargin")
{
    // The blurred shadow fades out across the blur margin, so the drawn range must reserve it or the fade is cut
    // at the frame edge
    ModelBounds3D bounds {.Min = {-0.3f, 0.0f, -0.25f}, .Max = {0.3f, 1.8f, 0.25f}};
    mat44 identity {1.0f};
    constexpr float32_t projection_factor {32.0f};
    constexpr float32_t blur {4.0f};
    int32_t margin {iround<int32_t>(blur * MODEL_SHADOW_BLUR_MARGIN_FACTOR)};

    optional<ModelSpriteLayout> hard {CalculateModelSpriteLayout(bounds, identity, identity, projection_factor, true)};
    optional<ModelSpriteLayout> blurred {CalculateModelSpriteLayout(bounds, identity, identity, projection_factor, true, false, {}, blur)};
    optional<ModelSpriteLayout> body_hard {CalculateModelSpriteLayout(bounds, identity, identity, projection_factor, false)};
    optional<ModelSpriteLayout> body_blurred {CalculateModelSpriteLayout(bounds, identity, identity, projection_factor, false, false, {}, blur)};

    REQUIRE(hard);
    REQUIRE(blurred);
    REQUIRE(body_hard);
    REQUIRE(body_blurred);

    // The margin belongs to the shadow alone: the name rect and the shadow-less layout do not move
    CHECK(blurred->ViewRect == hard->ViewRect);
    CHECK(body_blurred->DrawRect == body_hard->DrawRect);
    CHECK(body_blurred->DrawSize == body_hard->DrawSize);

    // The shadow keeps the body's x range and hangs below its root, so both side edges and the bottom edge move out
    // while the top edge stays with the head
    CHECK(blurred->DrawRect.x == hard->DrawRect.x - margin);
    CHECK(blurred->DrawRect.y == hard->DrawRect.y);
    CHECK(blurred->DrawRect.width == hard->DrawRect.width + 2 * margin);
    CHECK(blurred->DrawRect.height == hard->DrawRect.height + margin);
    CHECK(blurred->DrawSize.width > hard->DrawSize.width);
    CHECK(blurred->DrawSize.height >= hard->DrawSize.height);

    // A negative radius is a caller defect rather than a request for a sharper shadow
    CHECK_FALSE(CalculateModelSpriteLayout(bounds, identity, identity, projection_factor, true, false, {}, -1.0f).has_value());
}

FO_END_NAMESPACE

#endif
