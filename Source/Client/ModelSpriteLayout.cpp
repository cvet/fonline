// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ModelSpriteLayout.h"

#if FO_ENABLE_3D

FO_BEGIN_NAMESPACE

static constexpr float32_t MODEL_SPRITE_LAYOUT_GUARD {2.0f};

struct ProjectedLayoutBounds
{
    float32_t MinX {};
    float32_t MinY {};
    float32_t MaxX {};
    float32_t MaxY {};
    bool Initialized {};
};

static auto IsFinite(const mat44& value) -> bool;
static auto CalculateHarmonicRange(float32_t value_0, float32_t value_90, float32_t value_180) -> optional<pair<float32_t, float32_t>>;
static void IncludeProjectedRange(ProjectedLayoutBounds& bounds, const pair<float32_t, float32_t>& x_range, const pair<float32_t, float32_t>& y_range);
static auto IncludeProjectedCorner(const vec3& point, const mat44& post_direction_transform, float32_t projection_factor, bool include_shadow, float32_t shadow_margin, const vec3& ground_pos, ProjectedLayoutBounds& body_bounds, ProjectedLayoutBounds& draw_bounds) -> bool;
static auto RoundFrameDimension(uint64_t value, bool clamp_to_max, uint64_t max_value) -> optional<int32_t>;

auto UsesModelDetail(int32_t mode) noexcept -> bool
{
    return mode == MODEL_QUALITY_AUTOMATIC || mode == MODEL_QUALITY_MAXIMUM || mode == MODEL_QUALITY_BALANCED;
}

auto ResolveModelSpriteLevel(ModelSpriteBudget& budget, int32_t mode, int32_t count, bool close_zoom, float32_t frame_ms, float32_t cap_ms) -> int32_t
{
    if (mode == MODEL_QUALITY_MAXIMUM) {
        return MODEL_SPRITE_LEVEL_DETAIL;
    }
    if (mode == MODEL_QUALITY_PERFORMANCE) {
        return MODEL_SPRITE_LEVEL_LOW;
    }

    int32_t base {count <= 8 ? MODEL_SPRITE_LEVEL_DETAIL : (count <= 25 ? MODEL_SPRITE_LEVEL_FULL : (count <= 60 ? MODEL_SPRITE_LEVEL_MEDIUM : MODEL_SPRITE_LEVEL_LOW))};
    // Ignore loading stalls and require sustained pressure before rebuilding a different mesh
    float32_t sample {std::clamp(frame_ms, 0.0f, 80.0f)};

    if (mode == MODEL_QUALITY_BALANCED) {
        base = std::max(base, MODEL_SPRITE_LEVEL_FULL);
    }
    else {
        // The thresholds fit a 60 FPS frame. A slower known cap stretches them, because its waiting is not load
        float32_t pace {std::max(cap_ms * 60.0f / 1000.0f, 1.0f)};
        budget.FrameMs += (sample - budget.FrameMs) * 0.08f;

        if (count > 1 && budget.FrameMs > (budget.BaseLevel >= MODEL_SPRITE_LEVEL_MEDIUM ? 19.0f : 24.0f) * pace) {
            base = std::max(base, MODEL_SPRITE_LEVEL_MEDIUM);
        }
        if (count > 8 && budget.FrameMs > (budget.BaseLevel == MODEL_SPRITE_LEVEL_LOW ? 26.0f : 33.0f) * pace) {
            base = MODEL_SPRITE_LEVEL_LOW;
        }
    }

    // A close view shows few characters large, so a small population can afford one more level of detail
    bool discounted {mode == MODEL_QUALITY_AUTOMATIC && close_zoom && count <= 25 && base > MODEL_SPRITE_LEVEL_DETAIL};
    int32_t target {discounted ? base - 1 : base};

    if (!budget.Initialized || target == budget.Level) {
        budget.Initialized = true;
        budget.Level = target;
        budget.BaseLevel = base;
        budget.PendingLevel = target;
        budget.PendingMs = 0.0f;
        return budget.Level;
    }

    // Targets on one side of the level share a timer, or a population crossing a band edge would restart it forever
    bool rising {target > budget.Level};

    if ((budget.PendingLevel > budget.Level) != rising) {
        budget.PendingMs = 0.0f;
    }

    budget.PendingLevel = target;
    budget.PendingMs += sample;

    if (budget.PendingMs >= (rising ? 300.0f : 900.0f)) {
        budget.Level = target;
        budget.BaseLevel = base;
        budget.PendingMs = 0.0f;
    }

    return budget.Level;
}

