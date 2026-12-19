// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "CritterFramesCache.h"
#include "EngineBase.h"
#include "ItemFootprint.h"
#include "MapSprite.h"
#include "ResourceManager.h"
#include "SettingsStorage.h"
#include "SpriteGeometryOverlay.h"
#include "SpriteManager.h"

FO_BEGIN_NAMESPACE

class AgentHost;

enum class GeometryViewerTab : uint8_t
{
    Pictures,
    Prototypes,
};

// Footprint hexes that a try-on adds to and removes from the baked footprint of one angle, as raw offsets from the main hex
struct GeometryViewerAngleDiff
{
    int16_t Angle {};
    vector<ipos32> Added {};
    vector<ipos32> Removed {};
    int32_t BakedStrips {};
    int32_t ResolvedStrips {};
};

// One hex of the shown angle: Offset is a raw offset from the main hex
struct GeometryViewerHexInfo
{
    ipos32 Offset {};
    float32_t Coverage {};
    bool IsFootprint {};
    bool IsBakedFootprint {};
};

enum class GeometryViewerDrawKind : uint8_t
{
    Item,
    ItemStrip,
    Figure,
};

// One sprite of the view in the order the client draws it; Key is the client draw-order key of its hex and slot
struct GeometryViewerDrawEntry
{
    GeometryViewerDrawKind Kind {};
    size_t StripIndex {};
    uint64_t Key {};
};

// Sprite-geometry preview: shows what an fofrm GeometryBox and the baker make of a picture or an item prototype, and lets
// a box be tried on without writing anything. Owns no engine services; a host passes its own and calls Draw()
class GeometryViewer final
{
public:
    // The render target of the view in pixels, and the zoom limits
    static constexpr isize32 ViewSize {640, 520};
    static constexpr float32_t MinZoom {0.25f};
    static constexpr float32_t MaxZoom {8.0f};

    // The grid of hexes around the main hex: the hexes that can be inspected and the figure can stand on
    static constexpr int32_t GridRadius {8};

    // The default place of the figure: this many hexes from the main hex towards the viewer, facing the viewer
    static constexpr int32_t DefaultFigureDistance {3};
    static constexpr int32_t DefaultFigureDir {3};

    static constexpr ucolor AddedHexColor {80, 200, 255};
    static constexpr ucolor RemovedHexColor {255, 70, 200};
    static constexpr ucolor InspectedHexColor {255, 255, 90};
    static constexpr string_view FootprintOverrideNote {"The footprint of this prototype comes from its manual MultihexLines, so a box try-on changes only the picture-level geometry"};

    // The longest directory (with its trailing slash) that every name starts with, or empty when they share none
    static auto GetCommonDirectory(const vector<hstring>& names) -> string;

    // The item sprites and the figure in the order the client draws them: the item whole under its own rule or cut into
    // strips (each with its own hex), and the figure as a critter on its hex when there is one
    static auto BuildDrawOrder(DrawOrderType item_order, int8_t item_sub_layer, const vector<ItemStrip>& strips, optional<mpos> figure_hex) -> vector<GeometryViewerDrawEntry>;

    GeometryViewer() = delete;
    GeometryViewer(ptr<BaseEngine> engine, ptr<SpriteManager> spr_mngr, ptr<ResourceManager> res_mngr, ptr<CritterFramesCache> critter_frames);
    GeometryViewer(const GeometryViewer&) = delete;
    GeometryViewer(GeometryViewer&&) noexcept = delete;
    auto operator=(const GeometryViewer&) = delete;
    auto operator=(GeometryViewer&&) noexcept = delete;
    ~GeometryViewer();

    [[nodiscard]] auto IsVisible() const noexcept -> bool { return _visible; }
    [[nodiscard]] auto GetTab() const noexcept -> GeometryViewerTab { return _tab; }
    [[nodiscard]] auto GetPictures() const noexcept -> const vector<hstring>& { return _pictures; }
    [[nodiscard]] auto GetProtos() const noexcept -> const vector<hstring>& { return _protos; }
    [[nodiscard]] auto GetFilteredPictures() const noexcept -> const vector<hstring>& { return _filteredPictures; }
    [[nodiscard]] auto GetFilteredProtos() const noexcept -> const vector<hstring>& { return _filteredProtos; }

