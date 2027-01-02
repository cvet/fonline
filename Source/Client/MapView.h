// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "ClientEntity.h"
#include "CritterHexView.h"
#include "EntityProperties.h"
#include "EntityProtos.h"
#include "FileSystem.h"
#include "Geometry.h"
#include "ItemHexView.h"
#include "MapSprite.h"
#include "ModelSpriteLayout.h"
#include "PathFinding.h"
#include "ScriptSystem.h"
#include "SpriteManager.h"
#include "TwoDimensionalGrid.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(MapViewLoadException);

class ClientEngine;
class ItemHexView;
class CritterHexView;
class CritterView;

enum class LightFlag : uint16_t
{
    None = 0,
    Global = 0x01,
    Inverse = 0x02,
    StopDir0 = 0x04,
    StopDir1 = 0x08,
    StopDir2 = 0x10,
    StopDir3 = 0x20,
    StopDir4 = 0x40,
    StopDir5 = 0x80,
    StopDir6 = 0x100,
    StopDir7 = 0x200,
};

class MapView final : public ClientEntity, public EntityWithProto, public MapProperties
{
public:
    struct LightSource
    {
        ident_t Id {};
        mpos Hex {};
        ucolor Color {};
        int32_t Distance {};
        LightFlag Flags {};
        int32_t Intensity {};
        nptr<const ipos32> Offset {};
        bool Applied {};
        bool NeedReapply {};
        int32_t StartIntensity {};
        int32_t TargetIntensity {};
        int32_t CurIntensity {};
        ucolor CenterColor {};
        int32_t Capacity {};
        vector<tuple<mpos, uint8_t, bool>> FanHexes {}; // Hex, Alpha, UseOffsets
        vector<mpos> MarkedHexes {};
        nanotime Time {};
        bool Finishing {};
    };

    struct ViewField
    {
        ipos32 RawHex {};
        ipos32 Offset {};
    };

    struct Field
    {
        ipos32 Offset {};
        nptr<MapSprite> SpriteChain {};
        vector<ptr<CritterHexView>> Critters {};
        vector<ptr<CritterHexView>> OriginCritters {};
        vector<ptr<ItemHexView>> Items {};
        vector<ptr<ItemHexView>> OriginItems {};
        vector<pair<ptr<ItemHexView>, bool>> MultihexItems {}; // true if drawable
        unordered_map<ptr<LightSource>, ucolor> LightSources {};
        ucolor Light {}; // Strongest applied light; map sprites keep pointers to it
        nptr<ItemHexView> GroundTile {};
        int32_t RoofNum {};
        CornerType Corner {};
        bool IsView {};
        bool ScrollBlock {};
        bool HasWall {};
        bool HasTransparentWall {};
        bool HasScenery {};
        bool MoveBlocked {};
        bool MovableWithGag {};
        bool ShootBlocked {};
        bool LightBlocked {};
        bool HasRoof {};
    };

    struct FindPathResult
    {
        vector<mdir> DirSteps {};
        vector<uint16_t> ControlSteps {};
        ipos16 EndHexOffset {};
    };

    MapView(ptr<ClientEngine> engine, ident_t id, ptr<const ProtoMap> proto, isize32 screen_size, nptr<const Properties> props = nullptr);
    MapView(const MapView&) = delete;
    MapView(MapView&&) noexcept = delete;
    auto operator=(const MapView&) = delete;
    auto operator=(MapView&&) noexcept = delete;
    ~MapView() override;

