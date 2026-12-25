// FOnline Engine
// SPDX-License-Identifier: MIT

#include "MapView.h"

#include "Client.h"
#include "DefaultSprites.h"
#include "ItemFootprint.h"
#include "LineTracer.h"
#include "MapLoader.h"
#include "ModelInstance.h"
#include "ResourceDefaults.h"
#include "SpriteGeometry.h"

FO_BEGIN_NAMESPACE

static constexpr int32_t LIGHT_INTENSITY_MAX {100};
static constexpr int32_t LIGHT_CAPACITY_MAX {100};
static constexpr int32_t LIGHT_RAW_INTENSITY_MAX {10000};
static constexpr int32_t LIGHT_HEX_COLOR_MAX {200};
static constexpr int32_t LIGHT_COLOR_CHANNEL_MAX {255};
static constexpr float32_t MAP_DEPTH_RANGE_MARGIN {1000.0f};
static constexpr isize32 MAP_RENDER_TARGET_PADDING {GameSettings::MAP_HEX_WIDTH, GameSettings::MAP_HEX_LINE_HEIGHT * 2};
static constexpr timespan LIGHT_TRANSITION_DURATION {std::chrono::milliseconds {200}};

// A map flush effect may displace its lookup (a screen shake, a heat warp) by a few percent of the view
static constexpr int32_t MAP_COMPOSITE_MARGIN_DIVISOR {8};

void SpritePattern::Finish()
{
    if (!Finished) {
        Sprites.clear();
        Finished = true;
    }
}

void FogLayer::Dispose() noexcept
{
    Disposed = true;
}

MapView::MapView(ptr<ClientEngine> engine, ident_t id, ptr<const ProtoMap> proto, isize32 screen_size, nptr<const Properties> props) :
    ClientEntity(engine, id, engine->GetPropertyRegistrar(ENTITY_TYPE_NAME), props ? props : nptr<const Properties> {proto->GetProperties()}, proto->GetProperties()),
    EntityWithProto(proto),
    MapProperties(*GetInitRef())
{
    FO_TRACE_ZONE(Map);

    _name = strex("{}_{}", proto->GetName(), id);

    _maxScroll = {GameSettings::MAP_HEX_WIDTH, GameSettings::MAP_HEX_LINE_HEIGHT * 2};
    _screenSize = screen_size;
    _viewSize = fsize32(_screenSize);
    _scrollCheckEnabled = true;

    SetManualScrollSpeed(_engine->Settings->Hex.ScrollSpeed);
    SetSpritesZoom(1.0f);
    SetSpritesZoomTarget(1.0f);
    RefreshMinZoom();

    SetMapDayColor(ucolor {255, 255, 255, 255});
    SetGlobalDayColor(ucolor {255, 255, 255, 255});

    isize32 map_rt_size {CalculateMapRenderTargetSize()};
    auto release_targets_on_failure {scope_fail([this]() noexcept { safe_call([this] { DestroyRenderTargets(); }); })};

    if (!_engine->Settings->View.MapDirectDraw) {
        _rtMap = _engine->SprMngr.GetRtMngr().CreateRenderTarget(true, map_rt_size, true);
        _rtMap->SetCustomDrawEffect(_engine->EffectMngr.Effects.FlushMap);

        if (!_engine->Settings->View.DisableIndoorMask) {
            _rtIndoorMask = _engine->SprMngr.GetRtMngr().CreateRenderTarget(false, map_rt_size, false);
        }
    }

    if (!_engine->Settings->View.DisableLighting || !_engine->Settings->View.DisableFog) {
        isize32 rt_light_size {_engine->Settings->View.MapDirectDraw ? GetApp()->MainWindow.GetSize() : map_rt_size};
        _rtLight = _engine->SprMngr.GetRtMngr().CreateRenderTarget(false, rt_light_size, true);
    }

    _mapSize = GetSize();
    FO_VERIFY_AND_THROW(_mapSize.width > 0 && _mapSize.height > 0, "Map size must be positive", _mapSize.width, _mapSize.height);
    FO_VERIFY_AND_THROW(_mapSize.width <= GameSettings::MAX_MAP_SIZE && _mapSize.height <= GameSettings::MAX_MAP_SIZE, "Map size exceeds the engine maximum", _mapSize.width, _mapSize.height, GameSettings::MAX_MAP_SIZE);

    _hexField.emplace(_mapSize);

    _lightPoints.resize(1);

    _screenRawHex = ConvertToScreenRawHex(ipos32(GetWorkHex()));
    InitView();
    RecacheScrollBlocks();

    _eventUnsubscriber += (*_engine->SprMngr.GetWindow()->GetOnScreenSizeChanged()) += [this]() FO_DEFERRED { OnScreenSizeChanged(); };
}

MapView::~MapView()
{
    FO_VERIFY_AND_CONTINUE(_critters.empty(), "Client map view has critters during destruction", GetId(), _critters.size());
    FO_VERIFY_AND_CONTINUE(_crittersMap.empty(), "Client map view has critters map entries during destruction", GetId(), _crittersMap.size());
    FO_VERIFY_AND_CONTINUE(_items.empty(), "Client map view has items during destruction", GetId(), _items.size());
    FO_VERIFY_AND_CONTINUE(_itemsMap.empty(), "Client map view has item map entries during destruction", GetId(), _itemsMap.size());
    FO_VERIFY_AND_CONTINUE(_staticItems.empty(), "Client map view has static items during destruction", GetId(), _staticItems.size());
    FO_VERIFY_AND_CONTINUE(_dynamicItems.empty(), "Client map view has dynamic items during destruction", GetId(), _dynamicItems.size());
    FO_VERIFY_AND_CONTINUE(_processingItems.empty(), "Client map view has processing items during destruction", GetId(), _processingItems.size());
    FO_VERIFY_AND_CONTINUE(_spritePatterns.empty(), "Client map view has sprite patterns during destruction", GetId(), _spritePatterns.size());
    FO_VERIFY_AND_CONTINUE(!HasFogLayers(), "Client map view has fog layers during destruction", GetId());
    FO_VERIFY_AND_CONTINUE(_visibleLightSources.empty(), "Client map view has visible light sources during destruction", GetId(), _visibleLightSources.size());
    FO_VERIFY_AND_CONTINUE(_lightSources.empty(), "Client map view has light sources during destruction", GetId(), _lightSources.size());
    FO_VERIFY_AND_CONTINUE(!_rtMap, "Client map view still has map render target during destruction", GetId());
    FO_VERIFY_AND_CONTINUE(!_rtLight, "Client map view still has light render target during destruction", GetId());
    FO_VERIFY_AND_CONTINUE(!_rtIndoorMask, "Client map view still has indoor mask render target during destruction", GetId());
}

void MapView::OnDestroySelf()
{
    FO_TRACE_ZONE(Map);

    _engine->SprMngr.Flush();
    _eventUnsubscriber.Unsubscribe();

    for (auto& cr : _critters) {
        safe_call([&] { cr->DestroySelf(); });
    }
    for (auto& item : _items) {
        safe_call([&] { item->DestroySelf(); });
    }

    for (auto& pattern : _spritePatterns) {
        pattern->Finish();
    }

    for (auto& fog_slot : _fogs) {
        for (auto& fog : fog_slot) {
            fog->Disposed = true; // so a script still holding the handle recreates it on the next map
        }
    }

    // Managed wrappers may outlive unload indefinitely; they must not retain map storage or sprite pools
    _mapSprites.Clear();
    _indoorMaskSprites.Clear();
    _hexField.reset();
    decltype(_viewField) {}.swap(_viewField);
    _fogs = {};
    decltype(_hexTargetLight) {}.swap(_hexTargetLight);
    decltype(_visibleLightSources) {}.swap(_visibleLightSources);
    decltype(_lightPoints) {}.swap(_lightPoints);
    decltype(_lightSources) {}.swap(_lightSources);
    decltype(_critters) {}.swap(_critters);
    decltype(_crittersMap) {}.swap(_crittersMap);
    decltype(_items) {}.swap(_items);
    decltype(_staticItems) {}.swap(_staticItems);
    decltype(_dynamicItems) {}.swap(_dynamicItems);
    decltype(_processingItems) {}.swap(_processingItems);
    decltype(_itemsMap) {}.swap(_itemsMap);
    decltype(_deferredRefreshItems) {}.swap(_deferredRefreshItems);
    decltype(_spritePatterns) {}.swap(_spritePatterns);
    decltype(_critterToDeleteScratch) {}.swap(_critterToDeleteScratch);
    decltype(_itemToDeleteScratch) {}.swap(_itemToDeleteScratch);
    decltype(_reapplyLightSourcesScratch) {}.swap(_reapplyLightSourcesScratch);
    decltype(_removeLightSourcesScratch) {}.swap(_removeLightSourcesScratch);
    decltype(_fastPids) {}.swap(_fastPids);
    decltype(_ignorePids) {}.swap(_ignorePids);
    decltype(_headerExtraFields) {}.swap(_headerExtraFields);

    DestroyRenderTargets();
}

void MapView::DestroyRenderTargets()
{
    FO_TRACE_ZONE(Map);

    if (_rtMap) {
        _engine->SprMngr.GetRtMngr().DeleteRenderTarget(_rtMap);
        _rtMap.reset();
    }
    if (_rtLight) {
        _engine->SprMngr.GetRtMngr().DeleteRenderTarget(_rtLight);
        _rtLight.reset();
    }
    if (_rtIndoorMask) {
        _engine->EffectMngr.ClearIndoorMaskTexture(_rtIndoorMask->GetTexture());
        _engine->SprMngr.GetRtMngr().DeleteRenderTarget(_rtIndoorMask);
        _rtIndoorMask.reset();
    }
}

void MapView::EnableMapperMode()
{
    _mapperMode = true;
    _scrollCheckEnabled = false;

    RefreshMinZoom();
}

void MapView::LoadFromFile(string_view map_name, string_view file_name, const string& str)
{
    FO_TRACE_ZONE(Map);

    FO_VERIFY_AND_THROW(_mapperMode, "Mapper mode is not selected");

    _mapLoading = true;
    auto reset_loading {scope_exit([&]() noexcept { _mapLoading = false; })};
    auto max_id {_workEntityId.underlying_value()};

    MapLoader::Load(
        map_name, file_name, str, *_engine, _engine->Hashes,
        [this, &max_id, map_name](ident_t id, ptr<const ProtoCritter> proto, ptr<const map<string_view, string_view>> kv) {
            FO_VERIFY_AND_THROW(id, "Critter id is empty");
            FO_VERIFY_AND_THROW(_crittersMap.count(id) == 0, "Map file contains duplicate critter id", map_name, id, proto->GetProtoId());

            max_id = std::max(max_id, id.underlying_value());

            auto props {proto->GetProperties()->Copy()};
            props.ApplyFromText(*kv);

            auto props_ptr {make_nptr(&props)};
            auto cr {safe_alloc::make_refcounted<CritterHexView>(this, id, proto, props_ptr)};

            if (auto hex {cr->GetHex()}; !_mapSize.is_valid_pos(hex)) {
                cr->SetHex(_mapSize.clamp_pos(hex));
            }

            AddCritterInternal(cr);
        },
        [this, &max_id, map_name](ident_t id, ptr<const ProtoItem> proto, ptr<const map<string_view, string_view>> kv) {
            FO_VERIFY_AND_THROW(id, "Item id is empty");
            FO_VERIFY_AND_THROW(_itemsMap.count(id) == 0, "Map file contains duplicate item id", map_name, id, proto->GetProtoId());

            max_id = std::max(max_id, id.underlying_value());

            auto props {proto->GetProperties()->Copy()};
            props.ApplyFromText(*kv);
            MapLoader::ValidateItemProperties(props, *proto->GetProperties(), proto->GetName(), id);

            auto props_ptr {make_nptr(&props)};
            auto item {safe_alloc::make_refcounted<ItemHexView>(this, id, proto, props_ptr)};

            if (item->GetOwnership() == ItemOwnership::MapHex) {
                if (auto hex {item->GetHex()}; !_mapSize.is_valid_pos(hex)) {
                    item->SetHex(_mapSize.clamp_pos(hex));
                }

                AddItemInternal(item);
            }
            else if (item->GetOwnership() == ItemOwnership::CritterInventory) {
                auto cr {GetCritter(item->GetCritterId())};

                if (!cr) {
                    throw GenericException("Critter not found", item->GetCritterId());
                }

                cr->AddRawInvItem(item);
            }
            else if (item->GetOwnership() == ItemOwnership::ItemContainer) {
                auto cont {GetItem(item->GetContainerId())};

                if (!cont) {
                    throw GenericException("Container not found", item->GetContainerId());
                }

                cont->AddRawInnerItem(item);
            }
            else {
                FO_UNREACHABLE_PLACE();
            }
        });

    _workEntityId = ident_t {max_id};
    _mapLoading = false;

    RebuildMapNow();
}

auto MapView::CollectRemovedStaticItemIds() const -> unordered_set<ident_t>
{
    unordered_set<ident_t> removed_ids {};

    if (IsNonEmptyRemovedStaticItemIds()) {
        for (ident_t removed_id : GetRemovedStaticItemIds()) {
            removed_ids.emplace(removed_id);
        }
    }

    return removed_ids;
}

void MapView::StartStaticDataLoading()
{
    FO_TRACE_ZONE(Map);

    FO_VERIFY_AND_THROW(!_staticDataReader, "Static data is already loading");

    _staticDataFile = _engine->Resources.ReadFile(strex("{}.{}", GetProtoId(), ResourceExtensions::FomapBinClient));

    if (!_staticDataFile) {
        throw MapViewLoadException("Map file not found", GetProtoId());
    }

    auto& reader {_staticDataReader.emplace(_staticDataFile.GetDataSpan())};

    MapLoader::ReadBakedFileHeader(reader, GetProtoId());

    // Hashes
    {
        auto hashes_count {reader.read<uint32_t>()};

        // Counts and sizes come from a resource file that may be stale or damaged, so every one of them is
        // preflighted against the buffer before it drives an allocation or a loop
        reader.verify_payload_count(hashes_count, sizeof(uint32_t));

        for (uint32_t i {0}; i < hashes_count; i++) {
            string str {reader.read_string()};
            hstring hstr {_engine->Hashes.to_hashed_string(str)};
            ignore_unused(hstr);
        }
    }

    _staticItemsLeft = reader.read<uint32_t>();

    reader.verify_payload_count(_staticItemsLeft, sizeof(ident_t::underlying_type) + sizeof(hstring::hash_t) + sizeof(uint32_t));

    _items.reserve(_staticItemsLeft);
    _staticItems.reserve(_staticItemsLeft);
    _processingItems.reserve(256);

    // Static items the map instance dropped are skipped outright: no view, no field entry, no sprite
    _removedStaticItemIds = CollectRemovedStaticItemIds();
}

auto MapView::ContinueStaticDataLoading(optional<nanotime> deadline) -> bool
{
    FO_TRACE_ZONE(Map);

    FO_VERIFY_AND_THROW(_staticDataReader, "Static data is not loading");

    {
        auto& reader {_staticDataReader.value()};

        _mapLoading = true;
        auto reset_loading {scope_exit([this]() noexcept { _mapLoading = false; })};

        vector<uint8_t> props_data {};

        while (_staticItemsLeft != 0) {
            _staticItemsLeft--;

            ident_t static_id {ident_t {reader.read<ident_t::underlying_type>()}};
            auto item_pid_hash {reader.read<hstring::hash_t>()};
            hstring item_pid {_engine->Hashes.resolve_hash(item_pid_hash)};

            // A removed record still has to be walked past, because the entries are variable length and the
            // reader has no index to seek with
            auto item_proto {_engine->GetProtoItem(item_pid)};
            FO_VERIFY_AND_THROW(item_proto, "Missing required item prototype");

            auto item_props {Properties(item_proto->GetProperties()->GetRegistrar())};
            auto props_data_size {reader.read<uint32_t>()};
            reader.verify_payload_count(props_data_size, sizeof(uint8_t));
            props_data.resize(props_data_size);
            span<uint8_t> props_data_span {props_data};
            reader.read_bytes(props_data_span);

            if (_removedStaticItemIds.count(static_id) != 0) {
                continue;
            }

            item_props.RestoreAllData(props_data);

            auto item_props_ptr {make_nptr(&item_props)};
            auto static_item {safe_alloc::make_refcounted<ItemHexView>(this, static_id, item_proto, item_props_ptr)};
            static_item->SetStatic(true);

            AddItemInternal(static_item);

            if (deadline && _staticItemsLeft != 0 && nanotime::now() >= deadline.value()) {
                return false;
            }
        }

        reader.verify_end();
    }

    _staticDataReader.reset();
    _staticDataFile = File {};
    _staticItemsLeft = 0;
    _removedStaticItemIds.clear();

    EnsureRoofNums();
    RebuildMapNow();
    return true;
}

auto MapView::LoadRuntimeStaticItems(hstring map_pid, mpos dest_hex, int64_t id_offset) -> vector<ident_t>
{
    auto source_proto {_engine->GetProtoMap(map_pid)};

    if (!source_proto) {
        throw MapViewLoadException("Map proto not found", map_pid);
    }

    return LoadRuntimeStaticItems(map_pid, dest_hex, mpos {}, source_proto->GetSize(), id_offset);
}

auto MapView::LoadRuntimeStaticItems(hstring map_pid, mpos dest_hex, mpos source_hex, msize source_size, int64_t id_offset) -> vector<ident_t>
{
    FO_TRACE_ZONE(Map);

    auto source_proto {_engine->GetProtoMap(map_pid)};

    if (!source_proto) {
        throw MapViewLoadException("Map proto not found", map_pid);
    }

    msize source_map_size {source_proto->GetSize()};

    if (source_size.width <= 0 || source_size.height <= 0 || !source_map_size.is_valid_pos(source_hex) || safe_numeric_cast<int64_t>(source_hex.x) + source_size.width > source_map_size.width || safe_numeric_cast<int64_t>(source_hex.y) + source_size.height > source_map_size.height) {
        throw MapViewLoadException("Source area is outside the source map", map_pid, source_hex, source_size, source_map_size);
    }

    auto file {_engine->Resources.ReadFile(strex("{}.{}", map_pid, ResourceExtensions::FomapBinClient))};

    if (!file) {
        throw MapViewLoadException("Map file not found", map_pid);
    }

    data_reader reader {file.GetDataSpan()};
    MapLoader::ReadBakedFileHeader(reader, map_pid);

    {
        uint32_t hashes_count {reader.read<uint32_t>()};
        reader.verify_payload_count(hashes_count, sizeof(uint32_t));

        for (uint32_t i {0}; i < hashes_count; i++) {
            string str {reader.read_string()};
            (void)_engine->Hashes.to_hashed_string(str);
        }
    }

    uint32_t items_count {reader.read<uint32_t>()};
    reader.verify_payload_count(items_count, sizeof(ident_t::underlying_type) + sizeof(hstring::hash_t) + sizeof(uint32_t));

    struct LoadedItem
    {
        ptr<const ProtoItem> Proto;
        Properties Props;
    };

    vector<LoadedItem> loaded_items {};
    vector<ident_t> item_ids {};
    unordered_set<ident_t> unique_ids {};
    loaded_items.reserve(items_count);
    item_ids.reserve(items_count);
    unique_ids.reserve(items_count);
    vector<uint8_t> props_data {};

    // The source area's first hex lands at dest_hex
    auto move_hex {[dest_hex, source_hex, map_size = _mapSize, map_pid](mpos hex) -> mpos {
        int64_t x {safe_numeric_cast<int64_t>(hex.x) - source_hex.x + dest_hex.x};
        int64_t y {safe_numeric_cast<int64_t>(hex.y) - source_hex.y + dest_hex.y};

        if (x < 0 || y < 0 || x >= map_size.width || y >= map_size.height) {
            throw MapViewLoadException("Runtime static item lands outside the map", map_pid, hex, dest_hex, map_size);
        }

        return mpos {numeric_cast<mcoord_t>(x), numeric_cast<mcoord_t>(y)};
    }};

    for (uint32_t i {0}; i < items_count; i++) {
        ident_t baked_id {ident_t {reader.read<ident_t::underlying_type>()}};
        hstring item_pid {_engine->Hashes.resolve_hash(reader.read<hstring::hash_t>())};
        auto item_proto {_engine->GetProtoItem(item_pid)};
        FO_VERIFY_AND_THROW(item_proto, "Missing required item prototype", item_pid);

        uint32_t props_data_size {reader.read<uint32_t>()};
        reader.verify_payload_count(props_data_size, sizeof(uint8_t));
        props_data.resize(props_data_size);
        span<uint8_t> props_data_span {props_data};
        reader.read_bytes(props_data_span);

        Properties item_props {item_proto->GetProperties()->GetRegistrar()};
        item_props.RestoreAllData(props_data);

        // Positions move on the plain property set before the view exists, so no entity setter observes them
        ItemProperties item_view {item_props};
        mpos hex {item_view.GetHex()};

        if (hex.x < source_hex.x || hex.y < source_hex.y || hex.x - source_hex.x >= source_size.width || hex.y - source_hex.y >= source_size.height) {
            continue;
        }

        ident_t item_id {checked_add(baked_id.underlying_value(), id_offset)};

        if (!item_id) {
            throw MapViewLoadException("Runtime static item id is zero", map_pid, baked_id, id_offset);
        }
        if (_itemsMap.contains(item_id)) {
            throw MapViewLoadException("Runtime static item id is already used on the map", map_pid, item_id);
        }
        if (!unique_ids.emplace(item_id).second) {
            throw MapViewLoadException("Runtime static item id repeats", map_pid, item_id);
        }

        item_view.SetHex(move_hex(hex));

        if (item_view.IsNonEmptyMultihexMesh()) {
            vector<mpos> mesh {item_view.GetMultihexMesh()};

            for (mpos& mesh_hex : mesh) {
                mesh_hex = move_hex(mesh_hex);
            }

            item_view.SetMultihexMesh(mesh);
        }

        loaded_items.emplace_back(LoadedItem {.Proto = item_proto, .Props = std::move(item_props)});
        item_ids.emplace_back(item_id);
    }

    reader.verify_end();

    {
        bool was_loading {_mapLoading};
        _mapLoading = true;
        auto reset_loading {scope_exit([this, was_loading]() noexcept { _mapLoading = was_loading; })};

        _items.reserve(_items.size() + loaded_items.size());
        _staticItems.reserve(_staticItems.size() + loaded_items.size());

        for (size_t i {0}; i < loaded_items.size(); i++) {
            auto static_item {safe_alloc::make_refcounted<ItemHexView>(this, item_ids[i], loaded_items[i].Proto, make_nptr(&loaded_items[i].Props))};
            static_item->SetStatic(true);
            AddItemInternal(static_item);
            _runtimeStaticItems.emplace(item_ids[i]);
        }
    }

    if (!_mapLoading) {
        RebuildMap();
    }

    return item_ids;
}

void MapView::UnloadRuntimeStaticItems(const_span<ident_t> runtime_static_item_ids)
{
    FO_TRACE_ZONE(Map);

    unordered_set<ident_t> ids {};
    ids.reserve(runtime_static_item_ids.size());

    for (ident_t runtime_static_item_id : runtime_static_item_ids) {
        if (!_runtimeStaticItems.contains(runtime_static_item_id)) {
            throw GenericException("Static item is not a runtime static item of this map", GetProtoId(), runtime_static_item_id);
        }
        if (!ids.emplace(runtime_static_item_id).second) {
            throw GenericException("Runtime static item id to unload repeats", GetProtoId(), runtime_static_item_id);
        }
    }

    vector<refcount_ptr<ItemHexView>> items {};
    items.reserve(runtime_static_item_ids.size());

    for (ident_t runtime_static_item_id : runtime_static_item_ids) {
        _runtimeStaticItems.erase(runtime_static_item_id);

        // A removal the server recorded may have destroyed the view already
        if (auto it {_itemsMap.find(runtime_static_item_id)}; it != _itemsMap.end()) {
            items.emplace_back(it->second.hold_ref());
        }
    }

    if (items.empty()) {
        return;
    }

    // The ids leave the runtime set at once, but their views stay until the next teardown pass, outside script calls
    _engine->DeferTeardown([map = ptr<MapView> {this}.hold_ref(), items = std::move(items)]() mutable FO_DEFERRED { map->DestroyUnloadedRuntimeStaticItems(items); });
}

void MapView::DestroyUnloadedRuntimeStaticItems(span<refcount_ptr<ItemHexView>> unloaded_items)
{
    FO_TRACE_ZONE(Map);

    // The map may have been unloaded since the request, which destroyed its views together with it
    if (IsDestroying()) {
        return;
    }

    vector<ptr<ItemHexView>> items {};
    items.reserve(unloaded_items.size());
    int64_t x0 {std::numeric_limits<int64_t>::max()};
    int64_t y0 {std::numeric_limits<int64_t>::max()};
    int64_t x1 {std::numeric_limits<int64_t>::min()};
    int64_t y1 {std::numeric_limits<int64_t>::min()};

    for (ptr<ItemHexView> item : unloaded_items) {
        // A removal the server recorded meanwhile may have destroyed the view
        if (GetItem(item->GetId()) != item) {
            continue;
        }

        items.emplace_back(item);

        auto extend {[&](mpos hex) {
            x0 = std::min<int64_t>(x0, hex.x);
            y0 = std::min<int64_t>(y0, hex.y);
            x1 = std::max<int64_t>(x1, hex.x);
            y1 = std::max<int64_t>(y1, hex.y);
        }};

        extend(item->GetHex());

        if (auto multihex_entries {item->GetMultihexEntries()}) {
            for (mpos multihex : *multihex_entries) {
                extend(multihex);
            }
        }
    }

    if (items.empty()) {
        return;
    }

    DestroyItems(items);

    ReleaseEmptyFields(mpos {numeric_cast<mcoord_t>(x0), numeric_cast<mcoord_t>(y0)}, msize {numeric_cast<mcoord_t>(x1 - x0 + 1), numeric_cast<mcoord_t>(y1 - y0 + 1)});

    if (!_mapLoading) {
        RebuildMap();
    }
}

