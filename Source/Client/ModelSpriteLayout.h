// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "Application.h"
#include "ModelBounds.h"

#if FO_ENABLE_3D

FO_BEGIN_NAMESPACE

constexpr int32_t MODEL_SPRITE_FRAME_SCALE {2};

// Values of the Render.ModelQuality setting
constexpr int32_t MODEL_QUALITY_FIXED {0};
constexpr int32_t MODEL_QUALITY_AUTOMATIC {1};
constexpr int32_t MODEL_QUALITY_MAXIMUM {2};
constexpr int32_t MODEL_QUALITY_BALANCED {3};
constexpr int32_t MODEL_QUALITY_PERFORMANCE {4};

// Sprite levels from finest to coarsest: the close-up mesh, the ordinary mesh and its two reduced index streams
constexpr int32_t MODEL_SPRITE_LEVEL_DETAIL {0};
constexpr int32_t MODEL_SPRITE_LEVEL_FULL {1};
constexpr int32_t MODEL_SPRITE_LEVEL_MEDIUM {2};
constexpr int32_t MODEL_SPRITE_LEVEL_LOW {3};

// Keep in sync with the default 3D_Skinned shadow pass
constexpr float32_t SHADOW_CAMERA_ANGLE_COS {0.9010770213221f};
constexpr float32_t SHADOW_CAMERA_ANGLE_SIN {0.4336590845875f};
constexpr float32_t SHADOW_ANGLE_TAN {0.2548968037538f};

// Upper bound of Render.ModelShadowBlur in logical pixels: the shadow frame margin and the mask downscale grow with it
constexpr float32_t MODEL_SHADOW_BLUR_MAX {16.0f};
// The blurred shadow stays inside this multiple of the blur radius, so frame bounds reserve it around the shadow
constexpr float32_t MODEL_SHADOW_BLUR_MARGIN_FACTOR {1.25f};
// The composite kernel spans mask texels -4..4, two sigmas of this bound; a larger blur renders a coarser mask instead
constexpr float32_t MODEL_SHADOW_MASK_MAX_SIGMA {2.0f};

// Bake-host MAX_ATLAS_WIDTH is not the game device. MIN_ATLAS_SIZE is the portable GPU floor, and the model renders at 2x
constexpr int32_t MODEL_SPRITE_MAX_LOGICAL_FRAME_DIMENSION {AppRender::MIN_ATLAS_SIZE / MODEL_SPRITE_FRAME_SCALE};

// Frame size keys the intermediate render-target cache, so it is quantized to this grid: an envelope that
// breathed with the animation missed that cache and created a GPU texture mid-frame
constexpr int32_t MODEL_SPRITE_FRAME_ALIGNMENT {16};
static_assert(MODEL_SPRITE_FRAME_ALIGNMENT % MODEL_SPRITE_FRAME_SCALE == 0, "Frame alignment must keep frames aligned to the frame scale");
static_assert(MODEL_SPRITE_MAX_LOGICAL_FRAME_DIMENSION % MODEL_SPRITE_FRAME_ALIGNMENT == 0, "Portable logical frame cap must stay on the frame grid");

struct ModelSpriteBudget
{
    int32_t Level {};
    int32_t BaseLevel {}; // Level before the close-zoom discount; the frame-time thresholds follow it
    float32_t FrameMs {16.0f};
    float32_t PendingMs {};
    int32_t PendingLevel {};
    bool Initialized {};
};

struct ModelSpriteRotation
{
    size_t Offset {};
    float64_t Credit {};
};

enum class ModelSpriteBatch : uint8_t
{
    Full,
    Moving,
    Background,
};

struct ModelSpriteLayout
{
    isize32 DrawSize {};
    irect32 DrawRect {};
    irect32 ViewRect {};
};

struct ModelSpriteBoundsEnvelopeId
{
    array<int32_t, 2> BodyAnimationIndices {-1, -1};
    array<int32_t, 2> MoveAnimationIndices {-1, -1};
    uint64_t CombinedMeshGenerationRevision {};
    uint8_t BodyAnimationCount {};
    uint8_t MoveAnimationCount {};
    bool ShadowEnabled {};
    bool FullFrame {};
};