auto AllocateModelSpriteUpdates(ModelSpriteRotation& rotation, size_t count, int32_t rate, float32_t frame_ms, ModelSpriteBatch policy) -> pair<size_t, size_t>
{
    if (count == 0) {
        rotation = {};
        return {};
    }

    // Preserve fractional updates on fast frames. A slow frame never incurs a queue of obsolete poses
    float64_t fraction {std::clamp(numeric_cast<float64_t>(frame_ms) * numeric_cast<float64_t>(rate) / 1000.0, 0.0, 1.0)};
    rotation.Credit += numeric_cast<float64_t>(count) * fraction;
    size_t due {iround<size_t>(std::floor(rotation.Credit))};
    rotation.Credit -= numeric_cast<float64_t>(due);

    size_t limit {count};

    if (policy == ModelSpriteBatch::Moving) {
        limit = std::min(count, std::max(size_t {32}, (count + 1) / 2));
    }
    else if (policy == ModelSpriteBatch::Background) {
        limit = std::min(count, std::max(size_t {16}, (count + 3) / 4));
    }

    size_t batch {std::min(due, limit)};
    size_t first {rotation.Offset % count};
    rotation.Offset = (first + batch) % count;
    return {first, batch};
}

auto CalculateModelSpriteFrameSize(float32_t min_x, float32_t min_y, float32_t max_x, float32_t max_y, bool clamp_to_max_frame, isize32 max_logical_frame) -> optional<isize32>
{
    if (!std::isfinite(min_x) || !std::isfinite(min_y) || !std::isfinite(max_x) || !std::isfinite(max_y) || min_x > max_x || min_y > max_y) {
        return std::nullopt;
    }

    float64_t required_width {std::ceil(numeric_cast<float64_t>(max_x) - numeric_cast<float64_t>(min_x))};
    float64_t required_height {std::ceil(numeric_cast<float64_t>(max_y) - numeric_cast<float64_t>(min_y))};

    if (required_width > numeric_cast<float64_t>(std::numeric_limits<uint32_t>::max()) || required_height > numeric_cast<float64_t>(std::numeric_limits<uint32_t>::max())) {
        return std::nullopt;
    }

    // An empty cap means the caller has no live device, so the portable ceiling applies
    int32_t max_width {max_logical_frame.width > 0 ? max_logical_frame.width : MODEL_SPRITE_MAX_LOGICAL_FRAME_DIMENSION};
    int32_t max_height {max_logical_frame.height > 0 ? max_logical_frame.height : MODEL_SPRITE_MAX_LOGICAL_FRAME_DIMENSION};
    optional<int32_t> width {RoundFrameDimension(std::max<uint64_t>(4, iround<uint64_t>(required_width)), clamp_to_max_frame, numeric_cast<uint64_t>(max_width))};
    optional<int32_t> height {RoundFrameDimension(std::max<uint64_t>(4, iround<uint64_t>(required_height)), clamp_to_max_frame, numeric_cast<uint64_t>(max_height))};

    if (!width || !height) {
        return std::nullopt;
    }

    return isize32 {*width, *height};
}

auto CalculateModelSpriteFramePlacement(float32_t min_x, float32_t min_y, float32_t max_x, float32_t max_y, ipos32 current_pivot, float32_t guard_padding, isize32 minimum_size) -> optional<ModelSpriteFramePlacement>
{
    if (!std::isfinite(guard_padding) || guard_padding < 0.0f || minimum_size.width <= 0 || minimum_size.height <= 0) {
        return std::nullopt;
    }

    optional<isize32> required_size {CalculateModelSpriteFrameSize(min_x - numeric_cast<float32_t>(current_pivot.x) - guard_padding, min_y - numeric_cast<float32_t>(current_pivot.y) - guard_padding, max_x - numeric_cast<float32_t>(current_pivot.x) + guard_padding, max_y - numeric_cast<float32_t>(current_pivot.y) + guard_padding)};

    if (!required_size) {
        return std::nullopt;
    }

    required_size->width = std::max(required_size->width, minimum_size.width);
    required_size->height = std::max(required_size->height, minimum_size.height);

    float64_t required_pivot_x {numeric_cast<float64_t>(current_pivot.x) - std::round(std::floor(numeric_cast<float64_t>(min_x)) - numeric_cast<float64_t>(guard_padding))};
    float64_t required_pivot_y {numeric_cast<float64_t>(current_pivot.y) - std::round(std::floor(numeric_cast<float64_t>(min_y)) - numeric_cast<float64_t>(guard_padding))};

    return ModelSpriteFramePlacement {
        .Size = *required_size,
        .Pivot =
            {
                iround<int32_t>(std::clamp(required_pivot_x, 0.0, numeric_cast<float64_t>(required_size->width))),
                iround<int32_t>(std::clamp(required_pivot_y, 0.0, numeric_cast<float64_t>(required_size->height))),
            },
    };
}