    // The picture in view in either mode, and the prototype when the selection was made through one
    [[nodiscard]] auto GetSelectedPicture() const noexcept -> hstring { return _picture; }
    [[nodiscard]] auto GetSelectedProto() const noexcept -> hstring { return _proto; }
    [[nodiscard]] auto GetSelectedDir() const noexcept -> mdir { return mdir {_dir}; }
    [[nodiscard]] auto GetAngleIndex() const noexcept -> size_t { return _angleIndex; }
    [[nodiscard]] auto GetLayers() const noexcept -> uint8_t { return _layers; }
    [[nodiscard]] auto IsGridVisible() const noexcept -> bool { return _drawGrid; }
    [[nodiscard]] auto GetZoom() const noexcept -> float32_t { return _zoom; }
    [[nodiscard]] auto GetPan() const noexcept -> fpos32 { return _pan; }
    // Local pixels (from the main hex centre at zoom 1) to a position in the view
    [[nodiscard]] auto ToView(ipos32 local_pos) const -> ipos32;
    // The box, footprint, strips and sprite of the shown angle, as a rectangle in local pixels
    [[nodiscard]] auto GetShownBounds() const -> irect32;
    [[nodiscard]] auto GetListWidth() const noexcept -> float32_t { return _listWidth; }
    // The directory shown once above each list; the names below it are relative to it
    [[nodiscard]] auto GetPicturesDirectory() const noexcept -> const string& { return _picturesDirectory; }
    [[nodiscard]] auto GetProtosDirectory() const noexcept -> const string& { return _protosDirectory; }

    [[nodiscard]] auto GetBakedGeometry() const noexcept -> nptr<const SpriteGeometry> { return _baked; }
    // The baked angles, or the angles recomputed by an applied try-on
    [[nodiscard]] auto GetResolvedGeometry() const noexcept -> nptr<const SpriteGeometry>;
    [[nodiscard]] auto GetOverlay() const noexcept -> const SpriteGeometryOverlayData& { return _overlay; }
    [[nodiscard]] auto GetInfoRows() const noexcept -> const vector<pair<string, string>>& { return _infoRows; }
    [[nodiscard]] auto GetWarnings() const noexcept -> const vector<string>& { return _warnings; }
    [[nodiscard]] auto GetInspectedHex() const noexcept -> const optional<GeometryViewerHexInfo>& { return _inspectedHex; }

    [[nodiscard]] auto IsTryOnEnabled() const noexcept -> bool { return _tryOn; }
    [[nodiscard]] auto GetTryOnBox() const noexcept -> const SpriteGeometryBox& { return _tryBox; }
    [[nodiscard]] auto GetTryOnCoverage() const noexcept -> int32_t { return _tryCoverage; }
    [[nodiscard]] auto GetTryOnError() const noexcept -> const string& { return _tryError; }
    // How many times the angles were recomputed, so a frame that changes nothing can be told from one that does
    [[nodiscard]] auto GetTryOnRecomputeCount() const noexcept -> int32_t { return _recomputeCount; }
    [[nodiscard]] auto GetAngleDiffs() const noexcept -> const vector<GeometryViewerAngleDiff>& { return _diffs; }
    // The selected prototype has its own MultihexLines, which the game uses instead of the box footprint
    [[nodiscard]] auto IsFootprintOverridden() const -> bool;
    // Hexes claimed by each shown angle, counted when the angles are resolved
    [[nodiscard]] auto GetAngleHexCounts() const noexcept -> const vector<size_t>& { return _angleHexCounts; }
    // Hex outlines the try-on adds and removes at the shown angle
    [[nodiscard]] auto GetDiffOverlay() const noexcept -> const SpriteGeometryOverlayData& { return _diffOverlay; }
    // An fofrm line with the box as the parser reads it; empty while the try-on input is invalid
    [[nodiscard]] auto GetBoxLine() const -> string;

    // The figure: a critter standing on a hex of the grid to check how it overlaps the item
    [[nodiscard]] auto IsFigureShown() const noexcept -> bool { return _figureShown; }
    [[nodiscard]] auto GetCritterProtos() const noexcept -> const vector<hstring>& { return _critterProtos; }
    [[nodiscard]] auto GetFilteredCritterProtos() const noexcept -> const vector<hstring>& { return _filteredCritterProtos; }
    [[nodiscard]] auto GetFigureProto() const noexcept -> hstring { return _figureProto; }
    // The hex direction the figure faces, from 0 to the direction count
    [[nodiscard]] auto GetFigureDir() const noexcept -> int32_t { return _figureDir; }
    // The raw offset of the hex the figure stands on from the main hex
    [[nodiscard]] auto GetFigureHex() const noexcept -> ipos32 { return _figureHex; }
    // The pixel offset of the figure from the centre of its hex, as a critter keeps it: never past the border of the hex
    [[nodiscard]] auto GetFigureHexOffset() const noexcept -> ipos32 { return _figureHexOffset; }
    [[nodiscard]] auto IsFigureGrabbed() const noexcept -> bool { return _figureGrabbed; }
    // The figure is drawn at a position in local pixels (from the main hex centre at zoom 1) and no item sprite covers it there
    [[nodiscard]] auto IsFigureAt(ipos32 local_pos) const -> bool;
    // The figure has art; without it a silhouette stands in
    [[nodiscard]] auto HasFigureSprite() const noexcept -> bool { return !!_figureSprite; }
    // The figure stands inside the effective footprint of the item, where a critter cannot stand in the game
    [[nodiscard]] auto IsFigureBlocked() const noexcept -> bool { return _figureBlocked; }
    // The sprites in draw order; empty without a selection
    [[nodiscard]] auto GetDrawOrder() const noexcept -> const vector<GeometryViewerDrawEntry>& { return _drawOrder; }

