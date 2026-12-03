// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "EngineBase.h"
#include "ItemFootprint.h"
#include "ResourceManager.h"
#include "SettingsStorage.h"
#include "SpriteGeometryOverlay.h"
#include "SpriteManager.h"

FO_BEGIN_NAMESPACE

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

// Sprite-geometry preview: shows what an fofrm Box and the baker make of a picture or an item prototype, and lets
// a box be tried on without writing anything. Owns no engine services; a host passes its own and calls Draw()
class GeometryViewer final
{
public:
    // The render target of the view in pixels, and the zoom limits
    static constexpr isize32 ViewSize {640, 520};
    static constexpr float32_t MinZoom {0.25f};
    static constexpr float32_t MaxZoom {8.0f};

    static constexpr ucolor AddedHexColor {80, 200, 255};
    static constexpr ucolor RemovedHexColor {255, 70, 200};
    static constexpr ucolor InspectedHexColor {255, 255, 90};
    static constexpr string_view FootprintOverrideNote {"The footprint of this prototype comes from its MultihexLines override, so a box try-on changes only the picture-level geometry"};

    // The longest directory (with its trailing slash) that every name starts with, or empty when they share none
    static auto GetCommonDirectory(const vector<hstring>& names) -> string;

    GeometryViewer() = delete;
    GeometryViewer(ptr<BaseEngine> engine, ptr<SpriteManager> spr_mngr, ptr<ResourceManager> res_mngr);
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

    void SetVisible(bool visible) noexcept { _visible = visible; }

    // Standalone hosts have nothing else on screen, so the window takes the
    // whole viewport and drops its title bar and move/resize handles
    void SetFillViewport(bool fill) noexcept { _fillViewport = fill; }
    void Draw();

    // Persists the ImGui layout, zoom, layers, tab and last selection to the per-user settings store. Loaded in the
    // constructor (the ImGui layout applies lazily on the first Draw); a host calls SaveSettings() before teardown
    void SaveSettings();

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
    // A position in local pixels from the main hex centre at zoom 1; selects the hex under it, if any
    void InspectHexAt(ipos32 local_pos);

private:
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
    auto GetCurrentAngle() const -> const SpriteGeometryAngle&;
    auto GetProto() const -> nptr<const ProtoItem>;
    auto GetSpriteRect() const -> irect32;
    void CenterView(const irect32& bounds);
    auto ToLocal(fpos32 view_pos) const -> ipos32;

    ptr<BaseEngine> _engine;
    ptr<SpriteManager> _sprMngr;
    ptr<ResourceManager> _resMngr;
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
    vector<ipos32> _hexOutline {};
    vector<ipos32> _gridHexes {};
    vector<PrimitivePoint> _gridLines {};
    unique_nptr<RenderTexture> _renderTarget {};
};

FO_END_NAMESPACE