auto MergeModelSpriteFramePlacements(ModelSpriteFramePlacement current, ModelSpriteFramePlacement required) -> optional<ModelSpriteFramePlacement>
{
    // An animation or attached effect may put the whole visible envelope on one side of the root, so the pivot is
    // a signed root-relative anchor and only the frame dimensions must be positive
    auto is_valid {[](const ModelSpriteFramePlacement& placement) noexcept { return placement.Size.width > 0 && placement.Size.height > 0; }};

    if (!is_valid(current) || !is_valid(required)) {
        return std::nullopt;
    }

    // Quantize each side, not just the extents, so a pivot that drifts by a pixel keeps the same frame.
    // Rounding towards +infinity also covers a negative side (the root may sit outside the tight frame).
    auto align_up {[](int64_t value) noexcept -> int64_t {
        constexpr int64_t alignment {MODEL_SPRITE_FRAME_ALIGNMENT};
        int64_t steps {value >= 0 ? (value + alignment - 1) / alignment : -((-value) / alignment)};
        return steps * alignment;
    }};

    int64_t left {align_up(std::max<int64_t>(current.Pivot.x, required.Pivot.x))};
    int64_t top {align_up(std::max<int64_t>(current.Pivot.y, required.Pivot.y))};
    int64_t right {align_up(std::max<int64_t>(numeric_cast<int64_t>(current.Size.width) - current.Pivot.x, numeric_cast<int64_t>(required.Size.width) - required.Pivot.x))};
    int64_t bottom {align_up(std::max<int64_t>(numeric_cast<int64_t>(current.Size.height) - current.Pivot.y, numeric_cast<int64_t>(required.Size.height) - required.Pivot.y))};
    int64_t width {left + right};
    int64_t height {top + bottom};

    if (width <= 0 || height <= 0 || width > std::numeric_limits<int32_t>::max() || height > std::numeric_limits<int32_t>::max()) {
        return std::nullopt;
    }

    return ModelSpriteFramePlacement {
        .Size = {numeric_cast<int32_t>(width), numeric_cast<int32_t>(height)},
        .Pivot = {numeric_cast<int32_t>(left), numeric_cast<int32_t>(top)},
    };
}

auto SelectModelViewBounds(const ModelBounds3D& idle_bounds, const optional<ModelBounds3D>& active_animation_bounds, const mat44& post_direction_transform, const mat44& pre_direction_transform, float32_t projection_factor, isize32 max_logical_frame) -> ModelBounds3D
{
    // Names anchor to the stable idle silhouette so a raised weapon cannot lift them, except for a pose that sits
    // lower; tops are compared after the base transforms, since an imported model's raw Max.y is not a height
    if (!active_animation_bounds || !IsValidModelBounds(*active_animation_bounds) || !IsValidModelBounds(idle_bounds)) {
        return idle_bounds;
    }

    optional<ModelSpriteLayout> idle_layout {CalculateModelSpriteLayout(idle_bounds, post_direction_transform, pre_direction_transform, projection_factor, false, false, max_logical_frame)};
    optional<ModelSpriteLayout> active_layout {CalculateModelSpriteLayout(*active_animation_bounds, post_direction_transform, pre_direction_transform, projection_factor, false, false, max_logical_frame)};

    if (!idle_layout || !active_layout) {
        return idle_bounds;
    }

    return active_layout->ViewRect.y > idle_layout->ViewRect.y ? *active_animation_bounds : idle_bounds;
}