    void SetVisible(bool visible) noexcept { _visible = visible; }

    // Standalone hosts have nothing else on screen, so the window takes the
    // whole viewport and drops its title bar and move/resize handles
    void SetFillViewport(bool fill) noexcept { _fillViewport = fill; }
    void Draw();

    // Persists the ImGui layout, zoom, layers, tab and last selection to the per-user settings store. Loaded in the
    // constructor (the ImGui layout applies lazily on the first Draw); a host calls SaveSettings() before teardown
    void SaveSettings();

#if FO_HAVE_AGENT_VIEWERS
    // viewer.state and viewer.select of a standalone viewer host; the handlers run in the viewer frame
    void RegisterAgentTools(AgentHost& host);
    // The preview target frontend.capture reads; null until the first preview frame
    [[nodiscard]] auto GetAgentCaptureTexture() const noexcept -> nptr<const RenderTexture>;
#endif

    void SetTab(GeometryViewerTab tab) noexcept;
    void SetFilter(string_view filter);
    // The geometry of a picture, or of the picture of an item prototype shown at a direction
    void Select(hstring picture);
    void Select(hstring proto, mdir dir);
    // A prototype shown with a picture of its own, as an item that overrides the picture of its prototype
    void Select(hstring picture, hstring proto, mdir dir);
    void SelectAngle(size_t index);
    void StepAngle(int32_t step);
    void SetLayers(uint8_t layers);
    void SetGridVisible(bool visible) noexcept { _drawGrid = visible; }
    void SetZoom(float32_t zoom) noexcept;
    // Fits the shown geometry to the view, as a selection does
    void ResetView();
    void SetListWidth(float32_t width) noexcept;
    void SetTryOnEnabled(bool enabled);
    void SetTryOnBox(const SpriteGeometryBox& box);
    void SetTryOnCoverage(int32_t coverage);
    void ResetTryOn();
    void CopyBoxLine() const;

    void SetFigureShown(bool shown);
    // An empty proto selects the silhouette; any other must be a critter prototype
    void SelectFigureProto(hstring proto);
    void SetFigureFilter(string_view filter);
    void SetFigureDir(int32_t dir);
    // A raw offset of a hex from the main hex, within the grid; the figure stands on its centre
    void SetFigureHex(ipos32 hex);
    // A pixel offset inside the hex of the figure; past the hex border the figure goes to the neighbour and the offset keeps the
    // remainder. False and no change when that leaves the grid
    auto SetFigureHexOffset(ipos32 hex_offset) -> bool;
    // One hex towards a direction, standing on its centre; false and no move when it leaves the grid
    auto MoveFigure(int32_t dir) -> bool;
    // Takes the figure by the point of its sprite under a position in local pixels; false when IsFigureAt does not hold there
    auto GrabFigureAt(ipos32 local_pos) -> bool;
    // Moves the grabbed figure so that the grabbed point follows a position; false and no move when that leaves the grid
    auto DragFigureTo(ipos32 local_pos) -> bool;
    void ReleaseFigure() noexcept { _figureGrabbed = false; }
    void ResetFigure();
    // A position in local pixels from the main hex centre at zoom 1; selects the hex under it, if any
    void InspectHexAt(ipos32 local_pos);

private:
#if FO_HAVE_AGENT_VIEWERS
    auto BuildAgentStateJson(bool include_list) const -> string;
#endif
    void LoadSettings();
    void BuildLists();
    void BuildGrid();
    void ApplyFilter();
    void DrawList();
    void DrawView();
    void DrawLayerToggles();
    void DrawAngleButtons();
    void DrawPanel();
    void DrawInfo();
    void DrawAngleList();
    void DrawTryOn();
    void DrawFigure();
    void DrawFigureCombo();
    void HandleViewInput(fpos32 image_min);
    void RenderView();
    void DrawViewLabels(fpos32 image_min);