    [[nodiscard]] auto IsMapperMode() const noexcept -> bool { return _mapperMode; }
    [[nodiscard]] auto IsShowMapperOverlay() const noexcept -> bool { return _isShowMapperOverlay; }
    [[nodiscard]] auto IsShowMapperHiddenSprites() const noexcept -> bool { return _isShowMapperHiddenSprites; }
    [[nodiscard]] auto IsScrollCheck() const noexcept -> bool { return _scrollCheckEnabled; }
    [[nodiscard]] auto IsDeparted() const noexcept -> bool { return _departed; }
    [[nodiscard]] auto IsStaticDataLoading() const noexcept -> bool { return _staticDataReader.has_value(); }
    [[nodiscard]] auto GetScreenSize() const noexcept -> isize32 { return _screenSize; }
    [[nodiscard]] auto GetField(mpos hex) noexcept -> const Field& { return _hexField->GetCellForReading(hex); }
    // Grows whenever ShootBlocked of any field changes, so a value derived from these flags knows when to recount
    [[nodiscard]] auto GetShootBlockRevision() const noexcept -> uint64_t { return _shootBlockRevision; }
    [[nodiscard]] auto IsHexToDraw(mpos hex) const noexcept -> bool { return _hexField->GetCellForReading(hex).IsView; }
    [[nodiscard]] auto IsManualScrolling() const noexcept -> bool { return GetManualScroll() != ScrollDirection::None; }
    [[nodiscard]] auto GetVisibleLayers() const noexcept -> MapLayers { return _visibleLayers; }
    [[nodiscard]] auto IsLayerVisible(MapLayers layer) const noexcept -> bool { return is_enum_set(_visibleLayers, layer); }
    [[nodiscard]] auto IsAutoScrolling() const noexcept -> bool { return _autoScrollActive; }
    [[nodiscard]] auto GetHexContentSize(mpos hex) -> isize32;
    [[nodiscard]] auto CheckGagItem(mpos hex, const function<bool(ptr<const ItemHexView>)>& gag_callback) const -> bool;
    [[nodiscard]] auto GetScreenRawHex() const -> ipos32;
    [[nodiscard]] auto GetScrollOffset() const noexcept -> fpos32 { return _scrollOffset; }
    [[nodiscard]] auto GetCritters() -> span<refcount_ptr<CritterHexView>> { return _critters; }
    [[nodiscard]] auto GetCritters() const -> const_span<refcount_ptr<CritterHexView>> { return _critters; }
    [[nodiscard]] auto GetItems() -> span<refcount_ptr<ItemHexView>> { return _items; }
    [[nodiscard]] auto GetItems() const -> const_span<refcount_ptr<ItemHexView>> { return _items; }
    [[nodiscard]] auto IsRuntimeStaticItem(ident_t static_item_id) const noexcept -> bool { return _runtimeStaticItems.contains(static_item_id); }

    auto GenTempEntityId() -> ident_t;

    void EnableMapperMode();
    void SetScrollCheck(bool enabled);
    void MarkDeparted();
    void LoadFromFile(string_view map_name, string_view file_name, const string& str);
    void StartStaticDataLoading();
    // Creates static items until the deadline passes, at least one per call; true once the map holds all of them
    auto ContinueStaticDataLoading(optional<nanotime> deadline) -> bool;
    void ApplyStaticItemRemovals();
    auto LoadRuntimeStaticItems(hstring map_pid, mpos dest_hex, int64_t id_offset) -> vector<ident_t>;
    auto LoadRuntimeStaticItems(hstring map_pid, mpos dest_hex, mpos source_hex, msize source_size, int64_t id_offset) -> vector<ident_t>;
    void UnloadRuntimeStaticItems(const_span<ident_t> runtime_static_item_ids);
    void Process();

    void DrawMap();
    // Part of a map-sized target that the flush of one chunk can show, with the margin for shake and refraction
    static auto GetMapCompositeRect(const irect32& draw_area, isize32 target_size) noexcept -> irect32;
    auto DrawEntitySprite(ptr<ClientEntity> entity, ptr<RenderEffect> effect, ucolor color, int32_t padding) -> bool;

    auto FindPath(nptr<CritterHexView> cr, mpos start_hex, mpos& target_hex, int32_t cut, ipos16 target_hex_offset = {}, const function<bool(ptr<const ItemHexView>)>& gag_callback = {}) -> optional<FindPathResult>;
    auto CutPath(nptr<CritterHexView> cr, mpos start_hex, mpos& target_hex, int32_t cut) -> bool;
    auto TraceMoveWay(TraceDirectionInput input) const -> TraceDirectionOutput;
    void TraceBullet(mpos start_hex, mpos target_hex, int32_t dist, float32_t angle, nptr<vector<ptr<CritterHexView>>> critters, CritterFindType find_type, nptr<mpos> pre_block_hex, nptr<mpos> block_hex, nptr<vector<mpos>> hex_steps, bool check_shoot_blocks);