void MapView::ReleaseEmptyFields(mpos origin, msize size)
{
    FO_TRACE_ZONE(Map);

    constexpr int32_t side {numeric_cast<int32_t>(GameSettings::CLIENT_MAP_CHUNK_SIDE)};

    // Sprites keep pointers to the light of their hex and its neighbours, so blocks next to the view stay allocated
    int64_t view_x0 {std::numeric_limits<int64_t>::max()};
    int64_t view_y0 {std::numeric_limits<int64_t>::max()};
    int64_t view_x1 {std::numeric_limits<int64_t>::min()};
    int64_t view_y1 {std::numeric_limits<int64_t>::min()};

    for (const auto& vf : _viewField) {
        view_x0 = std::min<int64_t>(view_x0, vf.RawHex.x);
        view_y0 = std::min<int64_t>(view_y0, vf.RawHex.y);
        view_x1 = std::max<int64_t>(view_x1, vf.RawHex.x);
        view_y1 = std::max<int64_t>(view_y1, vf.RawHex.y);
    }

    auto is_releasable {[](const Field& field) -> bool { return field.Items.empty() && field.Critters.empty() && field.OriginItems.empty() && field.OriginCritters.empty() && field.MultihexItems.empty() && field.LightSources.empty() && !field.SpriteChain && !field.IsView && !field.ScrollBlock && field.RoofNum == 0 && !field.HasRoof; }};

    int64_t x_end {safe_numeric_cast<int64_t>(origin.x) + size.width};
    int64_t y_end {safe_numeric_cast<int64_t>(origin.y) + size.height};

    // Only blocks wholly inside the area are candidates; a partly covered block may still hold other content
    for (int64_t cy {(origin.y + side - 1) / side * side}; cy + side <= y_end; cy += side) {
        for (int64_t cx {(origin.x + side - 1) / side * side}; cx + side <= x_end; cx += side) {
            if (cx + side + side > view_x0 && cx - side <= view_x1 && cy + side + side > view_y0 && cy - side <= view_y1) {
                continue;
            }

            bool releasable {true};

            for (int64_t y {cy}; y < cy + side && releasable; y++) {
                for (int64_t x {cx}; x < cx + side && releasable; x++) {
                    releasable = is_releasable(_hexField->GetCellForReading(mpos {numeric_cast<mcoord_t>(x), numeric_cast<mcoord_t>(y)}));
                }
            }

            if (releasable) {
                _hexField->ClearArea(mpos {numeric_cast<mcoord_t>(cx), numeric_cast<mcoord_t>(cy)}, msize {numeric_cast<mcoord_t>(side), numeric_cast<mcoord_t>(side)});
            }
        }
    }
}

void MapView::EnsureRoofNums()
{
    FO_TRACE_ZONE(Map);

    if (!_roofNumsDirty) {
        return;
    }

    _roofNumsDirty = false;

    // Roof numbers live only on roof cells, so only the previously numbered cells need a reset
    for (mpos hex : _numberedRoofHexes) {
        if (_hexField->GetCellForReading(hex).RoofNum != 0) {
            _hexField->GetCellForWriting(hex)->RoofNum = 0;
        }
    }

    _numberedRoofHexes.clear();

    auto mark_roof_num {[this](ipos32 raw_hex, int32_t num) {
        std::stack<ipos32, vector<ipos32>> next_raw_hexes {};
        next_raw_hexes.push(raw_hex);

        while (!next_raw_hexes.empty()) {
            auto next_raw_hex {next_raw_hexes.top()};
            next_raw_hexes.pop();

            if (!_mapSize.is_valid_pos(next_raw_hex)) {
                continue;
            }

            mpos next_hex {_mapSize.from_raw_pos(next_raw_hex)};
            const auto& field {_hexField->GetCellForReading(next_hex)};

            if (field.RoofNum != 0 || !field.HasRoof) {
                continue;
            }

            _hexField->GetCellForWriting(next_hex)->RoofNum = num;
            _numberedRoofHexes.emplace_back(next_hex);

            next_raw_hexes.emplace(next_raw_hex.x + _engine->Settings->Geometry.MapTileStep, next_raw_hex.y);
            next_raw_hexes.emplace(next_raw_hex.x - _engine->Settings->Geometry.MapTileStep, next_raw_hex.y);
            next_raw_hexes.emplace(next_raw_hex.x, next_raw_hex.y + _engine->Settings->Geometry.MapTileStep);
            next_raw_hexes.emplace(next_raw_hex.x, next_raw_hex.y - _engine->Settings->Geometry.MapTileStep);
        }
    }};

    int32_t roof_num {1};

    // Visit roof cells in the former whole-map order (x major, y minor), so group numbers do not change
    vector<mpos> roof_hexes {_roofHexes.begin(), _roofHexes.end()};
    std::ranges::sort(roof_hexes, [](mpos a, mpos b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });

    for (mpos hex : roof_hexes) {
        const auto& field {_hexField->GetCellForReading(hex)};

        if (field.RoofNum == 0 && field.HasRoof) {
            // From the roof tile's own hex rather than one snapped to even: the lattice origin carries
            // whatever parity the author placed it on, and a snapped start misses odd-parity roofs entirely
            mark_roof_num(ipos32 {hex.x, hex.y}, roof_num);
            roof_num++;
        }
    }

    if (_hiddenRoofHex) {
        SetHiddenRoof(*_hiddenRoofHex);
    }

    RebuildMap();
}

void MapView::ApplyStaticItemRemovals()
{
    FO_TRACE_ZONE(Map);

    unordered_set<ident_t> removed_ids {CollectRemovedStaticItemIds()};
    bool fog_dirty {false};

    // The list only ever grows, so this is the whole of the live path: drop what the map no longer has.
    // An item is never built back here, and the server rejects a list that shrank
    vector<ptr<ItemHexView>> to_destroy {};

    for (ptr<ItemHexView> item : _staticItems) {
        if (removed_ids.count(item->GetId()) != 0) {
            fog_dirty = fog_dirty || !item->GetShootThru();
            to_destroy.emplace_back(item);
        }
    }

    if (to_destroy.empty()) {
        return;
    }

    DestroyItems(to_destroy);

    if (fog_dirty) {
        RebuildFog();
    }

    RebuildMap();
}

void MapView::Process()
{
    FO_TRACE_ZONE(Map);

    EnsureRoofNums();

    // Critters
    {
        _critterToDeleteScratch.clear();

        for (size_t i {0}; i < _critters.size(); i++) {
            auto cr {_critters[i].as_ptr()};

            cr->Process();

            if (cr->IsFinished()) {
                _critterToDeleteScratch.emplace_back(cr);
            }
        }

        for (ptr<CritterHexView> cr : _critterToDeleteScratch) {
            DestroyCritter(cr);
        }

        _critterToDeleteScratch.clear();
    }

    // Items
    {
        _itemToDeleteScratch.clear();

        for (ptr<ItemHexView> item : _processingItems) {
            if (item->IsNeedProcess()) {
                item->Process();
            }

            if (item->IsFinished()) {
                _itemToDeleteScratch.emplace_back(item);
            }
        }

        for (ptr<ItemHexView> item : _itemToDeleteScratch) {
            DestroyItem(item);
        }

        _itemToDeleteScratch.clear();
    }

    // Scroll and zoom
    {
        timespan fixed_dt {timespan(std::chrono::milliseconds(_engine->Settings->Hex.ScrollFixedDt))};
        FO_VERIFY_AND_THROW(fixed_dt > timespan::zero, "Map scroll step is not positive", fixed_dt);
        _scrollDtAccum = std::min(_scrollDtAccum + _engine->GameTime.GetFrameDeltaTime(), timespan(fixed_dt.value() * 10));

        // A frame longer than one step takes every whole step it covers, so the camera speed does not depend on the frame rate
        if (_scrollDtAccum >= fixed_dt) {
            int32_t steps {numeric_cast<int32_t>(_scrollDtAccum.value() / fixed_dt.value())};
            _scrollDtAccum -= timespan(fixed_dt.value() * steps);
            ProcessZoom(fixed_dt, steps);
            ProcessScroll(fixed_dt, steps);
        }
    }

#if FO_ENABLE_3D
    if (_engine->Settings->Render.ModelQuality != MODEL_QUALITY_FIXED) {
        ScheduleCritterSprites();
    }
#endif
}

#if FO_ENABLE_3D
void MapView::ScheduleCritterSprites()
{
    FO_TRACE_ZONE(Model);

    irect32 area {iround<int32_t>(std::floor(_scrollOffset.x)), iround<int32_t>(std::floor(_scrollOffset.y)), iround<int32_t>(std::ceil(_viewSize.width)), iround<int32_t>(std::ceil(_viewSize.height))};
    ipos32 mouse {ScreenToMapPos(_engine->MousePos)};
    // Focused, acting, moving, idle, then acting, moving and idle off screen
    array<vector<ptr<ModelInstance>>, 7> groups {};
    int32_t visible {};

    for (auto& cr : _critters) {
        auto model {cr->GetModel()};

        if (!model || cr->IsMounted()) {
            continue;
        }

        bool focused {cr->GetIsChosen()};
        bool acting {cr->IsAnimPlaying()};

        // Riders are drawn and animated inside this sprite, so it serves the most demanding critter aboard
        for (ident_t rider_id : cr->GetMountedCritters()) {
            if (auto rider {GetCritter(rider_id)}) {
                focused = focused || rider->GetIsChosen();
                acting = acting || rider->IsAnimPlaying();
            }
        }

        bool on_screen {cr->IsMapSpriteVisible() && _engine->SprMngr.GetMapSpriteDrawRect(cr->GetMapSprite(), area).has_value()};

        if (on_screen) {
            irect32 rect {cr->GetMapSprite()->GetViewRect()};
            bool hovered {mouse.x >= rect.x && mouse.y >= rect.y && mouse.x < rect.x + rect.width && mouse.y < rect.y + rect.height};
            focused = focused || hovered;
            visible++;
        }

        if (focused) {
            groups[0].emplace_back(model);
        }
        else if (acting) {
            groups[on_screen ? 1 : 4].emplace_back(model);
        }
        else if (cr->IsMoving()) {
            groups[on_screen ? 2 : 5].emplace_back(model);
        }
        else {
            groups[on_screen ? 3 : 6].emplace_back(model);
        }
    }

    const auto& render {_engine->Settings->Render};
    float32_t frame_ms {_engine->GameTime.GetFrameDeltaTime().to_ms<float32_t>()};
#if FO_WEB || FO_IOS || FO_ANDROID
    float32_t cap_ms {};
#else
    // Only the desktop loop paces itself to FixedFPS, and only without vertical sync
    float32_t cap_ms {!render.VSync && render.FixedFPS > 0 ? 1000.0f / numeric_cast<float32_t>(render.FixedFPS) : 0.0f};
#endif
    int32_t mode {render.ModelQuality};
    int32_t level {ResolveModelSpriteLevel(_spriteBudget, mode, visible, GetSpritesZoom() >= 1.75f, frame_ms, cap_ms)};

    constexpr array<int32_t, 4> rates {60, 30, 20, 12};
    int32_t rate {rates[numeric_cast<size_t>(level)]};
    // Keep one-shot actions independent of the walking crowd, including when both play on the same actor
    int32_t active_level {std::min(level, MODEL_SPRITE_LEVEL_MEDIUM)};
    int32_t active_rate {std::max(rate, 24)};
    array<int32_t, 7> levels {mode == MODEL_QUALITY_PERFORMANCE ? MODEL_SPRITE_LEVEL_FULL : MODEL_SPRITE_LEVEL_DETAIL, active_level, active_level, level, active_level, level, level};
    // Off screen script still waits for the events and the end of an action, and movement emits authored footsteps
    array<int32_t, 7> group_rates {60, active_rate, active_rate, rate, 24, 12, 4};
    array<ModelSpriteBatch, 7> policies {};

    if (level >= MODEL_SPRITE_LEVEL_MEDIUM) {
        policies[3] = ModelSpriteBatch::Background;
    }
    if (mode == MODEL_QUALITY_AUTOMATIC && level == MODEL_SPRITE_LEVEL_LOW) {
        policies[2] = ModelSpriteBatch::Moving;
        policies[5] = ModelSpriteBatch::Moving;
    }

    for (size_t group {0}; group < groups.size(); group++) {
        auto& models {groups[group]};
        auto [first, count] {AllocateModelSpriteUpdates(_spriteRotations[group], models.size(), group_rates[group], frame_ms, policies[group])};

        for (size_t i {0}; i < models.size(); i++) {
            models[(first + i) % models.size()]->ScheduleSprite(levels[group], i < count);
        }
    }
}
#endif

auto MapView::GetViewSize() const -> isize32
{
    float32_t zoom {GetSpritesZoom()};
    int32_t screen_hexes_width {_screenSize.width / GameSettings::MAP_HEX_WIDTH + ((_screenSize.width % GameSettings::MAP_HEX_WIDTH) != 0 ? 1 : 0)};
    int32_t screen_hexes_height {_screenSize.height / GameSettings::MAP_HEX_LINE_HEIGHT + ((_screenSize.height % GameSettings::MAP_HEX_LINE_HEIGHT) != 0 ? 1 : 0)};
    int32_t view_hexes_width {is_float_equal(zoom, 1.0f) ? screen_hexes_width : iround<int32_t>(std::ceil(numeric_cast<float32_t>(screen_hexes_width) / zoom))};
    int32_t view_hexes_height {is_float_equal(zoom, 1.0f) ? screen_hexes_height : iround<int32_t>(std::ceil(numeric_cast<float32_t>(screen_hexes_height) / zoom))};

    return {view_hexes_width, view_hexes_height};
}

auto MapView::CalculateMapRenderTargetSize() const noexcept -> isize32
{
    float32_t map_rt_scale {std::max(_engine->Settings->View.MapRenderTargetScale, 1.0f)};
    isize32 requested_size {
        iround<int32_t>(std::ceil(numeric_cast<float32_t>(_screenSize.width) * map_rt_scale)) + MAP_RENDER_TARGET_PADDING.width,
        iround<int32_t>(std::ceil(numeric_cast<float32_t>(_screenSize.height) * map_rt_scale)) + MAP_RENDER_TARGET_PADDING.height,
    };
    isize32 actual_size {
        std::min(requested_size.width, AppRender::MAX_ATLAS_WIDTH),
        std::min(requested_size.height, AppRender::MAX_ATLAS_HEIGHT),
    };

    if (actual_size != requested_size) {
        logging::write(logging::type::warning, "Map render target size {}x{} requested by View.MapRenderTargetScale {} is not supported; using {}x{}", requested_size.width, requested_size.height, map_rt_scale, actual_size.width, actual_size.height);
    }

    return actual_size;
}

void MapView::AddItemToField(ptr<ItemHexView> item)
{
    auto hex {item->GetHex()};
    auto field {_hexField->GetCellForWriting(hex)};

    vec_add_unique_value(field->OriginItems, item);
    vec_add_unique_value(field->Items, item);
    RecacheHexFlags(hex, field);

    vector<mpos> footprint_entries {};

    ItemFootprint::ForEachHex(*_engine, *item, hex, item->GetDir(), _mapSize, [&](mpos multihex, ItemFootprintSource source) {
        if (source == ItemFootprintSource::Origin) {
            return;
        }

        auto multihex_field {_hexField->GetCellForWriting(multihex)};

        if (vec_safe_add_unique_value(multihex_field->Items, item)) {
            bool drawable {source == ItemFootprintSource::Mesh ? item->GetDrawMultihexMesh() : item->GetDrawMultihexLines()};

            vec_add_unique_value(multihex_field->MultihexItems, pair(item, drawable));
            RecacheHexFlags(multihex, multihex_field);
            footprint_entries.emplace_back(multihex);
        }
    });

    item->SetMultihexEntries(std::move(footprint_entries));

    if (!item->GetLightThru()) {
        UpdateHexLightSources(hex);
    }

    UpdateItemLightSource(item);

    auto item_spr {item->GetSprite()};
    FO_VERIFY_AND_THROW(item_spr, "Item is missing its sprite");

    if (!MeasureMapBorders(item_spr, item->GetSpriteOffset()) && !_mapLoading) {
        if (IsHexToDraw(hex)) {
            DrawHexItem(item, field, hex, false);
        }

        if (item->HasMultihexEntries() && (item->GetDrawMultihexLines() || item->GetDrawMultihexMesh())) {
            auto multihex_entries {item->GetMultihexEntries()};
            FO_VERIFY_AND_THROW(multihex_entries, "Multihex entries collection is null");

            for (auto multihex : *multihex_entries) {
                if (auto multihex_field {_hexField->GetCellForWriting(multihex)}; multihex_field->IsView) {
                    for (auto&& [multihex_item, drawable] : multihex_field->MultihexItems) {
                        if (drawable && multihex_item == item) {
                            DrawHexItem(item, multihex_field, multihex, true);
                        }
                    }
                }
            }
        }
    }
}

void MapView::RemoveItemFromField(ptr<ItemHexView> item)
{
    auto hex {item->GetHex()};
    auto field {_hexField->GetCellForWriting(hex)};

    vec_remove_unique_value(field->OriginItems, item);
    vec_remove_unique_value(field->Items, item);
    RecacheHexFlags(hex, field);

    if (item->HasMultihexEntries()) {
        auto multihex_entries {item->GetMultihexEntries()};
        FO_VERIFY_AND_THROW(multihex_entries, "Multihex entries collection is null");

        for (auto multihex : *multihex_entries) {
            auto multihex_field {_hexField->GetCellForWriting(multihex)};
            vec_remove_unique_value(multihex_field->Items, item);
            vec_remove_unique_value_if(multihex_field->MultihexItems, [item](auto&& i) { return i.first == item; });
            RecacheHexFlags(multihex, multihex_field);
        }

        item->SetMultihexEntries({});
    }

    if (!item->GetLightThru()) {
        UpdateHexLightSources(hex);
    }

    FinishLightSource(item->GetId());
    item->InvalidateSprite();
}

void MapView::DrawHexItem(ptr<ItemHexView> item, ptr<Field> field, mpos hex, bool extra_draw)
{
    if (_mapperMode) {
        bool is_fast {_fastPids.count(item->GetProtoId()) != 0};

        if (!_isShowMapperHiddenSprites && item->GetAlwaysHideSprite()) {
            return;
        }
        if (!IsLayerVisible(MapLayers::Scenery) && !is_fast && item->GetIsScenery()) {
            return;
        }
        if (!IsLayerVisible(MapLayers::Items) && !is_fast && !item->GetIsScenery() && !item->GetIsWall()) {
            return;
        }
        if (!IsLayerVisible(MapLayers::Walls) && !is_fast && item->GetIsWall()) {
            return;
        }
        if (!IsLayerVisible(MapLayers::Tiles) && item->GetIsTile() && !item->GetIsRoofTile()) {
            return;
        }
        if (!IsLayerVisible(MapLayers::Roof) && item->GetIsTile() && item->GetIsRoofTile()) {
            return;
        }
        if (!IsLayerVisible(MapLayers::Fast) && is_fast) {
            return;
        }
        if (_ignorePids.count(item->GetProtoId()) != 0) {
            return;
        }
    }
    else {
        if (item->GetAlwaysHideSprite()) {
            return;
        }
        if (!IsLayerVisible(MapLayers::Roof) && item->GetIsTile() && item->GetIsRoofTile()) {
            return;
        }
    }

    bool is_roof {item->GetIsTile() && item->GetIsRoofTile()};
    bool hidden_roof_for_indoor_mask {is_roof && _hiddenRoofNum != 0 && _hiddenRoofNum == field->RoofNum};
    MapSpriteList& target_sprites {hidden_roof_for_indoor_mask ? _indoorMaskSprites : _mapSprites};

    DrawOrderType draw_order {MapSpriteList::GetItemDrawOrder(*item)};
    int8_t sub_layer {item->GetDrawOrderSubLayer()};

    // A standing item with sprite geometry is drawn as clipped strips, each ordered and lit by its own hex
    // but placed at the origin screen position, so the strips join into the full sprite
    vector<ItemStrip> strips {};

    if (!extra_draw) {
        strips = item->GetStrips(hex);
    }

    if (!strips.empty()) {
        for (size_t i {0}; i < strips.size(); i++) {
            const ItemStrip& strip {strips[i]};
            auto strip_spr {i == 0 ? item->AddSprite(target_sprites, draw_order, strip.Hex, sub_layer, &field->Offset) : item->AddExtraSprite(target_sprites, draw_order, strip.Hex, sub_layer, &field->Offset)};
            strip_spr->SetClipX(strip.Left, strip.Right);
            strip_spr->SetItemOwner(item, false);

            AddSpriteToChain(field, strip_spr);
        }

        return;
    }

    auto mspr {!extra_draw ? item->AddSprite(target_sprites, draw_order, hex, sub_layer, &field->Offset) : item->AddExtraSprite(target_sprites, draw_order, hex, sub_layer, &field->Offset)};
    mspr->SetItemOwner(item, extra_draw);

    AddSpriteToChain(field, mspr);

    // A flattened dynamic item lies on the ground among corpses and critters, so its picture is cut into ground-row bands
    if (draw_order == DrawOrderType::GroundItem) {
        AddGroundBands(target_sprites, item, item, mspr, field, hex, sub_layer, extra_draw);
    }

    if (is_roof) {
        mspr->SetEggAppearence(EggAppearenceType::Always);
    }
}

auto MapView::AddReceivedItem(ident_t id, hstring pid, mpos hex, mdir dir, const vector<vector<uint8_t>>& data, bool fade_in) -> ptr<ItemHexView>
{
    FO_VERIFY_AND_THROW(id, "Received client map item has an empty entity id", GetId(), pid, hex);
    FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(hex), "Received client map item targets a hex outside map bounds", GetId(), id, pid, hex, _mapSize);

    auto proto {_engine->GetProtoItem(pid)};
    FO_VERIFY_AND_THROW(proto, "Missing prototype instance");

    auto item {safe_alloc::make_refcounted<ItemHexView>(this, id, proto)};

    item->RestoreData(data);
    item->SetStatic(false);
    item->SetHex(hex);
    item->SetDir(dir);

    if (!item->GetShootThru()) {
        RebuildFog();
    }

    bool was_present {!!GetItem(id)};

    auto added {AddItemInternal(item)};

    if (fade_in && !was_present) {
        added->FadeUp();
    }

    return added;
}

auto MapView::AddMapperItem(hstring pid, mpos hex, nptr<const Properties> props, ident_t id) -> ptr<ItemHexView>
{
    FO_VERIFY_AND_THROW(_mapperMode, "Mapper item creation was requested outside mapper mode", GetId(), pid, hex);
    FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(hex), "Mapper item creation targets a hex outside map bounds", GetId(), pid, hex, _mapSize);

    auto proto {_engine->GetProtoItem(pid)};
    FO_VERIFY_AND_THROW(proto, "Missing prototype instance");

    if (props) {
        MapLoader::ValidateItemProperties(*props, *proto->GetProperties(), proto->GetName(), id);
    }

    auto item {safe_alloc::make_refcounted<ItemHexView>(this, id ? id : GenTempEntityId(), proto, props)};

    item->SetHex(hex);

    return AddItemInternal(item);
}

auto MapView::AddMapperTile(hstring pid, mpos hex, uint8_t layer, bool is_roof) -> ptr<ItemHexView>
{
    FO_VERIFY_AND_THROW(_mapperMode, "Mapper tile creation was requested outside mapper mode", GetId(), pid, hex, layer, is_roof);
    FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(hex), "Mapper tile creation targets a hex outside map bounds", GetId(), pid, hex, layer, is_roof, _mapSize);

    auto proto {_engine->GetProtoItem(pid)};
    FO_VERIFY_AND_THROW(proto, "Missing prototype instance");

    auto item {safe_alloc::make_refcounted<ItemHexView>(this, GenTempEntityId(), proto)};

    item->SetHex(hex);
    item->SetIsTile(true);
    item->SetIsRoofTile(is_roof);
    item->SetTileLayer(layer);

    MapLoader::ValidateItemProperties(*item->GetProperties(), *proto->GetProperties(), proto->GetName(), item->GetId());

    return AddItemInternal(item);
}

auto MapView::AddLocalItem(hstring pid, mpos hex) -> ptr<ItemHexView>
{
    FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(hex), "Local client map item creation targets a hex outside map bounds", GetId(), pid, hex, _mapSize);

    auto proto {_engine->GetProtoItem(pid)};
    FO_VERIFY_AND_THROW(proto, "Missing prototype instance");

    auto item {safe_alloc::make_refcounted<ItemHexView>(this, ident_t {}, proto)};

    item->SetStatic(false);
    item->SetHex(hex);

    return AddItemInternal(item);
}

auto MapView::AddItemInternal(ptr<ItemHexView> item) -> ptr<ItemHexView>
{
    FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(item->GetHex()), "Item hex is outside client map bounds while adding item", item->GetId(), item->GetHex(), _mapSize);
    FO_VERIFY_AND_THROW(item->GetOwnership() == ItemOwnership::MapHex, "Client map item has an unexpected ownership mode while being added to a map field", GetId(), item->GetId(), item->GetProtoId(), item->GetOwnership());

    if (item->GetId()) {
        if (auto prev_item {GetItem(item->GetId())}) {
            item->InheritAlphaFrom(prev_item);
            DestroyItem(prev_item);
        }
    }

    item->SetMapId(GetId());
    item->Init();

    _items.emplace_back(item.hold_ref());

    if (item->GetStatic()) {
        _staticItems.emplace_back(item);

        if (item->IsNeedProcess()) {
            _processingItems.emplace_back(item);
        }
    }
    else {
        _dynamicItems.emplace_back(item);
        _processingItems.emplace_back(item);
    }

    if (item->GetId()) {
        _itemsMap.emplace(item->GetId(), item);
    }

    AddItemToField(item);
    return item;
}