    void SelectPicture(hstring picture, hstring proto, int32_t dir);
    void ResetTryOnValues();
    void RefreshResolved();
    void RefreshAngle();
    void RefreshDiffs();
    void RefreshSprite();
    void RefreshInspectedHex();
    void RefreshFigure();
    void RefreshFigureSprite();
    void RefreshDrawOrder();
    void ApplyFigureFilter();
    auto FindGridHexAt(ipos32 local_pos) const -> optional<ipos32>;
    auto FindFigurePlace(ipos32 hex, ipos32 hex_offset) const -> optional<pair<ipos32, ipos32>>;
    auto PlaceFigure(ipos32 hex, ipos32 hex_offset) -> bool;
    auto GetFigureHexCenter() const -> ipos32;
    auto GetFigureCenter() const -> ipos32;
    auto GetFigureRect() const -> irect32;
    auto IsFigureCoveredAt(ipos32 local_pos) const -> bool;
    void HandleFigureKeys();
    auto GetCurrentAngle() const -> const SpriteGeometryAngle&;
    auto GetProto() const -> nptr<const ProtoItem>;
    auto GetSpriteRect() const -> irect32;
    void CenterView(const irect32& bounds);
    auto ToLocal(fpos32 view_pos) const -> ipos32;

    ptr<BaseEngine> _engine;
    ptr<SpriteManager> _sprMngr;
    ptr<ResourceManager> _resMngr;
    ptr<CritterFramesCache> _critterFrames;
    SettingsStorage _settings {"GeometryViewer"};
    string _pendingImguiLayout {};

    bool _visible {};
    bool _fillViewport {};

    // Lists are built once from the engine metadata; the filter narrows them
    vector<hstring> _pictures {};
    vector<hstring> _protos {};
    vector<hstring> _filteredPictures {};
    vector<hstring> _filteredProtos {};
    GeometryViewerTab _tab {GeometryViewerTab::Pictures};
    bool _forceTab {};
    array<char, 128> _filterBuf {};
    string _filter {};
    string _picturesDirectory {};
    string _protosDirectory {};
    float32_t _listWidth {};

    // Selection: a picture, optionally through a prototype, at a direction in degrees
    hstring _picture {};
    hstring _proto {};
    int32_t _dir {};
    size_t _angleIndex {};
    nptr<const SpriteGeometry> _baked {};
    optional<SpriteGeometry> _resolved {};

    uint8_t _layers {numeric_cast<uint8_t>(static_cast<uint8_t>(SpriteGeometryLayer::Box) | static_cast<uint8_t>(SpriteGeometryLayer::Footprint) | static_cast<uint8_t>(SpriteGeometryLayer::Strips))};
    bool _drawGrid {true};
    float32_t _zoom {1.0f};
    fpos32 _pan {};
    float32_t _dragAccum {};
    bool _dragMoved {};

    // Try-on: the input as typed, the message of a rejected input, and what the recompute produced
    bool _tryOn {};
    SpriteGeometryBox _tryBox {};
    int32_t _tryCoverage {};
    string _tryError {};
    int32_t _recomputeCount {};
    vector<GeometryViewerAngleDiff> _diffs {};
    vector<size_t> _angleHexCounts {};

    // Everything below is derived from the selection and is rebuilt when an input changes, never per frame
    SpriteGeometryOverlayData _overlay {};
    SpriteGeometryOverlayData _diffOverlay {};
    vector<ItemStrip> _strips {};
    vector<pair<string, string>> _infoRows {};
    vector<string> _warnings {};
    optional<GeometryViewerHexInfo> _inspectedHex {};
    shared_ptr<Sprite> _sprite {};
    hstring _spritePicture {};
    int16_t _spriteAngle {-1};
    ipos32 _spriteOffset {};
    // Figure: the critter prototype, the hex direction it faces, the hex it stands on as an offset from the main hex and its
    // pixel offset inside that hex; a grab keeps the grabbed point as an offset from the figure centre
    vector<hstring> _critterProtos {};
    vector<hstring> _filteredCritterProtos {};
    array<char, 128> _figureFilterBuf {};
    string _figureFilter {};
    bool _figureShown {};
    bool _figureGrabbed {};
    ipos32 _figureGrab {};
    hstring _figureProto {};
    int32_t _figureDir {};
    ipos32 _figureHex {};
    ipos32 _figureHexOffset {};
    bool _figureBlocked {};
    shared_ptr<Sprite> _figureSprite {};
    hstring _figureSpriteProto {};
    int32_t _figureSpriteDir {-1};
    vector<GeometryViewerDrawEntry> _drawOrder {};
    vector<ipos32> _hexOutline {};
    vector<ipos32> _gridHexes {};
    vector<PrimitivePoint> _gridLines {};
    unique_nptr<RenderTexture> _renderTarget {};
};

FO_END_NAMESPACE