    void SetShowMapperOverlay(bool show);
    void SetShowMapperHiddenSprites(bool show);

    void SetScreenSize(isize32 size);
    auto ScreenToMapPos(ipos32 screen_pos) const -> ipos32;
    auto MapToScreenPos(ipos32 map_pos) const -> ipos32;
    auto ConvertToScreenRawHex(ipos32 center_raw_hex) const -> ipos32;
    auto GetHexMapPos(mpos hex) const -> ipos32;
    auto GetMapDepthOriginY() const -> int32_t;
    auto IsOutsideArea(mpos hex) const -> bool;

    void RebuildMap();
    auto MeasureMapBorders(ptr<const Sprite> spr, ipos32 offset) -> bool;
    auto MeasureMapBorders(ptr<const ItemHexView> item) -> bool;
    void RecacheHexFlags(mpos hex);
    void Resize(msize size);

    void ChangeZoom(float32_t new_zoom, fpos32 anchor);
    void InstantZoom(float32_t new_zoom, fpos32 anchor);

    void SetDayColors(ucolor map_color, int32_t map_light_capacity, int32_t global_light_capacity);
    void ScrollToHex(mpos hex, ipos16 hex_offset, int32_t speed, bool can_stop);
    void ApplyScrollOffset(ipos32 offset, int32_t speed, bool can_stop);
    void SetExtraScrollOffset(fpos32 offset);
    void InstantScroll(fpos32 scroll);
    void InstantScrollTo(mpos center_hex);
    void SetViewArea(mpos hex, int32_t radius);
    auto IsHexInViewArea(mpos hex) const -> bool;
    void SetVisibleLayers(MapLayers layers) noexcept;

    // Critters
    auto AddReceivedCritter(ident_t id, hstring pid, mpos hex, mdir dir, const vector<vector<uint8_t>>& data, bool fade_in) -> ptr<CritterHexView>;
    auto AddMapperCritter(hstring pid, mpos hex, mdir dir, nptr<const Properties> props, ident_t id = {}) -> ptr<CritterHexView>;
    auto GetCritter(ident_t id) -> nptr<CritterHexView>;
    auto GetCrittersOnHex(mpos hex, CritterFindType find_type) -> vector<ptr<CritterHexView>>;
    auto GetCrittersOnHex(mpos hex, CritterFindType find_type) const -> vector<ptr<const CritterHexView>>;
    auto GetCrittersInRadius(mpos hex, int32_t radius, CritterFindType find_type) -> vector<ptr<CritterHexView>>;
    void MoveCritter(ptr<CritterHexView> cr, mpos to_hex, bool smoothly);
    void ReapplyCritterView(ptr<CritterHexView> cr);
    void DestroyCritter(ptr<CritterHexView> cr);

    // Items
    auto AddReceivedItem(ident_t id, hstring pid, mpos hex, mdir dir, const vector<vector<uint8_t>>& data, bool fade_in) -> ptr<ItemHexView>;
    auto AddMapperItem(hstring pid, mpos hex, nptr<const Properties> props, ident_t id = {}) -> ptr<ItemHexView>;
    auto AddMapperTile(hstring pid, mpos hex, uint8_t layer, bool is_roof) -> ptr<ItemHexView>;
    auto AddLocalItem(hstring pid, mpos hex) -> ptr<ItemHexView>;
    auto GetItem(ident_t id) -> nptr<ItemHexView>;
    auto GetItemOnHex(mpos hex) -> nptr<ItemHexView>;
    auto GetItemOnHex(mpos hex, hstring pid) -> nptr<ItemHexView>;
    auto GetItemsOnHex(mpos hex) -> span<ptr<ItemHexView>>;
    auto GetItemsOnHex(mpos hex) const -> const_span<ptr<ItemHexView>>;
    void RefreshItem(ptr<ItemHexView> item, bool deferred = false);
    void DefferedRefreshItems();
    void MoveItem(ptr<ItemHexView> item, mpos hex);
    void DestroyItem(ptr<ItemHexView> item);
    void DestroyItems(const_span<ptr<ItemHexView>> items);