// Rect is the drawn envelope the frame must keep, including live particles and full-frame effects
struct ModelSpriteBounds
{
    irect32 Rect {};
    isize32 RequiredFrameSize {};
    ipos32 Pivot {};
    ModelSpriteBoundsEnvelopeId EnvelopeId {};
};

struct ModelSpriteFramePlacement
{
    isize32 Size {};
    ipos32 Pivot {};
};

// Gaussian over mask texels -4..4 read by bilinear fetches: the centre texel, then the mirrored pairs 1-2 and 3-4
struct ModelShadowBlurKernel
{
    array<float32_t, 2> PairOffsets {}; // Mask texels from the centre to the fetch reading each pair
    array<float32_t, 3> Weights {}; // Centre, near pair and far pair; the centre plus both sides of each pair sum to one
};

// Modes whose close sprites reach the detail level, the only one that draws the separate close-up geometry
auto UsesModelDetail(int32_t mode) noexcept -> bool;
// cap_ms is the frame interval the application itself paces to, or zero when it is unknown
auto ResolveModelSpriteLevel(ModelSpriteBudget& budget, int32_t mode, int32_t count, bool close_zoom, float32_t frame_ms, float32_t cap_ms) -> int32_t;
auto AllocateModelSpriteUpdates(ModelSpriteRotation& rotation, size_t count, int32_t rate, float32_t frame_ms, ModelSpriteBatch policy) -> pair<size_t, size_t>;

auto CalculateModelSpriteFrameSize(float32_t min_x, float32_t min_y, float32_t max_x, float32_t max_y, bool clamp_to_max_frame = false, isize32 max_logical_frame = {}) -> optional<isize32>;
auto CalculateModelSpriteFramePlacement(float32_t min_x, float32_t min_y, float32_t max_x, float32_t max_y, ipos32 current_pivot, float32_t guard_padding, isize32 minimum_size) -> optional<ModelSpriteFramePlacement>;
auto MergeModelSpriteFramePlacements(ModelSpriteFramePlacement current, ModelSpriteFramePlacement required) -> optional<ModelSpriteFramePlacement>;
auto ResolveModelSpriteMaxLogicalFrame(int32_t max_texture_width, int32_t max_texture_height, int32_t device_atlas_width, int32_t device_atlas_height) -> isize32;
auto ClampModelSpriteFramePlacement(ModelSpriteFramePlacement placement, isize32 max_logical_frame) -> ModelSpriteFramePlacement;
auto ResolveModelShadowBlur(float32_t blur) noexcept -> float32_t;
auto GetModelShadowBlurMargin(float32_t blur) noexcept -> float32_t;
// Logical pixels per shadow mask texel, chosen so the kernel sigma stays within MODEL_SHADOW_MASK_MAX_SIGMA texels
auto GetModelShadowMaskDownscale(float32_t blur) -> int32_t;
auto CalculateModelShadowMaskSize(isize32 logical_frame_size, float32_t blur) -> isize32;
auto CalculateModelShadowBlurKernel(float32_t blur) -> ModelShadowBlurKernel;

// shadow_blur is a resolved blur radius in logical pixels; it widens the drawn shadow range and leaves the view range untouched
auto CalculateModelSpriteLayout(const ModelBounds3D& bounds, const mat44& post_direction_transform, const mat44& pre_direction_transform, float32_t projection_factor, bool include_shadow, bool clamp_to_max_frame = false, isize32 max_logical_frame = {}, float32_t shadow_blur = 0.0f) -> optional<ModelSpriteLayout>;
auto SelectModelViewBounds(const ModelBounds3D& idle_bounds, const optional<ModelBounds3D>& active_animation_bounds, const mat44& post_direction_transform, const mat44& pre_direction_transform, float32_t projection_factor, isize32 max_logical_frame = {}) -> ModelBounds3D;

FO_END_NAMESPACE

#endif