void MapView::RefreshItem(ptr<ItemHexView> item, bool deferred)
{
    FO_VERIFY_AND_THROW(item->GetMap() == this, "Item refresh requested for an item attached to a different client map", item->GetId(), item->GetMap()->GetId(), GetId());

    if (deferred) {
        _deferredRefreshItems.emplace(item.hold_ref());
    }
    else {
        RemoveItemFromField(item);
        AddItemToField(item);
    }
}

void MapView::DefferedRefreshItems()
{
    FO_TRACE_ZONE(Map);

    for (auto& item : to_vector(_deferredRefreshItems)) {
        if (!item->IsDestroyed()) {
            RefreshItem(item, false);
        }
    }

    _deferredRefreshItems.clear();
}

void MapView::MoveItem(ptr<ItemHexView> item, mpos hex)
{
    FO_VERIFY_AND_THROW(item->GetMap() == this, "Item move requested for an item attached to a different client map", item->GetId(), item->GetMap()->GetId(), GetId());
    FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(hex), "Item move target hex is outside client map bounds", item->GetId(), hex, _mapSize);

    RemoveItemFromField(item);
    item->SetHex(hex);
    AddItemToField(item);
}

void MapView::DestroyItem(ptr<ItemHexView> item)
{
    FO_VERIFY_AND_THROW(item->GetMap() == this, "Item destroy requested for an item attached to a different client map", item->GetId(), item->GetMap()->GetId(), GetId());

    auto item_ref_holder {item.hold_ref()};

    vec_remove_unique_value(_items, item_ref_holder);

    if (item->GetStatic()) {
        vec_remove_unique_value(_staticItems, item);
    }
    else {
        vec_remove_unique_value(_dynamicItems, item);
    }

    vec_safe_remove_unique_value(_processingItems, item);

    if (item->GetId()) {
        auto it {_itemsMap.find(item->GetId())};
        FO_VERIFY_AND_THROW(it != _itemsMap.end(), "Client map item lookup is missing during item destruction", GetId(), item->GetId(), _itemsMap.size());
        _itemsMap.erase(it);
    }

    RemoveItemFromField(item);
    CleanLightSourceOffsets(item->GetId());
    item->DestroySelf();
}

void MapView::DestroyItems(const_span<ptr<ItemHexView>> items)
{
    FO_TRACE_ZONE(Map);

    if (items.empty()) {
        return;
    }

    unordered_set<ptr<const ItemHexView>> to_destroy {};
    vector<ptr<ItemHexView>> unique_items {};
    to_destroy.reserve(items.size());
    unique_items.reserve(items.size());

    for (ptr<ItemHexView> item : items) {
        FO_VERIFY_AND_THROW(item->GetMap() == this, "Item destroy requested for an item attached to a different client map", item->GetId(), item->GetMap()->GetId(), GetId());

        if (to_destroy.emplace(item).second) {
            unique_items.emplace_back(item);
        }
    }

    vector<refcount_ptr<ItemHexView>> ref_holders {};
    ref_holders.reserve(unique_items.size());

    for (ptr<ItemHexView> item : unique_items) {
        ref_holders.emplace_back(item.hold_ref());
    }

    std::erase_if(_items, [&](const refcount_ptr<ItemHexView>& i) { return to_destroy.contains(i.get()); });
    std::erase_if(_staticItems, [&](const ptr<ItemHexView>& i) { return to_destroy.contains(i.get()); });
    std::erase_if(_dynamicItems, [&](const ptr<ItemHexView>& i) { return to_destroy.contains(i.get()); });
    std::erase_if(_processingItems, [&](const ptr<ItemHexView>& i) { return to_destroy.contains(i.get()); });

    for (ptr<ItemHexView> item : unique_items) {
        if (item->GetId()) {
            auto it {_itemsMap.find(item->GetId())};
            FO_VERIFY_AND_THROW(it != _itemsMap.end(), "Client map item lookup is missing during item destruction", GetId(), item->GetId(), _itemsMap.size());
            _itemsMap.erase(it);
        }

        RemoveItemFromField(item);
        CleanLightSourceOffsets(item->GetId());
        item->DestroySelf();
    }
}

auto MapView::GetItem(ident_t id) -> nptr<ItemHexView>
{
    if (auto it {_itemsMap.find(id)}; it != _itemsMap.end()) {
        return it->second;
    }

    return nullptr;
}

auto MapView::GetItemOnHex(mpos hex) -> nptr<ItemHexView>
{
    FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(hex), "Client map item lookup requested a hex outside map bounds", GetId(), hex, _mapSize);
    const auto& field {_hexField->GetCellForReading(hex)};

    if (field.Items.empty()) {
        return nullptr;
    }

    auto field2 {_hexField->GetCellForWriting(hex)};
    return field2->Items.front();
}

auto MapView::GetItemOnHex(mpos hex, hstring pid) -> nptr<ItemHexView>
{
    FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(hex), "Client map item lookup by proto requested a hex outside map bounds", GetId(), pid, hex, _mapSize);
    const auto& field {_hexField->GetCellForReading(hex)};

    if (field.Items.empty()) {
        return nullptr;
    }

    auto field2 {_hexField->GetCellForWriting(hex)};

    for (ptr<ItemHexView> item : field2->Items) {
        if (item->GetProtoId() == pid) {
            return item;
        }
    }

    return nullptr;
}

auto MapView::GetItemsOnHex(mpos hex) -> span<ptr<ItemHexView>>
{
    const auto& field {_hexField->GetCellForReading(hex)};

    if (field.Items.empty()) {
        return {};
    }

    auto field2 {_hexField->GetCellForWriting(hex)};
    return field2->Items;
}

auto MapView::GetItemsOnHex(mpos hex) const -> span<const ptr<ItemHexView>>
{
    const auto& field {_hexField->GetCellForReading(hex)};
    return field.Items;
}

auto MapView::GetHexContentSize(mpos hex) -> isize32
{
    optional<irect32> result {};

    if (const auto& field {_hexField->GetCellForReading(hex)}; field.IsView) {
        if (!field.Critters.empty()) {
            for (ptr<const CritterHexView> cr : field.Critters) {
                if (cr->IsMapSpriteVisible()) {
                    irect32 rect {cr->GetViewRect()};
                    result = result.has_value() ? result->expanded(rect) : rect;
                }
            }
        }

        if (!field.Items.empty()) {
            for (ptr<const ItemHexView> item : field.Items) {
                if (item->IsMapSpriteVisible()) {
                    auto spr {item->GetSprite()};

                    if (spr) {
                        int32_t x {field.Offset.x + GameSettings::MAP_HEX_WIDTH / 2 - spr->GetOffset().x};
                        int32_t y {field.Offset.y + GameSettings::MAP_HEX_HEIGHT / 2 - spr->GetOffset().y};
                        irect32 rect {irect32(ipos32(x, y), spr->GetSize())};
                        result = result.has_value() ? result->expanded(rect) : rect;
                    }
                }
            }
        }
    }

    return result.has_value() ? result.value().size() : isize32();
}

auto MapView::RunSpritePattern(string_view name, size_t count) -> nptr<SpritePattern>
{
    auto spr {_engine->ResMngr.LoadSprite(name, AtlasType::MapSprites)};

    if (!spr) {
        return nullptr;
    }

    spr->Prewarm();
    spr->PlayDefault();

    auto pattern {safe_alloc::make_refcounted<SpritePattern>()};

    pattern->Sprites.emplace_back(std::move(spr));

    for (size_t i {1}; i < count; i++) {
        auto next_spr {_engine->ResMngr.LoadSprite(name, AtlasType::MapSprites)};

        next_spr->Prewarm();
        next_spr->PlayDefault();

        pattern->Sprites.emplace_back(std::move(next_spr));
    }

    _spritePatterns.emplace_back(pattern);
    return pattern;
}

void MapView::RebuildMapNow()
{
    FO_TRACE_ZONE(Map);

    EnsureRoofNums();

    HideHexLines(0, _hVisible);
    FO_VERIFY_AND_THROW(!_mapSprites.HasActiveSprites(), "Map sprites must be cleared before reinitializing the view");
    FO_VERIFY_AND_THROW(!_indoorMaskSprites.HasActiveSprites(), "Indoor mask sprites must be cleared before reinitializing the view");
    FO_VERIFY_AND_THROW(_visibleLightSources.empty(), "Visible light sources must be empty before this operation");

    InitView();

    ShowHexLines(0, _hVisible);

    _rebuildMap = false;
    _engine->SprMngr.InvalidateEgg();
    _needRebuildLightPrimitives = true;
    _needReapplyLights = true;
    _engine->OnRenderMap_Rebuild.Fire(this);
}

void MapView::RebuildMapOffset(ipos32 axial_hex_offset)
{
    FO_TRACE_ZONE(Map);

    FO_VERIFY_AND_THROW(!_viewField.empty(), "Client map view-field is empty while rebuilding map offset", GetId(), _mapSize, _wVisible, _hVisible);
    FO_VERIFY_AND_THROW(std::abs(axial_hex_offset.y) % 2 == 0, "Client map axial vertical offset must stay aligned to two raw rows", GetId(), axial_hex_offset, _screenRawHex);

    int32_t ox {axial_hex_offset.x};
    int32_t oy {axial_hex_offset.y};
    ipos32 old_screen_raw_hex {_screenRawHex};

    // Hide opposite lines
    HideHexLines(-ox, -oy);

    // Shift view position
    mdir shift_ox_dir {ox > 0 ? hdir::East : hdir::West};
    mdir shift_oy_dir1 {oy > 0 ? hdir::SouthEast : hdir::NorthEast};
    mdir shift_oy_dir2 {oy > 0 ? hdir::SouthWest : hdir::NorthWest};

    if (ox != 0) {
        for (int32_t i {0}; i < std::abs(ox); i++) {
            GeometryHelper::MoveHexByDirUnsafe(_screenRawHex, shift_ox_dir);
        }
    }
    if (oy != 0) {
        for (int32_t i {0}; i < std::abs(oy) / 2; i++) {
            GeometryHelper::MoveHexByDirUnsafe(_screenRawHex, shift_oy_dir1);
            GeometryHelper::MoveHexByDirUnsafe(_screenRawHex, shift_oy_dir2);
        }
    }

    for (auto& vf : _viewField) {
        for (int32_t i {0}; i < std::abs(ox); i++) {
            GeometryHelper::MoveHexByDirUnsafe(vf.RawHex, shift_ox_dir);
        }
        for (int32_t i {0}; i < std::abs(oy) / 2; i++) {
            GeometryHelper::MoveHexByDirUnsafe(vf.RawHex, shift_oy_dir1);
            GeometryHelper::MoveHexByDirUnsafe(vf.RawHex, shift_oy_dir2);
        }

        if (_mapSize.is_valid_pos(vf.RawHex)) {
            mpos hex {_mapSize.from_raw_pos(vf.RawHex)};
            auto field {_hexField->GetCellForWriting(hex)};
            field->Offset = vf.Offset;
        }
    }

    // Show new lines
    ShowHexLines(ox, oy);

    // Critters text rect
    for (size_t i {0}; i < _critters.size(); i++) {
        _critters[i]->RefreshOffs();
    }

    // GetHexOffset(from, to) is GetHexPos(to) - GetHexPos(from), so a view-origin shift is a uniform pixel translation.
    // HideHex rebuilds when a light leaves the view
    if (!_needRebuildLightPrimitives) {
        ipos32 primitive_shift {GeometryHelper::GetHexOffset(_screenRawHex, old_screen_raw_hex)};

        if (primitive_shift.x != 0 || primitive_shift.y != 0) {
            fpos32 tex_shift {-numeric_cast<float32_t>(primitive_shift.x), -numeric_cast<float32_t>(primitive_shift.y)};

            for (auto& points : _lightPoints) {
                for (auto& point : points) {
                    point.PointPos += primitive_shift;
                    point.TexUV += tex_shift;
                }
            }
        }
    }

    _engine->OnRenderMap_Rebuild.Fire(this);
}

void MapView::ShowHexLines(int ox, int oy)
{
    FO_TRACE_ZONE(Map);

    // Show vertical line
    if (ox != 0) {
        int32_t from_x {ox > 0 ? std::max(_wVisible - ox, 0) : 0};
        int32_t to_x {ox > 0 ? _wVisible : std::min(-ox, _wVisible)};
        FO_VERIFY_AND_THROW(from_x < to_x, "Client map show-column range is empty after scroll offset calculation", GetId(), ox, _wVisible, from_x, to_x);

        for (int32_t x {from_x}; x < to_x; x++) {
            for (int32_t y {0}; y < _hVisible; y++) {
                ShowHex(_viewField[numeric_cast<size_t>(y * _wVisible + x)]);
            }
        }
    }

    // Show horizontal line
    if (oy != 0) {
        int32_t from_y {oy > 0 ? std::max(_hVisible - oy, 0) : 0};
        int32_t to_y {oy > 0 ? _hVisible : std::min(-oy, _hVisible)};
        FO_VERIFY_AND_THROW(from_y < to_y, "Client map show-row range is empty after scroll offset calculation", GetId(), oy, _hVisible, from_y, to_y);

        for (int32_t y {from_y}; y < to_y; y++) {
            for (int32_t x {0}; x < _wVisible; x++) {
                ShowHex(_viewField[numeric_cast<size_t>(y * _wVisible + x)]);
            }
        }
    }
}

void MapView::HideHexLines(int ox, int oy)
{
    FO_TRACE_ZONE(Map);

    // Hide vertical line
    if (ox != 0) {
        int32_t from_x {ox > 0 ? std::max(_wVisible - ox, 0) : 0};
        int32_t to_x {ox > 0 ? _wVisible : std::min(-ox, _wVisible)};
        FO_VERIFY_AND_THROW(from_x < to_x, "Client map hide-column range is empty after scroll offset calculation", GetId(), ox, _wVisible, from_x, to_x);

        for (int32_t x {from_x}; x < to_x; x++) {
            for (int32_t y {0}; y < _hVisible; y++) {
                HideHex(_viewField[numeric_cast<size_t>(y * _wVisible + x)]);
            }
        }
    }

    // Hide horizontal line
    if (oy != 0) {
        int32_t from_y {oy > 0 ? std::max(_hVisible - oy, 0) : 0};
        int32_t to_y {oy > 0 ? _hVisible : std::min(-oy, _hVisible)};
        FO_VERIFY_AND_THROW(from_y < to_y, "Client map hide-row range is empty after scroll offset calculation", GetId(), oy, _hVisible, from_y, to_y);

        for (int32_t y {from_y}; y < to_y; y++) {
            for (int32_t x {0}; x < _wVisible; x++) {
                HideHex(_viewField[numeric_cast<size_t>(y * _wVisible + x)]);
            }
        }
    }
}

void MapView::ShowHex(const ViewField& vf)
{
    if (!_mapSize.is_valid_pos(vf.RawHex)) {
        return;
    }

    mpos hex {_mapSize.from_raw_pos(vf.RawHex)};

    if (IsHexToDraw(hex)) {
        return;
    }

    auto field {_hexField->GetCellForWriting(hex)};
    field->IsView = true;
    field->Offset = vf.Offset;

    // Lighting
    if (!field->LightSources.empty()) {
        for (ptr<LightSource> ls : field->LightSources | std::views::keys) {
            auto it {_visibleLightSources.find(ls)};

            if (it == _visibleLightSources.end()) {
                _visibleLightSources.emplace(ls, 1);
                ls->NeedReapply = true;
            }
            else {
                it->second++;
            }
        }
    }

    // Items on hex
    if (!field->OriginItems.empty()) {
        for (ptr<ItemHexView> item : field->OriginItems) {
            DrawHexItem(item, field, hex, false);
        }
    }

    // Multihex items
    if (!field->MultihexItems.empty()) {
        for (auto&& [item, drawable] : field->MultihexItems) {
            if (drawable) {
                DrawHexItem(item, field, hex, true);
            }
        }
    }

    // Critters
    if (!field->OriginCritters.empty()) {
        for (ptr<CritterHexView> cr : field->OriginCritters) {
            DrawHexCritter(cr, field, hex);
        }
    }

    // Patterns
    if (!_spritePatterns.empty()) {
        for (auto it {_spritePatterns.begin()}; it != _spritePatterns.end();) {
            auto pattern {it->as_ptr()};

            if (pattern->Finished) {
                it = _spritePatterns.erase(it);
                continue;
            }

            ++it;

            if ((hex.x % pattern->EveryHex.x) != 0) {
                continue;
            }
            if ((hex.y % pattern->EveryHex.y) != 0) {
                continue;
            }

            if (pattern->InteractWithRoof && _hiddenRoofNum != 0 && _hiddenRoofNum == field->RoofNum) {
                continue;
            }

            if (pattern->CheckTileProperty) {
                if (!field->GroundTile) {
                    continue;
                }
                if (field->GroundTile->GetValueAsInt(static_cast<int32_t>(pattern->TileProperty)) != pattern->ExpectedTilePropertyValue) {
                    continue;
                }
            }
            else {
                continue;
            }

            auto spr {pattern->Sprites.at((numeric_cast<size_t>(hex.y) * (pattern->Sprites.size() / 5) + numeric_cast<size_t>(hex.x)) % pattern->Sprites.size()).as_nptr()};
            bool on_roof {pattern->InteractWithRoof && field->RoofNum != 0};
            ptr<MapSprite> mspr {_mapSprites.AddSprite(on_roof ? DrawOrderType::RoofParticles : DrawOrderType::Particles, hex, //
                {GameSettings::MAP_HEX_WIDTH / 2, GameSettings::MAP_HEX_HEIGHT / 2}, &field->Offset, //
                spr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0)};

            if (on_roof) {
                mspr->SetElevation(numeric_cast<int16_t>(_engine->Settings->Geometry.MapRoofElevation));
            }

            AddSpriteToChain(field, mspr);
        }
    }
}

void MapView::HideHex(const ViewField& vf)
{
    if (!_mapSize.is_valid_pos(vf.RawHex)) {
        return;
    }

    mpos hex {_mapSize.from_raw_pos(vf.RawHex)};

    if (!IsHexToDraw(hex)) {
        return;
    }

    auto field {_hexField->GetCellForWriting(hex)};
    field->IsView = false;

    InvalidateSpriteChain(field);

    // Lighting
    if (!field->LightSources.empty()) {
        for (ptr<LightSource> ls : field->LightSources | std::views::keys) {
            auto it {_visibleLightSources.find(ls)};

            FO_VERIFY_AND_THROW(it != _visibleLightSources.end(), "Lookup failed in visible light sources");
            FO_VERIFY_AND_THROW(it->second > 0, "Visible light source reference count must be positive");

            if (it->second > 1) {
                it->second--;
            }
            else {
                // Last visible hex of this light; leftover triangles would still draw
                _visibleLightSources.erase(it);
                _needRebuildLightPrimitives = true;
            }
        }
    }
}

void MapView::ProcessLighting()
{
    FO_TRACE_ZONE(Map);

    if (_engine->Settings->View.DisableLighting) {
        return;
    }

    if (_needReapplyLights) {
        _needReapplyLights = false;

        for (auto&& [ls, count] : copy(_visibleLightSources)) {
            ApplyLightFan(ls);
        }
    }

    _reapplyLightSourcesScratch.clear();
    _removeLightSourcesScratch.clear();

    for (ptr<LightSource> ls : _visibleLightSources | std::views::keys) {
        int32_t prev_intensity {ls->CurIntensity};

        if (ls->CurIntensity != ls->TargetIntensity) {
            float32_t elapsed_time {(_engine->GameTime.GetFrameTime() - ls->Time).div<float32_t>(LIGHT_TRANSITION_DURATION)};
            ls->CurIntensity = lerp(ls->StartIntensity, ls->TargetIntensity, std::clamp(elapsed_time, 0.0f, 1.0f));
        }

        if (ls->Finishing && ls->CurIntensity == 0) {
            _removeLightSourcesScratch.emplace_back(ls);
        }
        else if (ls->CurIntensity != prev_intensity || ls->NeedReapply) {
            _reapplyLightSourcesScratch.emplace_back(ls);
        }
    }

    for (ptr<LightSource> ls : _reapplyLightSourcesScratch) {
        ApplyLightFan(ls);
    }

    for (ptr<LightSource> ls : _removeLightSourcesScratch) {
        FO_VERIFY_AND_THROW(_lightSources.count(ls->Id) != 0, "Client map light source removal is missing the source in the active light map", GetId(), ls->Id, _lightSources.size(), _removeLightSourcesScratch.size());

        CleanLightFan(ls);
        _lightSources.erase(ls->Id);
    }

    _reapplyLightSourcesScratch.clear();
    _removeLightSourcesScratch.clear();

    if (_needRebuildLightPrimitives) {
        _needRebuildLightPrimitives = false;

        for (auto& points : _lightPoints) {
            points.clear();
        }

        size_t cur_points {0};

        for (ptr<const LightSource> ls : _visibleLightSources | std::views::keys) {
            FO_VERIFY_AND_THROW(ls->Applied, "Light source is not applied to the map view");

            // Split large entries to fit into 16-bit index
            if constexpr (sizeof(vindex_t) == 2) {
                while (_lightPoints[cur_points].size() > 0x7FFF) {
                    cur_points++;

                    if (cur_points >= _lightPoints.size()) {
                        _lightPoints.emplace_back();
                        break;
                    }
                }
            }

            LightFanToPrimitves(ls, _lightPoints[cur_points]);
        }
    }
}

void MapView::UpdateCritterLightSource(ptr<const CritterHexView> cr)
{
    FO_VERIFY_AND_THROW(cr->GetMap() == this, "Critter light update requested for a critter attached to a different client map", cr->GetId(), cr->GetMap()->GetId(), GetId());

    if (_engine->Settings->View.DisableLighting) {
        return;
    }

    if (cr->GetLightSource()) {
        UpdateLightSource(cr->GetId(), cr->GetHex(), cr->GetLightColor(), cr->GetLightDistance(), static_cast<LightFlag>(cr->GetLightFlags()), cr->GetLightIntensity(), cr->GetSpriteOffsetPtr());
    }
    else {
        FinishLightSource(cr->GetId());
    }
}

void MapView::UpdateItemLightSource(ptr<const ItemHexView> item)
{
    FO_VERIFY_AND_THROW(item->GetMap() == this, "Item light update requested for an item attached to a different client map", item->GetId(), item->GetMap()->GetId(), GetId());

    if (_engine->Settings->View.DisableLighting) {
        return;
    }

    if (item->GetLightSource()) {
        UpdateLightSource(item->GetId(), item->GetHex(), item->GetLightColor(), item->GetLightDistance(), static_cast<LightFlag>(item->GetLightFlags()), item->GetLightIntensity(), item->GetSpriteOffsetPtr());
    }
    else {
        FinishLightSource(item->GetId());
    }
}

void MapView::UpdateHexLightSources(mpos hex)
{
    if (_engine->Settings->View.DisableLighting) {
        return;
    }

    const auto& field {_hexField->GetCellForReading(hex)};

    for (auto&& ls_pair : copy(field.LightSources)) {
        ApplyLightFan(ls_pair.first);
    }
}

void MapView::UpdateLightSource(ident_t id, mpos hex, ucolor color, int32_t distance, LightFlag flags, int32_t intensity, nptr<const ipos32> offset)
{
    auto apply_updated_light_source {[this](ptr<LightSource> ls) {
        ls->TargetIntensity = std::clamp(std::abs(ls->Intensity), 0, LIGHT_INTENSITY_MAX);

        if (_mapLoading) {
            ls->CurIntensity = ls->TargetIntensity;
        }
        else {
            if (ls->CurIntensity != ls->TargetIntensity) {
                ls->StartIntensity = ls->CurIntensity;
                ls->Time = _engine->GameTime.GetFrameTime();
            }
        }

        ApplyLightFan(ls);
    }};

    auto it {_lightSources.find(id)};

    if (it == _lightSources.end()) {
        ptr<LightSource> ls {_lightSources.emplace(id, safe_alloc::make_unique<LightSource>(id, hex, color, distance, flags, intensity, offset)).first->second};

        apply_updated_light_source(ls);
    }
    else {
        auto ls {it->second.as_ptr()};

        // Ignore redundant updates
        if (!ls->Finishing && ls->Hex == hex && ls->Color == color && ls->Distance == distance && ls->Flags == flags && ls->Intensity == intensity && ls->Offset == offset) {
            return;
        }

        CleanLightFan(ls);

        ls->Finishing = false;
        ls->Hex = hex;
        ls->Color = color;
        ls->Distance = distance;
        ls->Flags = flags;
        ls->Intensity = intensity;
        ls->Offset = offset;

        apply_updated_light_source(ls);
    }
}

void MapView::FinishLightSource(ident_t id)
{
    auto it {_lightSources.find(id)};

    if (it != _lightSources.end()) {
        auto& ls {it->second};

        if (!ls->Finishing) {
            ls->Finishing = true;
            ls->StartIntensity = ls->CurIntensity;
            ls->TargetIntensity = 0;
            ls->Time = _engine->GameTime.GetFrameTime();
        }
    }
}

void MapView::CleanLightSourceOffsets(ident_t id)
{
    auto it {_lightSources.find(id)};

    if (it != _lightSources.end()) {
        auto& ls {it->second};

        if (ls->Offset) {
            // Built primitives hold PointOffset into the view being destroyed, so the pointers are nulled in
            // place; no rebuild is needed because the offset participates only through PointOffset
            for (auto& points : _lightPoints) {
                for (auto& point : points) {
                    if (point.PointOffset == ls->Offset) {
                        point.PointOffset = nullptr;
                    }
                }
            }

            ls->Offset = nullptr;
        }
    }
}