auto ResolveModelSpriteMaxLogicalFrame(int32_t max_texture_width, int32_t max_texture_height, int32_t device_atlas_width, int32_t device_atlas_height) -> isize32
{
    // The floor is applied last: one grid step must stay allocatable however small the setting or the device atlas is
    constexpr int32_t min_texture {MODEL_SPRITE_FRAME_SCALE * MODEL_SPRITE_FRAME_ALIGNMENT};
    int32_t texture_width {max_texture_width};
    int32_t texture_height {max_texture_height};

    if (device_atlas_width > 0) {
        texture_width = std::min(texture_width, device_atlas_width);
    }

    if (device_atlas_height > 0) {
        texture_height = std::min(texture_height, device_atlas_height);
    }

    texture_width = std::max(texture_width, min_texture);
    texture_height = std::max(texture_height, min_texture);

    int32_t logical_width {texture_width / MODEL_SPRITE_FRAME_SCALE};
    int32_t logical_height {texture_height / MODEL_SPRITE_FRAME_SCALE};
    logical_width = std::max((logical_width / MODEL_SPRITE_FRAME_ALIGNMENT) * MODEL_SPRITE_FRAME_ALIGNMENT, MODEL_SPRITE_FRAME_ALIGNMENT);
    logical_height = std::max((logical_height / MODEL_SPRITE_FRAME_ALIGNMENT) * MODEL_SPRITE_FRAME_ALIGNMENT, MODEL_SPRITE_FRAME_ALIGNMENT);

    return {logical_width, logical_height};
}

auto ClampModelSpriteFramePlacement(ModelSpriteFramePlacement placement, isize32 max_logical_frame) -> ModelSpriteFramePlacement
{
    int32_t width {std::min(placement.Size.width, max_logical_frame.width)};
    int32_t height {std::min(placement.Size.height, max_logical_frame.height)};
    width = std::max((width / MODEL_SPRITE_FRAME_ALIGNMENT) * MODEL_SPRITE_FRAME_ALIGNMENT, MODEL_SPRITE_FRAME_ALIGNMENT);
    height = std::max((height / MODEL_SPRITE_FRAME_ALIGNMENT) * MODEL_SPRITE_FRAME_ALIGNMENT, MODEL_SPRITE_FRAME_ALIGNMENT);

    bool shrunk {width < placement.Size.width || height < placement.Size.height};
    placement.Size = {width, height};

    if (shrunk) {
        placement.Pivot.x = std::clamp(placement.Pivot.x, 0, placement.Size.width);
        placement.Pivot.y = std::clamp(placement.Pivot.y, 0, placement.Size.height);
    }

    return placement;
}

auto ResolveModelShadowBlur(float32_t blur) noexcept -> float32_t
{
    // A negative or non-finite radius keeps the hard-edged shadow
    return std::isfinite(blur) ? std::clamp(blur, 0.0f, MODEL_SHADOW_BLUR_MAX) : 0.0f;
}

auto GetModelShadowBlurMargin(float32_t blur) noexcept -> float32_t
{
    return ResolveModelShadowBlur(blur) * MODEL_SHADOW_BLUR_MARGIN_FACTOR;
}

auto GetModelShadowMaskDownscale(float32_t blur) -> int32_t
{
    // The blur radius spans two sigmas, and an integer downscale keeps aligned frames an exact multiple of the mask
    float32_t sigma {ResolveModelShadowBlur(blur) * 0.5f};

    return std::max(iround<int32_t>(std::ceil(sigma / MODEL_SHADOW_MASK_MAX_SIGMA)), 1);
}

auto CalculateModelShadowMaskSize(isize32 logical_frame_size, float32_t blur) -> isize32
{
    int32_t downscale {GetModelShadowMaskDownscale(blur)};

    return {std::max((logical_frame_size.width + downscale - 1) / downscale, 1), std::max((logical_frame_size.height + downscale - 1) / downscale, 1)};
}

auto CalculateModelShadowBlurKernel(float32_t blur) -> ModelShadowBlurKernel
{
    float32_t sigma {ResolveModelShadowBlur(blur) * 0.5f / numeric_cast<float32_t>(GetModelShadowMaskDownscale(blur))};
    array<float32_t, 5> texel_weights {};

    for (size_t texel {0}; texel < texel_weights.size(); texel++) {
        float32_t distance {numeric_cast<float32_t>(texel)};
        texel_weights[texel] = sigma > 0.0f ? std::exp(-distance * distance / (2.0f * sigma * sigma)) : (texel == 0 ? 1.0f : 0.0f);
    }

    // A pair whose weights underflow keeps a fetch inside the pair; its zero weight drops the fetch from the sum
    float32_t near_weight {texel_weights[1] + texel_weights[2]};
    float32_t far_weight {texel_weights[3] + texel_weights[4]};
    float32_t total_weight {texel_weights[0] + 2.0f * (near_weight + far_weight)};
    ModelShadowBlurKernel kernel {};
    kernel.PairOffsets[0] = near_weight > 0.0f ? (texel_weights[1] + 2.0f * texel_weights[2]) / near_weight : 1.0f;
    kernel.PairOffsets[1] = far_weight > 0.0f ? (3.0f * texel_weights[3] + 4.0f * texel_weights[4]) / far_weight : 3.0f;
    kernel.Weights = {texel_weights[0] / total_weight, near_weight / total_weight, far_weight / total_weight};

    return kernel;
}

