// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "CritterFramesCache.h"
#include "EngineBase.h"
#include "ResourceManager.h"
#include "SettingsStorage.h"
#include "SpriteManager.h"

FO_BEGIN_NAMESPACE

class AgentHost;

#if FO_ENABLE_3D
struct ModelBone;
struct ModelAttachPoint;
#endif

// Critter animation preview: renders a prototype at real in-game size and plays the clips it actually
// has. Owns no engine services — a host passes its own and calls Draw() from its ImGui pass
class AnimationViewer final
{
public:
    AnimationViewer() = delete;
    AnimationViewer(ptr<BaseEngine> engine, ptr<SpriteManager> spr_mngr, ptr<ResourceManager> res_mngr, ptr<CritterFramesCache> critter_frames, ptr<GameTimer> game_time);
    AnimationViewer(const AnimationViewer&) = delete;
    AnimationViewer(AnimationViewer&&) noexcept = delete;
    auto operator=(const AnimationViewer&) = delete;
    auto operator=(AnimationViewer&&) noexcept = delete;
    ~AnimationViewer();

    [[nodiscard]] auto IsVisible() const noexcept -> bool { return _visible; }

    void SetVisible(bool visible) noexcept { _visible = visible; }

    // Standalone hosts have nothing else on screen, so the window takes the
    // whole viewport and drops its title bar and move/resize handles
    void SetFillViewport(bool fill) noexcept { _fillViewport = fill; }
    void Draw();

    // Persists the ImGui layout and the view options (zoom, facing, overlays, last critter) to the per-user
    // settings store. Loaded in the constructor (the ImGui layout applies lazily on the first Draw); a host calls SaveSettings() before teardown
    void SaveSettings();

#if FO_HAVE_AGENT_VIEWERS
    // viewer.state and viewer.select of a standalone viewer host; the handlers run in the viewer frame
    void RegisterAgentTools(AgentHost& host);
    // The preview target frontend.capture reads; null until the first preview frame
    [[nodiscard]] auto GetAgentCaptureTexture() const noexcept -> nptr<const RenderTexture>;
#endif

    // Row order of the animation list as indices into the label table: rows whose lower-case label contains the
    // search text, in table order or sorted by label
    static auto MakeAnimationListOrder(const vector<string>& lower_labels, bool sort_by_name, string_view search) -> vector<int32_t>;

private:
    struct AnimationEntry
    {
        CritterStateAnim StateAnim {};
        CritterActionAnim ActionAnim {};
        string Label {};
    };

#if FO_HAVE_AGENT_VIEWERS
    auto BuildAgentStateJson(bool include_list) const -> string;
#endif
    void DrawCritterList();
    void DrawPreview();
    void DrawDebugToggles();
    void DrawAnimationList();
    void DrawHierarchy();
#if FO_ENABLE_3D
    void DrawHierarchyNode(ptr<const ModelBone> bone, const vector<ModelAttachPoint>& attach_points);
    void DrawAttachedBoneNode(hstring name, const vector<ModelAttachPoint>& attach_points);
    void DrawAttachNode(const vector<ModelAttachPoint>& attach_points, int32_t index);
    static auto AttachKey(const ModelAttachPoint& point) -> string;
#endif

    void LoadSettings();
    void SelectCritter(hstring proto_id);
    void ApplyDir();
    void CollectAnimations();
    void PlayAnimation(const AnimationEntry& entry, bool looped, bool instant = false);
    void PlayIdle(bool instant = false);
    void PrewarmModel();
    // image_pos is the screen position of the preview's top-left corner, where the frame and its overlays are drawn
    void RenderPreview(fpos32 image_pos);
    void DrawRootCrosshair(fpos32 origin, ipos32 anchor);
    void DrawOverlays(fpos32 origin, ipos32 sprite_pos, isize32 sprite_size, float32_t draw_scale);

    auto MakeAnimationLabel(CritterStateAnim state_anim, CritterActionAnim action_anim) const -> string;
    static auto BoneColor(hstring bone_name) -> ucolor;

    ptr<BaseEngine> _engine;
    ptr<SpriteManager> _sprMngr;
    ptr<ResourceManager> _resMngr;
    ptr<CritterFramesCache> _critterFrames;
    ptr<GameTimer> _gameTime;
    SettingsStorage _settings {"AnimationViewer"};
    string _pendingImguiLayout {};

    bool _visible {};
    bool _fillViewport {};
    array<char, 128> _filterBuf {};
    hstring _selectedProtoId {};
    string _selectedModelName {};
    string _selectionError {};
    shared_ptr<Sprite> _previewSprite {};
    unique_nptr<RenderTexture> _renderTarget {};
    isize32 _renderTargetSize {};
    vector<AnimationEntry> _animations {};
    vector<string> _animationLowerLabels {}; // lower-case labels of _animations, for search and sorting
    vector<int32_t> _modelLayers {};
    int32_t _protoNameOffset {}; // per-critter NameOffset from the selected proto
    int32_t _playingIndex {-1};
    bool _looped {true};
    bool _sortAnimations {};
    array<char, 128> _animationSearchBuf {};
    // Facing is an angle in degrees, as in the engine: 210° is hex direction 3 (dir * 60 + 30), the
    // front-facing review angle
    float32_t _dirAngle {210.0f};
    float32_t _zoom {1.0f};
    fpos32 _pan {}; // camera pan offset (screen px), held-RMB drag

    // Direct draw renders a 3D model straight into the scene (real geometry +
    // depth) instead of through the cached atlas sprite. Off by default
    bool _directDraw {};

    // Direct draw scales the model to the zoom while sprite mode keeps native scale; tracked so an
    // unchanged effective scale skips the relayout
    float32_t _appliedModelScale {};

    // Debug overlays, all opt-in (off by default) for verifying a model's
    // authored anchor geometry
    bool _drawRoot {};
    bool _drawNameLevel {};
    bool _drawRenderRect {};
    bool _drawViewRect {};
    unordered_set<hstring> _enabledBones {}; // bones whose position marker is shown
    unordered_set<string> _enabledAttachments {}; // attachments whose point marker is shown, keyed by AttachKey
};

FO_END_NAMESPACE