void MapView::ApplyLightFan(ptr<LightSource> ls)
{
    FO_TRACE_ZONE(Map);

    if (ls->Applied) {
        CleanLightFan(ls);
    }

    FO_VERIFY_AND_THROW(!ls->Applied, "Light source is already applied to the map view");

    ls->Applied = true;
    ls->NeedReapply = false;

    mpos center_hex {ls->Hex};
    int32_t distance {std::max(1, ls->Distance)};
    auto prev_fan_hexes {std::move(ls->FanHexes)};

    ls->MarkedHexes.clear();
    ls->MarkedHexes.reserve(numeric_cast<size_t>(GeometryHelper::HexesInRadius(distance)));
    ls->FanHexes.clear();
    ls->FanHexes.reserve(numeric_cast<size_t>(distance) * GameSettings::MAP_DIR_COUNT);

    if (is_enum_set(ls->Flags, LightFlag::Global)) {
        _globalLights++;
    }

    if (is_enum_set(ls->Flags, LightFlag::Global)) {
        ls->Capacity = GetGlobalDayLightCapacity();
    }
    else if (ls->Intensity >= 0) {
        ls->Capacity = GetMapDayLightCapacity();
    }
    else {
        ls->Capacity = LIGHT_CAPACITY_MAX;
    }

    if (is_enum_set(ls->Flags, LightFlag::Inverse)) {
        ls->Capacity = LIGHT_CAPACITY_MAX - ls->Capacity;
    }

    int32_t raw_intensity {std::clamp(ls->CurIntensity, 0, LIGHT_INTENSITY_MAX) * LIGHT_RAW_INTENSITY_MAX / LIGHT_INTENSITY_MAX};
    int32_t clamped_capacity {std::clamp(ls->Capacity, 0, LIGHT_CAPACITY_MAX)};
    int64_t scaled_center_alpha {numeric_cast<int64_t>(raw_intensity) * LIGHT_COLOR_CHANNEL_MAX * clamped_capacity};
    uint8_t center_alpha {numeric_cast<uint8_t>(scaled_center_alpha / LIGHT_RAW_INTENSITY_MAX / LIGHT_CAPACITY_MAX)};

    ls->CenterColor = ucolor {ls->Color, center_alpha};

    MarkLight(ls, center_hex, raw_intensity);

    ipos32 raw_traced_hex {center_hex.x, center_hex.y};
    bool seek_start {true};
    optional<mpos> last_traced_hex {};

    // One spoke per hex direction, with LightFlag::StopDir0..StopDir7 carrying the blocked bits inside
    // ls->Flags, so (StopDir0 << i) gates spoke i
    for (int32_t i {0}, ii {GameSettings::MAP_DIR_COUNT}; i < ii; i++) {
        mdir dir {hdir((i + 2) % GameSettings::MAP_DIR_COUNT)};

        for (int32_t j {0}; j < distance; j++) {
            if (seek_start) {
                for (int32_t l {0}; l < distance; l++) {
#if FO_GEOMETRY == 1
                    GeometryHelper::MoveHexByDirUnsafe(raw_traced_hex, hdir::NorthEast);
#elif FO_GEOMETRY == 2
                    GeometryHelper::MoveHexByDirUnsafe(raw_traced_hex, hdir::North);
#endif
                }

                seek_start = false;
                j = -1;
            }
            else {
                GeometryHelper::MoveHexByDirUnsafe(raw_traced_hex, dir);
            }

            mpos traced_hex {_mapSize.clamp_pos(raw_traced_hex)};

            bool dir_disabled {is_enum_set(ls->Flags, static_cast<LightFlag>(static_cast<uint16_t>(LightFlag::StopDir0) << i))};
            if (dir_disabled) {
                traced_hex = center_hex;
            }
            else {
                TraceLightLine(ls, center_hex, traced_hex, distance, raw_intensity);
            }

            if (!last_traced_hex.has_value() || traced_hex != last_traced_hex.value()) {
                uint8_t traced_alpha {};
                bool use_offsets {false};

                if (ipos32 {traced_hex.x, traced_hex.y} != raw_traced_hex) {
                    traced_alpha = numeric_cast<uint8_t>(lerp(numeric_cast<int32_t>(center_alpha), 0, numeric_cast<float32_t>(GeometryHelper::GetDistance(center_hex, traced_hex)) / numeric_cast<float32_t>(distance)));

                    if (traced_hex == center_hex) {
                        use_offsets = true;
                    }
                }
                else {
                    traced_alpha = 0;
                    use_offsets = true;
                }

                ls->FanHexes.emplace_back(traced_hex, traced_alpha, use_offsets);
                last_traced_hex = traced_hex;
            }
        }
    }

    if (!ls->FanHexes.empty()) {
        _needRebuildLightPrimitives = true;
    }
}

void MapView::CleanLightFan(ptr<LightSource> ls)
{
    FO_TRACE_ZONE(Map);

    FO_VERIFY_AND_THROW(ls->Applied, "Light source is not applied to the map view");

    ls->Applied = false;

    if (is_enum_set(ls->Flags, LightFlag::Global)) {
        FO_VERIFY_AND_THROW(_globalLights > 0, "Global light counter underflowed while cleaning a light fan");
        _globalLights--;
    }

    for (const auto& hex : ls->MarkedHexes) {
        auto field {_hexField->GetCellForWriting(hex)};

        field->LightSources.erase(ls);
        CalculateHexLight(field);

        if constexpr (FO_DEBUG) {
            if (field->IsView) {
                FO_VERIFY_AND_THROW(_visibleLightSources[ls] > 0, "Visible light source reference count underflowed while cleaning a light fan");
                _visibleLightSources[ls]--;
            }
        }
    }

    if (!ls->FanHexes.empty()) {
        _needRebuildLightPrimitives = true;
    }

    if constexpr (FO_DEBUG) {
        FO_VERIFY_AND_THROW(_visibleLightSources.count(ls) == 0 || _visibleLightSources[ls] == 0, "Visible light source counter is already active before add");
    }

    _visibleLightSources.erase(ls);
}

void MapView::TraceLightLine(ptr<LightSource> ls, mpos from_hex, mpos& to_hex, int32_t distance, int32_t raw_intensity)
{
    const auto [base_sx, base_sy] {GeometryHelper::GetStepsCoords({from_hex.x, from_hex.y}, {to_hex.x, to_hex.y})};
    float64_t sx1_f {numeric_cast<float64_t>(base_sx)};
    float64_t sy1_f {numeric_cast<float64_t>(base_sy)};

    // The ray position is taken from the step count relative to the source hex, so it neither accumulates rounding
    // nor depends on where the light stands on the map
    int64_t step {0};
    int32_t curx1_i {numeric_cast<int32_t>(from_hex.x)};
    int32_t cury1_i {numeric_cast<int32_t>(from_hex.y)};

    int32_t cur_raw_intensity {raw_intensity};
    int32_t raw_intensity_sub {raw_intensity / distance};

    auto resolve_hex {[this](int32_t hx, int32_t hy) -> mpos { return _mapSize.from_raw_pos(hx, hy); }};

    while (true) {
        cur_raw_intensity -= raw_intensity_sub;
        step++;

        float64_t rel_x {sx1_f * numeric_cast<float64_t>(step)};
        float64_t rel_y {sy1_f * numeric_cast<float64_t>(step)};
        int32_t old_curx1_i {curx1_i};
        int32_t old_cury1_i {cury1_i};

        // Halves round up, as for the absolute position before
        int32_t round_x {iround<int32_t>(rel_x)};

        if (rel_x - numeric_cast<float64_t>(round_x) >= 0.5) {
            round_x++;
        }

        int32_t round_y {iround<int32_t>(rel_y)};

        if (rel_y - numeric_cast<float64_t>(round_y) >= 0.5) {
            round_y++;
        }

        curx1_i = checked_add(numeric_cast<int32_t>(from_hex.x), round_x);
        cury1_i = checked_add(numeric_cast<int32_t>(from_hex.y), round_y);

        // Left&Right trace
        int32_t ox {0};
        int32_t oy {0};

        if ((old_curx1_i % 2) != 0) {
            if (old_curx1_i + 1 == curx1_i && old_cury1_i + 1 == cury1_i) {
                ox = 1;
                oy = 1;
            }

            if (old_curx1_i - 1 == curx1_i && old_cury1_i + 1 == cury1_i) {
                ox = -1;
                oy = 1;
            }
        }
        else {
            if (old_curx1_i - 1 == curx1_i && old_cury1_i - 1 == cury1_i) {
                ox = -1;
                oy = -1;
            }

            if (old_curx1_i + 1 == curx1_i && old_cury1_i - 1 == cury1_i) {
                ox = 1;
                oy = -1;
            }
        }

        int32_t map_width {numeric_cast<int32_t>(_mapSize.width)};
        int32_t map_height {numeric_cast<int32_t>(_mapSize.height)};

        if (ox != 0) {
            // Left side
            ox = old_curx1_i + ox;

            if (ox < 0 || ox >= map_width || _hexField->GetCellForReading(resolve_hex(ox, old_cury1_i)).LightBlocked) {
                to_hex = resolve_hex(ox < 0 || ox >= map_width ? old_curx1_i : ox, old_cury1_i);
                MarkLightEnd(ls, resolve_hex(old_curx1_i, old_cury1_i), to_hex, cur_raw_intensity);
                break;
            }

            MarkLightStep(ls, resolve_hex(old_curx1_i, old_cury1_i), resolve_hex(ox, old_cury1_i), cur_raw_intensity);

            // Right side
            oy = old_cury1_i + oy;

            if (oy < 0 || oy >= map_height || _hexField->GetCellForReading(resolve_hex(old_curx1_i, oy)).LightBlocked) {
                to_hex = resolve_hex(old_curx1_i, oy < 0 || oy >= map_height ? old_cury1_i : oy);
                MarkLightEnd(ls, resolve_hex(old_curx1_i, old_cury1_i), to_hex, cur_raw_intensity);
                break;
            }

            MarkLightStep(ls, resolve_hex(old_curx1_i, old_cury1_i), resolve_hex(old_curx1_i, oy), cur_raw_intensity);
        }

        // Main trace
        if (curx1_i < 0 || curx1_i >= map_width || cury1_i < 0 || cury1_i >= map_height || _hexField->GetCellForReading(resolve_hex(curx1_i, cury1_i)).LightBlocked) {
            to_hex = resolve_hex(curx1_i < 0 || curx1_i >= map_width ? old_curx1_i : curx1_i, cury1_i < 0 || cury1_i >= map_height ? old_cury1_i : cury1_i);
            MarkLightEnd(ls, resolve_hex(old_curx1_i, old_cury1_i), to_hex, cur_raw_intensity);
            break;
        }

        MarkLightEnd(ls, resolve_hex(old_curx1_i, old_cury1_i), resolve_hex(curx1_i, cury1_i), cur_raw_intensity);

        if (curx1_i == numeric_cast<int32_t>(to_hex.x) && cury1_i == numeric_cast<int32_t>(to_hex.y)) {
            break;
        }
    }
}

void MapView::MarkLightStep(ptr<LightSource> ls, mpos from_hex, mpos to_hex, int32_t raw_intensity)
{
    const auto& field {_hexField->GetCellForReading(to_hex)};

    if (field.HasTransparentWall) {
        bool north_south {field.Corner == CornerType::NorthSouth || field.Corner == CornerType::North || field.Corner == CornerType::West};
        hdir dir {GeometryHelper::GetHexDir(from_hex, to_hex)};

        if (dir == hdir::NorthEast || (north_south && dir == hdir::East) || (!north_south && (dir == hdir::West || dir == hdir::NorthWest))) {
            MarkLight(ls, to_hex, raw_intensity);
        }
    }
    else {
        MarkLight(ls, to_hex, raw_intensity);
    }
}

void MapView::MarkLightEnd(ptr<LightSource> ls, mpos from_hex, mpos to_hex, int32_t raw_intensity)
{
    bool is_wall {false};
    bool north_south {false};
    const auto& field {_hexField->GetCellForReading(to_hex)};

    if (field.HasWall) {
        is_wall = true;

        if (field.Corner == CornerType::NorthSouth || field.Corner == CornerType::North || field.Corner == CornerType::West) {
            north_south = true;
        }
    }

    hdir dir {GeometryHelper::GetHexDir(from_hex, to_hex)};

    if (dir == hdir::NorthEast || (north_south && dir == hdir::East) || (!north_south && (dir == hdir::West || dir == hdir::NorthWest))) {
        MarkLight(ls, to_hex, raw_intensity);

        if (is_wall) {
            if (north_south) {
                if (to_hex.y > 0) {
                    MarkLightEndNeighbor(ls, _mapSize.from_raw_pos(to_hex.x, to_hex.y - 1), true, raw_intensity);
                }
                if (to_hex.y < _mapSize.height - 1) {
                    MarkLightEndNeighbor(ls, _mapSize.from_raw_pos(to_hex.x, to_hex.y + 1), true, raw_intensity);
                }
            }
            else {
                if (to_hex.x > 0) {
                    MarkLightEndNeighbor(ls, _mapSize.from_raw_pos(to_hex.x - 1, to_hex.y), false, raw_intensity);

                    if (to_hex.y > 0) {
                        MarkLightEndNeighbor(ls, _mapSize.from_raw_pos(to_hex.x - 1, to_hex.y - 1), false, raw_intensity);
                    }
                    if (to_hex.y < _mapSize.height - 1) {
                        MarkLightEndNeighbor(ls, _mapSize.from_raw_pos(to_hex.x - 1, to_hex.y + 1), false, raw_intensity);
                    }
                }
                if (to_hex.x < _mapSize.width - 1) {
                    MarkLightEndNeighbor(ls, _mapSize.from_raw_pos(to_hex.x + 1, to_hex.y), false, raw_intensity);

                    if (to_hex.y > 0) {
                        MarkLightEndNeighbor(ls, _mapSize.from_raw_pos(to_hex.x + 1, to_hex.y - 1), false, raw_intensity);
                    }
                    if (to_hex.y < _mapSize.height - 1) {
                        MarkLightEndNeighbor(ls, _mapSize.from_raw_pos(to_hex.x + 1, to_hex.y + 1), false, raw_intensity);
                    }
                }
            }
        }
    }
}

void MapView::MarkLightEndNeighbor(ptr<LightSource> ls, mpos hex, bool north_south, int32_t raw_intensity)
{
    const auto& field {_hexField->GetCellForReading(hex)};

    if (field.HasWall) {
        auto corner {field.Corner};

        if ((north_south && (corner == CornerType::NorthSouth || corner == CornerType::North || corner == CornerType::West)) || (!north_south && (corner == CornerType::EastWest || corner == CornerType::East)) || corner == CornerType::South) {
            MarkLight(ls, hex, raw_intensity / 2);
        }
    }
}

void MapView::MarkLight(ptr<LightSource> ls, mpos hex, int32_t raw_intensity)
{
    int32_t clamped_raw_intensity {std::clamp(raw_intensity, 0, LIGHT_RAW_INTENSITY_MAX)};
    int32_t clamped_capacity {std::clamp(ls->Capacity, 0, LIGHT_CAPACITY_MAX)};
    int64_t scaled_light_value {numeric_cast<int64_t>(clamped_raw_intensity) * LIGHT_HEX_COLOR_MAX * clamped_capacity};
    int32_t light_value {numeric_cast<int32_t>(scaled_light_value / LIGHT_RAW_INTENSITY_MAX / LIGHT_CAPACITY_MAX)};
    int32_t scaled_light_value_r {light_value * numeric_cast<int32_t>(ls->CenterColor.comp.r) / LIGHT_COLOR_CHANNEL_MAX};
    int32_t scaled_light_value_g {light_value * numeric_cast<int32_t>(ls->CenterColor.comp.g) / LIGHT_COLOR_CHANNEL_MAX};
    int32_t scaled_light_value_b {light_value * numeric_cast<int32_t>(ls->CenterColor.comp.b) / LIGHT_COLOR_CHANNEL_MAX};
    uint8_t light_value_r {numeric_cast<uint8_t>(std::clamp(scaled_light_value_r, 0, LIGHT_COLOR_CHANNEL_MAX))};
    uint8_t light_value_g {numeric_cast<uint8_t>(std::clamp(scaled_light_value_g, 0, LIGHT_COLOR_CHANNEL_MAX))};
    uint8_t light_value_b {numeric_cast<uint8_t>(std::clamp(scaled_light_value_b, 0, LIGHT_COLOR_CHANNEL_MAX))};
    ucolor light_color {ucolor {light_value_r, light_value_g, light_value_b, 0}};

    auto field {_hexField->GetCellForWriting(hex)};
    auto it {field->LightSources.find(ls)};

    if (it == field->LightSources.end()) {
        field->LightSources.emplace(ls, light_color);
        ls->MarkedHexes.emplace_back(hex);
        CalculateHexLight(field);

        if (field->IsView) {
            _visibleLightSources[ls]++;
        }
    }
    else {
        auto& cur_color {it->second};

        if (light_color.comp.r > cur_color.comp.r || light_color.comp.g > cur_color.comp.g || light_color.comp.b > cur_color.comp.b) {
            cur_color = light_color;
            CalculateHexLight(field);
        }
    }
}

void MapView::CalculateHexLight(ptr<Field> field)
{
    ucolor& hex_light {field->Light};

    hex_light = {};

    for (const auto& value : field->LightSources | std::views::values) {
        hex_light.comp.r = std::max(hex_light.comp.r, value.comp.r);
        hex_light.comp.g = std::max(hex_light.comp.g, value.comp.g);
        hex_light.comp.b = std::max(hex_light.comp.b, value.comp.b);
    }
}

void MapView::SetupSpriteLight(ptr<MapSprite> mspr, CornerType corner)
{
    mpos hex {mspr->GetHex()};

    if (hex.x < 1 || hex.x >= _mapSize.width - 1 || hex.y < 1 || hex.y >= _mapSize.height - 1) {
        mspr->SetLight(nullptr, nullptr, nullptr);
        return;
    }

    // Fields are written here so that the sprite keeps the addresses a later light change updates
    auto light_at {[this, hex](int32_t ox, int32_t oy) -> ptr<const ucolor> {
        mpos light_hex {numeric_cast<mcoord_t>(hex.x + ox), numeric_cast<mcoord_t>(hex.y + oy)};
        return &_hexField->GetCellForWriting(light_hex)->Light;
    }};

    switch (corner) {
    case CornerType::EastWest:
    case CornerType::East:
        mspr->SetLight(light_at(0, 0), light_at(-1, 0), light_at(1, 0));
        break;
    case CornerType::NorthSouth:
    case CornerType::West:
        mspr->SetLight(light_at(0, 0), light_at(0, 1), light_at(0, -1));
        break;
    case CornerType::South:
        mspr->SetLight(light_at(0, 0), light_at(-1, 0), light_at(0, -1));
        break;
    case CornerType::North:
        mspr->SetLight(light_at(0, 0), light_at(0, 1), light_at(1, 0));
        break;
    }
}

void MapView::LightFanToPrimitves(ptr<const LightSource> ls, vector<PrimitivePoint>& points) const
{
    FO_TRACE_ZONE(Map);

    if (ls->FanHexes.size() <= 1) {
        return;
    }

    ipos32 center_pos {GetHexMapPos(ls->Hex)};
    center_pos.x += GameSettings::MAP_HEX_WIDTH / 2;
    center_pos.y += GameSettings::MAP_HEX_HEIGHT / 2;

    // Per-light ovalization metadata
    const auto [screen_anchor_ox, screen_anchor_oy] {GeometryHelper::GetHexOffset(ipos32 {0, 0}, _screenRawHex)};
    fpos32 screen_anchor_tex {numeric_cast<float32_t>(screen_anchor_ox), numeric_cast<float32_t>(screen_anchor_oy)};
    int32_t natural_radius {std::max(1, ls->Distance)};
    float32_t fan_radius {numeric_cast<float32_t>(natural_radius)};
    float32_t center_alpha_norm {numeric_cast<float32_t>(ls->CenterColor.comp.a) / 255.0f};
    fpos32 light_egg_data {fan_radius, center_alpha_norm};
    float32_t semi_x_px {fan_radius * numeric_cast<float32_t>(GameSettings::MAP_HEX_WIDTH)};
    float32_t semi_y_px {fan_radius * numeric_cast<float32_t>(GameSettings::MAP_HEX_LINE_HEIGHT)};

    auto rim_dell {[semi_x_px, semi_y_px](float32_t ox, float32_t oy) noexcept -> float32_t {
        float32_t nx {ox / semi_x_px};
        float32_t ny {oy / semi_y_px};
        return std::sqrt(nx * nx + ny * ny);
    }};

    auto center_point {PrimitivePoint {.PointPos = center_pos, .PointColor = ls->CenterColor, .PointOffset = ls->Offset, .TexUV = screen_anchor_tex, .EggData = light_egg_data, .PointPosZ = 0.0f}};

    auto points_start_size {points.size()};
    points.reserve(points.size() + ls->FanHexes.size() * 3);

    for (size_t i {0}; i < ls->FanHexes.size(); i++) {
        const auto& fan_hex {ls->FanHexes[i]};
        mpos hex {std::get<0>(fan_hex)};
        uint8_t alpha {std::get<1>(fan_hex)};
        bool use_offsets {std::get<2>(fan_hex)};

        const auto [ox_int, oy_int] {GeometryHelper::GetHexOffset(ls->Hex, hex)};
        float32_t ox {numeric_cast<float32_t>(ox_int)};
        float32_t oy {numeric_cast<float32_t>(oy_int)};
        ipos32 pos {center_pos.x + iround<int32_t>(ox), center_pos.y + iround<int32_t>(oy)};
        ucolor color {ucolor(ls->CenterColor, alpha)};
        nptr<const ipos32> offset {use_offsets ? ls->Offset : nullptr};
        auto edge_point {PrimitivePoint {.PointPos = pos, .PointColor = color, .PointOffset = offset, .TexUV = screen_anchor_tex, .EggData = light_egg_data, .PointPosZ = rim_dell(ox, oy)}};

        points.emplace_back(edge_point);

        if (i > 0) {
            points.emplace_back(center_point);
            points.emplace_back(edge_point);

            if (i == ls->FanHexes.size() - 1) {
                points.emplace_back(points[points_start_size]);
                points.emplace_back(center_point);
            }
        }
    }

    FO_VERIFY_AND_THROW(points.size() % 3 == 0, "Client map border polygon points must be grouped into render triangles", GetId(), points.size(), 3);
}

auto MapView::GetHiddenRoofNum() -> int32_t
{
    EnsureRoofNums();
    return _hiddenRoofNum;
}

void MapView::SetHiddenRoof(mpos hex)
{
    _hiddenRoofHex = hex;
    EnsureRoofNums();

    // The lattice may be authored on any parity, so instead of the even-snapped hex this scans the
    // MapTileStep block below-and-left, which contains the covering hex whichever parity was used
    int32_t step {_engine->Settings->Geometry.MapTileStep};
    int32_t roof_num {0};

    for (int32_t dy {0}; dy > -step && roof_num == 0; dy--) {
        for (int32_t dx {0}; dx > -step && roof_num == 0; dx--) {
            ipos32 raw_hex {hex.x + dx, hex.y + dy};

            if (_mapSize.is_valid_pos(raw_hex)) {
                roof_num = _hexField->GetCellForReading(_mapSize.from_raw_pos(raw_hex)).RoofNum;
            }
        }
    }

    if (_hiddenRoofNum != roof_num) {
        _hiddenRoofNum = roof_num;
        RebuildMap();
    }
}

auto MapView::MeasureMapBorders(ptr<const Sprite> spr, ipos32 offset) -> bool
{
    int32_t left {std::max(spr->GetSize().width / 2 + spr->GetOffset().x + offset.x + _maxScroll.width - _wLeft * GameSettings::MAP_HEX_WIDTH, 0)};
    int32_t right {std::max(spr->GetSize().width / 2 - spr->GetOffset().x - offset.x + _maxScroll.width - _wRight * GameSettings::MAP_HEX_WIDTH, 0)};
    int32_t top {std::max(0 + spr->GetOffset().y + offset.y + _maxScroll.height - _hTop * GameSettings::MAP_HEX_LINE_HEIGHT, 0)};
    int32_t bottom {std::max(spr->GetSize().height - spr->GetOffset().y - offset.y + _maxScroll.height - _hBottom * GameSettings::MAP_HEX_LINE_HEIGHT, 0)};

    if (left != 0 || right != 0 || top != 0 || bottom != 0) {
        _wLeft += left / GameSettings::MAP_HEX_WIDTH + (left % GameSettings::MAP_HEX_WIDTH != 0 ? 1 : 0);
        _wRight += right / GameSettings::MAP_HEX_WIDTH + (right % GameSettings::MAP_HEX_WIDTH != 0 ? 1 : 0);
        _hTop += top / GameSettings::MAP_HEX_LINE_HEIGHT + (top % GameSettings::MAP_HEX_LINE_HEIGHT != 0 ? 1 : 0);
        _hTop += _hTop % 2;
        _hBottom += bottom / GameSettings::MAP_HEX_LINE_HEIGHT + (bottom % GameSettings::MAP_HEX_LINE_HEIGHT != 0 ? 1 : 0);

        if (!_mapLoading) {
            RebuildMap();
        }

        return true;
    }

    return false;
}

auto MapView::MeasureMapBorders(ptr<const ItemHexView> item) -> bool
{
    FO_VERIFY_AND_THROW(item->GetMap() == this, "Map border measurement requested for an item attached to a different client map", item->GetId(), item->GetMap()->GetId(), GetId());

    auto item_spr {item->GetSprite()};
    FO_VERIFY_AND_THROW(item_spr, "Item is missing its sprite");
    return MeasureMapBorders(item_spr, item->GetSpriteOffset());
}