auto CalculateModelSpriteLayout(const ModelBounds3D& bounds, const mat44& post_direction_transform, const mat44& pre_direction_transform, float32_t projection_factor, bool include_shadow, bool clamp_to_max_frame, isize32 max_logical_frame, float32_t shadow_blur) -> optional<ModelSpriteLayout>
{
    if (!std::isfinite(projection_factor) || projection_factor <= 0.0f || !std::isfinite(shadow_blur) || shadow_blur < 0.0f || !IsFinite(post_direction_transform) || !IsFinite(pre_direction_transform) || !IsValidModelBounds(bounds)) {
        return std::nullopt;
    }

    glm::vec4 ground {post_direction_transform * glm::vec4 {0.0f, 0.0f, 0.0f, 1.0f}};

    if (!std::isfinite(ground.x) || !std::isfinite(ground.y) || !std::isfinite(ground.z) || ground.w != 1.0f) {
        return std::nullopt;
    }

    vec3 ground_pos {ground};
    float32_t shadow_margin {shadow_blur * MODEL_SHADOW_BLUR_MARGIN_FACTOR};
    ProjectedLayoutBounds body_bounds {};
    ProjectedLayoutBounds draw_bounds {};

    for (uint32_t corner_index {0}; corner_index < 8; corner_index++) {
        vec3 corner {
            (corner_index & 1U) != 0 ? bounds.Max.x : bounds.Min.x,
            (corner_index & 2U) != 0 ? bounds.Max.y : bounds.Min.y,
            (corner_index & 4U) != 0 ? bounds.Max.z : bounds.Min.z,
        };
        glm::vec4 transformed {pre_direction_transform * glm::vec4 {corner, 1.0f}};

        if (!std::isfinite(transformed.x) || !std::isfinite(transformed.y) || !std::isfinite(transformed.z) || transformed.w != 1.0f) {
            return std::nullopt;
        }

        if (!IncludeProjectedCorner(vec3 {transformed}, post_direction_transform, projection_factor, include_shadow, shadow_margin, ground_pos, body_bounds, draw_bounds)) {
            return std::nullopt;
        }
    }

    if (!body_bounds.Initialized || !draw_bounds.Initialized) {
        return std::nullopt;
    }

    body_bounds.MinX -= MODEL_SPRITE_LAYOUT_GUARD;
    body_bounds.MinY -= MODEL_SPRITE_LAYOUT_GUARD;
    body_bounds.MaxX += MODEL_SPRITE_LAYOUT_GUARD;
    body_bounds.MaxY += MODEL_SPRITE_LAYOUT_GUARD;
    draw_bounds.MinX -= MODEL_SPRITE_LAYOUT_GUARD;
    draw_bounds.MinY -= MODEL_SPRITE_LAYOUT_GUARD;
    draw_bounds.MaxX += MODEL_SPRITE_LAYOUT_GUARD;
    draw_bounds.MaxY += MODEL_SPRITE_LAYOUT_GUARD;

    optional<isize32> draw_size {CalculateModelSpriteFrameSize(draw_bounds.MinX, draw_bounds.MinY, draw_bounds.MaxX, draw_bounds.MaxY, clamp_to_max_frame, max_logical_frame)};

    if (!draw_size) {
        return std::nullopt;
    }

    float64_t view_left {std::floor(numeric_cast<float64_t>(body_bounds.MinX))};
    float64_t view_top {std::floor(numeric_cast<float64_t>(body_bounds.MinY))};
    float64_t view_right {std::ceil(numeric_cast<float64_t>(body_bounds.MaxX))};
    float64_t view_bottom {std::ceil(numeric_cast<float64_t>(body_bounds.MaxY))};
    float64_t draw_left {std::floor(numeric_cast<float64_t>(draw_bounds.MinX))};
    float64_t draw_top {std::floor(numeric_cast<float64_t>(draw_bounds.MinY))};
    float64_t draw_right {std::ceil(numeric_cast<float64_t>(draw_bounds.MaxX))};
    float64_t draw_bottom {std::ceil(numeric_cast<float64_t>(draw_bounds.MaxY))};

    if (view_left < numeric_cast<float64_t>(std::numeric_limits<int32_t>::min()) || view_top < numeric_cast<float64_t>(std::numeric_limits<int32_t>::min()) || view_right > numeric_cast<float64_t>(std::numeric_limits<int32_t>::max()) || view_bottom > numeric_cast<float64_t>(std::numeric_limits<int32_t>::max()) || draw_left < numeric_cast<float64_t>(std::numeric_limits<int32_t>::min()) || draw_top < numeric_cast<float64_t>(std::numeric_limits<int32_t>::min()) || draw_right > numeric_cast<float64_t>(std::numeric_limits<int32_t>::max()) || draw_bottom > numeric_cast<float64_t>(std::numeric_limits<int32_t>::max())) {
        return std::nullopt;
    }

    int32_t view_rect_left {iround<int32_t>(view_left)};
    int32_t view_rect_top {iround<int32_t>(view_top)};
    int32_t view_rect_right {iround<int32_t>(view_right)};
    int32_t view_rect_bottom {iround<int32_t>(view_bottom)};
    int32_t draw_rect_left {iround<int32_t>(draw_left)};
    int32_t draw_rect_top {iround<int32_t>(draw_top)};
    int32_t draw_rect_right {iround<int32_t>(draw_right)};
    int32_t draw_rect_bottom {iround<int32_t>(draw_bottom)};

    if (view_rect_right <= view_rect_left || view_rect_bottom <= view_rect_top || draw_rect_right <= draw_rect_left || draw_rect_bottom <= draw_rect_top) {
        return std::nullopt;
    }

    return ModelSpriteLayout {
        .DrawSize = *draw_size,
        .DrawRect = {draw_rect_left, draw_rect_top, draw_rect_right - draw_rect_left, draw_rect_bottom - draw_rect_top},
        .ViewRect = {view_rect_left, view_rect_top, view_rect_right - view_rect_left, view_rect_bottom - view_rect_top},
    };
}