    auto GetHexAtScreen(ipos32 screen_pos, mpos& hex, nptr<ipos32> hex_offset) const -> bool;
    auto GetItemAtScreen(ipos32 screen_pos, bool& item_egg, int32_t extra_range, bool check_transparent, bool ignore_transparent_egg = false) -> pair<nptr<ItemHexView>, nptr<const MapSprite>>;
    auto GetCritterAtScreen(ipos32 screen_pos, bool ignore_chosen, int32_t extra_range, bool check_transparent) -> pair<nptr<CritterHexView>, nptr<const MapSprite>>;
    auto GetCrittersAtScreen(ipos32 screen_pos, int32_t extra_range) -> vector<ptr<CritterHexView>>;
    auto GetEntityAtScreen(ipos32 screen_pos, int32_t extra_range, bool check_transparent, bool ignore_transparent_egg = false) -> pair<nptr<ClientEntity>, nptr<const MapSprite>>;

    void UpdateCritterLightSource(ptr<const CritterHexView> cr);
    void UpdateItemLightSource(ptr<const ItemHexView> item);
    void UpdateHexLightSources(mpos hex);

    void SetHiddenRoof(mpos hex);
    void SetupSpriteLight(ptr<MapSprite> mspr, CornerType corner);
    // Lights a picture several hexes wide by every hex of its row, so pictures standing side by side join without a seam
    void SetupSpriteLightRow(ptr<MapSprite> mspr);
    auto GetHiddenRoofNum() -> int32_t;
    void EnsureRoofNums();

    void SetTransparentEgg(TransparentEggSlot slot, mpos hex, ipos32 hex_offset, isize32 egg_size, TransparentEggTarget target, bool apply_size_ext);
    void ClearTransparentEgg(TransparentEggSlot slot);

    auto AddMapSprite(ptr<const Sprite> spr, mpos hex, DrawOrderType draw_order, int8_t draw_order_sub_layer, ipos32 offset, nptr<const ipos32> poffset, nptr<const uint8_t> palpha, nptr<bool> callback) -> ptr<MapSprite>;

    auto IsFastPid(hstring pid) const -> bool;
    auto IsIgnorePid(hstring pid) const -> bool;
    void AddFastPid(hstring pid);
    void ClearFastPids();
    void AddIgnorePid(hstring pid);
    void SwitchIgnorePid(hstring pid);
    void ClearIgnorePids();

    void SetHeaderExtraFields(map<string, string> fields);
    auto SaveToText(string_view save_name) const -> string;

private:
    void DrawViewAreaMask(const irect32& draw_area);
    optional<pair<mpos, int32_t>> _viewArea {};
    array<ipos32, GameSettings::MAP_DIR_COUNT> _viewAreaBoundary {};
    struct TransparentEggInfo
    {
        mpos Hex {};
        ipos32 HexOffset {};
        isize32 Size {};
        TransparentEggTarget Target {};
        bool ApplySizeExt {};
        bool Valid {};
    };

    void ProcessScroll(int32_t steps);
    void ProcessZoom(int32_t steps);
    void RefreshMinZoom();
#if FO_ENABLE_3D
    void ScheduleCritterSprites();
#endif

    auto AddCritterInternal(ptr<CritterHexView> cr) -> ptr<CritterHexView>;
    void AddCritterToField(ptr<CritterHexView> cr);
    void RemoveCritterFromField(ptr<CritterHexView> cr);
    void SetMultihexCritter(ptr<CritterHexView> cr, bool set);
    void DrawHexCritter(ptr<CritterHexView> cr, ptr<Field> field, mpos hex);
    auto IsCritterHit(ptr<CritterHexView> cr, ipos32 pos, int32_t extra_range, bool check_transparent) -> bool;