void MapView::RecacheHexFlags(mpos hex)
{
    FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(hex), "Client map cannot recache flags for a hex outside map bounds", GetId(), hex, _mapSize);

    auto field {_hexField->GetCellForWriting(hex)};

    RecacheHexFlags(hex, field);
}

void MapView::RecacheHexFlags(mpos hex, ptr<Field> field)
{
    bool had_roof {field->HasRoof};
    field->HasWall = false;
    field->HasTransparentWall = false;
    field->HasScenery = false;
    field->MoveBlocked = field->ScrollBlock;
    field->MovableWithGag = !field->ScrollBlock;
    field->ShootBlocked = false;
    field->LightBlocked = false;
    field->Corner = CornerType::NorthSouth;
    field->GroundTile.reset();
    field->HasRoof = false;

    if (!field->Items.empty()) {
        for (ptr<ItemHexView> item : field->Items) {
            if (!field->HasWall && item->GetIsWall()) {
                field->HasWall = true;
                field->HasTransparentWall = item->GetLightThru();

                field->Corner = item->GetCorner();
            }
            else if (!field->HasScenery && item->GetIsScenery()) {
                field->HasScenery = true;

                if (!field->HasWall) {
                    field->Corner = item->GetCorner();
                }
            }

            if (!item->GetNoBlock()) {
                field->MoveBlocked = true;
                field->MovableWithGag = field->MovableWithGag && item->GetIsGag();
            }
            if (!item->GetShootThru()) {
                field->ShootBlocked = true;
                field->MovableWithGag = field->MovableWithGag && item->GetIsGag();
            }
            if (!field->LightBlocked && !item->GetLightThru()) {
                field->LightBlocked = true;
            }

            if (item->GetIsTile()) {
                if (item->GetIsRoofTile()) {
                    field->HasRoof = true;
                }
                else if (!field->GroundTile) {
                    field->GroundTile = item;
                }
            }
        }
    }

    if (field->ShootBlocked) {
        field->MoveBlocked = true;
    }

    field->MovableWithGag = field->MovableWithGag && field->MoveBlocked;

    if (had_roof != field->HasRoof) {
        _roofNumsDirty = true;

        if (field->HasRoof) {
            _roofHexes.emplace(hex);
        }
        else {
            _roofHexes.erase(hex);
        }
    }
}

void MapView::RecacheScrollBlocks()
{
    FO_TRACE_ZONE(Map);

    irect32 scroll_area {GetScrollAxialArea()};
    int32_t scroll_block_size {_engine->Settings->Hex.ScrollBlockSize};

    // Without a scroll area no cell is blocked; clearing the earlier blocked cells avoids a whole-map pass
    if (scroll_area.is_zero()) {
        for (mpos hex : std::exchange(_scrollBlockHexes, {})) {
            if (_mapSize.is_valid_pos(hex)) {
                _hexField->GetCellForWriting(hex)->ScrollBlock = false;
                RecacheHexFlags(hex);
            }
        }

        return;
    }

    _scrollBlockHexes.clear();

    for (mcoord_t hx {0}; hx < _mapSize.width; hx++) {
        for (mcoord_t hy {0}; hy < _mapSize.height; hy++) {
            mpos hex {hx, hy};
            const auto& field {_hexField->GetCellForReading(hex)};
            ipos32 axial_hex {GeometryHelper::GetHexAxialCoord(hex)};

            bool is_on_scroll_block {false};

            if (!scroll_area.is_zero()) {
                // Is hex on scroll block line
                if ((axial_hex.x >= scroll_area.x - scroll_block_size && axial_hex.x <= scroll_area.x + scroll_block_size) || //
                    (axial_hex.x >= scroll_area.x + scroll_area.width - scroll_block_size && axial_hex.x <= scroll_area.x + scroll_area.width + scroll_block_size) || //
                    (axial_hex.y >= scroll_area.y - scroll_block_size && axial_hex.y <= scroll_area.y + scroll_block_size) || //
                    (axial_hex.y >= scroll_area.y + scroll_area.height - scroll_block_size && axial_hex.y <= scroll_area.y + scroll_area.height + scroll_block_size)) {
                    is_on_scroll_block = true;
                }
            }

            if (is_on_scroll_block) {
                _scrollBlockHexes.emplace_back(hex);
            }

            if (is_on_scroll_block != field.ScrollBlock) {
                _hexField->GetCellForWriting(hex)->ScrollBlock = is_on_scroll_block;
                RecacheHexFlags(hex);
            }
        }
    }
}

void MapView::Resize(msize size)
{
    FO_TRACE_ZONE(Map);

    FO_VERIFY_AND_THROW(_mapperMode, "Mapper mode is not selected");
    FO_VERIFY_AND_THROW(size.width >= GameSettings::MIN_MAP_SIZE, "Map resize width is smaller than the engine minimum", size.width, GameSettings::MIN_MAP_SIZE);
    FO_VERIFY_AND_THROW(size.width <= GameSettings::MAX_MAP_SIZE, "Map resize width is larger than the engine maximum", size.width, GameSettings::MAX_MAP_SIZE);
    FO_VERIFY_AND_THROW(size.height >= GameSettings::MIN_MAP_SIZE, "Map resize height is smaller than the engine minimum", size.height, GameSettings::MIN_MAP_SIZE);
    FO_VERIFY_AND_THROW(size.height <= GameSettings::MAX_MAP_SIZE, "Map resize height is larger than the engine maximum", size.height, GameSettings::MAX_MAP_SIZE);

    for (const auto& vf : _viewField) {
        if (_mapSize.is_valid_pos(vf.RawHex)) {
            auto field {_hexField->GetCellForWriting(_mapSize.from_raw_pos(vf.RawHex))};
            field->IsView = false;
            InvalidateSpriteChain(field);
        }
    }

    // Remove objects on shrink; every critter and item view is in the view lists, so no cell scan is needed
    vector<ptr<CritterHexView>> outside_critters {};
    vector<ptr<ItemHexView>> outside_items {};

    for (auto& cr : _critters) {
        if (!size.is_valid_pos(cr->GetHex())) {
            outside_critters.emplace_back(cr);
        }
    }
    for (auto& item : _items) {
        if (!size.is_valid_pos(item->GetHex())) {
            outside_items.emplace_back(item);
        }
    }

    for (ptr<CritterHexView> cr : outside_critters) {
        DestroyCritter(cr);
    }
    for (ptr<ItemHexView> item : outside_items) {
        DestroyItem(item);
    }

    SetSize(size);
    _mapSize = size;

    SetWorkHex(_mapSize.clamp_pos(GetWorkHex()));

    // Field light moves with its cell, so no per-cell light pass is needed
    _hexField->Resize(_mapSize);

    RecacheScrollBlocks();
    RebuildMapNow();
}

void MapView::SetShowMapperOverlay(bool show)
{
    FO_VERIFY_AND_THROW(_mapperMode, "Mapper mode is not selected");

    if (_isShowMapperOverlay == show) {
        return;
    }

    _isShowMapperOverlay = show;
    RebuildMap();
}

void MapView::SetShowMapperHiddenSprites(bool show)
{
    FO_VERIFY_AND_THROW(_mapperMode, "Mapper mode is not selected");

    if (_isShowMapperHiddenSprites == show) {
        return;
    }

    _isShowMapperHiddenSprites = show;
    RebuildMap();
}

auto MapView::ScreenToMapPos(ipos32 screen_pos) const -> ipos32
{
    return (fpos32(screen_pos) / GetSpritesZoom() + _scrollOffset).round<int32_t>();
}

auto MapView::MapToScreenPos(ipos32 map_pos) const -> ipos32
{
    return ((fpos32(map_pos) - _scrollOffset) * GetSpritesZoom()).round<int32_t>();
}

void MapView::InitView()
{
    FO_TRACE_ZONE(Map);

    isize32 view_size {GetViewSize()};
    _wVisible = view_size.width + _wLeft + _wRight;
    _hVisible = view_size.height + _hTop + _hBottom;
    _viewField.resize(numeric_cast<size_t>(_hVisible) * numeric_cast<size_t>(_wVisible));

    // From screen left top to view left top
    ipos32 row_hex {_screenRawHex};

    for (int32_t i {0}; i < _wLeft; i++) {
        hdir dir {hdir::West};
        GeometryHelper::MoveHexByDirUnsafe(row_hex, dir);
    }
    for (int32_t i {0}; i < _hTop / 2; i++) {
        hdir dir1 {hdir::NorthWest};
        hdir dir2 {hdir::NorthEast};
        GeometryHelper::MoveHexByDirUnsafe(row_hex, dir1);
        GeometryHelper::MoveHexByDirUnsafe(row_hex, dir2);
    }

    // Assign view coords
    size_t vpos {0};
    int32_t oy {-GameSettings::MAP_HEX_LINE_HEIGHT * _hTop};

    for (int32_t yv {0}; yv < _hVisible; yv++) {
        ipos32 cur_hex {row_hex};
        int32_t ox {-(_wLeft * GameSettings::MAP_HEX_WIDTH) + (yv % 2 != 0 ? GameSettings::MAP_HEX_WIDTH / 2 : 0)};

        for (int32_t xv {0}; xv < _wVisible; xv++) {
            auto& vf {_viewField[vpos]};
            ++vpos;

            vf.Offset = {ox, oy};
            vf.RawHex = cur_hex;

            ox += GameSettings::MAP_HEX_WIDTH;
            GeometryHelper::MoveHexByDirUnsafe(cur_hex, hdir::East);
        }

        oy += GameSettings::MAP_HEX_LINE_HEIGHT;
        GeometryHelper::MoveHexByDirUnsafe(row_hex, yv % 2 == 0 ? hdir::SouthEast : hdir::SouthWest);
    }
}

void MapView::AddSpriteToChain(ptr<Field> field, ptr<MapSprite> mspr)
{
    if (!field->SpriteChain) {
        field->SpriteChain = mspr;
        mspr->CreateExtraChain(field->SpriteChain.get_pp());
    }
    else {
        field->SpriteChain->AddToExtraChain(mspr);
    }
}

// Every ground row of the picture becomes a band that sorts with the standing sprites of that row; all bands keep the
// origin hex, so light, depth and the entity hex queries stay those of the whole picture
void MapView::AddGroundBands(MapSpriteList& list, ptr<HexView> view, nptr<ItemHexView> item_owner, ptr<MapSprite> origin, ptr<Field> field, mpos hex, int8_t sub_layer, bool hit_test_when_hidden)
{
    auto [first_shift, last_shift] {origin->GetGroundBandShifts(_mapSize)};
    origin->SetGroundBand(0, first_shift, last_shift);

    for (int32_t row_shift {first_shift}; row_shift <= last_shift; row_shift++) {
        if (row_shift == 0) {
            continue;
        }

        auto band {view->AddExtraSprite(list, origin->GetDrawOrder(), hex, sub_layer, &field->Offset)};
        band->SetGroundBand(row_shift, first_shift, last_shift);

        if (item_owner) {
            band->SetItemOwner(item_owner, hit_test_when_hidden);
        }

        AddSpriteToChain(field, band);
    }
}

void MapView::InvalidateSpriteChain(ptr<Field> field)
{
    if (field->SpriteChain) {
        FO_VERIFY_AND_THROW(field->SpriteChain->IsValid(), "Map field sprite chain is invalid");

        while (field->SpriteChain) {
            FO_VERIFY_AND_THROW(field->SpriteChain->IsValid(), "Map field sprite chain is invalid");
            field->SpriteChain->Invalidate();
        }
    }
}

auto MapView::GetScreenRawHex() const -> ipos32
{
    return _screenRawHex;
}

auto MapView::GetScrollToHexCenter(mpos hex, ipos32 hex_offset) const -> fpos32
{
    // Critters and items stand on the hex visual center, half a hex away from its draw origin
    constexpr ipos32 hex_center {GameSettings::MAP_HEX_WIDTH / 2, GameSettings::MAP_HEX_HEIGHT / 2};
    ipos32 center_offset {iround<int32_t>(_viewSize.width) / 2, iround<int32_t>(_viewSize.height) / 2};
    ipos32 view_pos {GeometryHelper::GetHexPos(hex) + hex_center + hex_offset - center_offset};

    // The extra offset is not a part of the camera position and stays for its owner to remove
    return fpos32(view_pos - GeometryHelper::GetHexPos(_screenRawHex)) - _scrollOffset + _extraScrollOffset;
}

auto MapView::ConvertToScreenRawHex(ipos32 center_raw_hex) const -> ipos32
{
    ipos32 center_pos {GeometryHelper::GetHexPos(center_raw_hex)};
    ipos32 center_offset {ipos32(iround<int32_t>(_viewSize.width) / 2, iround<int32_t>(_viewSize.height) / 2)};
    return GeometryHelper::GetHexPosCoord(center_pos - center_offset);
}

auto MapView::GetHexMapPos(mpos hex) const -> ipos32
{
    ipos32 hex_offset {GeometryHelper::GetHexOffset(_screenRawHex, ipos32(hex))};
    return {hex_offset.x, hex_offset.y};
}

void MapView::SetTransparentEgg(TransparentEggSlot slot, mpos hex, ipos32 hex_offset, isize32 egg_size, TransparentEggTarget target, bool apply_size_ext)
{
    if (!_mapSize.is_valid_pos(hex)) {
        ClearTransparentEgg(slot);
        return;
    }

    auto& egg {_transparentEggs[static_cast<size_t>(slot)]};
    egg.Hex = hex;
    egg.HexOffset = hex_offset;
    egg.Size = egg_size;
    egg.Target = target;
    egg.ApplySizeExt = apply_size_ext;
    egg.Valid = true;

    UpdateTransparentEgg(slot);
}

void MapView::ClearTransparentEgg(TransparentEggSlot slot)
{
    _transparentEggs[static_cast<size_t>(slot)] = {};
    _engine->SprMngr.InvalidateEgg(slot);
}

void MapView::UpdateTransparentEgg(TransparentEggSlot slot)
{
    const auto& egg {_transparentEggs[static_cast<size_t>(slot)]};

    if (!egg.Valid) {
        _engine->SprMngr.InvalidateEgg(slot);
        return;
    }
    if (!_mapSize.is_valid_pos(egg.Hex)) {
        _engine->SprMngr.InvalidateEgg(slot);
        return;
    }

    // egg.HexOffset is hex-center-relative; GetHexMapPos is the cell top-left, so add half a hex
    ipos32 hex_pos {GetHexMapPos(egg.Hex)};
    int32_t center_x {hex_pos.x + GameSettings::MAP_HEX_WIDTH / 2 + egg.HexOffset.x};
    int32_t center_y {hex_pos.y + GameSettings::MAP_HEX_HEIGHT / 2 + egg.HexOffset.y};
    float32_t egg_width_ext {egg.ApplySizeExt ? numeric_cast<float32_t>(_engine->Settings->Render.EggEllipseWidthExt) : 0.0f};
    float32_t egg_height_ext {egg.ApplySizeExt ? numeric_cast<float32_t>(_engine->Settings->Render.EggEllipseHeightExt) : 0.0f};
    float32_t radius_w {std::max((numeric_cast<float32_t>(egg.Size.width) + egg_width_ext) * 0.5f, 1.0f)};
    float32_t radius_h {std::max((numeric_cast<float32_t>(egg.Size.height) + egg_height_ext) * 0.5f, 1.0f)};
    _engine->SprMngr.SetEgg(slot, egg.Hex, {numeric_cast<float32_t>(center_x), numeric_cast<float32_t>(center_y)}, {radius_w, radius_h}, egg.Target);
}

void MapView::UpdateTransparentEggs()
{
    UpdateTransparentEgg(TransparentEggSlot::Primary);
    UpdateTransparentEgg(TransparentEggSlot::Secondary);
}

// Map pixel row the scene depths of this view are measured from: the view's top row, whose depth is zero
auto MapView::GetMapDepthOriginY() const -> int32_t
{
    return GeometryHelper::GetHexPos(_screenRawHex).y;
}

void MapView::DrawMap()
{
    FO_TRACE_ZONE(Render);

    if (_rebuildMap) {
        RebuildMapNow();
    }

    UpdateTransparentEggs();

    // Depths are measured from the view's top pixel row, so the range spans what the view can draw, not the whole map: a
    // continent-sized map keeps the precision a small one has. Sprites are rooted at most an atlas page outside the view
    float32_t angle_rad {GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT};
    float32_t elev_extent {numeric_cast<float32_t>(std::max(_engine->Settings->Render.MapMaxElevation, 0))};
    float32_t row_margin {numeric_cast<float32_t>(AppRender::MAX_ATLAS_HEIGHT)};
    float32_t depth_half {(_viewSize.height + row_margin) * std::cos(angle_rad) / std::sin(angle_rad) + std::sin(angle_rad) * elev_extent + MAP_DEPTH_RANGE_MARGIN};
    _engine->SprMngr.GetRender().SetOrthoDepthRange(-depth_half, depth_half);
    auto restore_depth_range {scope_exit([this]() noexcept { _engine->SprMngr.GetRender().SetOrthoDepthRange(ORTHO_DEPTH_DEFAULT_NEAR, ORTHO_DEPTH_DEFAULT_FAR); })};

    ProcessLighting();
    PrepareFogToDraw();
    _mapSprites.SortIfNeeded();
    _indoorMaskSprites.SortIfNeeded();

    // Draw by parts only when the visible world extent exceeds the fixed map render target
    fsize32 screen_size {fsize32(_screenSize)};
    fpos32 draw_scale {screen_size.width / _viewSize.width, screen_size.height / _viewSize.height};
    bool direct_draw {_engine->Settings->View.MapDirectDraw};
    isize32 render_chunk_size {direct_draw ? _screenSize : _rtMap->GetSize() - MAP_RENDER_TARGET_PADDING};
    fsize32 render_chunk_size_f {fsize32(render_chunk_size)};
    int32_t steps_width {direct_draw ? 1 : iround<int32_t>(std::ceil(_viewSize.width / render_chunk_size_f.width))};
    int32_t steps_height {direct_draw ? 1 : iround<int32_t>(std::ceil(_viewSize.height / render_chunk_size_f.height))};

    for (int32_t step_x {0}; step_x < steps_width; step_x++) {
        for (int32_t step_y {0}; step_y < steps_height; step_y++) {
            irect32 draw_area {};

            if (direct_draw) {
                int32_t draw_x {iround<int32_t>(_scrollOffset.x)};
                int32_t draw_y {iround<int32_t>(_scrollOffset.y)};
                draw_area = {draw_x, draw_y, _screenSize.width, _screenSize.height};
            }
            else {
                FO_VERIFY_AND_THROW(_rtMap, "Map render target is null");
                _engine->SprMngr.GetRtMngr().PushRenderTarget(_rtMap);
                _engine->SprMngr.GetRtMngr().ClearCurrentRenderTarget(ucolor::clear, true);

                int32_t draw_x {iround<int32_t>(std::floor(_scrollOffset.x)) + step_x * render_chunk_size.width};
                int32_t draw_y {iround<int32_t>(std::floor(_scrollOffset.y)) + step_y * render_chunk_size.height};
                int32_t draw_width {std::min(iround<int32_t>(std::ceil(_viewSize.width)) - step_x * render_chunk_size.width, render_chunk_size.width)};
                int32_t draw_height {std::min(iround<int32_t>(std::ceil(_viewSize.height)) - step_y * render_chunk_size.height, render_chunk_size.height)};
                draw_area = {draw_x, draw_y, draw_width, draw_height};
            }

            float32_t step_xf {numeric_cast<float32_t>(step_x)};
            float32_t step_yf {numeric_cast<float32_t>(step_y)};
            float32_t chunk_origin_x {step_xf * render_chunk_size_f.width};
            float32_t chunk_origin_y {step_yf * render_chunk_size_f.height};
            float32_t source_x {std::fmod(_scrollOffset.x, 1.0f)};
            float32_t source_y {std::fmod(_scrollOffset.y, 1.0f)};
            float32_t source_width {std::min(_viewSize.width - chunk_origin_x, render_chunk_size_f.width)};
            float32_t source_height {std::min(_viewSize.height - chunk_origin_y, render_chunk_size_f.height)};
            frect32 source_rect {source_x, source_y, source_width, source_height};
            int32_t target_x {iround<int32_t>(std::floor(chunk_origin_x * draw_scale.x))};
            int32_t target_y {iround<int32_t>(std::floor(chunk_origin_y * draw_scale.y))};
            int32_t target_width {iround<int32_t>(std::ceil(source_width * draw_scale.x))};
            int32_t target_height {iround<int32_t>(std::ceil(source_height * draw_scale.y))};
            irect32 target_rect {target_x, target_y, target_width, target_height};

            auto set_camera_buffer {[&](ptr<RenderEffect> effect, ptr<RenderTarget> target) {
                if (!effect->IsNeedCameraBuf()) {
                    return;
                }

                ipos32 anchor_hex_pos {GetHexMapPos(mpos(0, 0))};
                ipos32 hex_center {GameSettings::MAP_HEX_WIDTH / 2, GameSettings::MAP_HEX_HEIGHT / 2};
                fpos32 anchor_world {fpos32(anchor_hex_pos + hex_center) - _scrollOffset};
                ptr<RenderTexture> texture {target->GetTexture()};
                float32_t sw_f {numeric_cast<float32_t>(_screenSize.width)};
                float32_t sh_f {numeric_cast<float32_t>(_screenSize.height)};
                float32_t scale_x {numeric_cast<float32_t>(texture->Size.width) / sw_f};
                float32_t scale_y {numeric_cast<float32_t>(texture->Size.height) / sh_f};
                float32_t origin_x {(chunk_origin_x - source_x) / sw_f};
                float32_t origin_y {(chunk_origin_y - source_y) / sh_f};

                // DrawTextureCopies supplies 1-v for a flipped source. Invert that transform in both affine bases
                if (texture->FlippedHeight) {
                    origin_y += scale_y;
                    scale_y = -scale_y;
                }

                // Keep the map anchor in pre-zoom units and the screen anchor continuous across chunks
                auto& cam_buf {effect->CameraBuf = RenderEffect::CameraBuffer()};
                cam_buf->MapAnchorScreenPos[0] = origin_x - anchor_world.x / sw_f;
                cam_buf->MapAnchorScreenPos[1] = origin_y - anchor_world.y / sh_f;
                cam_buf->MapAnchorScreenPos[2] = scale_x;
                cam_buf->MapAnchorScreenPos[3] = scale_y;
                cam_buf->ChunkScreenAnchor[0] = origin_x * draw_scale.x;
                cam_buf->ChunkScreenAnchor[1] = origin_y * draw_scale.y;
                cam_buf->ChunkScreenAnchor[2] = scale_x * draw_scale.x;
                cam_buf->ChunkScreenAnchor[3] = scale_y * draw_scale.y;
            }};

            _currentRenderDrawArea = draw_area;
            auto reset_render_draw_area {scope_exit([this]() noexcept { _currentRenderDrawArea.reset(); })};

            // Tiles
            _engine->OnRenderMap_BeforeTiles.Fire(this, draw_area);
            FO_VERIFY_AND_THROW(_engine->EffectMngr.Effects.Tile, "Tile effect is null");
            _engine->SprMngr.DrawSprites(_mapSprites, draw_area, GetMapDepthOriginY(), false, DrawOrderType::Tile, DrawOrderType::PreLight, GetMapDayColor(), _engine->EffectMngr.Effects.Tile);
            _engine->OnRenderMap_AfterTiles.Fire(this, draw_area);

            // Lighting
            if (!_engine->Settings->View.DisableLighting) {
                _engine->OnRenderMap_BeforeLighting.Fire(this, draw_area);
                FO_VERIFY_AND_THROW(_rtLight, "Lighting render target is not allocated");
                _engine->SprMngr.GetRtMngr().PushRenderTarget(_rtLight);
                _engine->SprMngr.GetRtMngr().ClearCurrentRenderTarget(ucolor::clear);

                for (auto& points : _lightPoints) {
                    _engine->SprMngr.DrawPoints(points, RenderPrimitiveType::TriangleList, &draw_area, _engine->EffectMngr.Effects.Light);
                }

                _engine->SprMngr.GetRtMngr().PopRenderTarget();

                auto flush_light {_engine->EffectMngr.Effects.FlushLight};
                FO_VERIFY_AND_THROW(flush_light, "Flush light effect is null");

                set_camera_buffer(flush_light, _rtLight);

                irect32 composite_rect {GetMapCompositeRect(draw_area)};
                frect32 composite_source {frect32(composite_rect)};
                _rtLight->SetCustomDrawEffect(flush_light);
                _engine->SprMngr.DrawRenderTarget(_rtLight, true, &composite_source, &composite_rect);
                _engine->OnRenderMap_AfterLighting.Fire(this, draw_area);
            }

            DrawSpritesWithFog(draw_area);
            _engine->OnRenderMap_AfterSprites.Fire(this, draw_area);

            // Fog layers drawn on top of all sprites (DrawOrderType::Last)
            if (!_engine->Settings->View.DisableFog && !_mapperMode && HasFogLayers()) {
                _engine->OnRenderMap_BeforeFog.Fire(this, draw_area);
                DrawFogSlot(draw_area, DrawOrderType::Last);
                _engine->OnRenderMap_AfterFog.Fire(this, draw_area);
            }

            _engine->OnRenderMap_AfterSpritesAndFog.Fire(this, draw_area);
            DrawViewAreaMask(draw_area);

            // Draw streched render target
            if (!direct_draw) {
                _engine->OnRenderMap_BeforeFlushMap.Fire(this, draw_area);
                _engine->SprMngr.GetRtMngr().PopRenderTarget();
                auto flush_map {_engine->EffectMngr.Effects.FlushMap};
                FO_VERIFY_AND_THROW(flush_map, "Flush map effect is null");
                _rtMap->SetCustomDrawEffect(flush_map);

                if (flush_map->IsNeedIndoorMaskTex()) {
                    if (_rtIndoorMask && !_engine->Settings->View.DisableIndoorMask) {
                        _engine->SprMngr.GetRtMngr().PushRenderTarget(_rtIndoorMask);
                        _engine->SprMngr.GetRtMngr().ClearCurrentRenderTarget(ucolor::clear);
                        FO_VERIFY_AND_THROW(_engine->EffectMngr.Effects.Roof, "Roof effect is null");
                        _engine->SprMngr.DrawSprites(_indoorMaskSprites, draw_area, GetMapDepthOriginY(), false, DrawOrderType::Roof, DrawOrderType::Roof4, GetMapDayColor(), _engine->EffectMngr.Effects.Roof);
                        _engine->SprMngr.GetRtMngr().PopRenderTarget();
                        flush_map->IndoorMaskTex = _rtIndoorMask->GetTexture();
                    }
                    else {
                        flush_map->IndoorMaskTex = nullptr;
                    }
                }

                set_camera_buffer(flush_map, _rtMap);

                FO_VERIFY_AND_THROW(_rtMap, "Map render target is not allocated");
                _engine->SprMngr.DrawRenderTarget(_rtMap, false, &source_rect, &target_rect);
                _engine->OnRenderMap_AfterFlushMap.Fire(this, draw_area);
            }
        }
    }
}