static auto IsFinite(const mat44& value) -> bool
{
    ptr<const float32_t> values {glm::value_ptr(value)};

    for (size_t i {0}; i < 16; i++) {
        if (!std::isfinite(values[i])) {
            return false;
        }
    }

    return true;
}

static auto CalculateHarmonicRange(float32_t value_0, float32_t value_90, float32_t value_180) -> optional<pair<float32_t, float32_t>>
{
    float64_t center {(numeric_cast<float64_t>(value_0) + numeric_cast<float64_t>(value_180)) * 0.5};
    float64_t cosine {(numeric_cast<float64_t>(value_0) - numeric_cast<float64_t>(value_180)) * 0.5};
    float64_t sine {numeric_cast<float64_t>(value_90) - center};
    float64_t radius {std::hypot(cosine, sine)};
    float64_t range_min {center - radius};
    float64_t range_max {center + radius};

    if (!std::isfinite(range_min) || !std::isfinite(range_max) || range_min < numeric_cast<float64_t>(std::numeric_limits<float32_t>::lowest()) || range_max > numeric_cast<float64_t>(std::numeric_limits<float32_t>::max())) {
        return std::nullopt;
    }

    return pair<float32_t, float32_t> {numeric_cast<float32_t>(range_min), numeric_cast<float32_t>(range_max)};
}

static void IncludeProjectedRange(ProjectedLayoutBounds& bounds, const pair<float32_t, float32_t>& x_range, const pair<float32_t, float32_t>& y_range)
{
    if (!bounds.Initialized) {
        bounds.MinX = x_range.first;
        bounds.MinY = y_range.first;
        bounds.MaxX = x_range.second;
        bounds.MaxY = y_range.second;
        bounds.Initialized = true;
    }
    else {
        bounds.MinX = std::min(bounds.MinX, x_range.first);
        bounds.MinY = std::min(bounds.MinY, y_range.first);
        bounds.MaxX = std::max(bounds.MaxX, x_range.second);
        bounds.MaxY = std::max(bounds.MaxY, y_range.second);
    }
}