    auto AddItemInternal(ptr<ItemHexView> item) -> ptr<ItemHexView>;
    void AddItemToField(ptr<ItemHexView> item);
    void RemoveItemFromField(ptr<ItemHexView> item);
    void DrawHexItem(ptr<ItemHexView> item, ptr<Field> field, mpos hex, bool extra_draw);
    auto CollectRemovedStaticItemIds() const -> unordered_set<ident_t>;

    void RecacheHexFlags(mpos hex, ptr<Field> field);
    void RecacheScrollBlocks();
    void DestroyUnloadedRuntimeStaticItems(span<refcount_ptr<ItemHexView>> unloaded_items);
    void ReleaseEmptyFields(mpos origin, msize size);

    void RebuildMapNow();
    void RebuildMapOffset(ipos32 axial_hex_offset);
    void ShowHexLines(int ox, int oy); // ox: -1 left 1 right oy: -1 top 1 bottom
    void HideHexLines(int ox, int oy);
    void ShowHex(const ViewField& vf);
    void HideHex(const ViewField& vf);

    auto GetViewSize() const -> isize32;
    auto GetScrollToHexCenter(mpos hex, ipos32 hex_offset) const -> fpos32;
    auto CalculateMapRenderTargetSize() const noexcept -> isize32;
    void InitView();

    void AddSpriteToChain(ptr<Field> field, ptr<MapSprite> mspr);
    void AddBodyStrips(ptr<CritterHexView> cr, ptr<MapSprite> origin, ptr<Field> field, mpos hex);
    // Row shift under which the ground bands may not sort: the picture lies on the foot of a standing item of a farther row
    auto GetGroundBandFloor(mpos hex, int32_t first_shift, irect32 picture_rect) const -> int32_t;
    void AddGroundBands(MapSpriteList& list, ptr<HexView> view, nptr<ItemHexView> item_owner, ptr<MapSprite> origin, ptr<Field> field, mpos hex, int8_t sub_layer, bool hit_test_when_hidden);
    void InvalidateSpriteChain(ptr<Field> field);

    void DrawSpriteLayers(const irect32& draw_area);
    void PrepareIndoorMaskTarget();

    void UpdateTransparentEgg(TransparentEggSlot slot);
    void UpdateTransparentEggs();

    void ProcessLighting();
    void UpdateLightSource(ident_t id, mpos hex, ucolor color, int32_t distance, LightFlag flags, int32_t intensity, nptr<const ipos32> offset);
    void FinishLightSource(ident_t id);
    void CleanLightSourceOffsets(ident_t id);
    void ApplyLightFan(ptr<LightSource> ls);
    void CleanLightFan(ptr<LightSource> ls);
    void TraceLightLine(ptr<LightSource> ls, mpos from_hex, mpos& to_hex, int32_t distance, int32_t raw_intensity);
    void MarkLightStep(ptr<LightSource> ls, mpos from_hex, mpos to_hex, int32_t raw_intensity);
    void MarkLightEnd(ptr<LightSource> ls, mpos from_hex, mpos to_hex, int32_t raw_intensity);
    void MarkLightEndNeighbor(ptr<LightSource> ls, mpos hex, bool north_south, int32_t raw_intensity);
    void MarkLight(ptr<LightSource> ls, mpos hex, int32_t raw_intensity);
    void CalculateHexLight(ptr<Field> field);
    void LightFanToPrimitves(ptr<const LightSource> ls, vector<PrimitivePoint>& points) const;

    void OnDestroySelf() override;
    void DestroyRenderTargets();
    void OnScreenSizeChanged();

    EventUnsubscriber _eventUnsubscriber {};

    bool _mapperMode {};
    bool _departed {};
    bool _mapLoading {};
    File _staticDataFile {};
    optional<data_reader> _staticDataReader {};
    uint32_t _staticItemsLeft {};
    unordered_set<ident_t> _removedStaticItemIds {};
    msize _mapSize {};
    ident_t _workEntityId {};
    map<string, string> _headerExtraFields {};