void MapView::DrawSpritesWithFog(const irect32& draw_area)
{
    FO_TRACE_ZONE(Render);

    auto has_fog {[this]() { return !_engine->Settings->View.DisableFog && !_mapperMode && HasFogLayers(); }};
    auto draw_segment {[&](DrawOrderType from, DrawOrderType to, ptr<RenderEffect> effect, bool use_egg, bool with_fog, ucolor day_color) {
        size_t begin {static_cast<size_t>(from)};
        size_t end {static_cast<size_t>(to)};
        FO_VERIFY_AND_THROW(begin <= end, "Requested fogged draw-order segment has inverted boundaries", from, to);

        if (with_fog) {
            for (size_t order {begin}; order <= end && order < static_cast<size_t>(DrawOrderType::Last); order++) {
                if (_fogs[order].empty()) {
                    continue;
                }

                DrawOrderType boundary {static_cast<DrawOrderType>(order)};
                _engine->SprMngr.DrawSprites(_mapSprites, draw_area, GetMapDepthOriginY(), use_egg, static_cast<DrawOrderType>(begin), boundary, day_color, effect);
                DrawFogSlot(draw_area, boundary);

                begin = order + 1;
            }
        }

        if (begin <= end) {
            _engine->SprMngr.DrawSprites(_mapSprites, draw_area, GetMapDepthOriginY(), use_egg, static_cast<DrawOrderType>(begin), to, day_color, effect);
        }
    }};

    // Keep ground decals in the flat stage. A second draw would cover overlays submitted by BeforeSprites
    _engine->OnRenderMap_BeforeFlatSprites.Fire(this, draw_area);
    FO_VERIFY_AND_THROW(_engine->EffectMngr.Effects.Flat, "Flat effect is null");

    bool flat_fog {has_fog()};
    if (flat_fog) {
        for (size_t order {0}; order < static_cast<size_t>(DrawOrderType::Light); order++) {
            DrawFogSlot(draw_area, static_cast<DrawOrderType>(order));
        }
    }

    draw_segment(DrawOrderType::AfterLight, DrawOrderType::FlatEnd, _engine->EffectMngr.Effects.Flat, false, flat_fog, GetMapDayColor());
    _engine->OnRenderMap_AfterFlatSprites.Fire(this, draw_area);

    _engine->OnRenderMap_BeforeSprites.Fire(this, draw_area);
    FO_VERIFY_AND_THROW(_engine->EffectMngr.Effects.Generic, "Generic effect is null");
    FO_VERIFY_AND_THROW(_engine->EffectMngr.Effects.Roof, "Roof effect is null");

    bool sprite_fog {has_fog()};
    ucolor day_color {GetMapDayColor()};
    draw_segment(DrawOrderType::NormalBegin, DrawOrderType::NormalEnd, _engine->EffectMngr.Effects.Generic, true, sprite_fog, day_color);
    draw_segment(DrawOrderType::Roof, DrawOrderType::Last, _engine->EffectMngr.Effects.Roof, true, sprite_fog, day_color);
}

void MapView::DrawFogSlot(const irect32& draw_area, DrawOrderType draw_order)
{
    for (auto& fog : _fogs[static_cast<size_t>(draw_order)]) {
        const_span<PrimitivePoint> fog_points {fog->Shape.GetPoints()};

        if (fog_points.empty()) {
            continue;
        }

        auto fog_effect {fog->CustomFogEffect ? fog->CustomFogEffect : _engine->EffectMngr.Effects.Fog};
        FO_VERIFY_AND_THROW(fog_effect, "Fog effect is null");

        if (fog->CustomFlushEffect) {
            // The hexagon profile is rasterized into the light target first, so the custom effect composites
            // its analytic oval, tint and mist edge from the fog's own fields, passed below as script values
            FO_VERIFY_AND_THROW(_rtLight, "Lighting render target is not allocated");
            _engine->SprMngr.GetRtMngr().PushRenderTarget(_rtLight);
            _engine->SprMngr.GetRtMngr().ClearCurrentRenderTarget(ucolor::clear);

            _engine->SprMngr.DrawPoints(fog_points, RenderPrimitiveType::TriangleStrip, &draw_area, fog_effect);

            _engine->SprMngr.GetRtMngr().PopRenderTarget();

            auto flush_effect {fog->CustomFlushEffect};
            FO_VERIFY_AND_THROW(flush_effect, "Flush effect is null");

            if (flush_effect->IsNeedScriptValueBuf() && fog_points.size() >= 3) {
                auto to_target {[&draw_area](const PrimitivePoint& p) -> ipos32 {
                    ipos32 pos {p.PointPos};

                    if (p.PointOffset) {
                        pos += *p.PointOffset;
                    }

                    return pos - ipos32 {draw_area.x, draw_area.y};
                }};

                // Index 2 is the first inserted center point of the triangle strip; the ring points fan
                // around it. Semi-axes are the farthest extent from the center along each axis
                ipos32 center {to_target(fog_points[2])};
                int32_t semi_x {0};
                int32_t semi_y {0};

                for (const auto& p : fog_points) {
                    ipos32 s {to_target(p)};
                    semi_x = std::max(semi_x, std::abs(s.x - center.x));
                    semi_y = std::max(semi_y, std::abs(s.y - center.y));
                }

                auto rt_tex {_rtLight->GetTexture()};
                float32_t rt_w {numeric_cast<float32_t>(rt_tex->Size.width)};
                float32_t rt_h {numeric_cast<float32_t>(rt_tex->Size.height)};
                float32_t center_v {numeric_cast<float32_t>(center.y) / rt_h};

                if (rt_tex->FlippedHeight) {
                    center_v = 1.0f - center_v;
                }

                // Added to (TexCoord - center) the shader gets each pixel's world position, which pins the rim
                // noise to the world so it stays stable under camera scroll
                float32_t world_x {numeric_cast<float32_t>(fog->OriginWorldPos.x) / rt_w};
                float32_t world_y {numeric_cast<float32_t>(fog->OriginWorldPos.y) / rt_h};

                const float32_t values[14] {numeric_cast<float32_t>(center.x) / rt_w, center_v, //
                    numeric_cast<float32_t>(semi_x) / rt_w, numeric_cast<float32_t>(semi_y) / rt_h, //
                    fog->OvalRoundness, fog->EdgeNoise, fog->Depth, fog->ClearRadius, //
                    numeric_cast<float32_t>(fog->TintColor.comp.r) / 255.0f, numeric_cast<float32_t>(fog->TintColor.comp.g) / 255.0f, numeric_cast<float32_t>(fog->TintColor.comp.b) / 255.0f, //
                    0.0f, // [2].w reserved
                    world_x, world_y}; // [3].xy world-anchored noise offset
                _engine->EffectMngr.SetEffectScriptValues(flush_effect, 0, const_span<float32_t> {values, 14});
            }

            irect32 composite_rect {GetMapCompositeRect(draw_area)};
            frect32 composite_source {frect32(composite_rect)};
            _rtLight->SetCustomDrawEffect(flush_effect);
            _engine->SprMngr.DrawRenderTarget(_rtLight, true, &composite_source, &composite_rect);
        }
        else {
            // Without a custom flush effect: draw the fog points straight into the scene
            _engine->SprMngr.DrawPoints(fog_points, RenderPrimitiveType::TriangleStrip, &draw_area, fog_effect);
        }
    }
}

// The light target is sized for the widest zoom, so a full-target composite shades pixels no flush ever shows
auto MapView::GetMapCompositeRect(const irect32& draw_area) const -> irect32
{
    FO_VERIFY_AND_THROW(_rtLight, "Lighting render target is not allocated");

    isize32 rt_size {_rtLight->GetSize()};
    int32_t width {draw_area.width + MAP_RENDER_TARGET_PADDING.width + draw_area.width / MAP_COMPOSITE_MARGIN_DIVISOR};
    int32_t height {draw_area.height + MAP_RENDER_TARGET_PADDING.height + draw_area.height / MAP_COMPOSITE_MARGIN_DIVISOR};

    return {0, 0, std::min(width, rt_size.width), std::min(height, rt_size.height)};
}

auto MapView::DrawEntitySprite(ptr<ClientEntity> entity, ptr<RenderEffect> effect, ucolor color, int32_t padding) -> bool
{
    FO_VERIFY_AND_THROW(padding >= 0, "Sprite draw padding must not be negative");

    if (!_currentRenderDrawArea.has_value()) {
        throw ScriptException("Map sprite draw is available only inside map render stage events");
    }

    nptr<const MapSprite> mspr {};

    if (auto cr {entity.dyn_cast<CritterHexView>()}) {
        if (cr->GetMap() != this || !cr->IsMapSpriteValid()) {
            return false;
        }

        mspr = cr->GetMapSprite();
    }
    else if (auto item {entity.dyn_cast<ItemHexView>()}; item) {
        if (item->GetMap() != this || !item->IsMapSpriteValid()) {
            return false;
        }

        mspr = item->GetMapSprite();
    }
    else {
        throw ScriptException("Entity has no map sprite", entity->GetId());
    }

    FO_VERIFY_AND_THROW(mspr, "Entity has no map sprite to draw");

    if (mspr->IsHidden()) {
        return false;
    }

    auto spr {mspr->GetSprite()};

    if (!spr) {
        return false;
    }

    irect32 mspr_rect {mspr->GetDrawRect()};
    mspr_rect.x -= _currentRenderDrawArea->x;
    mspr_rect.y -= _currentRenderDrawArea->y;

    if (mspr_rect.x > _currentRenderDrawArea->width || mspr_rect.x + mspr_rect.width < 0 || mspr_rect.y > _currentRenderDrawArea->height || mspr_rect.y + mspr_rect.height < 0) {
        return false;
    }

    _engine->SprMngr.DrawSpriteWithEffect(spr, mspr_rect.pos(), color, effect, padding);
    return true;
}

void MapView::PrepareFogToDraw()
{
    FO_TRACE_ZONE(Map);

    for (auto& fog_slot : _fogs) {
        for (auto it {fog_slot.begin()}; it != fog_slot.end();) {
            if ((*it)->Disposed || (*it)->get_refcount() == 1) {
                it = fog_slot.erase(it);
            }
            else {
                ++it;
            }
        }
    }

    if (_engine->Settings->View.DisableFog) {
        return;
    }
    if (_mapperMode) {
        return;
    }

    FogShape::Input input {};
    input.MapHexWidth = _engine->Settings->Geometry.MapHexWidth;
    input.MapHexHeight = _engine->Settings->Geometry.MapHexHeight;
    input.MapSize = _mapSize;
    input.FrameTime = _engine->GameTime.GetFrameTime();
    input.TraceBulletToBlock = [this](mpos start_hex, mpos target_hex, int32_t dist, bool check_shoot_blocks) {
        mpos block_hex {};
        TraceBullet(start_hex, target_hex, dist, 0.0f, nullptr, CritterFindType::Any, nullptr, &block_hex, nullptr, check_shoot_blocks);
        return block_hex;
    };

    for (auto& fog : _fogs | std::views::join) {
        auto fog_input {input};
        fog_input.FogExtraLength = fog->ExtraLength;
        fog_input.FogTransitionDuration = fog->TransitionDuration;
        fog_input.Enabled = fog->Enabled;
        fog_input.Distance = fog->Distance;
        fog_input.Radius = fog->Radius;
        fog_input.OverlayColor = fog->OverlayColor;
        fog_input.CenterColor = fog->CenterColor;
        fog_input.TraceMode = fog->Traced ? FogShape::TraceModeType::Overlay : FogShape::TraceModeType::None;
        fog_input.CheckShootBlocks = fog->CheckShootBlocks;

        ipos32 base_draw_offset {};
        ipos32 draw_offset {};

        if (fog->FollowCritter) {
            auto cr {GetCritter(fog->OriginCritterId)};
            if (!cr) {
                fog->Shape.Clear();
                continue;
            }

            fog_input.FogOrigin.Valid = true;
            fog_input.FogOrigin.BaseHex = cr->GetHex();
            fog_input.FogOrigin.LookDistance = cr->GetLookDistance();

            base_draw_offset = GeometryHelper::GetHexOffset(_screenRawHex, ipos32(fog_input.FogOrigin.BaseHex));
            draw_offset = base_draw_offset + *cr->GetSpriteOffsetPtr();
            // Absolute world-pixel position of the origin (camera-independent), incl. the sub-hex sprite
            // offset for smooth flow; the shader anchors the rim noise to it so it streams as the fog moves
            fog->OriginWorldPos = GeometryHelper::GetHexOffset(ipos32 {}, ipos32(fog_input.FogOrigin.BaseHex)) + *cr->GetSpriteOffsetPtr();
        }
        else {
            fog_input.FogOrigin.Valid = true;
            fog_input.FogOrigin.BaseHex = fog->OriginHex;
            fog_input.FogOrigin.LookDistance = fog->Radius;

            base_draw_offset = GeometryHelper::GetHexOffset(_screenRawHex, ipos32(fog->OriginHex));
            draw_offset = base_draw_offset;
            fog->OriginWorldPos = GeometryHelper::GetHexOffset(ipos32 {}, ipos32(fog->OriginHex));
        }

        fog->Shape.SetBaseDrawOffset(base_draw_offset);
        fog->Shape.SetDrawOffset(draw_offset);
        fog->Shape.Prepare(fog_input);
    }
}

auto MapView::IsOutsideArea(mpos hex) const -> bool
{
    irect32 scroll_area {GetScrollAxialArea()};

    if (!scroll_area.is_zero()) {
        ipos32 axial_hex {GeometryHelper::GetHexAxialCoord(hex)};

        if (axial_hex.x < scroll_area.x || axial_hex.x > scroll_area.x + scroll_area.width || //
            axial_hex.y < scroll_area.y || axial_hex.y > scroll_area.y + scroll_area.height) {
            return true;
        }
    }

    return false;
}

void MapView::SetViewArea(mpos hex, int32_t radius)
{
    _viewArea.reset();

    if (radius <= 0) {
        return;
    }

    FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(hex) && radius <= std::numeric_limits<int16_t>::max(), "Invalid map view area", hex, radius);

    for (int32_t dir {0}; dir < GameSettings::MAP_DIR_COUNT; dir++) {
        ipos32 corner {hex};

        for (int32_t step {0}; step < radius; step++) {
            GeometryHelper::MoveHexByDirUnsafe(corner, mdir(hdir(dir)));
        }

        _viewAreaBoundary[numeric_cast<size_t>(dir)] = corner;
    }

    _viewArea.emplace(hex, radius);
    InstantScrollTo(hex);
}

auto MapView::IsHexInViewArea(mpos hex) const -> bool
{
    return !_viewArea || GeometryHelper::GetDistance(_viewArea->first, hex) <= _viewArea->second;
}

void MapView::DrawViewAreaMask(const irect32& draw_area)
{
    if (!_viewArea) {
        return;
    }

    ipos32 center {GeometryHelper::GetHexOffset(_screenRawHex, ipos32(_viewArea->first))};
    ipos32 world_center {GeometryHelper::GetHexPos(_viewArea->first)};
    array<PrimitivePoint, (GameSettings::MAP_DIR_COUNT + 1) * 2> points {};
    array<PrimitivePoint, (GameSettings::MAP_DIR_COUNT + 1) * 2> interior {};
    fpos32 semi_axes {};
    fpos32 texture_offset {numeric_cast<float32_t>(draw_area.x), numeric_cast<float32_t>(draw_area.y)};
    float32_t scale {(numeric_cast<float32_t>(_viewArea->second) + 0.5f) / numeric_cast<float32_t>(_viewArea->second)};

    for (const auto& boundary : _viewAreaBoundary) {
        fpos32 ray {fpos32(GeometryHelper::GetHexOffset(_screenRawHex, boundary) - center) * scale};
        semi_axes.x = std::max(semi_axes.x, std::abs(ray.x));
        semi_axes.y = std::max(semi_axes.y, std::abs(ray.y));
    }

    for (size_t i {0}; i <= numeric_cast<size_t>(GameSettings::MAP_DIR_COUNT); i++) {
        ipos32 corner {GeometryHelper::GetHexOffset(_screenRawHex, _viewAreaBoundary[i % _viewAreaBoundary.size()])};
        fpos32 ray {fpos32(corner - center) * scale};
        float32_t reach {1.0f + numeric_cast<float32_t>(draw_area.width + draw_area.height) * 4.0f / std::max(1.0f, std::max(std::abs(ray.x), std::abs(ray.y)))};
        points[i * 2].PointPos = center + (ray * reach).round<int32_t>();
        points[i * 2 + 1].PointPos = center + ray.round<int32_t>();
        points[i * 2].PointColor = ucolor {255, 0, 0, 255};
        points[i * 2 + 1].PointColor = ucolor {255, 0, 0, 255};
        fpos32 normalized_ray {ray.x / semi_axes.x, ray.y / semi_axes.y};
        points[i * 2].TexUV = normalized_ray * reach - texture_offset;
        points[i * 2 + 1].TexUV = normalized_ray - texture_offset;
        points[i * 2].EggData = fpos32(world_center) + ray * reach;
        points[i * 2 + 1].EggData = fpos32(world_center) + ray;
        interior[i * 2] = points[i * 2 + 1];
        interior[i * 2 + 1].PointPos = center;
        interior[i * 2 + 1].PointColor = ucolor {0, 0, 0, 255};
        interior[i * 2 + 1].TexUV = -texture_offset;
        interior[i * 2 + 1].EggData = fpos32(world_center);
    }

    auto effect {_engine->EffectMngr.LoadEffect(EffectUsage::Primitive, EffectDefaults::ViewAreaFog)};
    FO_VERIFY_AND_THROW(effect, "Bounded view fog effect is null");
    _engine->SprMngr.DrawPoints(interior, RenderPrimitiveType::TriangleStrip, &draw_area, effect);
    _engine->SprMngr.DrawPoints(points, RenderPrimitiveType::TriangleStrip, &draw_area, effect);
}

// Each step covers a share of the way that is still left, so several steps in one frame compound instead of adding up
static auto GetEasedShare(int32_t speed, timespan step_dt, int32_t steps) -> float32_t
{
    float32_t step_share {std::clamp(numeric_cast<float32_t>(speed) / 10.0f * step_dt.to_sec<float32_t>(), 0.0f, 1.0f)};
    return 1.0f - std::pow(1.0f - step_share, numeric_cast<float32_t>(steps));
}

void MapView::ProcessScroll(timespan step_dt, int32_t steps)
{
    bool is_manual_scrolling {IsManualScrolling()};

    if (is_manual_scrolling && _autoScrollCanStop) {
        _autoScrollActive = false;
    }

    fpos32 scroll {};

    if (_autoScrollActive) {
        float32_t scroll_share {GetEasedShare(_autoScrollSpeed, step_dt, steps)};
        scroll.x = lerp(0.0f, _autoScrollOffset.x, scroll_share);
        scroll.y = lerp(0.0f, _autoScrollOffset.y, scroll_share);

        _autoScrollOffset -= scroll;

        if (_autoScrollOffset.dist() < 0.001f) {
            _autoScrollActive = false;
        }
    }
    else {
        if (!is_manual_scrolling) {
            return;
        }

        ScrollDirection manual_scroll {GetManualScroll()};

        if (is_enum_set(manual_scroll, ScrollDirection::Left)) {
            scroll.x -= 1.0f;
        }
        if (is_enum_set(manual_scroll, ScrollDirection::Right)) {
            scroll.x += 1.0f;
        }
        if (is_enum_set(manual_scroll, ScrollDirection::Up)) {
            scroll.y -= 1.0f;
        }
        if (is_enum_set(manual_scroll, ScrollDirection::Down)) {
            scroll.y += 1.0f;
        }

        if (std::abs(scroll.x) < 0.1f && std::abs(scroll.y) < 0.1f) {
            return;
        }

        float32_t zoom {GetSpritesZoom()};
        float32_t scroll_step {numeric_cast<float32_t>(GetManualScrollSpeed()) / zoom * step_dt.to_sec<float32_t>() * numeric_cast<float32_t>(steps)};
        scroll.x *= scroll_step;
        scroll.y *= scroll_step;
    }

    InstantScroll(scroll);
}

void MapView::ChangeZoom(float32_t new_zoom, fpos32 anchor)
{
    if (!_engine->Settings->View.MapZoomEnabled) {
        return;
    }

    _zoomAnchor = anchor;
    SetSpritesZoomTarget(new_zoom);
}

void MapView::ProcessZoom(timespan step_dt, int32_t steps)
{
    if (!_engine->Settings->View.MapZoomEnabled) {
        return;
    }

    float32_t init_zoom {GetSpritesZoom()};
    float32_t target_zoom {GetSpritesZoomTarget()};

    if (is_float_equal(init_zoom, target_zoom)) {
        return;
    }

    float32_t min_zoom {_scrollCheckEnabled ? _minZoomScroll : GameSettings::MIN_ZOOM};
    constexpr float32_t max_zoom {GameSettings::MAX_ZOOM};
    float32_t clamped_target_zoom {std::clamp(target_zoom, min_zoom, max_zoom)};

    if (!is_float_equal(target_zoom, clamped_target_zoom)) {
        SetSpritesZoomTarget(clamped_target_zoom);
    }

    if (is_float_equal(init_zoom, clamped_target_zoom)) {
        return;
    }

    if (init_zoom >= min_zoom && init_zoom <= max_zoom) {
        constexpr float32_t zoom_stop_bias {0.001f};

        float32_t new_zoom {lerp(init_zoom, clamped_target_zoom, GetEasedShare(_engine->Settings->Hex.ZoomSpeed, step_dt, steps))};

        if (std::abs(new_zoom - clamped_target_zoom) < zoom_stop_bias) {
            new_zoom = clamped_target_zoom;
        }

        InstantZoom(new_zoom, _zoomAnchor);
    }
    else {
        InstantZoom(clamped_target_zoom, _zoomAnchor);
    }
}

void MapView::InstantZoom(float32_t new_zoom, fpos32 anchor)
{
    FO_TRACE_ZONE(Map);

    if (!_engine->Settings->View.MapZoomEnabled) {
        return;
    }

    FO_VERIFY_AND_THROW(new_zoom >= GameSettings::MIN_ZOOM, "Requested map zoom is smaller than the engine minimum", new_zoom, GameSettings::MIN_ZOOM);
    FO_VERIFY_AND_THROW(new_zoom <= GameSettings::MAX_ZOOM, "Requested map zoom is larger than the engine maximum", new_zoom, GameSettings::MAX_ZOOM);

    float32_t init_zoom {GetSpritesZoom()};
    isize32 init_size {GetViewSize()};

    SetSpritesZoom(new_zoom);

    isize32 new_size {GetViewSize()};
    bool size_changed {init_size != new_size};

    _viewSize.width = numeric_cast<float32_t>(_screenSize.width) / new_zoom;
    _viewSize.height = numeric_cast<float32_t>(_screenSize.height) / new_zoom;

    if (size_changed) {
        int32_t size_diff_width {new_size.width - init_size.width};
        int32_t size_diff_height {new_size.height - init_size.height};

        if (size_diff_width < 0) {
            HideHexLines(-size_diff_width, 0);
        }
        if (size_diff_height < 0) {
            HideHexLines(0, -size_diff_height);
        }

        InitView();

        if (size_diff_width > 0) {
            ShowHexLines(size_diff_width, 0);
        }
        if (size_diff_height > 0) {
            ShowHexLines(0, size_diff_height);
        }

        RebuildFog();

        if (!_departed) {
            _engine->OnScreenScroll.Fire();
        }
    }

    float32_t screen_width {numeric_cast<float32_t>(_screenSize.width)};
    float32_t screen_height {numeric_cast<float32_t>(_screenSize.height)};
    float32_t changed_width {screen_width / new_zoom - screen_width / init_zoom};
    float32_t changed_height {screen_height / new_zoom - screen_height / init_zoom};

    InstantScroll(-fpos32(changed_width * anchor.x, changed_height * anchor.y));
}