static auto IncludeProjectedCorner(const vec3& point, const mat44& post_direction_transform, float32_t projection_factor, bool include_shadow, float32_t shadow_margin, const vec3& ground_pos, ProjectedLayoutBounds& body_bounds, ProjectedLayoutBounds& draw_bounds) -> bool
{
    array<vec3, 3> world_points {};
    constexpr array<float32_t, 3> angles {0.0f, 90.0f, 180.0f};

    for (size_t i {0}; i < angles.size(); i++) {
        mat44 direction_transform {glm::rotate(mat44 {1.0f}, angles[i] * DEG_TO_RAD_FLOAT, vec3 {0.0f, 1.0f, 0.0f})};
        glm::vec4 world {post_direction_transform * direction_transform * glm::vec4 {point, 1.0f}};

        if (!std::isfinite(world.x) || !std::isfinite(world.y) || !std::isfinite(world.z) || world.w != 1.0f) {
            return false;
        }

        world_points[i] = vec3 {world};
    }

    auto screen_x {[projection_factor](const vec3& value) { return value.x * projection_factor; }};
    auto screen_y {[projection_factor](const vec3& value) { return -value.y * projection_factor; }};
    optional<pair<float32_t, float32_t>> body_x_range {CalculateHarmonicRange(screen_x(world_points[0]), screen_x(world_points[1]), screen_x(world_points[2]))};
    optional<pair<float32_t, float32_t>> body_y_range {CalculateHarmonicRange(screen_y(world_points[0]), screen_y(world_points[1]), screen_y(world_points[2]))};

    if (!body_x_range || !body_y_range) {
        return false;
    }

    IncludeProjectedRange(body_bounds, *body_x_range, *body_y_range);
    IncludeProjectedRange(draw_bounds, *body_x_range, *body_y_range);

    if (!include_shadow) {
        return true;
    }

    array<vec3, 3> shadow_points {world_points};

    for (vec3& shadow_pos : shadow_points) {
        float32_t shadow_distance {(shadow_pos.y - ground_pos.y) * SHADOW_CAMERA_ANGLE_COS};
        shadow_distance -= (ground_pos.z - shadow_pos.z) * SHADOW_CAMERA_ANGLE_SIN;
        shadow_pos.y -= shadow_distance * SHADOW_CAMERA_ANGLE_COS;
        shadow_distance *= SHADOW_ANGLE_TAN;
        shadow_pos.y += shadow_distance * SHADOW_CAMERA_ANGLE_SIN;
        shadow_pos.z -= 10.0f;
    }

    optional<pair<float32_t, float32_t>> shadow_x_range {CalculateHarmonicRange(screen_x(shadow_points[0]), screen_x(shadow_points[1]), screen_x(shadow_points[2]))};
    optional<pair<float32_t, float32_t>> shadow_y_range {CalculateHarmonicRange(screen_y(shadow_points[0]), screen_y(shadow_points[1]), screen_y(shadow_points[2]))};

    if (!shadow_x_range || !shadow_y_range) {
        return false;
    }

    // The margin reaches 2.5 sigma of the kernel, so the blurred shadow fades out before the frame ends
    IncludeProjectedRange(draw_bounds, {shadow_x_range->first - shadow_margin, shadow_x_range->second + shadow_margin}, {shadow_y_range->first - shadow_margin, shadow_y_range->second + shadow_margin});
    return true;
}

static auto RoundFrameDimension(uint64_t value, bool clamp_to_max, uint64_t max_value) -> optional<int32_t>
{
    constexpr uint64_t alignment {MODEL_SPRITE_FRAME_ALIGNMENT};
    uint64_t cap {std::max(max_value, alignment)};

    // Particles reject an oversize frame to keep the established atlas slot. Model sprites clamp to the authored
    // texture cap instead, so a valid envelope that does not fit is drawn cropped
    if (value > cap) {
        if (!clamp_to_max) {
            return std::nullopt;
        }

        value = cap;
    }

    uint64_t rounded {(std::max<uint64_t>(value, 1) + alignment - 1) / alignment * alignment};

    if (rounded > cap) {
        if (!clamp_to_max) {
            return std::nullopt;
        }

        rounded = (cap / alignment) * alignment;
        rounded = std::max(rounded, alignment);
    }

    return numeric_cast<int32_t>(rounded);
}

FO_END_NAMESPACE

#endif