    vector<refcount_ptr<CritterHexView>> _critters {};
    unordered_map<ident_t, ptr<CritterHexView>> _crittersMap {};
#if FO_ENABLE_3D
    int32_t _modelQuality {};
    ModelSpriteBudget _spriteBudget {};
    array<ModelSpriteRotation, 7> _spriteRotations {};
#endif
    vector<refcount_ptr<ItemHexView>> _items {};
    vector<ptr<ItemHexView>> _staticItems {};
    unordered_set<ident_t> _runtimeStaticItems {};
    vector<ptr<ItemHexView>> _dynamicItems {};
    vector<ptr<ItemHexView>> _processingItems {};
    unordered_map<ident_t, ptr<ItemHexView>> _itemsMap {};
    unordered_set<refcount_ptr<ItemHexView>> _deferredRefreshItems {};

    optional<ChunkedTwoDimensionalGrid<Field, mpos, msize, GameSettings::CLIENT_MAP_CHUNK_SIDE>> _hexField {};
    uint64_t _shootBlockRevision {};

    bool _rebuildMap {};
    MapSpriteList _mapSprites {};
    MapSpriteList _indoorMaskSprites {};

    fpos32 _zoomAnchor {};
    float32_t _minZoomScroll {};
    bool _scrollCheckEnabled {};
    irect32 _scrollArea {};
    fpos32 _scrollOffset {};
    fpos32 _extraScrollOffset {};
    timespan _scrollDtAccum {};

    MapLayers _visibleLayers {MapLayers::All};
    bool _autoScrollActive {};
    bool _autoScrollCanStop {};
    fpos32 _autoScrollOffset {};
    int32_t _autoScrollSpeed {};

    bool _isShowMapperOverlay {true};
    bool _isShowMapperHiddenSprites {true};

    nptr<RenderTarget> _rtMap {};
    nptr<RenderTarget> _rtIndoorMask {}; // Currently-hidden-roof alpha mask; tells the weather shader where the player can see inside and should not be visually obstructed by snow/rain/dust
    nptr<RenderTarget> _rtLight {}; // Lighting accumulation target
    optional<irect32> _currentRenderDrawArea {};

    isize32 _maxScroll {};
    isize32 _screenSize {};
    fsize32 _viewSize {};
    ipos32 _screenRawHex {}; // Left-top corner
    int32_t _hTop {};
    int32_t _hBottom {};
    int32_t _wLeft {};
    int32_t _wRight {};
    int32_t _wVisible {};
    int32_t _hVisible {};
    vector<ViewField> _viewField {};

    vector<ucolor> _hexTargetLight {};
    nanotime _hexLightTime {};

    unordered_map<ident_t, unique_ptr<LightSource>> _lightSources {};
    unordered_map<ptr<LightSource>, size_t> _visibleLightSources {};
    vector<vector<PrimitivePoint>> _lightPoints {};
    size_t _globalLights {};
    bool _needReapplyLights {};
    bool _needRebuildLightPrimitives {};

    // Reused per-frame scratch buffers for Process() / ProcessLighting()
    vector<ptr<CritterHexView>> _critterToDeleteScratch {};
    vector<ptr<ItemHexView>> _itemToDeleteScratch {};
    vector<ptr<LightSource>> _reapplyLightSourcesScratch {};
    vector<ptr<LightSource>> _removeLightSourcesScratch {};

    int32_t _hiddenRoofNum {};
    optional<mpos> _hiddenRoofHex {};
    unordered_set<mpos> _roofHexes {};
    vector<mpos> _numberedRoofHexes {};
    vector<mpos> _scrollBlockHexes {};
    bool _roofNumsDirty {true};

    array<TransparentEggInfo, SpriteManager::EGG_SLOT_COUNT> _transparentEggs {};

    unordered_set<hstring> _fastPids {};
    unordered_set<hstring> _ignorePids {};
};

FO_END_NAMESPACE