void MapView::InstantScroll(fpos32 scroll)
{
    _scrollOffset += scroll;

    if (_scrollCheckEnabled) {
        irect32 scroll_area {GetScrollAxialArea()};

        if (!scroll_area.is_zero()) {
            ipos32 screen_pos {GeometryHelper::GetHexPos(_screenRawHex)};
            float32_t zoom {GetSpritesZoom()};
            fpos32 view_size {fpos32(numeric_cast<float32_t>(_screenSize.width), numeric_cast<float32_t>(_screenSize.height)) / zoom};
            int32_t area_l {scroll_area.x * GameSettings::MAP_HEX_WIDTH / 2 + GameSettings::MAP_HEX_WIDTH};
            int32_t area_t {scroll_area.y * GameSettings::MAP_HEX_LINE_HEIGHT + GameSettings::MAP_HEX_LINE_HEIGHT};
            int32_t area_r {(scroll_area.x + scroll_area.width) * GameSettings::MAP_HEX_WIDTH / 2 + GameSettings::MAP_HEX_WIDTH};
            int32_t area_b {(scroll_area.y + scroll_area.height) * GameSettings::MAP_HEX_LINE_HEIGHT + GameSettings::MAP_HEX_LINE_HEIGHT};

            // Area edges relative to the view origin are found in integers, so far out on a large map the small
            // scroll offset keeps its fraction instead of meeting millions of pixels in float
            float32_t to_l {numeric_cast<float32_t>(area_l - screen_pos.x)};
            float32_t to_t {numeric_cast<float32_t>(area_t - screen_pos.y)};
            float32_t to_r {numeric_cast<float32_t>(area_r - screen_pos.x)};
            float32_t to_b {numeric_cast<float32_t>(area_b - screen_pos.y)};

            if (_scrollOffset.x < to_l) {
                _scrollOffset.x = to_l;
            }
            if (_scrollOffset.y < to_t) {
                _scrollOffset.y = to_t;
            }
            if (_scrollOffset.x + view_size.x - to_r >= 0.0f) {
                _scrollOffset.x = to_r - view_size.x - 0.001f;
            }
            if (_scrollOffset.y + view_size.y - to_b >= 0.0f) {
                _scrollOffset.y = to_b - view_size.y - 0.001f;
            }
        }
    }

    float32_t max_scroll_width {numeric_cast<float32_t>(_maxScroll.width)};
    float32_t max_scroll_height {numeric_cast<float32_t>(_maxScroll.height)};
    int32_t xmove {0};
    int32_t ymove {0};

    while (_scrollOffset.x < 0.0f) {
        xmove += -1;
        _scrollOffset.x += max_scroll_width;
    }
    while (_scrollOffset.x >= max_scroll_width) {
        xmove += 1;
        _scrollOffset.x -= max_scroll_width;
    }
    while (_scrollOffset.y < 0.0f) {
        ymove += -2;
        _scrollOffset.y += max_scroll_height;
    }
    while (_scrollOffset.y >= max_scroll_height) {
        ymove += 2;
        _scrollOffset.y -= max_scroll_height;
    }

    SetScrollOffset(_scrollOffset.round<int32_t>());

    if (xmove != 0 || ymove != 0) {
        RebuildMapOffset({xmove, ymove});

        if (!_departed) {
            _engine->OnScreenScroll.Fire();
        }
    }
}

void MapView::ScrollToHex(mpos hex, ipos16 hex_offset, int32_t speed, bool can_stop)
{
    _autoScrollActive = false;
    ApplyScrollOffset(GetScrollToHexCenter(hex, ipos32(hex_offset)).round<int32_t>(), speed, can_stop);
}

void MapView::ApplyScrollOffset(ipos32 offset, int32_t speed, bool can_stop)
{
    if (!_autoScrollActive) {
        _autoScrollActive = true;
        _autoScrollOffset = {};
    }

    _autoScrollCanStop = can_stop;
    _autoScrollSpeed = speed;
    _autoScrollOffset += fpos32(offset);
}

void MapView::SetExtraScrollOffset(fpos32 offset)
{
    InstantScroll(-_extraScrollOffset);
    InstantScroll(offset);
    _extraScrollOffset = offset;
}

void MapView::RefreshMinZoom()
{
    if (irect32 scroll_area {GetScrollAxialArea()}; !scroll_area.is_zero()) {
        constexpr float32_t min_zoom_bias {1.1f};
        float32_t min_zoom_x {numeric_cast<float32_t>(_screenSize.width) / numeric_cast<float32_t>(scroll_area.width * (GameSettings::MAP_HEX_WIDTH / 2)) * min_zoom_bias};
        float32_t min_zoom_y {numeric_cast<float32_t>(_screenSize.height) / numeric_cast<float32_t>(scroll_area.height * GameSettings::MAP_HEX_LINE_HEIGHT) * min_zoom_bias};

        _minZoomScroll = std::max(min_zoom_x, min_zoom_y);

        if (!_mapperMode && _minZoomScroll > 1.0f) {
            _minZoomScroll = GameSettings::MIN_ZOOM;
        }

        _minZoomScroll = std::min(_minZoomScroll, GameSettings::MAX_ZOOM);
    }
    else {
        _minZoomScroll = GameSettings::MIN_ZOOM;
    }

    if (_scrollCheckEnabled) {
        SetSpritesZoomTarget(std::max(_minZoomScroll, GetSpritesZoomTarget()));
    }
}

void MapView::SetScrollCheck(bool enabled)
{
    if (_scrollCheckEnabled == enabled) {
        return;
    }

    _scrollCheckEnabled = enabled;

    if (enabled) {
        RefreshMinZoom();

        float32_t target_zoom {GetSpritesZoomTarget()};

        if (!is_float_equal(GetSpritesZoom(), target_zoom)) {
            InstantZoom(target_zoom, {0.5f, 0.5f});
        }

        InstantScroll({});
    }
}

void MapView::MarkDeparted()
{
    // The camera stays where the player last saw it while the contents keep living
    _departed = true;
    _autoScrollActive = false;
    SetManualScroll(ScrollDirection::None);
    SetSpritesZoomTarget(GetSpritesZoom());
}

void MapView::SetVisibleLayers(MapLayers layers) noexcept
{
    if (_visibleLayers != layers) {
        _visibleLayers = layers;
        _rebuildMap = true;
    }
}

void MapView::AddCritterToField(ptr<CritterHexView> cr)
{
    auto hex {cr->GetHex()};
    FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(hex), "Client map cannot add critter to a field outside map bounds", GetId(), cr->GetId(), hex, _mapSize);
    auto field {_hexField->GetCellForWriting(hex)};

    vec_add_unique_value(field->OriginCritters, cr);
    vec_add_unique_value(field->Critters, cr);
    RecacheHexFlags(hex, field);
    SetMultihexCritter(cr, true);
    UpdateCritterLightSource(cr);

    if (!_mapLoading && IsHexToDraw(hex)) {
        DrawHexCritter(cr, field, hex);
    }
}

void MapView::RemoveCritterFromField(ptr<CritterHexView> cr)
{
    auto hex {cr->GetHex()};
    FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(hex), "Client map cannot remove critter from a field outside map bounds", GetId(), cr->GetId(), hex, _mapSize);
    auto field {_hexField->GetCellForWriting(hex)};

    vec_remove_unique_value(field->OriginCritters, cr);
    vec_remove_unique_value(field->Critters, cr);
    RecacheHexFlags(hex, field);
    SetMultihexCritter(cr, false);
    FinishLightSource(cr->GetId());
    cr->InvalidateSprite();
}

auto MapView::GetCritter(ident_t id) -> nptr<CritterHexView>
{
    if (!id) {
        return nullptr;
    }

    auto it {_crittersMap.find(id)};
    if (it == _crittersMap.end()) {
        return nullptr;
    }

    return it->second;
}

auto MapView::AddReceivedCritter(ident_t id, hstring pid, mpos hex, mdir dir, const vector<vector<uint8_t>>& data, bool fade_in) -> ptr<CritterHexView>
{
    FO_VERIFY_AND_THROW(id, "Received client map critter has an empty entity id", GetId(), pid, hex);
    FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(hex), "Received client map critter targets a hex outside map bounds", GetId(), id, pid, hex, _mapSize);

    auto proto {_engine->GetProtoCritter(pid)};
    FO_VERIFY_AND_THROW(proto, "Critter prototype is missing");
    auto cr {safe_alloc::make_refcounted<CritterHexView>(this, id, proto)};

    cr->RestoreData(data);
    cr->SetHex(hex);
    cr->ChangeDir(dir);

    // Detect re-addition: if the previous view is still around (fading out), the new view inherits its
    // alpha in AddCritterInternal, so we must skip the FadeUp() reset to keep the transition smooth
    bool was_present {!!GetCritter(id)};

    auto added {AddCritterInternal(cr)};

    if (fade_in && !was_present) {
        added->FadeUp();
    }

    return added;
}

auto MapView::AddMapperCritter(hstring pid, mpos hex, mdir dir, nptr<const Properties> props, ident_t id) -> ptr<CritterHexView>
{
    FO_VERIFY_AND_THROW(_mapperMode, "Mapper critter creation was requested outside mapper mode", GetId(), pid, hex, dir);
    FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(hex), "Mapper critter creation targets a hex outside map bounds", GetId(), pid, hex, _mapSize);

    auto proto {_engine->GetProtoCritter(pid)};
    FO_VERIFY_AND_THROW(proto, "Missing prototype instance");

    auto cr {safe_alloc::make_refcounted<CritterHexView>(this, id ? id : GenTempEntityId(), proto, props)};

    cr->SetHex(hex);
    cr->ChangeDir(dir);

    return AddCritterInternal(cr);
}

auto MapView::AddCritterInternal(ptr<CritterHexView> cr) -> ptr<CritterHexView>
{
    if (cr->GetId()) {
        if (auto prev_cr {GetCritter(cr->GetId())}) {
            cr->InheritAlphaFrom(prev_cr);
            DestroyCritter(prev_cr);
        }
    }

    cr->SetMapId(GetId());
    cr->Init();

    AddCritterToField(cr);

    vec_add_unique_value(_critters, cr.hold_ref());

    if (cr->GetId()) {
        _crittersMap.emplace(cr->GetId(), cr);
    }

    return cr;
}

void MapView::DestroyCritter(ptr<CritterHexView> cr)
{
    FO_VERIFY_AND_THROW(cr->GetMap() == this, "Critter destroy requested for a critter attached to a different client map", cr->GetId(), cr->GetMap()->GetId(), GetId());

    auto cr_ref_holder {cr.hold_ref()};
    vec_remove_unique_value(_critters, cr_ref_holder);

    if (cr->GetId()) {
        auto it_map {_crittersMap.find(cr->GetId())};
        FO_VERIFY_AND_THROW(it_map != _crittersMap.end(), "Lookup failed in critters map");
        _crittersMap.erase(it_map);
    }

    RemoveCritterFromField(cr);
    CleanLightSourceOffsets(cr->GetId());
    cr->DestroySelf();
}

auto MapView::GetCrittersOnHex(mpos hex, CritterFindType find_type) -> vector<ptr<CritterHexView>>
{
    const auto& field {_hexField->GetCellForReading(hex)};

    if (field.Critters.empty()) {
        return {};
    }

    auto field2 {_hexField->GetCellForWriting(hex)};
    vector<ptr<CritterHexView>> critters {};
    critters.reserve(field2->Critters.size());

    for (ptr<CritterHexView> cr : field2->Critters) {
        if (cr->CheckFind(find_type)) {
            critters.emplace_back(cr);
        }
    }

    return critters;
}

auto MapView::GetCrittersOnHex(mpos hex, CritterFindType find_type) const -> vector<ptr<const CritterHexView>>
{
    const auto& field {_hexField->GetCellForReading(hex)};

    if (field.Critters.empty()) {
        return {};
    }

    vector<ptr<const CritterHexView>> critters {};
    critters.reserve(field.Critters.size());

    for (ptr<const CritterHexView> cr : field.Critters) {
        if (cr->CheckFind(find_type)) {
            critters.emplace_back(cr);
        }
    }

    return critters;
}

auto MapView::GetCrittersInRadius(mpos hex, int32_t radius, CritterFindType find_type) -> vector<ptr<CritterHexView>>
{
    vector<ptr<CritterHexView>> critters {};

    int32_t hexes_in_radius {GeometryHelper::HexesInRadius(radius)};

    if (numeric_cast<size_t>(hexes_in_radius) < _critters.size()) {
        unordered_set<ptr<const CritterHexView>> seen {};
        seen.reserve(numeric_cast<size_t>(hexes_in_radius));

        for (int32_t i {0}; i < hexes_in_radius; i++) {
            if (mpos cur_hex {hex}; GeometryHelper::MoveHexAroundAway(cur_hex, i, _mapSize)) {
                const auto& field {_hexField->GetCellForReading(cur_hex)};

                if (field.Critters.empty()) {
                    continue;
                }

                auto field2 {_hexField->GetCellForWriting(cur_hex)};

                for (ptr<CritterHexView> cr : field2->Critters) {
                    if (seen.insert(cr).second && cr->CheckFind(find_type)) {
                        critters.emplace_back(cr);
                    }
                }
            }
        }
    }
    else {
        critters.reserve(_critters.size());

        for (refcount_ptr<CritterHexView>& cr_ref : _critters) {
            auto cr {cr_ref.as_ptr()};
            int32_t distance {GeometryHelper::GetDistance(hex, cr->GetHex()) - cr->GetMultihex()};

            if (distance <= radius && cr->CheckFind(find_type)) {
                critters.emplace_back(cr);
            }
        }
    }

    return critters;
}

void MapView::MoveCritter(ptr<CritterHexView> cr, mpos to_hex, bool smoothly)
{
    FO_VERIFY_AND_THROW(cr->GetMap() == this, "Critter move requested for a critter attached to a different client map", cr->GetId(), cr->GetMap()->GetId(), GetId());
    FO_VERIFY_AND_THROW(_mapSize.is_valid_pos(to_hex), "Critter move target hex is outside client map bounds", cr->GetId(), to_hex, _mapSize);

    auto cur_hex {cr->GetHex()};

    if (cur_hex == to_hex) {
        return;
    }

    RemoveCritterFromField(cr);

    cr->SetHex(to_hex);

    if (smoothly) {
        ipos32 hex_offset {GeometryHelper::GetHexOffset(to_hex, cur_hex)};

        cr->AddExtraOffs(hex_offset);
    }

    AddCritterToField(cr);
}

void MapView::ReapplyCritterView(ptr<CritterHexView> cr)
{
    RemoveCritterFromField(cr);
    AddCritterToField(cr);
}

void MapView::SetMultihexCritter(ptr<CritterHexView> cr, bool set)
{
    int32_t multihex {cr->GetMultihex()};

    if (multihex != 0) {
        auto hex {cr->GetHex()};
        int32_t hexes_around {GeometryHelper::HexesInRadius(multihex)};

        for (int32_t i {1}; i < hexes_around; i++) {
            if (auto multihex_hex {hex}; GeometryHelper::MoveHexAroundAway(multihex_hex, i, _mapSize)) {
                auto field {_hexField->GetCellForWriting(multihex_hex)};

                if (set) {
                    vec_add_unique_value(field->Critters, cr);
                }
                else {
                    vec_remove_unique_value(field->Critters, cr);
                }

                RecacheHexFlags(multihex_hex, field);
            }
        }
    }
}

void MapView::DrawHexCritter(ptr<CritterHexView> cr, ptr<Field> field, mpos hex)
{
    if (_mapperMode && !IsLayerVisible(MapLayers::Critters)) {
        return;
    }

    if (cr->GetDrawFlatten()) {
        // A flattened critter lies on the ground, so a part of the body in front of a wall stays in front of it
        auto origin {cr->AddSprite(_mapSprites, DrawOrderType::GroundCritter, hex, 0, &field->Offset)};
        AddSpriteToChain(field, origin);
        AddGroundBands(_mapSprites, cr, nullptr, origin, field, hex, 0, false);
    }
    else {
        auto mspr {cr->AddSprite(_mapSprites, DrawOrderType::Critter, hex, 0, &field->Offset)};
        AddSpriteToChain(field, mspr);

        // A body standing on several hexes is cut into strips, so each column sorts with the row of its front hex
        if (cr->GetMultihex() > 0 && AtlasSprite::FindRegionDrawable(cr->GetSprite())) {
            AddBodyStrips(cr, mspr, field, hex);
        }
    }
}

// Column k of the body belongs to the footprint hex nearest to the camera, as sprite geometry strips of items do; all
// strips keep the critter hex, so light, depth and the entity hex queries stay those of the whole body
void MapView::AddBodyStrips(ptr<CritterHexView> cr, ptr<MapSprite> origin, ptr<Field> field, mpos hex)
{
    int32_t hexes_around {GeometryHelper::HexesInRadius(cr->GetMultihex())};
    vector<ipos32> raw_hexes {};
    raw_hexes.reserve(numeric_cast<size_t>(hexes_around));

    for (int32_t i {0}; i < hexes_around; i++) {
        ipos32 raw_hex {ipos32(hex)};
        GeometryHelper::MoveHexAroundAwayUnsafe(raw_hex, i);
        raw_hexes.emplace_back(raw_hex);
    }

    SpriteGeometryStrips strips {SpriteGeometryHelper::ComputeStrips(raw_hexes)};

    if (strips.Hexes.size() < 2) {
        return;
    }

    for (size_t i {0}; i < strips.Hexes.size(); i++) {
        int32_t left {i == 0 ? std::numeric_limits<int32_t>::min() : strips.Cuts[i - 1]};
        int32_t right {i + 1 == strips.Hexes.size() ? std::numeric_limits<int32_t>::max() : strips.Cuts[i]};
        ipos32 raw_sort_hex {raw_hexes[numeric_cast<size_t>(strips.Hexes[i])]};
        mpos sort_hex {_mapSize.is_valid_pos(raw_sort_hex) ? _mapSize.from_raw_pos(raw_sort_hex) : hex};

        // The strip under the sprite root is the critter sprite itself
        if (left <= 0 && 0 < right) {
            origin->SetBodyStrip(left, right, sort_hex);
            continue;
        }

        auto strip {cr->AddExtraSprite(_mapSprites, DrawOrderType::Critter, hex, 0, &field->Offset)};
        strip->SetBodyStrip(left, right, sort_hex);

        AddSpriteToChain(field, strip);
    }
}

auto MapView::GetHexAtScreen(ipos32 screen_pos, mpos& hex, nptr<ipos32> hex_offset) const -> bool
{
    ipos32 pos {ScreenToMapPos(screen_pos)};
    ipos32 screen_offset {GeometryHelper::GetHexPos(_screenRawHex)};

    // Sprites anchor at the hex visual center while GetHexPos works from the draw origin, so the lookup point
    // is biased by half a hex to resolve the nearest center and match the critter HexOffset convention
    ipos32 hex_center {GameSettings::MAP_HEX_WIDTH / 2, GameSettings::MAP_HEX_HEIGHT / 2};
    ipos32 offset {};
    ipos32 raw_hex {GeometryHelper::GetHexPosCoord(screen_offset + pos - hex_center, &offset)};

    if (_mapSize.is_valid_pos(raw_hex) && IsHexInViewArea(_mapSize.from_raw_pos(raw_hex))) {
        hex = _mapSize.from_raw_pos(raw_hex);

        if (hex_offset) {
            *hex_offset = offset;
        }

        return true;
    }

    return false;
}

auto MapView::GetItemAtScreen(ipos32 screen_pos, bool& item_egg, int32_t extra_range, bool check_transparent, bool ignore_transparent_egg) -> pair<nptr<ItemHexView>, nptr<const MapSprite>>
{
    FO_TRACE_ZONE(Map);

    ipos32 pos {ScreenToMapPos(screen_pos)};

    pair<nptr<ItemHexView>, nptr<const MapSprite>> best {};
    pair<nptr<ItemHexView>, nptr<const MapSprite>> best_egg {};
    int64_t best_sort {std::numeric_limits<int64_t>::min()};
    int64_t best_egg_sort {std::numeric_limits<int64_t>::min()};

    auto process_sprite {[&](ptr<ItemHexView> item, ptr<const MapSprite> mspr) {
        if (!IsHexInViewArea(item->GetHex())) {
            return;
        }

        int64_t sort_value {safe_numeric_cast<int64_t>(mspr->GetSortValue())};

        if (sort_value <= best_sort && sort_value <= best_egg_sort) {
            return;
        }

        irect32 rect {mspr->GetDrawRect()};
        irect32 check_rect {rect};
        check_rect.x -= extra_range;
        check_rect.y -= extra_range;
        check_rect.width += extra_range * 2;
        check_rect.height += extra_range * 2;

        if (pos.x < check_rect.x || pos.x > check_rect.x + check_rect.width || pos.y < check_rect.y || pos.y > check_rect.y + check_rect.height) {
            return;
        }

        if (auto clip_x {mspr->GetClipMapX()}; clip_x && (pos.x < clip_x->first || pos.x >= clip_x->second)) {
            return;
        }
        if (auto clip_y {mspr->GetClipMapY()}; clip_y && (pos.y < clip_y->first || pos.y >= clip_y->second)) {
            return;
        }

        bool potentially_egg {!ignore_transparent_egg && _engine->SprMngr.IsEggTransp(pos, mspr)};

        if (potentially_egg ? sort_value <= best_egg_sort : sort_value <= best_sort) {
            return;
        }

        if (check_transparent) {
            auto spr {mspr->GetSprite()};

            if (!spr) {
                return;
            }

            ipos32 check_pos {pos.x - rect.x, pos.y - rect.y};

            if (!_engine->SprMngr.SpriteHitTest(spr, check_pos)) {
                return;
            }
        }

        if (potentially_egg) {
            best_egg_sort = sort_value;
            best_egg = {item, mspr};
        }
        else {
            best_sort = sort_value;
            best = {item, mspr};
        }
    }};

    auto process_sprite_list {[&](const MapSpriteList& sprite_list) {
        for (const auto& mspr_owner : sprite_list.GetActiveSprites()) {
            ptr<const MapSprite> mspr {mspr_owner};
            nptr<ItemHexView> item {mspr->GetItemOwner()};

            if (!item || ((mspr->IsHidden() || item->IsFullyTransparent()) && !mspr->IsItemHitTestWhenHidden())) {
                continue;
            }

            process_sprite(item.as_ptr(), mspr);
        }
    }};

    process_sprite_list(_mapSprites);
    process_sprite_list(_indoorMaskSprites);

    if (best.first) {
        item_egg = false;
        return best;
    }

    if (best_egg.first) {
        item_egg = true;
        return best_egg;
    }

    return {};
}

// A picture cut into strips or ground bands competes through the part drawn at the point
static auto FindMapSpritePartAt(ptr<const HexView> view, ipos32 map_pos) -> ptr<const MapSprite>
{
    auto origin {view->GetMapSprite()};
    auto extra_sprites {view->GetExtraMapSprites()};

    if ((!origin->GetClipX() && !origin->GetClipY()) || !extra_sprites) {
        return origin;
    }

    for (const auto& [mspr, valid] : *extra_sprites) {
        if (!valid || !mspr) {
            continue;
        }

        auto clip_x {mspr->GetClipMapX()};
        auto clip_y {mspr->GetClipMapY()};

        if (clip_x && (map_pos.x < clip_x->first || map_pos.x >= clip_x->second)) {
            continue;
        }
        if (clip_y && (map_pos.y < clip_y->first || map_pos.y >= clip_y->second)) {
            continue;
        }

        return mspr.as_ptr();
    }

    // The point inside the origin part, or beside the picture such as inside the click tolerance, keeps the origin
    return origin;
}

auto MapView::GetCritterAtScreen(ipos32 screen_pos, bool ignore_chosen, int32_t extra_range, bool check_transparent) -> pair<nptr<CritterHexView>, nptr<const MapSprite>>
{
    FO_TRACE_ZONE(Map);

    ipos32 pos {ScreenToMapPos(screen_pos)};

    nptr<CritterHexView> best {nullptr};
    nptr<const MapSprite> best_mspr {nullptr};
    int64_t best_sort {std::numeric_limits<int64_t>::min()};

    for (size_t i {0}; i < _critters.size(); i++) {
        auto cr {_critters[i].as_ptr()};

        if (ignore_chosen && cr->GetIsChosen()) {
            continue;
        }
        if (!IsCritterHit(cr, pos, extra_range, check_transparent)) {
            continue;
        }

        auto mspr {FindMapSpritePartAt(cr, pos)};
        int64_t sort_value {safe_numeric_cast<int64_t>(mspr->GetSortValue())};

        if (sort_value <= best_sort) {
            continue;
        }

        best_sort = sort_value;
        best = cr;
        best_mspr = mspr;
    }

    if (!best) {
        return {};
    }

    return {best, best_mspr};
}

auto MapView::GetCrittersAtScreen(ipos32 screen_pos, int32_t extra_range) -> vector<ptr<CritterHexView>>
{
    FO_TRACE_ZONE(Map);

    ipos32 pos {ScreenToMapPos(screen_pos)};

    vector<ptr<CritterHexView>> hits {};

    for (size_t i {0}; i < _critters.size(); i++) {
        auto cr {_critters[i].as_ptr()};

        if (IsCritterHit(cr, pos, extra_range, false)) {
            hits.emplace_back(cr);
        }
    }

    std::ranges::stable_sort(hits, std::ranges::greater {}, [pos](ptr<CritterHexView> cr) { return FindMapSpritePartAt(cr, pos)->GetSortValue(); });
    return hits;
}

auto MapView::IsCritterHit(ptr<CritterHexView> cr, ipos32 pos, int32_t extra_range, bool check_transparent) -> bool
{
    if (!cr->IsMapSpriteVisible() || cr->IsFinishing()) {
        return false;
    }

    auto mspr {cr->GetMapSprite()};
    irect32 bound_rect {check_transparent ? mspr->GetDrawRect() : mspr->GetViewRect()};
    int32_t l {bound_rect.x - extra_range};
    int32_t t {bound_rect.y - extra_range};
    int32_t r {bound_rect.x + bound_rect.width + extra_range};
    int32_t b {bound_rect.y + bound_rect.height + extra_range};

    if (pos.x < l || pos.x > r || pos.y < t || pos.y > b) {
        return false;
    }

    if (check_transparent) {
        auto spr {cr->GetSprite()};

        if (!spr) {
            return false;
        }

        return _engine->SprMngr.SpriteHitTest(spr, {pos.x - bound_rect.x, pos.y - bound_rect.y});
    }

    return true;
}

auto MapView::GetEntityAtScreen(ipos32 screen_pos, int32_t extra_range, bool check_transparent, bool ignore_transparent_egg) -> pair<nptr<ClientEntity>, nptr<const MapSprite>>
{
    bool item_egg {false};
    auto item_hit {GetItemAtScreen(screen_pos, item_egg, extra_range, check_transparent, ignore_transparent_egg)};
    auto cr_hit {GetCritterAtScreen(screen_pos, false, extra_range, check_transparent)};

    if (cr_hit.first && item_hit.first) {
        if (item_hit.first->IsTransparent() || item_egg || item_hit.second->GetSortValue() <= cr_hit.second->GetSortValue()) {
            item_hit.first = nullptr;
        }
        else {
            cr_hit.first = nullptr;
        }
    }

    if (cr_hit.first) {
        return pair(nptr<ClientEntity>(cr_hit.first), cr_hit.second);
    }
    else {
        return pair(nptr<ClientEntity>(item_hit.first), item_hit.second);
    }
}

auto MapView::CheckGagItem(mpos hex, const function<bool(ptr<const ItemHexView>)>& gag_callback) const -> bool
{
    const auto& field {_hexField->GetCellForReading(hex)};

    if (!field.MovableWithGag) {
        return false;
    }

    for (ptr<const ItemHexView> item : field.Items) {
        if (item->GetIsGag() && !gag_callback(item)) {
            return false;
        }
    }

    return true;
}

// Where a critter will stand that long from now and whether it is to stay there. It cannot walk through the one that asks,
// so a plan that runs into that one's body is taken to end in front of it
struct CritterStand
{
    mpos Hex {};
    bool Resting {};
    bool HeadOn {};
};

static auto EvaluateCritterStand(ptr<const CritterHexView> cr, ptr<const CritterHexView> asking_cr, timespan look_ahead) -> CritterStand
{
    CritterStand stand {};
    stand.Hex = cr->GetHex();
    auto moving {cr->GetMoving()};

    if (!moving) {
        stand.Resting = true;
        stand.HeadOn = cr->GetMovementBlocker() == asking_cr->GetId();
        return stand;
    }

    if (moving->IsHeldByLease()) {
        stand.Resting = true;
        return stand;
    }

    vector<mpos> hexes_left {moving->EvaluateHexesAhead(moving->GetWholeTime())};
    size_t steps_ahead {moving->EvaluateHexesAhead(look_ahead + cr->GetMovingCatchUpLeft()).size()};
    int32_t body_reach {asking_cr->GetMultihex() + cr->GetMultihex()};

    for (size_t i {0}; i < hexes_left.size(); i++) {
        if (GeometryHelper::GetDistance(hexes_left[i], asking_cr->GetHex()) <= body_reach) {
            stand.HeadOn = true;
            return stand;
        }
        if (i >= steps_ahead) {
            return stand;
        }

        stand.Hex = hexes_left[i];
    }

    stand.Resting = true;
    return stand;
}

// The critters that can be anywhere near a hex that long from now
static auto CanCritterReach(ptr<const CritterHexView> cr, mpos hex, int32_t radius, timespan look_ahead) -> bool
{
    int32_t reach {radius + cr->GetMultihex()};

    if (auto moving {cr->GetMoving()}) {
        float32_t distance {(look_ahead + cr->GetMovingCatchUpLeft()).to_sec<float32_t>() * numeric_cast<float32_t>(moving->GetSpeed())};
        reach += iround<int32_t>(std::ceil(distance / numeric_cast<float32_t>(GameSettings::MAP_HEX_WIDTH))) + 1;
    }

    return GeometryHelper::GetDistance(cr->GetHex(), hex) <= reach;
}

// Whether cr may not walk through the other one while Geometry.CritterBlockPass is on
static auto IsPassBlocker(ptr<const CritterHexView> cr, ptr<const CritterHexView> other) -> bool
{
    if (other == cr || !cr->GetPathfindingObstacle() || !other->GetPathfindingObstacle() || other->GetIsAttached() || other->IsFinishing()) {
        return false;
    }
    if (cr->GetMovementGroup() != ident_t {} && cr->GetMovementGroup() == other->GetMovementGroup()) {
        return false;
    }
    if (other->GetId() == cr->GetPassingCritterId()) {
        return false;
    }

    // Bodies that share hexes already may part in any direction
    return GeometryHelper::GetDistance(cr->GetHex(), other->GetHex()) > cr->GetMultihex() + other->GetMultihex();
}

auto MapView::FindPassBlocker(ptr<const CritterHexView> cr, mpos hex, int32_t radius, timespan look_ahead) const -> optional<CritterInWay>
{
    if (!_engine->Settings->Geometry.CritterBlockPass) {
        return std::nullopt;
    }

    optional<CritterInWay> head_on_blocker {};

    for (const refcount_ptr<CritterHexView>& other_ref : _critters) {
        ptr<const CritterHexView> other {other_ref.as_ptr()};

        if (!IsPassBlocker(cr, other) || !CanCritterReach(other, hex, radius, look_ahead)) {
            continue;
        }

        CritterStand stand {EvaluateCritterStand(other, cr, look_ahead)};

        if (GeometryHelper::GetDistance(stand.Hex, hex) > radius + other->GetMultihex()) {
            continue;
        }

        CritterInWay blocker {.CritterId = other->GetId(), .Resting = stand.Resting, .HeadOn = stand.HeadOn};

        if (!blocker.HeadOn) {
            return blocker;
        }

        if (!head_on_blocker || (blocker.Resting && !head_on_blocker->Resting)) {
            head_on_blocker = blocker;
        }
    }

    return head_on_blocker;
}

auto MapView::FindStopBlocker(ptr<const CritterHexView> cr, mpos hex, timespan look_ahead) const -> optional<CritterInWay>
{
    bool block_stop {_engine->Settings->Geometry.CritterBlockStop};

    if ((!block_stop && !_engine->Settings->Geometry.CritterBlockPass) || !cr->GetPathfindingObstacle()) {
        return std::nullopt;
    }

    ident_t movement_group {cr->GetMovementGroup()};

    for (const refcount_ptr<CritterHexView>& other_ref : _critters) {
        ptr<const CritterHexView> other {other_ref.as_ptr()};

        if (other == cr || !other->GetPathfindingObstacle() || other->GetIsAttached() || other->IsFinishing()) {
            continue;
        }
        if (!block_stop && movement_group != ident_t {} && other->GetMovementGroup() == movement_group) {
            continue;
        }
        if (!CanCritterReach(other, hex, cr->GetMultihex(), look_ahead)) {
            continue;
        }

        CritterStand stand {EvaluateCritterStand(other, cr, look_ahead)};

        if (stand.Resting && GeometryHelper::GetDistance(stand.Hex, hex) <= cr->GetMultihex() + other->GetMultihex()) {
            return CritterInWay {.CritterId = other->GetId(), .Resting = true, .HeadOn = stand.HeadOn};
        }
    }

    return std::nullopt;
}

auto MapView::IsHexTakenByCritter(mpos hex, ptr<const CritterHexView> ignore_cr) const -> bool
{
    if (!_engine->Settings->Geometry.CritterBlockStop && !_engine->Settings->Geometry.CritterBlockPass) {
        return false;
    }

    return std::ranges::any_of(_hexField->GetCellForReading(hex).Critters, [&ignore_cr](ptr<const CritterHexView> cr) { return cr != ignore_cr && cr->GetPathfindingObstacle() && !cr->GetIsAttached(); });
}

auto MapView::FindPath(nptr<CritterHexView> find_cr, mpos start_hex, mpos& target_hex, int32_t cut, ipos16 target_hex_offset, const function<bool(ptr<const ItemHexView>)>& gag_callback, nptr<CritterWay> critter_way, int32_t max_length) -> optional<FindPathResult>
{
    FO_VERIFY_AND_THROW(!find_cr || find_cr->GetMap() == this, "Critter belongs to a different map view");
    FO_VERIFY_AND_THROW(!critter_way || find_cr, "Critters stand in the way of a critter only", start_hex, target_hex);

    bool block_pass {critter_way && _engine->Settings->Geometry.CritterBlockPass};
    bool block_stop {critter_way && (block_pass || _engine->Settings->Geometry.CritterBlockStop)};

    if (start_hex == target_hex && !block_stop) {
        return FindPathResult();
    }

    int32_t multihex {};
    ipos16 from_hex_offset {};

    if (find_cr) {
        multihex = find_cr->GetMultihex();
        from_hex_offset = find_cr->GetHexOffset();
    }

    FindPathInput input {};
    input.FromHex = start_hex;
    input.FromHexOffset = from_hex_offset;
    input.ToHex = target_hex;
    input.ToHexOffset = target_hex_offset;
    input.MapSize = _mapSize;
    input.MaxLength = max_length != 0 ? std::min(max_length, _engine->Settings->Geometry.MaxPathFindLength) : _engine->Settings->Geometry.MaxPathFindLength;
    input.EnclosureProbeLimit = _engine->Settings->Geometry.PathFindEnclosureProbe;
    input.CritterDetour = _engine->Settings->Geometry.PathFindCritterDetour;
    input.Cut = cut < 0 ? 0 : cut;
    input.Multihex = multihex;
    input.FreeMovement = _engine->Settings->Geometry.MapFreeMovement;

    vector<ptr<const CritterHexView>> met_blockers {};

    if (block_pass) {
        for (ident_t met_cr_id : critter_way->MetBlockers) {
            auto met_cr {GetCritter(met_cr_id)};

            if (met_cr && !met_cr->IsMoving() && IsPassBlocker(find_cr.as_ptr(), met_cr.as_ptr())) {
                met_blockers.emplace_back(met_cr.as_ptr());
            }
        }
    }

    // Critters further off may be gone by the time the way gets there, so only the ones at its first step close it, and
    // the ones the order has run into before
    auto is_closed_by_critter {[&](mpos hex) -> bool {
        if (std::ranges::any_of(met_blockers, [hex](ptr<const CritterHexView> met_cr) { return GeometryHelper::GetDistance(met_cr->GetHex(), hex) <= met_cr->GetMultihex(); })) {
            return true;
        }
        if (GeometryHelper::GetDistance(start_hex, hex) != multihex + 1) {
            return false;
        }

        auto blocker {FindPassBlocker(find_cr.as_ptr(), hex, 0, critter_way->LookAhead)};

        if (blocker && blocker->Resting) {
            vec_safe_add_unique_value(critter_way->MetBlockers, blocker->CritterId);
        }

        return blocker.has_value();
    }};

    auto is_trigger_hex {[this](mpos hex) -> bool { return std::ranges::any_of(_hexField->GetCellForReading(hex).Items, [](ptr<const ItemHexView> item) { return item->GetIsTrigger(); }); }};

    auto check_ground {[&](mpos hex) -> HexBlockResult {
        if (!_hexField->GetCellForReading(hex).MoveBlocked) {
            return HexBlockResult::Passable;
        }

        return gag_callback && CheckGagItem(hex, gag_callback) ? HexBlockResult::DeferGag : HexBlockResult::Blocked;
    }};

    input.CheckHex = [&](mpos hex) -> HexBlockResult {
        HexBlockResult ground {check_ground(hex)};

        if (ground != HexBlockResult::Passable) {
            return ground;
        }
        if (block_pass && is_closed_by_critter(hex)) {
            return HexBlockResult::Blocked;
        }

        for (auto cr : _hexField->GetCellForReading(hex).Critters) {
            if (cr->GetPathfindingObstacle() && find_cr != cr) {
                return HexBlockResult::DeferCritter;
            }
        }

        return HexBlockResult::Passable;
    };

    if (block_stop) {
        // A way led past its target must not set off a trigger nobody asked for. The hidden ones only the server knows,
        // so it cuts such a way itself
        bool trigger_end_allowed {is_trigger_hex(target_hex)};

        input.CheckGround = [&check_ground](mpos hex) -> HexBlockResult { return check_ground(hex); };
        input.CheckStop = [&, trigger_end_allowed](mpos hex) -> bool {
            if (!trigger_end_allowed && hex != start_hex && GeometryHelper::GetDistance(hex, input.ToHex) > input.Cut && is_trigger_hex(hex)) {
                return false;
            }

            return !FindStopBlocker(find_cr.as_ptr(), hex, critter_way->LookAhead).has_value();
        };
    }

    auto output {PathFinding::FindPath(input)};

    if (output.Result == FindPathOutput::ResultType::Ok) {
        target_hex = output.NewToHex;

        FindPathResult result {};
        result.DirSteps = std::move(output.Steps);
        result.ControlSteps = std::move(output.ControlSteps);
        result.EndHexOffset = output.EndHexOffset;
        return result;
    }

    if (output.Result == FindPathOutput::ResultType::AlreadyHere) {
        target_hex = output.NewToHex;
        return FindPathResult();
    }

    return std::nullopt;
}

bool MapView::CutPath(nptr<CritterHexView> cr, mpos start_hex, mpos& target_hex, int32_t cut)
{
    FO_VERIFY_AND_THROW(!cr || cr->GetMap() == this, "Critter belongs to a different map view");

    return !!FindPath(cr, start_hex, target_hex, cut);
}

auto MapView::TraceMoveWay(TraceDirectionInput input, nptr<const CritterHexView> cr, timespan look_ahead) const -> TraceDirectionOutput
{
    input.MapSize = _mapSize;

    input.CheckHex = [this, cr, look_ahead, start_hex = input.StartHex, first_step_ring = input.Multihex + 1](mpos hex) {
        if (_hexField->GetCellForReading(hex).MoveBlocked) {
            return HexBlockResult::Blocked;
        }
        if (cr && GeometryHelper::GetDistance(start_hex, hex) == first_step_ring && FindPassBlocker(cr.as_ptr(), hex, 0, look_ahead).has_value()) {
            return HexBlockResult::Blocked;
        }

        return HexBlockResult::Passable;
    };

    return PathFinding::TraceDirection(input);
}

void MapView::TraceBullet(mpos start_hex, mpos target_hex, int32_t dist, float32_t angle, nptr<vector<ptr<CritterHexView>>> critters, CritterFindType find_type, nptr<mpos> pre_block_hex, nptr<mpos> block_hex, nptr<vector<mpos>> hex_steps, bool check_shoot_blocks)
{
    int32_t check_dist {dist != 0 ? dist : GeometryHelper::GetDistance(start_hex, target_hex)};
    mpos next_hex {start_hex};
    mpos prev_hex {next_hex};

    LineTracer tracer {start_hex, target_hex, angle, _mapSize};

    for (int32_t i {0}; i < check_dist; i++) {
        if (!tracer.GetNextHex(next_hex).has_value()) {
            break;
        }

        if (check_shoot_blocks && _hexField->GetCellForReading(next_hex).ShootBlocked) {
            break;
        }

        if (hex_steps) {
            hex_steps->emplace_back(next_hex);
        }

        if (critters) {
            auto hex_critters {GetCrittersOnHex(next_hex, find_type)};

            for (ptr<CritterHexView> cr : hex_critters) {
                critters->emplace_back(cr);
            }
        }

        prev_hex = next_hex;
    }

    if (pre_block_hex) {
        *pre_block_hex = prev_hex;
    }
    if (block_hex) {
        *block_hex = next_hex;
    }
}

void MapView::InstantScrollTo(mpos center_hex)
{
    FO_VERIFY_AND_THROW(!_viewField.empty(), "Client map view-field is empty while scrolling to a center hex", GetId(), center_hex, _mapSize, _wVisible, _hVisible);

    _autoScrollActive = false;
    InstantScroll(GetScrollToHexCenter(center_hex, {}));
}

void MapView::RebuildMap()
{
    _rebuildMap = true;
}

void MapView::RebuildFog()
{
    for (auto& fog : _fogs | std::views::join) {
        fog->Shape.RequestRebuild();
    }
}

auto MapView::HasFogLayers() const noexcept -> bool
{
    return std::ranges::any_of(_fogs, [](const auto& fog_slot) { return !fog_slot.empty(); });
}

auto MapView::AddFog(nptr<CritterView> cr, DrawOrderType draw_order, nptr<RenderEffect> custom_flush_effect) -> ptr<FogLayer>
{
    auto hex_cr {cr.dyn_cast<CritterHexView>()};
    if (!hex_cr || hex_cr->GetMap() != this) {
        throw ScriptException("Fog critter is not a hex critter on this map");
    }

    auto fog {safe_alloc::make_refcounted<FogLayer>()};
    fog->DrawOrder = draw_order;
    fog->FollowCritter = true;
    fog->OriginCritterId = hex_cr->GetId();
    fog->CustomFlushEffect = custom_flush_effect;

    _fogs[static_cast<size_t>(draw_order)].emplace_back(fog);
    return fog;
}

auto MapView::AddFog(mpos hex, DrawOrderType draw_order, nptr<RenderEffect> custom_flush_effect) -> ptr<FogLayer>
{
    auto fog {safe_alloc::make_refcounted<FogLayer>()};
    fog->DrawOrder = draw_order;
    fog->FollowCritter = false;
    fog->OriginHex = hex;
    fog->CustomFlushEffect = custom_flush_effect;

    _fogs[static_cast<size_t>(draw_order)].emplace_back(fog);
    return fog;
}

auto MapView::AddMapSprite(ptr<const Sprite> spr, mpos hex, DrawOrderType draw_order, int8_t draw_order_sub_layer, ipos32 offset, nptr<const ipos32> poffset, nptr<const uint8_t> palpha, nptr<bool> callback) -> ptr<MapSprite>
{
    auto field {_hexField->GetCellForWriting(hex)};
    ptr<MapSprite> mspr {_mapSprites.AddSprite(draw_order, hex, //
        {(GameSettings::MAP_HEX_WIDTH / 2) + offset.x, (GameSettings::MAP_HEX_HEIGHT / 2) + offset.y}, &field->Offset, spr, nullptr, //
        poffset, nullptr, palpha, nullptr, callback, draw_order_sub_layer)};
    AddSpriteToChain(field, mspr);
    return mspr;
}

void MapView::OnScreenSizeChanged()
{
    FO_TRACE_ZONE(Map);

    if (_engine->Settings->View.MapDirectDraw) {
        isize32 window_size {GetApp()->MainWindow.GetSize()};

        SetScreenSize(window_size);

        if (_rtLight) {
            _engine->SprMngr.GetRtMngr().ResizeRenderTarget(_rtLight, window_size);
        }
    }

    RebuildMapNow();
}

void MapView::SetScreenSize(isize32 size)
{
    FO_TRACE_ZONE(Map);

    if (_screenSize == size) {
        return;
    }

    _screenSize = size;
    _viewSize = fsize32(_screenSize) / GetSpritesZoom();

    isize32 map_rt_size {CalculateMapRenderTargetSize()};
    auto& rt_mngr {_engine->SprMngr.GetRtMngr()};

    if (_rtMap) {
        rt_mngr.ResizeRenderTarget(_rtMap, map_rt_size);
    }
    if (_rtLight && !_engine->Settings->View.MapDirectDraw) {
        rt_mngr.ResizeRenderTarget(_rtLight, map_rt_size);
    }

    if (!_viewField.empty()) {
        auto chosen {_engine->GetMapChosen()};

        if (chosen && chosen->GetMap() == this) {
            InstantScrollTo(chosen->GetHex());
        }
    }

    RebuildMapNow();

    if (_viewArea) {
        InstantScroll({});
    }
}

void MapView::AddFastPid(hstring pid)
{
    FO_VERIFY_AND_THROW(_mapperMode, "Mapper mode is not selected");

    _fastPids.emplace(pid);
}

auto MapView::IsFastPid(hstring pid) const -> bool
{
    FO_VERIFY_AND_THROW(_mapperMode, "Mapper mode is not selected");

    return _fastPids.count(pid) != 0;
}

void MapView::ClearFastPids()
{
    FO_VERIFY_AND_THROW(_mapperMode, "Mapper mode is not selected");

    _fastPids.clear();
}

void MapView::AddIgnorePid(hstring pid)
{
    FO_VERIFY_AND_THROW(_mapperMode, "Mapper mode is not selected");
    _ignorePids.emplace(pid);
}

void MapView::SwitchIgnorePid(hstring pid)
{
    FO_VERIFY_AND_THROW(_mapperMode, "Mapper mode is not selected");

    if (_ignorePids.count(pid) != 0) {
        _ignorePids.erase(pid);
    }
    else {
        _ignorePids.emplace(pid);
    }
}

auto MapView::IsIgnorePid(hstring pid) const -> bool
{
    FO_VERIFY_AND_THROW(_mapperMode, "Mapper mode is not selected");

    return _ignorePids.count(pid) != 0;
}

void MapView::ClearIgnorePids()
{
    FO_VERIFY_AND_THROW(_mapperMode, "Mapper mode is not selected");

    _ignorePids.clear();
}

auto MapView::GenTempEntityId() -> ident_t
{
    FO_VERIFY_AND_THROW(_mapperMode, "Mapper mode is not selected");

    ident_t next_id {ident_t {(_workEntityId.underlying_value() + 1)}};

    while (_itemsMap.count(next_id) != 0 || _crittersMap.count(next_id) != 0) {
        next_id = ident_t {next_id.underlying_value() + 1};
    }

    _workEntityId = next_id;
    return next_id;
}

void MapView::SetHeaderExtraFields(map<string, string> fields)
{
    _headerExtraFields = std::move(fields);
}

auto MapView::SaveToText(string_view save_name) const -> string
{
    FO_TRACE_ZONE(Map);

    FO_VERIFY_AND_THROW(!save_name.empty(), "Map save name is empty");
    FO_VERIFY_AND_THROW(save_name.find('/') == string_view::npos && save_name.find('$') == string_view::npos, "Map save name must not contain a slash or dollar sign, they are reserved for nested section addressing", save_name);

    string fomap {};
    fomap.reserve(0x1000000); // 1mb

    auto fill_generic_section {[&fomap](string_view name, const map<string, string>& section) {
        fomap.append("[").append(name).append("]").append("\n");

        for (auto&& [key, value] : section) {
            fomap.append(key).append(" = ").append(value).append("\n");
        }

        fomap.append("\n");
    }};

    auto fill_item_section {[&fomap](string_view name, const map<string, string>& section) {
        fomap.append("[").append(name).append("]").append("\n");

        for (auto&& [key, value] : section) {
            if (key == "MultihexMesh") {
                auto hex_str {strex(value).split(' ')};
                FO_VERIFY_AND_THROW(hex_str.size() % 2 == 0, "Mapper item MultihexMesh field must contain x/y coordinate pairs", name, key, value, hex_str.size());
                fomap.append(key).append(" = ");

                for (size_t i {0}; i < hex_str.size(); i += 2) {
                    fomap.append(i == 0 ? "\\\n" : " \\\n");
                    fomap.append(" ").append(hex_str[i]).append(" ").append(hex_str[i + 1]);
                }
            }
            else {
                fomap.append(key).append(" = ").append(value);
            }

            fomap.append("\n");
        }

        fomap.append("\n");
    }};

    auto fill_critter {[&fill_generic_section](ptr<const CritterView> cr) {
        auto kv {cr->GetProperties()->SaveToText(cr->GetProto()->GetProperties())};
        kv["$Id"] = strex("{}", cr->GetId());
        kv["$Proto"] = cr->GetProto()->GetName();
        fill_generic_section("$Name/Critter", kv);
    }};

    auto fill_item {[&fill_item_section](ptr<const ItemView> item) {
        MapLoader::ValidateItemProperties(*item->GetProperties(), *item->GetProto()->GetProperties(), item->GetProto()->GetName(), item->GetId());
        auto kv {item->GetProperties()->SaveToText(item->GetProto()->GetProperties())};
        kv["$Id"] = strex("{}", item->GetId());
        kv["$Proto"] = item->GetProto()->GetName();
        fill_item_section("$Name/Item", kv);
    }};

    // Header
    auto proto_map_kv {GetProperties()->SaveToText(nullptr)};

    proto_map_kv["$Name"] = string(save_name);

    for (const auto& [key, value] : _headerExtraFields) {
        proto_map_kv.emplace(key, value);
    }

    fill_generic_section("ProtoMap", proto_map_kv);

    // Critters
    for (size_t i {0}; i < _critters.size(); i++) {
        auto cr {_critters[i].as_ptr()};
        fill_critter(cr);

        const_span<refcount_ptr<ItemView>> inv_items {cr->GetInvItems()};

        for (size_t j {0}; j < inv_items.size(); j++) {
            fill_item(inv_items[j]);
        }
    }

    // Items
    for (size_t i {0}; i < _items.size(); i++) {
        auto item {_items[i].as_ptr()};
        fill_item(item);

        const_span<refcount_ptr<ItemView>> inner_items {item->GetInnerItems()};

        for (size_t j {0}; j < inner_items.size(); j++) {
            fill_item(inner_items[j]);
        }
    }

    // Each section emits a separator; a standalone map ends at its final row
    fomap.pop_back();

    return fomap;
}

void MapView::SetDayColors(ucolor map_color, int32_t map_light_capacity, ucolor global_color, int32_t global_light_capacity)
{
    int32_t clamped_map_light_capacity {std::clamp(map_light_capacity, 0, LIGHT_CAPACITY_MAX)};
    int32_t clamped_global_light_capacity {std::clamp(global_light_capacity, 0, LIGHT_CAPACITY_MAX)};

    if (GetMapDayColor() != map_color) {
        SetMapDayColor(map_color);
        _needReapplyLights = true;
    }

    if (GetGlobalDayColor() != global_color) {
        SetGlobalDayColor(global_color);
        _needReapplyLights = _needReapplyLights || _globalLights != 0;
    }

    if (GetMapDayLightCapacity() != clamped_map_light_capacity) {
        SetMapDayLightCapacity(clamped_map_light_capacity);
        _needReapplyLights = true;
    }

    if (GetGlobalDayLightCapacity() != clamped_global_light_capacity) {
        SetGlobalDayLightCapacity(clamped_global_light_capacity);
        _needReapplyLights = _needReapplyLights || _globalLights != 0;
    }
}

FO_END_NAMESPACE
