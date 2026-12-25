// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Client.h"

#include "AngelScriptScripting.h"
#include "DefaultSprites.h"
#include "ManagedScripting.h"
#include "MetadataRegistration.h"
#include "Movement.h"
#include "NativeScripting.h"
#include "ParticleSprites.h"
#include "ResourceIndex.h"
#include "UpdateDescriptor.h"

FO_BEGIN_NAMESPACE

static auto DownscalePixels(const_span<ucolor> pixels, isize32 size, int32_t factor, isize32 result_size) -> vector<ucolor>;

static constexpr timespan FRAME_HEALTH_REPORT_INTERVAL {std::chrono::seconds {1}};

void ClientInitHook(ptr<ClientEngine>);

auto GetClientResourceIndexPath(const ClientSettings& settings) -> string
{
    vector<string> pack_dirs {GetClientPackDirs(settings)};

    // Beside the packs the updater writes, which is the writable overlay when there is one
    return strex(pack_dirs.back()).combine_path(RESOURCE_INDEX_FILE_NAME).str();
}

auto GetClientResources(const ClientSettings& settings) -> FileSystem
{
    FO_TRACE_ZONE(FileSystem);

    FileSystem resources {};
    vector<string> client_packs {settings.GetClientResourcePacks()};
    vector<string> pack_dirs {GetClientPackDirs(settings)};
    string index_path {GetClientResourceIndexPath(settings)};
    vector<string> indexed_packs {GetResourceIndexPackNames(client_packs)};
    bool index_mounted {false};

    // Embedded keeps its configured position
    if (settings.Common.Packaged && !indexed_packs.empty() && IsResourceIndexCurrent(index_path, pack_dirs, indexed_packs)) {
        unique_nptr<ResourceIndexSource> index {};

        try {
            index = safe_alloc::make_unique<ResourceIndexSource>(index_path, pack_dirs);
        }
        catch (const std::exception& ex) {
            logging::write(logging::type::warning, "Client resources: discarding invalid merged index {}, {}", index_path, ex.what());
            (void)fs::remove_file(index_path);
        }

        if (index) {
            size_t prefix_size {client_packs.size() - indexed_packs.size()};

            for (size_t i {0}; i < prefix_size; ++i) {
                AddClientPackSource(resources, settings, client_packs[i]);
            }

            resources.AddCustomSource(index.take_not_null());
            index_mounted = true;
        }
    }

    if (!index_mounted) {
        for (const string& pack : client_packs) {
            AddClientPackSource(resources, settings, pack);
        }
    }

    return resources;
}

ClientEngine::ClientEngine(ptr<GlobalSettings> settings, FileSystem&& resources, ptr<IAppWindow> window, ClientAgentRole agent_role) :
    BaseEngine(settings, std::move(resources), [&] { RegisterClientMetadata(this, &resources); }),
    EffectMngr(Settings, make_ptr(&Resources), window->GetRender()),
    SprMngr(Settings, window, make_ptr(&GameTime), make_ptr(&EffectMngr), make_ptr(&Hashes)),
    ResMngr(make_ptr(&Resources), make_ptr(&SprMngr), make_nptr(static_cast<const EngineMetadata*>(this))),
    CritterFrames(this),
    FontMngr(make_ptr(&SprMngr), make_ptr(&ResMngr)),
    AudioMngr(Settings, make_ptr(&Resources), window->GetAudio()),
    Cache(fs::make_writable_path(settings->Common.UserWritablePath, settings->Common.CachePath)),
    _conn(Settings, ClientConnection::ResourceMode::CommonForInterthread)
{
    FO_TRACE_ZONE(Engine);

    // Headless test clients still execute the normal draw pipeline, so dummy mode
    // must synthesize the full default effect set instead of the updater-only subset
    EffectMngr.LoadDefaultEffects();

    // Init sprite subsystems
    ResMngr.RegisterSpriteFactory(safe_alloc::make_unique<DefaultSpriteFactory>(&SprMngr, &ResMngr));
    ResMngr.RegisterSpriteFactory(safe_alloc::make_unique<ParticleSpriteFactory>(&SprMngr, &ResMngr, Settings, &EffectMngr, &GameTime, &Hashes));
#if FO_ENABLE_3D
    ResMngr.RegisterSpriteFactory(safe_alloc::make_unique<ModelSpriteFactory>(&SprMngr, &ResMngr, Settings, this, &EffectMngr, &GameTime, this));
#endif

    ResMngr.LoadDefaultSprites(*Settings);
    FontMngr.BindDefaultFont(true);
    AudioMngr.IndexFiles();

    MapEngineType<PlayerView>(EngineMetadata::GetBaseType(PlayerView::ENTITY_TYPE_NAME));
    MapEngineType<ItemView>(EngineMetadata::GetBaseType(ItemView::ENTITY_TYPE_NAME));
    MapEngineType<ItemHexView>(EngineMetadata::GetBaseType(ItemView::ENTITY_TYPE_NAME));
    MapEngineType<CritterView>(EngineMetadata::GetBaseType(CritterView::ENTITY_TYPE_NAME));
    MapEngineType<CritterHexView>(EngineMetadata::GetBaseType(CritterView::ENTITY_TYPE_NAME));
    MapEngineType<MapView>(EngineMetadata::GetBaseType(MapView::ENTITY_TYPE_NAME));
    MapEngineType<LocationView>(EngineMetadata::GetBaseType(LocationView::ENTITY_TYPE_NAME));

    MapScriptTypes(this);
#if FO_ANGELSCRIPT_SCRIPTING
    InitAngelScriptScripting(this, *settings, Resources);
#endif
#if FO_MANAGED_SCRIPTING
    InitManagedScripting(this, &Resources, fs::make_writable_path(Settings->Common.UserWritablePath, Settings->Common.CachePath));
#endif
#if FO_NATIVE_SCRIPTING
    InitNativeScripting(this, Settings, Resources, fs::make_writable_path(Settings->Common.UserWritablePath, Settings->Common.CachePath), "Client", GetLinkedNativeScriptLibrary("Client"));
#endif

    logging::write("Client compatibility version: {}", Settings->Network.CompatibilityVersion);

    string metadata_version {!Settings->Network.ForceMetadataVersion.empty() ? Settings->Network.ForceMetadataVersion : string(GetMetadataVersion())};
    _conn.SetMetadataVersion(metadata_version);
    logging::write("Client metadata version: {}", metadata_version);

    Hashes.set_resolve_hash_failure_handler([this](hstring::hash_t hash) FO_DEFERRED { HandleUnresolvedHash(hash); });

    _curLang = TextPack {&Hashes};
    _curLang.LoadFromResources(Resources, Settings->Client.Language);
    SetCurLangName(Settings->Client.Language);

    // Project hooks and scripts register their agent tools while the modules initialize; a viewer starts its own host later
#if FO_HAVE_AGENT_CLIENT
    if (agent_role == ClientAgentRole::Client) {
        CreateAgentHost("Client", static_cast<AgentScope>(FO_AGENT_CLIENT_SCOPES));
        RegisterClientAgentTools(true);
    }
#else
    // A host that is enabled but silently absent would leave agents waiting for an endpoint that never appears
    if (agent_role == ClientAgentRole::Client && Settings->Agent.Enabled) {
        throw AgentInterfaceException("Agent.Enabled is set, but this build does not compile the agent interface into the client role");
    }
#endif

    // Modules initialization
    ClientInitHook(this);

    InitModules();

    OnStart.Fire();

    // Connection handlers
    _conn.SetConnectHandler([this](ClientConnection::ConnectResult result) FO_DEFERRED { Net_OnConnect(result); });
    _conn.SetDisconnectHandler([this]() FO_DEFERRED { Net_OnDisconnect(); });
    _conn.AddMessageHandler(NetMessage::LoginSuccess, [this]() FO_DEFERRED { Net_OnLoginSuccess(); });
    _conn.AddMessageHandler(NetMessage::PlaceToGameComplete, [this]() FO_DEFERRED { Net_OnPlaceToGameComplete(); });
    _conn.AddMessageHandler(NetMessage::AddCritter, [this]() FO_DEFERRED { Net_OnAddCritter(); });
    _conn.AddMessageHandler(NetMessage::RemoveCritter, [this]() FO_DEFERRED { Net_OnRemoveCritter(); });
    _conn.AddMessageHandler(NetMessage::CritterVisibilityMode, [this]() FO_DEFERRED { Net_OnCritterVisibilityMode(); });
    _conn.AddMessageHandler(NetMessage::CritterMoveItem, [this]() FO_DEFERRED { Net_OnCritterMoveItem(); });
    _conn.AddMessageHandler(NetMessage::CritterTeleport, [this]() FO_DEFERRED { Net_OnCritterTeleport(); });
    _conn.AddMessageHandler(NetMessage::CritterMove, [this]() FO_DEFERRED { Net_OnCritterMove(); });
    _conn.AddMessageHandler(NetMessage::CritterMoveSpeed, [this]() FO_DEFERRED { Net_OnCritterMoveSpeed(); });
    _conn.AddMessageHandler(NetMessage::CritterDir, [this]() FO_DEFERRED { Net_OnCritterDir(); });
    _conn.AddMessageHandler(NetMessage::CritterPos, [this]() FO_DEFERRED { Net_OnCritterPos(); });
    _conn.AddMessageHandler(NetMessage::CritterMoveLease, [this]() FO_DEFERRED { Net_OnCritterMoveLease(); });
    _conn.AddMessageHandler(NetMessage::CritterAttachments, [this]() FO_DEFERRED { Net_OnCritterAttachments(); });
    _conn.AddMessageHandler(NetMessage::Property, [this]() FO_DEFERRED { Net_OnProperty(); });
    _conn.AddMessageHandler(NetMessage::InfoMessage, [this]() FO_DEFERRED { Net_OnInfoMessage(); });
    _conn.AddMessageHandler(NetMessage::ChosenAddItem, [this]() FO_DEFERRED { Net_OnChosenAddItem(); });
    _conn.AddMessageHandler(NetMessage::ChosenRemoveItem, [this]() FO_DEFERRED { Net_OnChosenRemoveItem(); });
    _conn.AddMessageHandler(NetMessage::TimeSync, [this]() FO_DEFERRED { Net_OnTimeSync(); });
    _conn.AddMessageHandler(NetMessage::ViewMap, [this]() FO_DEFERRED { Net_OnViewMap(); });
    _conn.AddMessageHandler(NetMessage::LoadMap, [this]() FO_DEFERRED { Net_OnLoadMap(); });
    _conn.AddMessageHandler(NetMessage::SomeItems, [this]() FO_DEFERRED { Net_OnSomeItems(); });
    _conn.AddMessageHandler(NetMessage::RemoteCall, [this]() FO_DEFERRED { Net_OnRemoteCall(); });
    _conn.AddMessageHandler(NetMessage::AddItemOnMap, [this]() FO_DEFERRED { Net_OnAddItemOnMap(); });
    _conn.AddMessageHandler(NetMessage::RemoveItemFromMap, [this]() FO_DEFERRED { Net_OnRemoveItemFromMap(); });
    _conn.AddMessageHandler(NetMessage::InitData, [this]() FO_DEFERRED { Net_OnInitData(); });
    _conn.AddMessageHandler(NetMessage::AddCustomEntity, [this]() FO_DEFERRED { Net_OnAddCustomEntity(); });
    _conn.AddMessageHandler(NetMessage::RemoveCustomEntity, [this]() FO_DEFERRED { Net_OnRemoveCustomEntity(); });
    _conn.AddMessageHandler(NetMessage::HashList, [this]() FO_DEFERRED { Net_OnHashList(); });
    _conn.AddMessageHandler(NetMessage::TextList, [this]() FO_DEFERRED { Net_OnTextList(); });

    // Properties that sending to clients
    {
        auto wrap_post_setter {[this](void (ClientEngine::*callback)(ptr<Entity>, ptr<const Property>)) -> PropertyPostSetCallback {
            return [this, callback](nptr<Entity> entity, ptr<const Property> prop) FO_DEFERRED {
                FO_VERIFY_AND_THROW(entity, "Property owner entity is null");
                (this->*callback)(entity, prop);
            };
        }};

        auto set_send_callbacks {[&wrap_post_setter](nptr<const PropertyRegistrar> registrar, void (ClientEngine::*callback)(ptr<Entity>, ptr<const Property>)) {
            FO_VERIFY_AND_THROW(registrar, "Missing property registrar");

            for (size_t i {1}; i < registrar->GetPropertiesCount(); i++) {
                auto prop {registrar->GetPropertyByIndex(numeric_cast<int32_t>(i))};
                FO_VERIFY_AND_THROW(prop, "Missing property by index");

                if (!prop->IsModifiableByClient() && !prop->IsModifiableByAnyClient()) {
                    continue;
                }

                prop->AddPostSetter(wrap_post_setter(callback));
            }
        }};

        set_send_callbacks(GetPropertyRegistrar(GameProperties::ENTITY_TYPE_NAME), &ClientEngine::OnSendGlobalValue);
        set_send_callbacks(GetPropertyRegistrar(PlayerProperties::ENTITY_TYPE_NAME), &ClientEngine::OnSendPlayerValue);
        set_send_callbacks(GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME), &ClientEngine::OnSendItemValue);
        set_send_callbacks(GetPropertyRegistrar(CritterProperties::ENTITY_TYPE_NAME), &ClientEngine::OnSendCritterValue);
        set_send_callbacks(GetPropertyRegistrar(MapProperties::ENTITY_TYPE_NAME), &ClientEngine::OnSendMapValue);
        set_send_callbacks(GetPropertyRegistrar(LocationProperties::ENTITY_TYPE_NAME), &ClientEngine::OnSendLocationValue);
    }

    // Properties with custom behaviours
    {
        auto wrap_post_setter {[this](void (ClientEngine::*callback)(ptr<Entity>, ptr<const Property>)) -> PropertyPostSetCallback {
            return [this, callback](nptr<Entity> entity, ptr<const Property> prop) FO_DEFERRED {
                FO_VERIFY_AND_THROW(entity, "Property owner entity is null");
                (this->*callback)(entity, prop);
            };
        }};

        auto set_callback {[](nptr<const PropertyRegistrar> registrar, int32_t prop_index, PropertyPostSetCallback callback) {
            FO_VERIFY_AND_THROW(registrar, "Missing property registrar");

            auto prop {registrar->GetPropertyByIndex(prop_index)};
            FO_VERIFY_AND_THROW(prop, "Missing property by index");
            prop->AddPostSetter(std::move(callback));
        }};

        set_callback(GetPropertyRegistrar(MapProperties::ENTITY_TYPE_NAME), MapView::RemovedStaticItemIds_RegIndex, wrap_post_setter(&ClientEngine::OnSetMapRemovedStaticItems));
        set_callback(GetPropertyRegistrar(CritterProperties::ENTITY_TYPE_NAME), CritterView::LookDistance_RegIndex, wrap_post_setter(&ClientEngine::OnSetCritterLookDistance));
        set_callback(GetPropertyRegistrar(CritterProperties::ENTITY_TYPE_NAME), CritterView::ModelName_RegIndex, wrap_post_setter(&ClientEngine::OnSetCritterModelName));
        set_callback(GetPropertyRegistrar(CritterProperties::ENTITY_TYPE_NAME), CritterView::HideSprite_RegIndex, wrap_post_setter(&ClientEngine::OnSetCritterHideSprite));
        set_callback(GetPropertyRegistrar(CritterProperties::ENTITY_TYPE_NAME), CritterView::Elevation_RegIndex, wrap_post_setter(&ClientEngine::OnSetCritterElevation));
        set_callback(GetPropertyRegistrar(CritterProperties::ENTITY_TYPE_NAME), CritterView::DrawFlatten_RegIndex, wrap_post_setter(&ClientEngine::OnSetCritterDrawFlatten));
        set_callback(GetPropertyRegistrar(CritterProperties::ENTITY_TYPE_NAME), CritterView::VisualOffset_RegIndex, wrap_post_setter(&ClientEngine::OnSetCritterVisualOffset));
        set_callback(GetPropertyRegistrar(CritterProperties::ENTITY_TYPE_NAME), CritterView::LightSource_RegIndex, wrap_post_setter(&ClientEngine::OnSetCritterLight));
        set_callback(GetPropertyRegistrar(CritterProperties::ENTITY_TYPE_NAME), CritterView::LightIntensity_RegIndex, wrap_post_setter(&ClientEngine::OnSetCritterLight));
        set_callback(GetPropertyRegistrar(CritterProperties::ENTITY_TYPE_NAME), CritterView::LightDistance_RegIndex, wrap_post_setter(&ClientEngine::OnSetCritterLight));
        set_callback(GetPropertyRegistrar(CritterProperties::ENTITY_TYPE_NAME), CritterView::LightFlags_RegIndex, wrap_post_setter(&ClientEngine::OnSetCritterLight));
        set_callback(GetPropertyRegistrar(CritterProperties::ENTITY_TYPE_NAME), CritterView::LightColor_RegIndex, wrap_post_setter(&ClientEngine::OnSetCritterLight));
        set_callback(GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME), ItemView::Colorize_RegIndex, wrap_post_setter(&ClientEngine::OnSetItemFlags));
        set_callback(GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME), ItemView::ColorizeColor_RegIndex, wrap_post_setter(&ClientEngine::OnSetItemFlags));
        set_callback(GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME), ItemView::ShootThru_RegIndex, wrap_post_setter(&ClientEngine::OnSetItemFlags));
        set_callback(GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME), ItemView::LightThru_RegIndex, wrap_post_setter(&ClientEngine::OnSetItemFlags));
        set_callback(GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME), ItemView::NoBlock_RegIndex, wrap_post_setter(&ClientEngine::OnSetItemFlags));
        set_callback(GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME), ItemView::LightSource_RegIndex, wrap_post_setter(&ClientEngine::OnSetItemSomeLight));
        set_callback(GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME), ItemView::LightIntensity_RegIndex, wrap_post_setter(&ClientEngine::OnSetItemSomeLight));
        set_callback(GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME), ItemView::LightDistance_RegIndex, wrap_post_setter(&ClientEngine::OnSetItemSomeLight));
        set_callback(GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME), ItemView::LightFlags_RegIndex, wrap_post_setter(&ClientEngine::OnSetItemSomeLight));
        set_callback(GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME), ItemView::LightColor_RegIndex, wrap_post_setter(&ClientEngine::OnSetItemSomeLight));
        set_callback(GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME), ItemView::PicMap_RegIndex, wrap_post_setter(&ClientEngine::OnSetItemPicMap));
        set_callback(GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME), ItemView::Offset_RegIndex, wrap_post_setter(&ClientEngine::OnSetItemOffsetCoords));
        set_callback(GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME), ItemView::DrawOrderSubLayer_RegIndex, wrap_post_setter(&ClientEngine::OnSetItemDrawOrderSubLayer));
        set_callback(GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME), ItemView::HideSprite_RegIndex, wrap_post_setter(&ClientEngine::OnSetItemHideSprite));
        set_callback(GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME), ItemView::Elevation_RegIndex, wrap_post_setter(&ClientEngine::OnSetItemElevation));
        set_callback(GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME), ItemView::SpriteEffect_RegIndex, wrap_post_setter(&ClientEngine::OnSetItemSpriteEffect));
    }

    _eventUnsubscriber += (*window->GetOnScreenSizeChanged()) += [this]() FO_DEFERRED { OnScreenSizeChanged.Fire(); };

    VerifyInboundRemoteCallLimits();

#if FO_HAVE_AGENT_CLIENT
    StartAgentHost();
#endif

    FinishStartingUp();
}

ClientEngine::ClientEngine(ptr<GlobalSettings> settings, FileSystem&& resources, ptr<IAppWindow> window, const MetadataRegistrar& mapper_registrar) :
    BaseEngine(settings, std::move(resources), mapper_registrar),
    EffectMngr(Settings, make_ptr(&Resources), window->GetRender()),
    SprMngr(Settings, window, make_ptr(&GameTime), make_ptr(&EffectMngr), make_ptr(&Hashes)),
    ResMngr(make_ptr(&Resources), make_ptr(&SprMngr), make_nptr(static_cast<const EngineMetadata*>(this))),
    CritterFrames(this),
    FontMngr(make_ptr(&SprMngr), make_ptr(&ResMngr)),
    AudioMngr(Settings, make_ptr(&Resources), window->GetAudio()),
    Cache(fs::make_writable_path(settings->Common.UserWritablePath, settings->Common.CachePath)),
    _conn(Settings, ClientConnection::ResourceMode::CommonForInterthread)
{
    auto registrar {GetPropertyRegistrar(CritterProperties::ENTITY_TYPE_NAME)};
    FO_VERIFY_AND_THROW(registrar, "Missing property registrar");

    auto prop {registrar->GetPropertyByIndex(CritterView::DrawFlatten_RegIndex)};
    FO_VERIFY_AND_THROW(prop, "Missing property by index");

    prop->AddPostSetter([this](nptr<Entity> entity, ptr<const Property> changed_prop) FO_DEFERRED {
        FO_VERIFY_AND_THROW(entity, "Property owner entity is null");

        OnSetCritterDrawFlatten(entity, changed_prop);
    });

    // The mapper body registers its tools while its modules initialize and starts the host when it is running
#if FO_HAVE_AGENT_MAPPER
    CreateAgentHost("Mapper", static_cast<AgentScope>(FO_AGENT_MAPPER_SCOPES));
    RegisterClientAgentTools(false);
#else
    if (Settings->Agent.Enabled) {
        throw AgentInterfaceException("Agent.Enabled is set, but this build does not compile the agent interface into the mapper role");
    }
#endif

    // Start-up is not finished here: the mapper builds on this constructor and keeps coming up through
    // its own body, so MapperEngine is what declares itself running
}

ClientEngine::~ClientEngine()
{
    // Every client entity borrows this engine (property registrars, protos, hashes, resource views), so one that outlives it dangles;
    // the script references and the view hierarchy are gone by now, so a non-zero count is a reference that was never given back
    int32_t live_entities {_liveEntityCount.load(std::memory_order_acquire)};
    FO_VERIFY_AND_CONTINUE(live_entities == 0, "Client entities outlived the client engine", live_entities);
}

void ClientEngine::Shutdown()
{
    FO_TRACE_ZONE(Engine);

    Disconnect();

    OnFinish.Fire();

    ProcessDeferredTeardown();

#if FO_HAVE_AGENT_CLIENT
    _agentHost.reset();
#endif

    _eventUnsubscriber.Unsubscribe();

    UnsubscribeAllEvents();
    ClearAllTimeEvents();

    TimeEventMngr.ClearTimeEvents();

    _conn.SetConnectHandler(nullptr);
    _conn.SetDisconnectHandler(nullptr);
    _conn.Disconnect();

    SprMngr.GetRender().SetRenderTarget(nullptr);
    SprMngr.UnsubscribeWindowEvents();
    ResMngr.UnsubscribeEvents();

    _chosen.reset();

    DestroyDepartedMap();

    if (_curMap) {
        auto map {GetCurMap()};
        FO_VERIFY_AND_THROW(map, "Map is null");
        map->DestroySelf();
        _curMap.reset();
    }

    if (_curLocation) {
        auto location {GetCurLocation()};
        FO_VERIFY_AND_THROW(location, "Location is null");
        location->DestroySelf();
        _curLocation.reset();
    }

    if (_curPlayer) {
        auto player {GetCurPlayer()};
        FO_VERIFY_AND_THROW(player, "Player is null");
        player->DestroySelf();
        _curPlayer.reset();
    }

    for (size_t i {0}; i < _offMapCritters.size(); i++) {
        _offMapCritters[i]->DestroySelf();
    }

    _offMapCritters.clear();
    _scheduledCallbacks.clear();

    DestroyInnerEntities();

    // Property callbacks of the teardown above may still have deferred removals
    ProcessDeferredTeardown();

    ShutdownBackends();

    FO_VERIFY_AND_THROW(GetRefCount() == 1, "Client engine still has external references after shutdown", GetRefCount());
}

void ClientEngine::ScheduleDelayedCallback(timespan delay, function<void()> body)
{
    nanotime fire_time {GameTime.GetFrameTime() + delay};
    auto pos {std::ranges::lower_bound(_scheduledCallbacks, fire_time, {}, &ScheduledCallback::FireTime)};
    _scheduledCallbacks.insert(pos, ScheduledCallback {.FireTime = fire_time, .Body = std::move(body)});
}

void ClientEngine::ProcessScheduledCallbacks()
{
    FO_TRACE_ZONE(Engine);

    // Execute only callbacks that were due when this pass began
    nanotime now {GameTime.GetFrameTime()};
    auto due_end {std::ranges::upper_bound(_scheduledCallbacks, now, {}, &ScheduledCallback::FireTime)};
    size_t due_count {numeric_cast<size_t>(std::distance(_scheduledCallbacks.begin(), due_end))};
    vector<function<void()>> callbacks {};
    callbacks.reserve(due_count);

    for (auto it {_scheduledCallbacks.begin()}; it != due_end; ++it) {
        callbacks.emplace_back(std::move(it->Body));
    }

    _scheduledCallbacks.erase(_scheduledCallbacks.begin(), due_end);

    for (auto& body : callbacks) {
        try {
            body();
        }
        catch (const std::exception& ex) {
            exceptions::report_and_continue(ex);
        }
    }
}

void ClientEngine::DeferTeardown(function<void()> teardown)
{
    _deferredTeardown.emplace_back(std::move(teardown));
}

void ClientEngine::ProcessDeferredTeardown()
{
    FO_TRACE_ZONE(Entity);

    // Teardown runs property callbacks and events, and what their scripts defer in turn runs in the same pass
    while (!_deferredTeardown.empty()) {
        vector<function<void()>> teardowns {};
        teardowns.swap(_deferredTeardown);

        for (auto& teardown : teardowns) {
            try {
                teardown();
            }
            catch (const std::exception& ex) {
                exceptions::report_and_continue(ex);
            }
        }
    }
}

auto ClientEngine::ResolveCritterAnimationSprite(hstring model_name, CritterStateAnim state_anim, CritterActionAnim action_anim) -> shared_ptr<SpriteSheet>
{
    uint32_t spr_id {0};
    auto release_handle {scope_exit([&]() noexcept { safe_call([&] { AnimFree(spr_id); }); })};

    if (OnCritterAnimationSprite.Fire(model_name, state_anim, action_anim, spr_id) != EventResult::ContinueChain || spr_id == 0) {
        return nullptr;
    }

    auto sprite {AnimGetSpr(spr_id)};
    FO_VERIFY_AND_THROW(sprite, "Animation resolver returned an unknown sprite handle", spr_id);

    auto sprite_sheet {sprite->MakeCopy().dyn_cast<SpriteSheet>()};
    FO_VERIFY_AND_THROW(sprite_sheet, "Animation resolver must return a sprite sheet", spr_id);

    return sprite_sheet;
}

auto ClientEngine::ResolveCritterAnimationSubstitute(hstring base_model_name, CritterStateAnim base_state_anim, CritterActionAnim base_action_anim, hstring& model_name, CritterStateAnim& state_anim, CritterActionAnim& action_anim) -> bool
{
    return OnCritterAnimationSubstitute.Fire(base_model_name, base_state_anim, base_action_anim, model_name, state_anim, action_anim) == EventResult::ContinueChain;
}

auto ClientEngine::IsConnecting() const noexcept -> bool
{
    return _conn.IsConnecting();
}

auto ClientEngine::IsConnected() const noexcept -> bool
{
    return _conn.IsConnected();
}

auto ClientEngine::GetChosen() noexcept -> nptr<CritterView>
{
    if (_chosen) {
        if (_chosen->IsDestroyed()) {
            _chosen.reset();
        }
    }

    return _chosen;
}

auto ClientEngine::GetMapChosen() noexcept -> nptr<CritterHexView>
{
    auto chosen {GetChosen()};

    if (!chosen) {
        return nullptr;
    }

    return chosen.dyn_cast<CritterHexView>();
}

auto ClientEngine::GetOffMapCritter(ident_t cr_id) -> nptr<CritterView>
{
    for (size_t i {0}; i < _offMapCritters.size(); i++) {
        auto cr {_offMapCritters[i].as_ptr()};

        if (cr->GetId() == cr_id) {
            return cr;
        }
    }

    return nullptr;
}

void ClientEngine::MainLoop()
{
    FO_TRACE_ZONE(Engine);

    FrameAdvance();

#if FO_TRACE_ENABLED
    TracyPlot("Client FPS", numeric_cast<int64_t>(GameTime.GetFramesPerSecond()));
#endif

    if (Settings->Network.MoveSyncTrace) {
        TraceFrameHealth();
    }

    ProcessDeferredTeardown();

    // Network
    if (_connectionRequest && !_conn.IsConnecting() && !_conn.IsConnected()) {
        OnConnecting.Fire();
        _conn.Connect();
    }

    if (_conn.IsConnected() && GetCurLangName() != _reportedLangName) {
        Net_SendLanguage();
    }

    nanotime network_start {nanotime::now()};
    bool arriving {_mapArriving};

    if (arriving) {
        ContinueMapArrival();
    }

    _conn.Process();

    _mapArrivalFrameWork = arriving || _mapArriving ? nanotime::now() - network_start : timespan {};
    ProcessInputEvents();
    ProcessScheduledCallbacks();
    TimeEventMngr.ProcessTimeEvents();

    // Reporting an overrun is itself a script call that can overrun, so a record produced here simply arrives
    // on the next frame instead of recursing
    for (const ScriptOverrunRecord& overrun : TakeScriptOverruns()) {
        OnScriptOverrun.Fire(overrun.Entry, overrun.MaxExecution, overrun.MaxLockWait, overrun.Count);
    }

#if FO_HAVE_AGENT_CLIENT
    if (_agentHost) {
        _agentHost->DispatchMainLoop();
    }
#endif

    OnLoop.Fire();

    if (_curMap) {
        auto map {GetCurMap()};
        FO_VERIFY_AND_THROW(map, "Map is null");
        map->Process();
    }

    // The departed map lives until the next one has had its time to take over
    if (_departedMap && _departedMapReleaseTime && GameTime.GetFrameTime() >= _departedMapReleaseTime.value()) {
        DestroyDepartedMap();
    }

    if (_departedMap) {
        auto departed {GetDepartedMap()};
        FO_VERIFY_AND_THROW(departed, "Departed map is null");
        departed->Process();
    }

    ProcessDirectMove();
    ProcessCritterInWay();

    bool manual_scrolling {false};

    if (_curMap) {
        auto map {GetCurMap()};
        FO_VERIFY_AND_THROW(map, "Map is null");
        manual_scrolling = map->IsManualScrolling();
    }

    SprMngr.GetWindow()->GrabInput(manual_scrolling || MouseGrabRequested);

    // Render
    EffectMngr.UpdateEffects(GameTime);
    FontMngr.FrameUpdate();

    {
        // An abandoned frame still holds the scene render target, and Application::EndFrame requires none bound —
        // without this release a recoverable draw failure escalates into a shutdown
        auto abort_scene_on_fail {scope_fail([this]() noexcept {
            SprMngr.AbortScene();
            ReleaseAbandonedOffscreenSurfaces();
        })};

        SprMngr.BeginScene();

        // Make dirty offscreen surfaces
        if (!PreDirtyOffscreenSurfaces.empty()) {
            DirtyOffscreenSurfaces.insert(DirtyOffscreenSurfaces.end(), PreDirtyOffscreenSurfaces.begin(), PreDirtyOffscreenSurfaces.end());
            PreDirtyOffscreenSurfaces.clear();
        }

        CanDrawInScripts = true;
        auto restore_draw_scope {scope_exit([this]() noexcept { CanDrawInScripts = false; })};

        OnRenderIface.Fire();

        // A script that throws between activating and presenting a surface leaves it bound, and BeginScene clears the
        // render-target stack but not this list — an abandoned surface would fail EndScene on every following frame
        ReleaseAbandonedOffscreenSurfaces();

        ProcessVideo();

        SprMngr.EndScene();
        abort_scene_on_fail.release();
    }
}

auto ClientEngine::CaptureScreen(int32_t max_side, isize32& size) -> vector<ucolor>
{
    FO_TRACE_ZONE(Engine);

    auto main_rt {SprMngr.GetMainRenderTarget()};

    if (!main_rt) {
        throw GenericException("SpriteManager has no main render target (FO_DIRECT_SPRITES_DRAW build?)");
    }

    return CaptureTexture(main_rt->GetTexture(), max_side, size);
}

auto ClientEngine::CaptureTexture(ptr<const RenderTexture> texture, int32_t max_side, isize32& size) const -> vector<ucolor>
{
    FO_TRACE_ZONE(Engine);

    if (max_side < 0) {
        throw GenericException("Negative capture side limit", max_side);
    }

    isize32 texture_size {texture->Size};
    auto pixels {texture->GetTextureRegion({0, 0}, texture_size)};

    if (texture->FlippedHeight) {
        auto width {numeric_cast<size_t>(texture_size.width)};

        if (width != 0) {
            vector<ucolor> row_buf {vector<ucolor>(width)};
            size_t row_bytes {width * sizeof(ucolor)};

            auto row_buf_data {make_nptr(row_buf.data())};
            FO_VERIFY_AND_THROW(row_buf_data, "Row buffer data is null");
            auto pixels_data {make_nptr(pixels.data())};
            FO_VERIFY_AND_THROW(pixels_data, "Pixel data is null");

            for (int32_t y {0}; y < texture_size.height / 2; y++) {
                auto top {numeric_cast<size_t>(y) * width};
                auto bottom {numeric_cast<size_t>(texture_size.height - 1 - y) * width};
                memory::copy(row_buf_data, pixels_data.get() + top, row_bytes);
                memory::copy(pixels_data.get() + top, pixels_data.get() + bottom, row_bytes);
                memory::copy(pixels_data.get() + bottom, row_buf_data, row_bytes);
            }
        }
    }

    int32_t longest_side {std::max(texture_size.width, texture_size.height)};

    if (max_side != 0 && longest_side > max_side) {
        int32_t factor {(longest_side + max_side - 1) / max_side};
        isize32 scaled_size {(texture_size.width + factor - 1) / factor, (texture_size.height + factor - 1) / factor};
        size = scaled_size;
        return DownscalePixels(pixels, texture_size, factor, scaled_size);
    }

    size = texture_size;
    return pixels;
}

void ClientEngine::ProcessInputEvents()
{
    FO_TRACE_ZONE(Engine);

    auto input {SprMngr.GetInput()};

    if (SprMngr.IsWindowFocused()) {
        InputEvent ev {};

        while (input->PollEvent(ev)) {
            ProcessInputEvent(ev);
        }
    }
    else {
        MousePos = input->GetMousePosition();

        OnInputLost.Fire();
    }

    if (HasForcedMousePos) {
        MousePos = ForcedMousePos;
    }
}

void ClientEngine::ProcessInputEvent(const InputEvent& ev)
{
    if (_video && !_video->Clip.IsStopped() && _videoCanInterrupt) {
        if (ev.Type == InputEvent::EventType::KeyDownEvent || ev.Type == InputEvent::EventType::MouseDownEvent || ev.Type == InputEvent::EventType::TouchDownEvent || ev.Type == InputEvent::EventType::TouchMoveEvent || ev.Type == InputEvent::EventType::TouchUpEvent || ev.Type == InputEvent::EventType::TouchTapEvent || ev.Type == InputEvent::EventType::TouchDoubleTapEvent || ev.Type == InputEvent::EventType::TouchScrollEvent || ev.Type == InputEvent::EventType::TouchZoomEvent) {
            _video->Clip.Stop();
        }
    }

    if (ev.Type == InputEvent::EventType::KeyDownEvent) {
        auto key_code {ev.KeyDown.Code};
        // Windows turns Alt+numpad into an OS text-input event whose payload can be a bare C0 control character
        string key_text {};
        key_text.reserve(ev.KeyDown.Text.length());

        for (char ch : ev.KeyDown.Text) {
            uint8_t code {static_cast<uint8_t>(ch)};

            if (code >= 0x20 && code != 0x7F) {
                key_text += ch;
            }
        }

        // Text event that carried nothing but control characters has no payload left to deliver
        if (key_code != KeyCode::Text || !key_text.empty() || ev.KeyDown.Text.empty()) {
            OnKeyDown.Fire(key_code, key_text);
        }
    }
    else if (ev.Type == InputEvent::EventType::KeyUpEvent) {
        auto key_code {ev.KeyUp.Code};

        OnKeyUp.Fire(key_code);
    }
    else if (ev.Type == InputEvent::EventType::MouseMoveEvent) {
        MousePos = {ev.MouseMove.MouseX, ev.MouseMove.MouseY};

        OnMouseMove.Fire({ev.MouseMove.DeltaX, ev.MouseMove.DeltaY});
    }
    else if (ev.Type == InputEvent::EventType::MouseDownEvent) {
        OnMouseDown.Fire(ev.MouseDown.Button);
    }
    else if (ev.Type == InputEvent::EventType::MouseUpEvent) {
        OnMouseUp.Fire(ev.MouseUp.Button);
    }
    else if (ev.Type == InputEvent::EventType::MouseWheelEvent) {
        if (ev.MouseWheel.Delta > 0) {
            OnMouseDown.Fire(MouseButton::WheelUp);
            OnMouseUp.Fire(MouseButton::WheelUp);
        }
        else {
            OnMouseDown.Fire(MouseButton::WheelDown);
            OnMouseUp.Fire(MouseButton::WheelDown);
        }
    }
    else if (ev.Type == InputEvent::EventType::TouchDownEvent) {
        MousePos = {ev.TouchDown.TouchX, ev.TouchDown.TouchY};

        OnTouchDown.Fire(ev.TouchDown.FingerId, MousePos);
    }
    else if (ev.Type == InputEvent::EventType::TouchMoveEvent) {
        MousePos = {ev.TouchMove.TouchX, ev.TouchMove.TouchY};

        OnTouchMove.Fire(ev.TouchMove.FingerId, MousePos, {ev.TouchMove.DeltaX, ev.TouchMove.DeltaY});
    }
    else if (ev.Type == InputEvent::EventType::TouchUpEvent) {
        MousePos = {ev.TouchUp.TouchX, ev.TouchUp.TouchY};

        OnTouchUp.Fire(ev.TouchUp.FingerId, MousePos);
    }
    else if (ev.Type == InputEvent::EventType::TouchTapEvent) {
        MousePos = {ev.TouchTap.TouchX, ev.TouchTap.TouchY};

        OnTouchTap.Fire(MousePos);
    }
    else if (ev.Type == InputEvent::EventType::TouchDoubleTapEvent) {
        MousePos = {ev.TouchDoubleTap.TouchX, ev.TouchDoubleTap.TouchY};

        OnTouchDoubleTap.Fire(MousePos);
    }
    else if (ev.Type == InputEvent::EventType::TouchScrollEvent) {
        MousePos = {ev.TouchScroll.TouchX, ev.TouchScroll.TouchY};

        OnTouchScroll.Fire(MousePos, {ev.TouchScroll.DeltaX, ev.TouchScroll.DeltaY});
    }
    else if (ev.Type == InputEvent::EventType::TouchZoomEvent) {
        MousePos = {ev.TouchZoom.TouchX, ev.TouchZoom.TouchY};

        OnTouchZoom.Fire(MousePos, ev.TouchZoom.Factor);
    }
}

void ClientEngine::Net_OnConnect(ClientConnection::ConnectResult result)
{
    FO_TRACE_ZONE(Engine);

    if (result == ClientConnection::ConnectResult::Success) {
        FO_VERIFY_AND_THROW(!_curPlayer, "Cur player is already set");
        _curPlayer = safe_alloc::make_refcounted<PlayerView>(this, ident_t {});
        _seenMoveCorrection = 0;
        Net_SendLanguage();
        OnConnected.Fire();
    }
    else if (result == ClientConnection::ConnectResult::CompatibilityOutdated) {
        throw ResourcesOutdatedException("Binary outdated");
    }
    else if (result == ClientConnection::ConnectResult::MetadataOutdated) {
        throw ResourcesOutdatedException("Client metadata does not match the server", GetMetadataVersion(), _conn.GetServerMetadataVersion());
    }
    else if (result == ClientConnection::ConnectResult::UpdaterOutdated) {
        throw ResourcesOutdatedException("Updater outdated");
    }
    else {
        _connectionRequest = false;
        OnConnectingFailed.Fire();
    }
}

void ClientEngine::Net_OnDisconnect()
{
    FO_TRACE_ZONE(Engine);

    UnloadMap(false);

    if (_curPlayer) {
        auto player {GetCurPlayer()};
        FO_VERIFY_AND_THROW(player, "Player is null");
        player->DestroySelf();
        _curPlayer.reset();
    }

    DestroyInnerEntities();

    // The next connection delivers its texts anew
    _deliveredTexts.Clear();

    _connectionRequest = false;
    OnDisconnected.Fire();
}

void ClientEngine::HandleOutboundRemoteCall(hstring name, ptr<Entity> caller, const_span<uint8_t> data, RemoteCallAudience audience)
{
    ignore_unused(caller);

    FO_VERIFY_AND_THROW(audience == RemoteCallAudience::Owner, "Client remote calls go to the server only", name);
    FO_VERIFY_AND_THROW(_conn.IsConnected(), "Remote call requires an established client connection", name);

    _conn.OutBuf->StartMsg(NetMessage::RemoteCall);
    _conn.OutBuf->Write<hstring>(name);
    _conn.OutBuf->Write<int32_t>(numeric_cast<int32_t>(data.size()));
    _conn.OutBuf->Push(data);
    _conn.OutBuf->EndMsg();
}

// The server delivers the texts of its own collections in the language this client reads
void ClientEngine::Net_SendLanguage()
{
    _conn.OutBuf->StartMsg(NetMessage::SendLanguage);
    _conn.OutBuf->Write(GetCurLangName());
    _conn.OutBuf->EndMsg();

    _reportedLangName = GetCurLangName();
}

void ClientEngine::HandleUnresolvedHash(hstring::hash_t hash)
{
    if (!_conn.IsConnected() || _conn.OutBuf->IsMsgStarted()) {
        return;
    }

    _conn.OutBuf->StartMsg(NetMessage::UnresolvedHash);
    _conn.OutBuf->Write(hash);
    _conn.OutBuf->EndMsg();

    _conn.FlushPendingData();
}

void ClientEngine::Net_SendDir(ptr<CritterHexView> cr)
{
    FO_VERIFY_AND_THROW(_curMap, "No current map");
    auto map {GetCurMap()};
    FO_VERIFY_AND_THROW(map, "Map is null");

    _conn.OutBuf->StartMsg(NetMessage::SendCritterDir);
    _conn.OutBuf->Write(map->GetId());
    _conn.OutBuf->Write(cr->GetId());
    _conn.OutBuf->Write(cr->GetDir());
    _conn.OutBuf->EndMsg();
}

void ClientEngine::Net_SendMove(ptr<CritterHexView> cr, mpos ordered_hex)
{
    FO_TRACE_ZONE(Network);

    FO_VERIFY_AND_THROW(cr->IsMoving(), "Critter is not moving");
    FO_VERIFY_AND_THROW(_curMap, "No current map");

    auto map {GetCurMap()};
    FO_VERIFY_AND_THROW(map, "Map is null");
    auto moving {cr->GetMoving()};
    FO_VERIFY_AND_THROW(moving, "Missing active movement state");

    if (std::cmp_greater(moving->GetSteps().size(), Settings->Geometry.MaxPathFindLength)) {
        break_into_debugger();
        cr->StopMoving();
        return;
    }

    _localMoveCritterId = cr->GetId();
    _orderedHex = ordered_hex;
    _reportedBlockerId = {};

    _conn.OutBuf->StartMsg(NetMessage::SendCritterMove);
    _conn.OutBuf->Write(map->GetId());
    _conn.OutBuf->Write(cr->GetId());
    _conn.OutBuf->Write(_seenMoveCorrection);
    _conn.OutBuf->Write(moving->GetSpeed());
    _conn.OutBuf->Write(moving->GetStartHex());
    _conn.OutBuf->Write(numeric_cast<uint16_t>(moving->GetSteps().size()));

    for (auto step : moving->GetSteps()) {
        _conn.OutBuf->Write(step.hex());
    }

    _conn.OutBuf->Write(numeric_cast<uint16_t>(moving->GetControlSteps().size()));

    for (auto control_step : moving->GetControlSteps()) {
        _conn.OutBuf->Write(control_step);
    }

    _conn.OutBuf->Write(moving->GetEndHexOffset());
    _conn.OutBuf->Write(ordered_hex);

    // A held direction's plan goes with its number and lease; a path to a point runs to its end
    uint32_t plan_seq {0};
    float32_t lease_distance {0.0f};

    if (_directMove.has_value() && _directMove->Plan.as_nptr() == moving) {
        plan_seq = _directMove->PlanSeq;
        lease_distance = _directMove->LeaseDistance;
    }

    _conn.OutBuf->Write(plan_seq);
    _conn.OutBuf->Write(lease_distance);
    _conn.OutBuf->Write(nanotime::now().milliseconds());
    _conn.OutBuf->EndMsg();

    if (Settings->Network.MoveSyncTrace) {
        mpos start_hex {moving->GetStartHex()};
        mpos end_hex {moving->GetEndHex()};

        TraceMoveSync("move_send", strex("cr={} start={},{} end={},{} steps={} speed={} whole_ms={}", cr->GetId(), start_hex.x, start_hex.y, end_hex.x, end_hex.y, moving->GetSteps().size(), moving->GetSpeed(), iround<int32_t>(moving->GetWholeTime().to_ms<float64_t>())).strv());
    }
}

void ClientEngine::Net_SendStopMove(ptr<CritterHexView> cr)
{
    FO_VERIFY_AND_THROW(_curMap, "No current map");
    auto map {GetCurMap()};
    FO_VERIFY_AND_THROW(map, "Map is null");

    _conn.OutBuf->StartMsg(NetMessage::SendStopCritterMove);
    _conn.OutBuf->Write(map->GetId());
    _conn.OutBuf->Write(cr->GetId());
    _conn.OutBuf->Write(_seenMoveCorrection);
    _conn.OutBuf->Write(cr->GetHex());
    _conn.OutBuf->Write(cr->GetHexOffset());
    _conn.OutBuf->Write(cr->GetDir());
    _conn.OutBuf->Write(nanotime::now().milliseconds());
    _conn.OutBuf->EndMsg();

    if (Settings->Network.MoveSyncTrace) {
        mpos hex {cr->GetHex()};
        ipos16 hex_offset {cr->GetHexOffset()};

        TraceMoveSync("stop_send", strex("cr={} hex={},{} offset={},{}", cr->GetId(), hex.x, hex.y, hex_offset.x, hex_offset.y).strv());
    }
}

void ClientEngine::Net_SendMoveLease(ptr<CritterHexView> cr, uint32_t plan_seq, float32_t lease_distance)
{
    FO_VERIFY_AND_THROW(_curMap, "No current map");
    auto map {GetCurMap()};
    FO_VERIFY_AND_THROW(map, "Map is null");

    _conn.OutBuf->StartMsg(NetMessage::SendCritterMoveLease);
    _conn.OutBuf->Write(map->GetId());
    _conn.OutBuf->Write(cr->GetId());
    _conn.OutBuf->Write(plan_seq);
    _conn.OutBuf->Write(lease_distance);
    _conn.OutBuf->Write(nanotime::now().milliseconds());
    _conn.OutBuf->EndMsg();

    if (Settings->Network.MoveSyncTrace) {
        TraceMoveSync("lease_send", strex("cr={} seq={} lease_dist={}", cr->GetId(), plan_seq, lease_distance).strv());
    }
}

void ClientEngine::Net_SendCritterInWay(ptr<CritterHexView> cr, ident_t blocker_id)
{
    FO_VERIFY_AND_THROW(_curMap, "No current map");
    auto map {GetCurMap()};
    FO_VERIFY_AND_THROW(map, "Map is null");

    _conn.OutBuf->StartMsg(NetMessage::SendCritterInWay);
    _conn.OutBuf->Write(map->GetId());
    _conn.OutBuf->Write(cr->GetId());
    _conn.OutBuf->Write(blocker_id);
    _conn.OutBuf->EndMsg();

    if (Settings->Network.MoveSyncTrace) {
        TraceMoveSync("in_way_send", strex("cr={} blocker={}", cr->GetId(), blocker_id).strv());
    }
}

void ClientEngine::Net_SendMoveFinished(ptr<CritterHexView> cr, mpos end_hex)
{
    FO_VERIFY_AND_THROW(_curMap, "No current map");
    auto map {GetCurMap()};
    FO_VERIFY_AND_THROW(map, "Map is null");

    _conn.OutBuf->StartMsg(NetMessage::SendCritterMoveFinished);
    _conn.OutBuf->Write(map->GetId());
    _conn.OutBuf->Write(cr->GetId());
    _conn.OutBuf->Write(end_hex);
    _conn.OutBuf->Write(cr->GetHex());
    _conn.OutBuf->Write(cr->GetHexOffset());
    _conn.OutBuf->Write(cr->GetDir());
    _conn.OutBuf->EndMsg();

    if (Settings->Network.MoveSyncTrace) {
        mpos hex {cr->GetHex()};

        TraceMoveSync("finish_send", strex("cr={} end={},{} hex={},{}", cr->GetId(), end_hex.x, end_hex.y, hex.x, hex.y).strv());
    }
}

void ClientEngine::Net_SendProperty(NetProperty type, ptr<const Property> prop, ptr<const Entity> entity)
{
    FO_TRACE_ZONE(Network);

    auto props {entity->GetProperties()};
    props->ValidateForRawData(prop);
    auto prop_raw_data {props->GetRawData(prop)};

    _conn.OutBuf->StartMsg(NetMessage::SendProperty);
    _conn.OutBuf->Write(numeric_cast<uint32_t>(prop_raw_data.size()));
    _conn.OutBuf->Write(type);

    switch (type) {
    case NetProperty::CritterItem: {
        auto client_entity {entity.dyn_cast<const ClientEntity>()};
        FO_VERIFY_AND_THROW(client_entity, "Missing client entity instance");
        auto item {client_entity.dyn_cast<const ItemView>()};
        FO_VERIFY_AND_THROW(item, "Missing item instance");
        _conn.OutBuf->Write(item->GetCritterId());
        _conn.OutBuf->Write(client_entity->GetId());
    } break;
    case NetProperty::Critter: {
        auto client_entity {entity.dyn_cast<const ClientEntity>()};
        FO_VERIFY_AND_THROW(client_entity, "Missing client entity instance");
        _conn.OutBuf->Write(client_entity->GetId());
    } break;
    case NetProperty::MapItem: {
        auto client_entity {entity.dyn_cast<const ClientEntity>()};
        FO_VERIFY_AND_THROW(client_entity, "Missing client entity instance");
        _conn.OutBuf->Write(client_entity->GetId());
    } break;
    case NetProperty::ChosenItem: {
        auto client_entity {entity.dyn_cast<const ClientEntity>()};
        FO_VERIFY_AND_THROW(client_entity, "Missing client entity instance");
        _conn.OutBuf->Write(client_entity->GetId());
    } break;
    default:
        break;
    }

    _conn.OutBuf->Write(prop->GetRegIndex());
    _conn.OutBuf->Push(prop_raw_data);
    _conn.OutBuf->EndMsg();
}

void ClientEngine::Net_OnInitData()
{
    FO_TRACE_ZONE(Entity);

    auto data_size {_conn.InBuf->Read<uint32_t>()};

    FO_VERIFY_AND_THROW(data_size <= _conn.InBuf->GetUnreadSize(), "Update descriptor exceeds its message", data_size);
    vector<uint8_t> data {};
    data.resize(data_size);

    _conn.InBuf->Pop(data.data(), data_size);

    _conn.InBuf->ReadPropsData(_globalsPropertiesData);
    auto time {_conn.InBuf->Read<synctime>()};

    RestoreData(_globalsPropertiesData);
    GameTime.SetSynchronizedTime(time);
    SetSynchronizedTime(time);

    if (!data.empty()) {
        for (const UpdateDescriptorEntry& entry : ReadUpdateDescriptor(data)) {
            if (entry.Target != UpdateFileTarget::ClientResources || !Settings->Common.Packaged) {
                continue;
            }

            // The same comparison the updater declares resources ready on, so the two cannot reject each other in a loop
            if (!IsClientResourcePackCurrent(*Settings, strex(entry.Name).erase_file_extension(), entry.PackHeader.value().ContentHash)) {
                throw ResourcesOutdatedException("Resource pack outdated", entry.Name);
            }
        }
    }
}

void ClientEngine::Net_OnHashList()
{
    FO_TRACE_ZONE(Core);

    auto count {_conn.InBuf->Read<uint32_t>()};

    // The server sends the strings this client lacks ahead of the message that carries their hashes
    for (uint32_t i {0}; i < count; i++) {
        string str {_conn.InBuf->Read<string>()};
        (void)Hashes.to_hashed_string(str);
    }
}

// The server sends an entry once per connection, ahead of the first message carrying its key; a replacing list
// brings every entry again in the language the client switched to
void ClientEngine::Net_OnTextList()
{
    FO_TRACE_ZONE(Core);

    TextPack texts {&Hashes};
    bool replace {ReadTextList(*_conn.InBuf, Hashes, texts)};

    if (replace) {
        _deliveredTexts.Clear();
    }

    _deliveredTexts.Merge(texts);

    if (replace) {
        OnServerTextsReplaced.Fire();
    }
}

void ClientEngine::Net_OnLoginSuccess()
{
    FO_TRACE_ZONE(Entity);

    logging::write("Authentication success");

    auto player_id {_conn.InBuf->Read<ident_t>()};
    _conn.InBuf->ReadPropsData(_globalsPropertiesData);
    _conn.InBuf->ReadPropsData(_playerPropertiesData);

    RestoreData(_globalsPropertiesData);

    FO_VERIFY_AND_THROW(_curPlayer, "Current player is null");
    auto player {GetCurPlayer()};
    FO_VERIFY_AND_THROW(player, "Player is null");
    FO_VERIFY_AND_THROW(!player->GetId(), "Current player already has an assigned id");
    player->SetId(player_id, true);
    player->RestoreData(_playerPropertiesData);

    FO_VERIFY_AND_THROW(!HasInnerEntities(), "Has inner entities is already set");
    ReceiveCustomEntities(this);

    OnLoginSuccess.Fire();
}

void ClientEngine::Net_OnAddCritter()
{
    FO_TRACE_ZONE(Entity);

    auto cr_id {_conn.InBuf->Read<ident_t>()};
    hstring pid {_conn.InBuf->Read<hstring>(Hashes)};
    auto hex {_conn.InBuf->Read<mpos>()};
    auto hex_offset {_conn.InBuf->Read<ipos16>()};
    auto dir {_conn.InBuf->Read<mdir>()};
    bool is_controlled_by_player {_conn.InBuf->Read<bool>()};
    bool is_chosen {_conn.InBuf->Read<bool>()};
    _conn.InBuf->ReadPropsData(_tempPropertiesData);

    nptr<CritterHexView> hex_cr {};
    refcount_ptr<CritterView> cr {[&]() -> refcount_ptr<CritterView> {
        if (_curMap) {
            auto map {GetCurMap()};
            FO_VERIFY_AND_THROW(map, "Map is null");
            auto added_cr {map->AddReceivedCritter(cr_id, pid, hex, dir, _tempPropertiesData, _mapLoaded)};
            hex_cr = added_cr;

            return added_cr.hold_ref();
        }

        auto proto {GetProtoCritter(pid)};
        FO_VERIFY_AND_THROW(proto, "Missing prototype instance");

        size_t erase_index {_offMapCritters.size()};

        for (size_t i {0}; i < _offMapCritters.size(); i++) {
            if (_offMapCritters[i]->GetId() == cr_id) {
                erase_index = i;
                break;
            }
        }

        if (erase_index != _offMapCritters.size()) {
            break_into_debugger();
            _offMapCritters[erase_index]->MarkAsDestroyed();
            _offMapCritters.erase(_offMapCritters.begin() + numeric_cast<ptrdiff_t>(erase_index));
        }

        auto off_map_cr {safe_alloc::make_refcounted<CritterView>(this, cr_id, proto)};
        off_map_cr->RestoreData(_tempPropertiesData);
        _offMapCritters.emplace_back(off_map_cr);

        return off_map_cr;
    }()};

    ReceiveCustomEntities(cr);

    cr->SetHexOffset(hex_offset);
    cr->SetControlledByPlayer(is_controlled_by_player);
    cr->SetIsChosen(is_chosen);

    // Initial items
    auto items_count {_conn.InBuf->Read<uint32_t>()};

    for (uint32_t i {0}; i < items_count; i++) {
        auto item_id {_conn.InBuf->Read<ident_t>()};
        hstring item_pid {_conn.InBuf->Read<hstring>(Hashes)};
        auto item_slot {_conn.InBuf->Read<CritterItemSlot>()};
        _conn.InBuf->ReadPropsData(_tempPropertiesData);

        auto proto {GetProtoItem(item_pid)};
        FO_VERIFY_AND_THROW(proto, "Missing prototype instance");

        auto item {cr->AddReceivedInvItem(item_id, proto, item_slot, _tempPropertiesData)};

        ReceiveCustomEntities(item);
    }

    // Visibility mode (sent regardless of context; default Full off the map)
    auto vis_mode {_conn.InBuf->Read<CritterVisibilityMode>()};
    cr->SetVisibilityMode(vis_mode);

    // Initial attachment
    bool is_attached {_conn.InBuf->Read<bool>()};
    auto attach_master {_conn.InBuf->Read<ident_t>()};

    auto attached_critters_count {_conn.InBuf->Read<uint16_t>()};
    vector<ident_t> attached_critters {};
    attached_critters.resize(attached_critters_count);

    for (uint16_t i {0}; i < attached_critters_count; i++) {
        attached_critters[i] = _conn.InBuf->Read<ident_t>();
    }

    // Attachment callbacks need the master even when the rider was already attached on arrival
    cr->SetAttachMaster(attach_master);
    cr->SetIsAttached(is_attached);
    cr->SetAttachedCritters(std::move(attached_critters));

    if (_curMap) {
        auto map {GetCurMap()};
        FO_VERIFY_AND_THROW(map, "Map is null");

        if (is_attached) {
            span<refcount_ptr<CritterHexView>> map_critters {map->GetCritters()};

            for (size_t i {0}; i < map_critters.size(); i++) {
                auto map_cr {map_critters[i].as_ptr()};

                if (map_cr->IsAttachedCritter(cr_id)) {
                    map_cr->MoveAttachedCritters();
                    break;
                }
            }
        }

        FO_VERIFY_AND_THROW(hex_cr, "Attached-critter hex critter must be resolved on the current map");

        if (hex_cr->HasAttachedCritters()) {
            hex_cr->MoveAttachedCritters();
        }
    }

    // Initial moving
    bool is_moving {_conn.InBuf->Read<bool>()};

    if (is_moving) {
        ReceiveCritterMoving(hex_cr);
    }

    if (hex_offset != ipos16 {} && hex_cr) {
        hex_cr->RefreshOffs();
    }

    if (is_chosen) {
        _chosen = cr;
    }

    // Traced after the chosen is assigned, so a client re-entering its own critter on login names itself as the viewer
    if (hex_cr && Settings->Network.MoveSyncTrace) {
        mpos cur_hex {hex_cr->GetHex()};

        TraceMoveSync("in", strex("cr={} own={} hex={},{} moving={}", cr_id, is_chosen ? 1 : 0, cur_hex.x, cur_hex.y, is_moving ? 1 : 0).strv());
    }

    if (hex_cr) {
        FO_VERIFY_AND_THROW(_curMap, "No current map");
        auto map {GetCurMap()};
        FO_VERIFY_AND_THROW(map, "Map is null");

#if FO_ENABLE_3D
        if (hex_cr->IsModel()) {
            auto model {hex_cr->GetModel()};
            FO_VERIFY_AND_THROW(model, "Critter model is null");
            model->PrewarmParticles();
            model->StartMeshGeneration();
        }
#endif

        if (is_chosen) {
            map->RebuildFog();
        }

        hex_cr->RefreshView(true);
        hex_cr->RefreshOffs();

        if (items_count != 0 && !is_chosen) {
            map->UpdateCritterLightSource(hex_cr);
        }
    }

    OnCritterIn.Fire(cr);
}

void ClientEngine::Net_OnRemoveCritter()
{
    FO_TRACE_ZONE(Entity);

    auto cr_id {_conn.InBuf->Read<ident_t>()};

    if (_curMap) {
        auto map {GetCurMap()};
        FO_VERIFY_AND_THROW(map, "Map is null");
        auto cr {map->GetCritter(cr_id)};

        if (!cr) {
            break_into_debugger();
            return;
        }

        if (Settings->Network.MoveSyncTrace) {
            mpos hex {cr->GetHex()};

            TraceMoveSync("out", strex("cr={} own={} hex={},{}", cr_id, cr->GetIsChosen() ? 1 : 0, hex.x, hex.y).strv());
        }

        cr->Finish();

        OnCritterOut.Fire(cr);

        if (GetChosen() == cr) {
            _chosen.reset();
        }
    }
    else {
        size_t erase_index {_offMapCritters.size()};

        for (size_t i {0}; i < _offMapCritters.size(); i++) {
            if (_offMapCritters[i]->GetId() == cr_id) {
                erase_index = i;
                break;
            }
        }

        if (erase_index == _offMapCritters.size()) {
            break_into_debugger();
            return;
        }

        auto cr {copy(_offMapCritters[erase_index])};

        OnCritterOut.Fire(cr);
        _offMapCritters.erase(_offMapCritters.begin() + numeric_cast<ptrdiff_t>(erase_index));

        if (GetChosen() == cr) {
            _chosen.reset();
        }

        cr->DestroySelf();
    }
}

void ClientEngine::Net_OnCritterVisibilityMode()
{
    FO_TRACE_ZONE(Entity);

    auto cr_id {_conn.InBuf->Read<ident_t>()};
    auto mode {_conn.InBuf->Read<CritterVisibilityMode>()};

    if (_curMap) {
        auto map {GetCurMap()};
        FO_VERIFY_AND_THROW(map, "Map is null");

        if (auto cr {map->GetCritter(cr_id)}) {
            cr->SetVisibilityMode(mode);
            OnCritterVisibilityModeChanged.Fire(cr, mode);
        }
        else {
            break_into_debugger();
        }
    }
}

void ClientEngine::Net_OnInfoMessage()
{
    FO_TRACE_ZONE(Script);

    auto info_message {_conn.InBuf->Read<EngineInfoMessage>()};
    string extra_text {_conn.InBuf->Read<string>()};

    OnInfoMessage.Fire(info_message, extra_text);
}

void ClientEngine::Net_OnCritterDir()
{
    FO_TRACE_ZONE(Map);

    auto cr_id {_conn.InBuf->Read<ident_t>()};
    auto dir {_conn.InBuf->Read<mdir>()};

    if (!_curMap) {
        break_into_debugger();
        return;
    }

    auto map {GetCurMap()};
    FO_VERIFY_AND_THROW(map, "Map is null");
    auto cr {map->GetCritter(cr_id)};

    if (cr) {
        if (cr->GetControlledByPlayer()) {
            cr->ChangeLookDir(dir);
        }
        else {
            cr->ChangeDir(dir);
        }
    }
}

void ClientEngine::Net_OnCritterMove()
{
    FO_TRACE_ZONE(Map);

    auto cr_id {_conn.InBuf->Read<ident_t>()};
    nptr<CritterHexView> cr {};

    ReceiveMoveCorrection();

    if (_curMap) {
        auto map {GetCurMap()};
        FO_VERIFY_AND_THROW(map, "Map is null");
        cr = map->GetCritter(cr_id);
    }

    ReceiveCritterMoving(cr);

    if (cr) {
        cr->RefreshView();
    }
}

void ClientEngine::Net_OnCritterMoveSpeed()
{
    FO_TRACE_ZONE(Map);

    auto cr_id {_conn.InBuf->Read<ident_t>()};
    auto speed {_conn.InBuf->Read<uint16_t>()};

    if (!_curMap) {
        break_into_debugger();
        return;
    }

    auto map {GetCurMap()};
    FO_VERIFY_AND_THROW(map, "Map is null");
    auto cr {map->GetCritter(cr_id)};

    if (!cr) {
        return;
    }

    if (!cr->IsMoving()) {
        return;
    }

    auto moving {cr->GetMoving()};
    FO_VERIFY_AND_THROW(moving, "Missing active movement state");

    if (speed == moving->GetSpeed()) {
        return;
    }

    uint16_t old_speed {moving->GetSpeed()};
    timespan old_elapsed {moving->GetElapsedTime()};

    moving->ChangeSpeed(speed, GameTime.GetFrameTime());

    if (Settings->Network.MoveSyncTrace) {
        mpos hex {cr->GetHex()};

        TraceMoveSync("speed_recv", strex("cr={} own={} old_speed={} speed={} hex={},{} elapsed_ms={} rebased_ms={} whole_ms={}", cr_id, cr->GetIsChosen() ? 1 : 0, old_speed, speed, hex.x, hex.y, iround<int32_t>(old_elapsed.to_ms<float64_t>()), iround<int32_t>(moving->GetElapsedTime().to_ms<float64_t>()), iround<int32_t>(moving->GetWholeTime().to_ms<float64_t>())).strv());
    }

    cr->RefreshView();
}

void ClientEngine::Net_OnCritterMoveItem()
{
    FO_TRACE_ZONE(Entity);

    auto cr_id {_conn.InBuf->Read<ident_t>()};
    auto prev_slot {_conn.InBuf->Read<CritterItemSlot>()};
    auto cur_slot {_conn.InBuf->Read<CritterItemSlot>()};
    auto moved_item_id {_conn.InBuf->Read<ident_t>()};

    nptr<CritterView> cr {};

    if (_curMap) {
        auto map {GetCurMap()};
        FO_VERIFY_AND_THROW(map, "Map is null");
        cr = map->GetCritter(cr_id);
    }
    else {
        cr = GetOffMapCritter(cr_id);
    }

    if (!cr) {
        break_into_debugger();

        // Skip rest data
        auto items_count {_conn.InBuf->Read<uint32_t>()};

        for (uint32_t i {0}; i < items_count; i++) {
            (void)_conn.InBuf->Read<ident_t>();
            (void)_conn.InBuf->Read<hstring>(Hashes);
            (void)_conn.InBuf->Read<CritterItemSlot>();
            _conn.InBuf->ReadPropsData(_tempPropertiesData);
            ReceiveCustomEntities(nullptr);
        }

        return;
    }

    auto items_count {_conn.InBuf->Read<uint32_t>()};

    if (cr->GetIsChosen()) {
        FO_VERIFY_AND_THROW(items_count == 0, "Chosen critter received an inventory snapshot");
    }
    else {
        cr->DeleteAllInvItems();

        for (uint32_t i {0}; i < items_count; i++) {
            auto item_id {_conn.InBuf->Read<ident_t>()};
            hstring item_pid {_conn.InBuf->Read<hstring>(Hashes)};
            auto item_slot {_conn.InBuf->Read<CritterItemSlot>()};
            _conn.InBuf->ReadPropsData(_tempPropertiesData);

            auto proto {GetProtoItem(item_pid)};
            FO_VERIFY_AND_THROW(proto, "Missing prototype instance");

            auto item {cr->AddReceivedInvItem(item_id, proto, item_slot, _tempPropertiesData)};

            ReceiveCustomEntities(item);
        }
    }

    // An unchanged slot only refreshes the public inventory
    bool slot_moved {prev_slot != cur_slot};

    // Apply authoritative slots before the view refresh and script callbacks inspect the inventory
    if (slot_moved && moved_item_id && cr->GetIsChosen()) {
        cr->ApplyAuthoritativeItemSlotMove(moved_item_id, prev_slot, cur_slot);
    }

    auto hex_cr {cr.dyn_cast<CritterHexView>()};

    if (hex_cr) {
        hex_cr->RefreshView();
    }

    // Handlers see the refreshed view and may start an animation, which the second refresh takes into account
    if (slot_moved) {
        nptr<ItemView> moved_item {moved_item_id ? cr->GetInvItem(moved_item_id) : nullptr};
        OnCritterItemMoved.Fire(cr, moved_item, prev_slot, cur_slot, false);

        if (hex_cr) {
            hex_cr->RefreshView();
        }
    }

    if (hex_cr && _curMap) {
        auto map {GetCurMap()};
        FO_VERIFY_AND_THROW(map, "Map is null");
        map->UpdateCritterLightSource(hex_cr);
    }
}

void ClientEngine::Net_OnCritterTeleport()
{
    FO_TRACE_ZONE(Map);

    auto cr_id {_conn.InBuf->Read<ident_t>()};
    auto to_hex {_conn.InBuf->Read<mpos>()};

    if (!_curMap) {
        break_into_debugger();
        return;
    }

    auto map {GetCurMap()};
    FO_VERIFY_AND_THROW(map, "Map is null");
    auto cr {map->GetCritter(cr_id)};

    if (!cr) {
        return;
    }

    if (Settings->Network.MoveSyncTrace) {
        mpos prev_hex {cr->GetHex()};

        TraceMoveSync("teleport_recv", strex("cr={} own={} hex={},{} prev_hex={},{} was_moving={}", cr_id, cr->GetIsChosen() ? 1 : 0, to_hex.x, to_hex.y, prev_hex.x, prev_hex.y, cr->IsMoving() ? 1 : 0).strv());
    }

    // The server stops a critter before teleporting it, so a plan still playing here would walk it back onto the old path
    cr->StopMoving();
    map->MoveCritter(cr, to_hex, false);

    if (cr->GetHexOffset() != ipos16 {}) {
        cr->SetHexOffset({});
        cr->RefreshOffs();
    }

    if (cr->GetIsChosen()) {
        map->ScrollToHex(cr->GetHex(), cr->GetHexOffset(), 100, false);
    }
}

void ClientEngine::Net_OnCritterPos()
{
    FO_TRACE_ZONE(Map);

    auto cr_id {_conn.InBuf->Read<ident_t>()};

    ReceiveMoveCorrection();

    auto hex {_conn.InBuf->Read<mpos>()};
    auto hex_offset {_conn.InBuf->Read<ipos16>()};
    auto dir {_conn.InBuf->Read<mdir>()};

    if (!_curMap) {
        break_into_debugger();
        return;
    }

    auto map {GetCurMap()};
    FO_VERIFY_AND_THROW(map, "Map is null");
    FO_VERIFY_AND_THROW(map->GetSize().is_valid_pos(hex), "Received critter movement target is outside the current client map bounds", cr_id, hex, map->GetId(), map->GetSize());

    auto cr {map->GetCritter(cr_id)};

    if (!cr) {
        return;
    }

    if (Settings->Network.MoveSyncTrace) {
        mpos prev_hex {cr->GetHex()};
        ipos16 prev_hex_offset {cr->GetHexOffset()};

        // The hex jump alone overstates a correction a sub-hex offset re-splits invisibly, so the drawn distance travels too
        ipos32 prev_pos {GeometryHelper::GetHexPos(prev_hex)};
        ipos32 new_pos {GeometryHelper::GetHexPos(hex)};
        float32_t err_x {numeric_cast<float32_t>((new_pos.x + hex_offset.x) - (prev_pos.x + prev_hex_offset.x))};
        float32_t err_y {numeric_cast<float32_t>((new_pos.y + hex_offset.y) - (prev_pos.y + prev_hex_offset.y))};
        int32_t err_px {iround<int32_t>(std::sqrt(err_x * err_x + err_y * err_y))};

        TraceMoveSync("pos_recv", strex("cr={} own={} hex={},{} off={},{} prev_hex={},{} prev_off={},{} jump={} err_px={} was_moving={}", cr_id, cr->GetIsChosen() ? 1 : 0, hex.x, hex.y, hex_offset.x, hex_offset.y, prev_hex.x, prev_hex.y, prev_hex_offset.x, prev_hex_offset.y, GeometryHelper::GetDistance(prev_hex, hex), err_px, cr->IsMoving() ? 1 : 0).strv());
    }

    cr->StopMoving();

    cr->ChangeLookDir(dir);
    cr->ChangeMoveDir(dir);

    if (cr->GetHex() != hex) {
        map->MoveCritter(cr, hex, true);

        if (cr->GetIsChosen()) {
            map->RebuildFog();
        }
    }

    auto cr_hex_offset {cr->GetHexOffset()};

    if (cr_hex_offset != hex_offset) {
        cr->AddExtraOffs({cr_hex_offset.x - hex_offset.x, cr_hex_offset.y - hex_offset.y});
        cr->SetHexOffset(hex_offset);
        cr->RefreshOffs();
    }

    cr->RefreshView();
}

void ClientEngine::Net_OnCritterMoveLease()
{
    FO_TRACE_ZONE(Map);

    auto cr_id {_conn.InBuf->Read<ident_t>()};
    auto server_revision {_conn.InBuf->Read<uint64_t>()};
    float32_t lease_distance {_conn.InBuf->Read<float32_t>()};
    auto sender_ms {_conn.InBuf->Read<int64_t>()};

    timespan late_time {_conn.RegisterSenderTime(sender_ms, nanotime::now())};

    if (!_curMap) {
        return;
    }

    auto map {GetCurMap()};
    FO_VERIFY_AND_THROW(map, "Map is null");
    auto cr {map->GetCritter(cr_id)};

    // A lease for a plan this client no longer shows - a newer plan came, the critter stopped or left sight - is spent
    if (!cr || cr->GetIsChosen() || !cr->IsMoving() || cr->GetMovingServerRevision() != server_revision) {
        return;
    }

    auto moving {cr->GetMoving()};
    FO_VERIFY_AND_THROW(moving, "Missing active movement state");
    FO_VERIFY_AND_THROW(std::isfinite(lease_distance) && lease_distance > 0.0f, "Movement renewal must name a finite positive distance", lease_distance);
    timespan client_lease_time {EvaluateMovementLeaseDuration(lease_distance + cr->GetMovingServerDistanceShift(), moving->GetSpeed())};

    if (client_lease_time <= moving->GetLeaseTime()) {
        return;
    }

    moving->SetLeaseTime(client_lease_time, GameTime.GetFrameTime());

    // A renewal a stall held back finds the critter waiting at the old lease: it runs to where it would be by now
    timespan catch_up_time {EvaluateLateCatchUp(late_time, std::chrono::milliseconds {Settings->Network.MoveLateCatchUpMinMs}, std::chrono::milliseconds {Settings->Network.MoveLateCatchUpMaxMs})};

    if (catch_up_time > timespan::zero) {
        timespan smooth_time {std::min(catch_up_time, timespan {std::chrono::milliseconds {Settings->Client.MoveCatchUpSmoothMaxMs}})};
        moving->FastForward(catch_up_time - smooth_time);
        cr->SetMovingCatchUp(smooth_time);
    }

    if (Settings->Network.MoveSyncTrace) {
        TraceMoveSync("lease_recv", strex("cr={} revision={} lease_ms={} late_ms={} catchup_ms={}", cr_id, server_revision, iround<int32_t>(client_lease_time.to_ms<float64_t>()), late_time.milliseconds(), catch_up_time.milliseconds()).strv());
    }
}

void ClientEngine::Net_OnCritterAttachments()
{
    FO_TRACE_ZONE(Map);

    auto cr_id {_conn.InBuf->Read<ident_t>()};
    bool is_attached {_conn.InBuf->Read<bool>()};
    auto attach_master {_conn.InBuf->Read<ident_t>()};

    auto attached_critters_count {_conn.InBuf->Read<uint16_t>()};
    vector<ident_t> attached_critters {};
    attached_critters.resize(attached_critters_count);

    for (uint16_t i {0}; i < attached_critters_count; i++) {
        attached_critters[i] = _conn.InBuf->Read<ident_t>();
    }

    if (_curMap) {
        auto map {GetCurMap()};
        FO_VERIFY_AND_THROW(map, "Map is null");
        auto cr {map->GetCritter(cr_id)};

        if (!cr) {
            break_into_debugger();
            return;
        }

        cr->SetAttachMaster(attach_master);

        if (cr->GetIsAttached() != is_attached) {
            cr->SetIsAttached(is_attached);

            if (is_attached) {
                span<refcount_ptr<CritterHexView>> map_critters {map->GetCritters()};

                for (size_t i {0}; i < map_critters.size(); i++) {
                    auto map_cr {map_critters[i].as_ptr()};

                    if (map_cr->IsAttachedCritter(cr_id)) {
                        map_cr->MoveAttachedCritters();
                        break;
                    }
                }
            }
        }

        cr->SetAttachedCritters(std::move(attached_critters));

        if (cr->HasAttachedCritters()) {
            cr->MoveAttachedCritters();
        }
    }
    else {
        auto cr {GetOffMapCritter(cr_id)};

        if (!cr) {
            break_into_debugger();
            return;
        }

        cr->SetAttachMaster(attach_master);
        cr->SetIsAttached(is_attached);
        cr->SetAttachedCritters(std::move(attached_critters));
    }
}

void ClientEngine::Net_OnChosenAddItem()
{
    FO_TRACE_ZONE(Entity);

    auto item_id {_conn.InBuf->Read<ident_t>()};
    hstring item_pid {_conn.InBuf->Read<hstring>(Hashes)};
    auto item_slot {_conn.InBuf->Read<CritterItemSlot>()};
    _conn.InBuf->ReadPropsData(_tempPropertiesData);

    auto chosen {GetChosen()};

    if (!chosen) {
        logging::write(logging::type::warning, "Chosen is not created on add item");
        break_into_debugger();

        // Skip rest data
        ReceiveCustomEntities(nullptr);

        return;
    }

    if (auto prev_item {chosen->GetInvItem(item_id)}) {
        chosen->DeleteInvItem(prev_item);
    }

    auto proto {GetProtoItem(item_pid)};
    FO_VERIFY_AND_THROW(proto, "Missing prototype instance");

    auto item {chosen->AddReceivedInvItem(item_id, proto, item_slot, _tempPropertiesData)};

    ReceiveCustomEntities(item);

    if (_curMap) {
        auto map {GetCurMap()};
        FO_VERIFY_AND_THROW(map, "Map is null");
        map->RebuildFog();

        if (auto hex_chosen {chosen.dyn_cast<CritterHexView>()}) {
            hex_chosen->RefreshView();
            map->UpdateCritterLightSource(hex_chosen);
        }
    }

    OnItemInvIn.Fire(item);
}

void ClientEngine::Net_OnChosenRemoveItem()
{
    FO_TRACE_ZONE(Entity);

    auto item_id {_conn.InBuf->Read<ident_t>()};

    auto chosen {GetChosen()};

    if (!chosen) {
        logging::write(logging::type::warning, "Chosen is not created in remove item");
        break_into_debugger();
        return;
    }

    auto item {chosen->GetInvItem(item_id)};

    if (!item) {
        // Valid case, item may be removed locally
        return;
    }

    auto item_clone {item->CreateRefClone()};
    chosen->DeleteInvItem(item);

    OnItemInvOut.Fire(item_clone);

    if (_curMap) {
        auto map {GetCurMap()};
        FO_VERIFY_AND_THROW(map, "Map is null");

        if (auto hex_chosen {chosen.dyn_cast<CritterHexView>()}) {
            hex_chosen->RefreshView();
            map->UpdateCritterLightSource(hex_chosen);
        }
    }
}

void ClientEngine::Net_OnAddItemOnMap()
{
    FO_TRACE_ZONE(Entity);

    auto hex {_conn.InBuf->Read<mpos>()};
    auto dir {_conn.InBuf->Read<mdir>()};
    auto item_id {_conn.InBuf->Read<ident_t>()};
    hstring item_pid {_conn.InBuf->Read<hstring>(Hashes)};
    _conn.InBuf->ReadPropsData(_tempPropertiesData);

    if (!_curMap) {
        break_into_debugger();

        // Skip rest data
        ReceiveCustomEntities(nullptr);

        return;
    }

    auto map {GetCurMap()};
    FO_VERIFY_AND_THROW(map, "Map is null");
    auto item {map->AddReceivedItem(item_id, item_pid, hex, dir, _tempPropertiesData, _mapLoaded)};

    ReceiveCustomEntities(item);

    OnItemMapIn.Fire(item);
}

void ClientEngine::Net_OnRemoveItemFromMap()
{
    FO_TRACE_ZONE(Entity);

    auto item_id {_conn.InBuf->Read<ident_t>()};

    if (!_curMap) {
        break_into_debugger();
        return;
    }

    auto map {GetCurMap()};
    FO_VERIFY_AND_THROW(map, "Map is null");
    auto item {map->GetItem(item_id)};

    if (item) {
        OnItemMapOut.Fire(item);

        // Refresh borders
        if (!item->GetShootThru()) {
            map->RebuildFog();
        }

        item->Finish();
    }
}

void ClientEngine::Net_OnPlaceToGameComplete()
{
    FO_TRACE_ZONE(Map);

    _mapLoaded = true;
    _mapArriving = false;
    _conn.SetInboundDeadline(std::nullopt);

    if (_departedMap && !_departedMapReleaseTime) {
        _departedMapReleaseTime = GameTime.GetFrameTime() + std::chrono::milliseconds {Settings->View.DepartedMapRetainTime};
    }

    auto chosen {GetChosen()};

    if (_curMap && chosen) {
        auto map {GetCurMap()};
        FO_VERIFY_AND_THROW(map, "Map is null");

        map->InstantScrollTo(chosen->GetHex());

        if (auto hex_chosen {chosen.dyn_cast<CritterHexView>()}) {
            hex_chosen->RefreshView();
            hex_chosen->RefreshOffs();
            map->UpdateCritterLightSource(hex_chosen);
        }
    }

    OnMapLoaded.Fire();

    // The map names the load that ended, so a run stopped on a loading screen is read against its start line
    if (_curMap) {
        logging::write("Map loaded {} {}", _curMap->GetProtoId(), _curMap->GetId());
    }
    else {
        logging::write("Map loaded");
    }
}

void ClientEngine::Net_OnProperty()
{
    FO_TRACE_ZONE(Entity);

    auto data_size {_conn.InBuf->Read<uint32_t>()};
    auto type {_conn.InBuf->Read<NetProperty>()};

    ident_t cr_id {};
    ident_t item_id {};
    ident_t entity_id {};

    switch (type) {
    case NetProperty::CritterItem:
        cr_id = _conn.InBuf->Read<ident_t>();
        item_id = _conn.InBuf->Read<ident_t>();
        break;
    case NetProperty::Critter:
        cr_id = _conn.InBuf->Read<ident_t>();
        break;
    case NetProperty::MapItem:
        item_id = _conn.InBuf->Read<ident_t>();
        break;
    case NetProperty::ChosenItem:
        item_id = _conn.InBuf->Read<ident_t>();
        break;
    case NetProperty::CustomEntity:
        entity_id = _conn.InBuf->Read<ident_t>();
        break;
    default:
        break;
    }

    auto property_index {_conn.InBuf->Read<uint16_t>()};

    PropertyRawData prop_data {};
    _conn.InBuf->Pop(prop_data.Alloc(data_size), data_size);

    nptr<Entity> entity {};
    refcount_nptr<ClientEntity> custom_entity_holder {};

    switch (type) {
    case NetProperty::Game:
        entity = this;
        break;
    case NetProperty::Player:
        entity = GetCurPlayer();
        break;
    case NetProperty::Critter:
        if (_curMap) {
            auto map {GetCurMap()};
            FO_VERIFY_AND_THROW(map, "Map is null");
            entity = map->GetCritter(cr_id);
        }

        break;
    case NetProperty::Chosen:
        entity = GetChosen();
        break;
    case NetProperty::MapItem:
        if (_curMap) {
            auto map {GetCurMap()};
            FO_VERIFY_AND_THROW(map, "Map is null");
            entity = map->GetItem(item_id);
        }

        break;
    case NetProperty::CritterItem:
        if (_curMap) {
            auto map {GetCurMap()};
            FO_VERIFY_AND_THROW(map, "Map is null");

            if (auto cr {map->GetCritter(cr_id)}) {
                entity = cr->GetInvItem(item_id);
            }
        }

        break;
    case NetProperty::ChosenItem:
        if (auto chosen {GetChosen()}) {
            entity = chosen->GetInvItem(item_id);
        }

        break;
    case NetProperty::Map:
        entity = GetCurMap();
        break;
    case NetProperty::Location:
        entity = GetCurLocation();
        break;
    case NetProperty::CustomEntity:
        custom_entity_holder = GetEntity(entity_id);
        entity = custom_entity_holder.as_nptr();
        break;
    default:
        FO_UNREACHABLE_PLACE();
    }

    if (!entity) {
        break_into_debugger();
        return;
    }

    auto prop {entity->GetProperties()->GetRegistrar()->GetPropertyByIndex(property_index)};

    if (!prop) {
        break_into_debugger();
        return;
    }

    FO_VERIFY_AND_THROW(!prop->IsDisabled(), "Property is disabled");
    FO_VERIFY_AND_THROW(!prop->IsVirtual(), "Property is virtual");

    {
        _sendIgnoreEntity = entity;
        _sendIgnoreProperty = prop;

        auto revert_send_ignore {scope_exit([this]() noexcept {
            _sendIgnoreEntity = nullptr;
            _sendIgnoreProperty = nullptr;
        })};

        // The message is read whole and the server owns the value, so a failed callback is not a fault of the connection
        entity->SetValueFromData(prop, prop_data, true);
    }
}

void ClientEngine::Net_OnTimeSync()
{
    FO_TRACE_ZONE(Core);

    auto time {_conn.InBuf->Read<synctime>()};

    GameTime.SetSynchronizedTimeMonotonic(time);
    SetSynchronizedTime(GameTime.GetSynchronizedTime());
}

void ClientEngine::Net_OnLoadMap()
{
    FO_TRACE_ZONE(Map);

    logging::write("Change map");

    auto loc_id {_conn.InBuf->Read<ident_t>()};
    auto map_id {_conn.InBuf->Read<ident_t>()};
    hstring loc_pid {_conn.InBuf->Read<hstring>(Hashes)};
    hstring map_pid {_conn.InBuf->Read<hstring>(Hashes)};
    int32_t map_index_in_loc {_conn.InBuf->Read<int32_t>()};

    if (map_pid) {
        _conn.InBuf->ReadPropsData(_tempPropertiesData);
        _conn.InBuf->ReadPropsData(_tempPropertiesDataExt);
    }

    UnloadMap(true);

    _curMapLocPid = loc_pid;
    _curMapIndexInLoc = map_index_in_loc;

    if (map_pid) {
        auto loc_proto {GetProtoLocation(loc_pid)};
        FO_VERIFY_AND_THROW(loc_proto, "Missing required location prototype");
        auto map_proto {GetProtoMap(map_pid)};
        FO_VERIFY_AND_THROW(map_proto, "Missing required map prototype");

        isize32 screen_size {SprMngr.GetScreenSize()};
        OnPreLoadMap.Fire(loc_pid, map_pid, screen_size);

        _curLocation = safe_alloc::make_refcounted<LocationView>(this, loc_id, loc_proto);
        auto location {GetCurLocation()};
        FO_VERIFY_AND_THROW(location, "Location is null");
        location->RestoreData(_tempPropertiesDataExt);

        _curMap = safe_alloc::make_refcounted<MapView>(this, map_id, map_proto, screen_size);
        auto map {GetCurMap()};
        FO_VERIFY_AND_THROW(map, "Map is null");
        map->RestoreData(_tempPropertiesData);
        map->StartStaticDataLoading();

        ReceiveCustomEntities(location);
        ReceiveCustomEntities(map);
    }
    else {
        logging::write("Start load off-map context");
        OnMapLoad.Fire();
    }

    _mapArriving = true;
    ContinueMapArrival();
}

void ClientEngine::ContinueMapArrival()
{
    FO_TRACE_ZONE(Map);

    optional<nanotime> deadline {};

    // A slow frame gives the arrival as long as the rest of the frame took, so a low frame rate does not stretch it out
    if (Settings->View.MapArrivalFrameBudget > 0) {
        timespan budget {std::chrono::milliseconds {Settings->View.MapArrivalFrameBudget}};
        timespan frame_rest {GameTime.GetFrameDeltaTime() - _mapArrivalFrameWork};
        deadline = nanotime::now() + std::max(budget, frame_rest);
    }

    // Messages after the map change need its static items, so they wait until the map holds all of them
    if (_curMap) {
        auto map {GetCurMap()};
        FO_VERIFY_AND_THROW(map, "Map is null");

        if (map->IsStaticDataLoading()) {
            if (!map->ContinueStaticDataLoading(deadline)) {
                _conn.SetInboundDeadline(nanotime::zero);
                return;
            }

            logging::write("Start load map {} {}", map->GetProtoId(), map->GetId());
            OnMapLoad.Fire();
        }
    }

    _conn.SetInboundDeadline(deadline);
}

void ClientEngine::Net_OnSomeItems()
{
    FO_TRACE_ZONE(Entity);

    any_t context_param {any_t(_conn.InBuf->Read<string>())};
    auto items_count {_conn.InBuf->Read<uint32_t>()};

    vector<refcount_ptr<ItemView>> items {};
    items.reserve(items_count);

    for (uint32_t i {0}; i < items_count; i++) {
        auto item {ReceiveDetachedItem()};
        FO_VERIFY_AND_THROW(item->GetId(), "Item id is empty", i, items_count);
        items.emplace_back(std::move(item));
    }

    auto items2 {vec_transform(items, [](auto&& item) -> ptr<ItemView> { return item; })};
    OnReceiveItems.Fire(items2, context_param);
}

void ClientEngine::Net_OnViewMap()
{
    FO_TRACE_ZONE(Script);

    auto hex {_conn.InBuf->Read<mpos>()};
    int32_t radius {_conn.InBuf->Read<int32_t>()};

    if (!_curMap) {
        break_into_debugger();
        return;
    }

    _curMap->SetViewArea(hex, radius);
    OnMapView.Fire(hex);
}

void ClientEngine::Net_OnRemoteCall()
{
    FO_TRACE_ZONE(Script);

    hstring remote_call_name {_conn.InBuf->Read<hstring>(Hashes)};
    int32_t data_size {_conn.InBuf->Read<int32_t>()};

    _remoteCallData.resize(numeric_cast<size_t>(data_size));

    _conn.InBuf->Pop(_remoteCallData.data(), numeric_cast<size_t>(data_size));

    HandleInboundRemoteCall(remote_call_name, nullptr, _remoteCallData);
}

void ClientEngine::Net_OnAddCustomEntity()
{
    FO_TRACE_ZONE(Entity);

    auto holder_id {_conn.InBuf->Read<ident_t>()};
    hstring holder_entry {_conn.InBuf->Read<hstring>(Hashes)};
    auto id {_conn.InBuf->Read<ident_t>()};
    hstring pid {_conn.InBuf->Read<hstring>(Hashes)};
    _conn.InBuf->ReadPropsData(_tempPropertiesDataCustomEntity);

    refcount_nptr<Entity> holder {};

    if (holder_id) {
        holder = GetEntity(holder_id);

        if (!holder) {
            break_into_debugger();
            return;
        }
    }
    else {
        holder = ptr<Entity> {this}.hold_ref();
    }

    auto entity {CreateCustomEntityView(holder, holder_entry, id, pid, _tempPropertiesDataCustomEntity)};

    OnCustomEntityIn.Fire(entity);
}

void ClientEngine::Net_OnRemoveCustomEntity()
{
    FO_TRACE_ZONE(Entity);

    auto id {_conn.InBuf->Read<ident_t>()};

    auto entity {GetEntity(id)};

    if (!entity) {
        break_into_debugger();
        return;
    }

    auto custom_entity {entity.dyn_cast<CustomEntityView>()};

    if (!custom_entity) {
        break_into_debugger();
        return;
    }

    OnCustomEntityOut.Fire(custom_entity);

    refcount_nptr<Entity> holder {};

    if (custom_entity->GetCustomHolderId()) {
        holder = GetEntity(custom_entity->GetCustomHolderId());
    }
    else {
        holder = ptr<Entity> {this}.hold_ref();
    }

    if (holder) {
        holder->RemoveInnerEntity(custom_entity->GetCustomHolderEntry(), custom_entity);
    }
    else {
        break_into_debugger();
    }

    custom_entity->DestroySelf();
}

auto ClientEngine::ReceiveDetachedItem() -> refcount_ptr<ItemView>
{
    FO_TRACE_ZONE(Entity);

    // A static item carries no entity id, so an empty id is a valid state here rather than a broken message
    auto item_id {_conn.InBuf->Read<ident_t>()};
    hstring pid {_conn.InBuf->Read<hstring>(Hashes)};
    _conn.InBuf->ReadPropsData(_tempPropertiesData);

    auto proto {GetProtoItem(pid)};
    FO_VERIFY_AND_THROW(proto, "Missing prototype instance");

    auto item {safe_alloc::make_refcounted<ItemView>(this, item_id, proto)};
    item->RestoreData(_tempPropertiesData);

    // Ownership is not synchronized, so a received view would keep the zero default and read as an
    // item lying on a map hex; these detached snapshots belong nowhere on this side
    item->SetOwnership(ItemOwnership::Nowhere);

    ReceiveCustomEntities(item);

    return item;
}

void ClientEngine::ReceiveCustomEntities(nptr<Entity> holder)
{
    auto entries_count {_conn.InBuf->Read<uint16_t>()};

    if (entries_count == 0) {
        return;
    }

    for (uint16_t i {0}; i < entries_count; i++) {
        hstring entry {_conn.InBuf->Read<hstring>(Hashes)};
        auto entities_count {_conn.InBuf->Read<uint32_t>()};

        for (uint32_t j {0}; j < entities_count; j++) {
            auto id {_conn.InBuf->Read<ident_t>()};
            hstring pid {_conn.InBuf->Read<hstring>(Hashes)};
            _conn.InBuf->ReadPropsData(_tempPropertiesDataCustomEntity);

            if (holder) {
                auto entity {CreateCustomEntityView(holder, entry, id, pid, _tempPropertiesDataCustomEntity)};

                ReceiveCustomEntities(entity);
            }
            else {
                ReceiveCustomEntities(nullptr);
            }
        }
    }
}

auto ClientEngine::CreateCustomEntityView(ptr<Entity> holder, hstring entry, ident_t id, hstring pid, const vector<vector<uint8_t>>& data) -> ptr<CustomEntityView>
{
    FO_TRACE_ZONE(Entity);

    hstring type_name {GetEntityType(holder->GetTypeName()).HolderEntries.at(entry).TargetType};

    FO_VERIFY_AND_THROW(IsValidEntityType(type_name), "Invalid entity type name");

    bool has_protos {GetEntityType(type_name).HasProtos};
    nptr<const ProtoEntity> proto {};

    if (pid) {
        FO_VERIFY_AND_THROW(has_protos, "Pid provided for an entity type without protos");
        proto = GetProtoEntity(type_name, pid);
        FO_VERIFY_AND_THROW(proto, "Missing prototype instance");
    }
    else {
        FO_VERIFY_AND_THROW(!has_protos, "Has protos is already set");
    }

    auto registrar {GetPropertyRegistrar(type_name)};
    FO_VERIFY_AND_THROW(registrar, "Missing property registrar");

    refcount_ptr<CustomEntityView> entity {[&]() -> refcount_ptr<CustomEntityView> {
        if (proto) {
            return safe_alloc::make_refcounted<CustomEntityWithProtoView>(this, id, registrar, proto);
        }

        return safe_alloc::make_refcounted<CustomEntityView>(this, id, registrar, nullptr, nullptr);
    }()};

    entity->RestoreData(data);

    if (auto holder_with_id {holder.dyn_cast<ClientEntity>()}) {
        entity->SetCustomHolderId(holder_with_id->GetId());
    }
    else {
        FO_VERIFY_AND_THROW(holder == this, "Custom client entity holder must be a client entity or the client engine", id, entry, holder->GetTypeName(), holder->GetId());
    }

    entity->SetCustomHolderEntry(entry);
    holder->AddInnerEntity(entry, entity);
    return entity;
}

// The number stays with the connection rather than the map, so it is taken even when the critter is not here to be moved
void ClientEngine::ReceiveMoveCorrection()
{
    uint32_t correction {_conn.InBuf->Read<uint32_t>()};

    if (correction != 0) {
        _seenMoveCorrection = correction;
    }
}

void ClientEngine::ReceiveCritterMoving(nptr<CritterHexView> cr)
{
    auto whole_time {_conn.InBuf->Read<uint32_t>()};
    auto offset_time {_conn.InBuf->Read<uint32_t>()};
    auto speed {_conn.InBuf->Read<uint16_t>()};
    auto start_hex {_conn.InBuf->Read<mpos>()};

    auto steps_count {_conn.InBuf->Read<uint16_t>()};
    vector<mdir> steps {};
    steps.resize(steps_count);

    for (uint16_t i {0}; i < steps_count; i++) {
        steps[i] = mdir(_conn.InBuf->Read<hdir>());
    }

    auto control_steps_count {_conn.InBuf->Read<uint16_t>()};
    vector<uint16_t> control_steps {};
    control_steps.resize(control_steps_count);

    for (uint16_t i {0}; i < control_steps_count; i++) {
        control_steps[i] = _conn.InBuf->Read<uint16_t>();
    }

    auto end_hex_offset {_conn.InBuf->Read<ipos16>()};
    auto server_revision {_conn.InBuf->Read<uint64_t>()};
    float32_t lease_distance {_conn.InBuf->Read<float32_t>()};
    auto sender_ms {_conn.InBuf->Read<int64_t>()};

    timespan late_time {_conn.RegisterSenderTime(sender_ms, nanotime::now())};

    if (!_curMap) {
        break_into_debugger();
        return;
    }

    if (!cr) {
        break_into_debugger();
        return;
    }

    auto map {GetCurMap()};
    FO_VERIFY_AND_THROW(map, "Map is null");

    mpos prev_hex {cr->GetHex()};
    mpos plan_start_hex {start_hex};

    cr->StopMoving();

    // A plan the server started ahead - it caught up with a player whose move arrived late - begins where another
    // player's copy stands at its start and runs faster to where the server has it, instead of skipping the steps
    timespan server_ahead_time {};

    if (!cr->GetIsChosen() && offset_time != 0 && prev_hex == start_hex) {
        server_ahead_time = std::chrono::milliseconds {offset_time};
        offset_time = 0;
    }

    ipos16 start_hex_offset {cr->GetHexOffset()};
    size_t joined_steps {0};

    // The previous plan can carry this copy of the critter a few steps past where the new one starts, when that one
    // took longer to arrive: the new plan is joined where the critter stands instead of walking it back to the start
    if (offset_time == 0 && start_hex != cr->GetHex()) {
        joined_steps = FindPathPrefixSteps(start_hex, steps, cr->GetHex(), map->GetSize(), numeric_cast<size_t>(Settings->Network.MovePlanJoinMaxSteps));

        if (joined_steps != 0 && joined_steps < steps.size()) {
            DropPathPrefix(steps, control_steps, joined_steps);
            start_hex = cr->GetHex();
        }
        else {
            joined_steps = 0;
        }
    }

    if (offset_time == 0 && start_hex != cr->GetHex()) {
        ipos32 cr_offset {GeometryHelper::GetHexOffset(start_hex, cr->GetHex())};
        start_hex_offset = {numeric_cast<int16_t>(start_hex_offset.x + cr_offset.x), numeric_cast<int16_t>(start_hex_offset.y + cr_offset.y)};
    }

    // A joined plan is shorter than the one the server timed, so its duration is its own
    if (joined_steps != 0) {
        cr->SetMoving(safe_alloc::make_refcounted<MovingContext>(map->GetSize(), speed, std::move(steps), std::move(control_steps), GameTime.GetFrameTime(), std::chrono::milliseconds {offset_time}, start_hex, start_hex_offset, end_hex_offset));
    }
    else {
        cr->SetMoving(safe_alloc::make_refcounted<MovingContext>(map->GetSize(), speed, std::move(steps), std::move(control_steps), GameTime.GetFrameTime(), std::chrono::milliseconds {offset_time}, start_hex, start_hex_offset, end_hex_offset, std::chrono::milliseconds {whole_time}));
    }

    auto moving {cr->GetMoving()};
    FO_VERIFY_AND_THROW(moving, "Missing active movement state");
    moving->ValidateRuntimeState();

    // A copy joined further along is shorter than the server's plan; a lease's distance moves with it.
    // The player's own critter is not held by a lease: its plans are its own input
    float32_t distance_shift {(moving->GetWholeTime() - timespan {std::chrono::milliseconds {whole_time}}).to_sec<float32_t>() * numeric_cast<float32_t>(speed)};
    cr->SetMovingServerPlan(server_revision, distance_shift);

    if (lease_distance > 0.0f && !cr->GetIsChosen()) {
        moving->SetLeaseTime(EvaluateMovementLeaseDuration(lease_distance + distance_shift, speed), GameTime.GetFrameTime());
    }

    // A plan a stall held back is where the critter was seconds ago: the critter catches up with where it is by now,
    // running the way faster rather than jumping, up to the smooth limit, and skipping what lies beyond it
    timespan catch_up_time {EvaluateLateCatchUp(late_time, std::chrono::milliseconds {Settings->Network.MoveLateCatchUpMinMs}, std::chrono::milliseconds {Settings->Network.MoveLateCatchUpMaxMs}) + server_ahead_time};
    timespan smooth_time {};

    if (catch_up_time > timespan::zero) {
        timespan smooth_limit {cr->GetIsChosen() ? timespan::zero : timespan {std::chrono::milliseconds {Settings->Client.MoveCatchUpSmoothMaxMs}}};
        smooth_time = std::min(catch_up_time, smooth_limit);
        moving->FastForward(catch_up_time - smooth_time);
        cr->SetMovingCatchUp(smooth_time);
    }

    if (Settings->Network.MoveSyncTrace) {
        mpos end_hex {moving->GetEndHex()};
        ipos16 plan_start_off {moving->GetStartHexOffset()};
        ipos16 plan_end_off {moving->GetEndHexOffset()};

        TraceMoveSync("move_recv", //
            strex("cr={} own={} start={},{} end={},{} start_off={},{} end_off={},{} prev_hex={},{} "
                  "offset_ms={} whole_ms={} joined={} lease_ms={} late_ms={} ahead_ms={} catchup_ms={} smooth_ms={}", //
                cr->GetId(), cr->GetIsChosen() ? 1 : 0, //
                plan_start_hex.x, plan_start_hex.y, //
                end_hex.x, end_hex.y, //
                plan_start_off.x, plan_start_off.y, plan_end_off.x, plan_end_off.y, //
                prev_hex.x, prev_hex.y, //
                offset_time + numeric_cast<uint32_t>(server_ahead_time.milliseconds()), whole_time, //
                joined_steps, iround<int32_t>(moving->GetLeaseTime().to_ms<float64_t>()), //
                late_time.milliseconds(), server_ahead_time.milliseconds(), //
                catch_up_time.milliseconds(), smooth_time.milliseconds())
                .strv());
    }
}

auto ClientEngine::GetEntity(ident_t id) -> refcount_nptr<ClientEntity>
{
    scoped_lock locker {_allEntitiesLocker};

    auto it {_allEntities.find(id)};

    if (it == _allEntities.end()) {
        return nullptr;
    }

    // A finalizer may already be retiring the entity and waiting to unregister it under the same lock
    return it->second.try_hold_ref();
}

void ClientEngine::RegisterEntity(ptr<ClientEntity> entity)
{
    FO_VERIFY_AND_THROW(entity->GetId(), "Entity has no assigned id");

    scoped_lock locker {_allEntitiesLocker};

    _allEntities.insert_or_assign(entity->GetId(), entity);
}

void ClientEngine::UnregisterEntity(ptr<ClientEntity> entity)
{
    FO_VERIFY_AND_THROW(entity->GetId(), "Entity has no assigned id");

    scoped_lock locker {_allEntitiesLocker};

    // Only this entity's own borrow is erased: registration is by id, so the id may already carry a successor
    auto it {_allEntities.find(entity->GetId())};

    if (it != _allEntities.end() && it->second == entity) {
        _allEntities.erase(it);
    }
}

auto ClientEngine::AnimLoad(hstring name, AtlasType atlas_type) -> uint32_t
{
    return AnimLoadResolved(name, atlas_type, mdir {}, -1, ipos32 {});
}

auto ClientEngine::AnimLoad(hstring name, AtlasType atlas_type, mdir dir) -> uint32_t
{
    nptr<const SpriteGeometry> geometry {GetSpriteGeometry(name)};

    if (!geometry) {
        return AnimLoadResolved(name, atlas_type, dir, -1, ipos32 {});
    }

    size_t angle_index {SpriteGeometryHelper::ResolveAngleIndex(*geometry, dir)};

    return AnimLoadResolved(name, atlas_type, dir, numeric_cast<int32_t>(angle_index), geometry->Angles[angle_index].ScreenShift);
}

auto ClientEngine::AnimLoadResolved(hstring name, AtlasType atlas_type, mdir dir, int32_t direction, ipos32 screen_shift) -> uint32_t
{
    if (auto it {_ifaceAnimationsCache.find({name, atlas_type, direction})}; it != _ifaceAnimationsCache.end()) {
        auto& cached_anim {it->second};

        cached_anim->Anim->PlayDefault();

        _ifaceAnimations.emplace(++_ifaceAnimCounter, std::move(cached_anim));
        _ifaceAnimationsCache.erase(it);

        return _ifaceAnimCounter;
    }

    auto anim {ResMngr.LoadSprite(name, atlas_type, dir)};

    if (!anim) {
        return 0;
    }

    anim->PlayDefault();

    auto iface_anim {safe_alloc::make_unique<IfaceAnim>()};

    iface_anim->Name = name;
    iface_anim->Atlas = atlas_type;
    iface_anim->Direction = direction;
    iface_anim->ScreenShift = screen_shift;
    iface_anim->Anim = anim;

    _ifaceAnimations.emplace(++_ifaceAnimCounter, std::move(iface_anim));

    return _ifaceAnimCounter;
}

auto ClientEngine::AnimAdd(shared_ptr<Sprite> sprite) -> uint32_t
{
    FO_VERIFY_AND_THROW(sprite, "Cannot register a null sprite");

    auto iface_anim {safe_alloc::make_unique<IfaceAnim>()};
    iface_anim->Anim = std::move(sprite);

    _ifaceAnimations.emplace(++_ifaceAnimCounter, std::move(iface_anim));
    return _ifaceAnimCounter;
}

void ClientEngine::AnimFree(uint32_t anim_id)
{
    if (auto it {_ifaceAnimations.find(anim_id)}; it != _ifaceAnimations.end()) {
        auto iface_anim {std::move(it->second)};
        _ifaceAnimations.erase(it);

        iface_anim->Anim->Stop();

        if (iface_anim->Name) {
            _ifaceAnimationsCache.emplace(tuple {iface_anim->Name, iface_anim->Atlas, iface_anim->Direction}, std::move(iface_anim));
        }
    }
}

auto ClientEngine::AnimGetSpr(uint32_t anim_id) -> nptr<Sprite>
{
    if (anim_id == 0) {
        return nullptr;
    }

    if (auto it {_ifaceAnimations.find(anim_id)}; it != _ifaceAnimations.end()) {
        return it->second->Anim;
    }

    return nullptr;
}

auto ClientEngine::AnimGetScreenShift(uint32_t anim_id) const -> ipos32
{
    if (auto it {_ifaceAnimations.find(anim_id)}; it != _ifaceAnimations.end()) {
        return it->second->ScreenShift;
    }

    return ipos32 {};
}

void ClientEngine::OnSendGlobalValue(ptr<Entity> entity, ptr<const Property> prop)
{
    FO_VERIFY_AND_THROW(entity == this, "Global property sender received an entity different from the client engine", string_view {prop->GetName()}, entity->GetTypeName(), entity->GetId());

    if (_sendIgnoreEntity == entity && _sendIgnoreProperty == prop) {
        return;
    }

    if (prop->IsModifiableByAnyClient()) {
        Net_SendProperty(NetProperty::Game, prop, this);
    }
    else {
        throw GenericException("Unable to send global modifiable property", prop->GetName());
    }
}

void ClientEngine::OnSendPlayerValue(ptr<Entity> entity, ptr<const Property> prop)
{
    nptr<const Entity> cur_player {GetCurPlayer()};
    FO_VERIFY_AND_THROW(cur_player == entity, "Player property sender received an entity different from the current player", prop->GetName(), entity->GetTypeName(), entity->GetId(), _curPlayer ? _curPlayer->GetId() : ident_t {});

    if (_sendIgnoreEntity == entity && _sendIgnoreProperty == prop) {
        return;
    }

    FO_VERIFY_AND_THROW(_curPlayer, "No current player");
    auto player {GetCurPlayer()};
    FO_VERIFY_AND_THROW(player, "Player is null");

    if (!player->GetId()) {
        throw ScriptException("Can't modify player public/protected property on not-logged-in player");
    }

    Net_SendProperty(NetProperty::Player, prop, player);
}

void ClientEngine::OnSendCritterValue(ptr<Entity> entity, ptr<const Property> prop)
{
    if (_sendIgnoreEntity == entity && _sendIgnoreProperty == prop) {
        return;
    }

    auto cr {entity.dyn_cast<CritterView>()};
    FO_VERIFY_AND_THROW(cr, "Missing critter instance");

    if (cr->GetIsChosen()) {
        Net_SendProperty(NetProperty::Chosen, prop, cr);
    }
    else if (prop->IsModifiableByAnyClient()) {
        Net_SendProperty(NetProperty::Critter, prop, cr);
    }
    else {
        throw GenericException("Unable to send critter modifiable property", prop->GetName());
    }
}

void ClientEngine::OnSendItemValue(ptr<Entity> entity, ptr<const Property> prop)
{
    if (_sendIgnoreEntity == entity && _sendIgnoreProperty == prop) {
        return;
    }

    auto item {entity.dyn_cast<const ItemView>()};

    if (item) {
        if (item->GetStatic() || !item->GetId()) {
            return;
        }

        if (item->GetOwnership() == ItemOwnership::CritterInventory) {
            nptr<const CritterView> cr {};

            if (_curMap) {
                auto map {GetCurMap()};
                FO_VERIFY_AND_THROW(map, "Map is null");
                cr = map->GetCritter(item->GetCritterId());
            }
            else {
                cr = GetOffMapCritter(item->GetCritterId());
            }

            if (cr) {
                if (cr->GetIsChosen()) {
                    Net_SendProperty(NetProperty::ChosenItem, prop, item);
                    return;
                }

                if (prop->IsModifiableByAnyClient()) {
                    Net_SendProperty(NetProperty::CritterItem, prop, item);
                    return;
                }
            }

            throw GenericException("Unable to send item (critter) modifiable property", prop->GetName());
        }
        else if (item->GetOwnership() == ItemOwnership::MapHex) {
            if (prop->IsModifiableByAnyClient()) {
                Net_SendProperty(NetProperty::MapItem, prop, item);
            }
            else {
                throw GenericException("Unable to send item (map) modifiable property", prop->GetName());
            }
        }
        else {
            throw GenericException("Unable to send item (container) modifiable property", prop->GetName());
        }
    }
}

void ClientEngine::OnSendMapValue(ptr<Entity> entity, ptr<const Property> prop)
{
    nptr<const Entity> cur_map_entity {GetCurMap()};
    FO_VERIFY_AND_THROW(cur_map_entity == entity, "Map property sender received an entity different from the current map", prop->GetName(), entity->GetTypeName(), entity->GetId(), _curMap ? _curMap->GetId() : ident_t {});

    if (_sendIgnoreEntity == entity && _sendIgnoreProperty == prop) {
        return;
    }

    auto cur_map {GetCurMap()};
    FO_VERIFY_AND_THROW(cur_map, "Current map is null");

    if (prop->IsModifiableByAnyClient()) {
        Net_SendProperty(NetProperty::Map, prop, cur_map);
    }
    else {
        throw GenericException("Unable to send map modifiable property", prop->GetName());
    }
}

void ClientEngine::OnSendLocationValue(ptr<Entity> entity, ptr<const Property> prop)
{
    nptr<const Entity> cur_location_entity {GetCurLocation()};
    FO_VERIFY_AND_THROW(cur_location_entity == entity, "Location property sender received an entity different from the current location", prop->GetName(), entity->GetTypeName(), entity->GetId(), _curLocation ? _curLocation->GetId() : ident_t {});

    if (_sendIgnoreEntity == entity && _sendIgnoreProperty == prop) {
        return;
    }

    auto cur_location {GetCurLocation()};
    FO_VERIFY_AND_THROW(cur_location, "Current location is null");

    if (prop->IsModifiableByAnyClient()) {
        Net_SendProperty(NetProperty::Location, prop, cur_location);
    }
    else {
        throw GenericException("Unable to send location modifiable property", prop->GetName());
    }
}

void ClientEngine::OnSetMapRemovedStaticItems(ptr<Entity> entity, ptr<const Property> prop)
{
    ignore_unused(prop);

    auto map {entity.dyn_cast<MapView>()};
    FO_VERIFY_AND_THROW(map, "Missing map view instance");

    map->ApplyStaticItemRemovals();
}

void ClientEngine::OnSetCritterLookDistance(ptr<Entity> entity, ptr<const Property> prop)
{
    ignore_unused(prop);

    if (auto cr {entity.dyn_cast<CritterHexView>()}) {
        if (cr->GetIsChosen()) {
            auto map {cr->GetMap()};
            map->RebuildFog();
        }
    }
}

void ClientEngine::OnSetCritterModelName(ptr<Entity> entity, ptr<const Property> prop)
{
    ignore_unused(prop);

    if (auto cr {entity.dyn_cast<CritterHexView>()}) {
#if FO_ENABLE_3D
        cr->RefreshModel();

        if (cr->IsModel()) {
            auto model {cr->GetModel()};
            FO_VERIFY_AND_THROW(model, "Critter model is null");
            model->StartMeshGeneration();
        }
#endif

        cr->RefreshView();
    }
}

void ClientEngine::OnSetCritterHideSprite(ptr<Entity> entity, ptr<const Property> prop)
{
    ignore_unused(prop);

    if (auto cr {entity.dyn_cast<CritterHexView>()}) {
#if FO_ENABLE_3D
        cr->SetSpriteVisiblity(!cr->GetHideSprite() && !cr->IsMounted());
#else
        cr->SetSpriteVisiblity(!cr->GetHideSprite());
#endif
    }
}

void ClientEngine::OnSetCritterElevation(ptr<Entity> entity, ptr<const Property> prop)
{
    ignore_unused(prop);

    if (auto cr {entity.dyn_cast<CritterHexView>()}) {
        cr->RefreshSprite();
    }
}

void ClientEngine::OnSetCritterVisualOffset(ptr<Entity> entity, ptr<const Property> prop)
{
    ignore_unused(prop);

    if (auto cr {entity.dyn_cast<CritterHexView>()}) {
        cr->RefreshOffs();
    }
}

void ClientEngine::OnSetCritterDrawFlatten(ptr<Entity> entity, ptr<const Property> prop)
{
    ignore_unused(prop);

    if (auto cr {entity.dyn_cast<CritterHexView>()}; cr && cr->IsMapSpriteValid()) {
        cr->GetMap()->ReapplyCritterView(cr);
    }
}

void ClientEngine::OnSetItemFlags(ptr<Entity> entity, ptr<const Property> prop)
{
    // Colorize, ColorizeColor, ShootThru, LightThru, NoBlock

    if (auto item {entity.dyn_cast<ItemHexView>()}) {
        bool rebuild_cache {false};

        auto colorize_prop {item->GetPropertyColorize()};
        auto colorize_color_prop {item->GetPropertyColorizeColor()};
        auto shoot_thru_prop {item->GetPropertyShootThru()};
        auto light_thru_prop {item->GetPropertyLightThru()};
        auto no_block_prop {item->GetPropertyNoBlock()};

        if (prop == colorize_prop || prop == colorize_color_prop) {
            item->RefreshAlpha();
            item->RefreshSprite();
        }
        else if (prop == shoot_thru_prop) {
            auto map {item->GetMap()};
            map->RebuildFog();
            rebuild_cache = true;
        }
        else if (prop == light_thru_prop) {
            auto map {item->GetMap()};
            map->UpdateHexLightSources(item->GetHex());
            rebuild_cache = true;
        }
        else if (prop == no_block_prop) {
            rebuild_cache = true;
        }

        if (rebuild_cache) {
            auto map {item->GetMap()};
            map->RecacheHexFlags(item->GetHex());

            if (auto entries {item->GetMultihexEntries()}) {
                for (auto hex : *entries) {
                    map->RecacheHexFlags(hex);
                }
            }
        }
    }
}

void ClientEngine::OnSetItemSomeLight(ptr<Entity> entity, ptr<const Property> prop)
{
    // LightSource, LightIntensity, LightDistance, LightFlags, LightColor

    ignore_unused(prop);

    if (auto hex_item {entity.dyn_cast<ItemHexView>()}) {
        auto map {hex_item->GetMap()};
        map->UpdateItemLightSource(hex_item);
    }
}

void ClientEngine::OnSetCritterLight(ptr<Entity> entity, ptr<const Property> prop)
{
    // Re-apply the critter's light fan after a single bundled write to Critter.Light

    ignore_unused(prop);

    if (auto hex_cr {entity.dyn_cast<CritterHexView>()}) {
        auto map {hex_cr->GetMap()};
        map->UpdateCritterLightSource(hex_cr);
    }
}

void ClientEngine::OnSetItemPicMap(ptr<Entity> entity, ptr<const Property> prop)
{
    ignore_unused(prop);

    if (auto item {entity.dyn_cast<ItemHexView>()}) {
        item->RefreshAnim();

        // The sprite geometry selects the footprint, so the field entries are built again
        item->GetMap()->RefreshItem(item);
    }
}

void ClientEngine::OnSetItemOffsetCoords(ptr<Entity> entity, ptr<const Property> prop)
{
    ignore_unused(prop);

    if (auto item {entity.dyn_cast<ItemHexView>()}) {
        item->RefreshOffs();
        auto map {item->GetMap()};
        map->MeasureMapBorders(item);
    }
}

void ClientEngine::OnSetItemDrawOrderSubLayer(ptr<Entity> entity, ptr<const Property> prop)
{
    ignore_unused(prop);

    // The sub-layer is part of the sort key fixed when a sprite is added, so the item's sprites are added again
    if (auto item {entity.dyn_cast<ItemHexView>()}) {
        item->GetMap()->RefreshItem(item);
    }
}

void ClientEngine::OnSetItemHideSprite(ptr<Entity> entity, ptr<const Property> prop)
{
    ignore_unused(prop);

    if (auto item {entity.dyn_cast<ItemHexView>()}) {
        item->SetSpriteVisiblity(!item->GetHideSprite());
    }
}

void ClientEngine::OnSetItemSpriteEffect(ptr<Entity> entity, ptr<const Property> prop)
{
    ignore_unused(prop);

    if (auto item {entity.dyn_cast<ItemHexView>()}) {
        item->RefreshDrawEffect();
    }
}

void ClientEngine::OnSetItemElevation(ptr<Entity> entity, ptr<const Property> prop)
{
    ignore_unused(prop);

    if (auto item {entity.dyn_cast<ItemHexView>()}) {
        item->RefreshSprite();
        auto map {item->GetMap()};
        map->MeasureMapBorders(item);
    }
}

void ClientEngine::ChangeLanguage(string_view lang_name)
{
    auto lang_pack {TextPack {&Hashes}};
    lang_pack.LoadFromResources(Resources, lang_name);

    // The server hears of the change from the next frame and sends the delivered texts again in this language;
    // until then they stay in the previous one
    _curLang = std::move(lang_pack);
    SetCurLangName(lang_name);
}

// Texts the server delivered are consulted only for a key the baked packs of the current language do not hold
auto ClientEngine::GetCurLangPack(TextPackKey key) const -> const TextPack&
{
    if (!_curLang.IsTextPresent(key) && _deliveredTexts.IsTextPresent(key)) {
        return _deliveredTexts;
    }

    return _curLang;
}

auto ClientEngine::GetLangPack(string_view lang_name) -> const TextPack&
{
    if (lang_name.empty() || lang_name == GetCurLangName()) {
        return _curLang;
    }

    for (auto&& [cached_lang_name, cached_pack] : _langPackCache) {
        if (cached_lang_name == lang_name) {
            return cached_pack;
        }
    }

    TextPack lang_pack {&Hashes};
    lang_pack.LoadFromResources(Resources, lang_name);
    auto& [cached_lang_name, cached_pack] {_langPackCache.emplace_back(string {lang_name}, std::move(lang_pack))};
    return cached_pack;
}

void ClientEngine::UnloadMap(bool keep_departed)
{
    FO_TRACE_ZONE(Map);

    OnMapUnload.Fire();

    // A held direction belongs to the map it was given on; on the next one the input says again whether it is still held
    _directMove.reset();

    // An earlier departure has served its transition; the map being left now takes its place
    DestroyDepartedMap();

    if (_curMap) {
        auto map {GetCurMap()};
        FO_VERIFY_AND_THROW(map, "Map is null");

        if (keep_departed && Settings->View.DepartedMapRetainTime > 0) {
            DepartMap(map);
        }
        else {
            map->DestroySelf();
        }

        _curMap.reset();

        CleanupSpriteCache();
    }

    if (_curLocation) {
        auto location {GetCurLocation()};
        FO_VERIFY_AND_THROW(location, "Location is null");
        location->DestroySelf();
        _curLocation.reset();
    }

    for (size_t i {0}; i < _offMapCritters.size(); i++) {
        _offMapCritters[i]->DestroySelf();
    }

    _offMapCritters.clear();

    AudioMngr.StopSounds();

    _mapLoaded = false;
    _mapArriving = false;
    _conn.SetInboundDeadline(std::nullopt);
}

void ClientEngine::DepartMap(ptr<MapView> map)
{
    _departedMap = _curMap;
    _departedMapReleaseTime.reset();
    map->MarkDeparted();

    // The departing player sees its critter fade out the way the observers left on that map see it
    if (auto chosen {GetMapChosen()}; chosen && chosen->GetMap() == map) {
        chosen->Finish();
    }

    _chosen.reset();
}

void ClientEngine::DestroyDepartedMap()
{
    refcount_nptr<MapView> departed {std::move(_departedMap)};
    _departedMap.reset();
    _departedMapReleaseTime.reset();

    if (departed) {
        departed->DestroySelf();
        CleanupSpriteCache();
    }
}

void ClientEngine::ReleaseDepartedMap()
{
    // Scripts may be inside an event of this map's entities, so the map is destroyed before its next processing
    if (_departedMap) {
        _departedMapReleaseTime = GameTime.GetFrameTime();
    }
}

void ClientEngine::CleanupSpriteCache()
{
    _ifaceAnimationsCache.clear();

    // Map critter views borrow their frames from this cache, so it is trimmed only while no map is alive
    if (!_curMap && !_departedMap) {
        CritterFrames.CleanupCritterFrames();
    }

    ResMngr.CleanupSpriteCache();
}

void ClientEngine::DestroyInnerEntities()
{
    FO_TRACE_ZONE(Entity);

    if (HasInnerEntities()) {
        auto inner_entities {GetInnerEntities()};
        FO_VERIFY_AND_THROW(inner_entities, "Inner entities collection is null");

        for (auto& entities : *inner_entities | std::views::values) {
            for (auto& entity : entities) {
                auto custom_entity {require_refcount_ptr(entity.dyn_cast<CustomEntityView>())};
                custom_entity->DestroySelf();
            }
        }

        ClearInnerEntities();
    }
}

void ClientEngine::Connect()
{
    _connectionRequest = true;
}

void ClientEngine::Disconnect()
{
    _connectionRequest = false;
    _conn.Disconnect();
}

void ClientEngine::RequestDisconnect()
{
    _connectionRequest = false;

    // Disconnection destroys the session entities, so a script call only requests it
    DeferTeardown([this]() FO_DEFERRED {
        // A connection requested after the disconnect outlives the teardown that clears the request
        bool connection_request {_connectionRequest};
        _conn.Disconnect();
        _connectionRequest = connection_request;
    });
}

void ClientEngine::CritterMoveTo(ptr<CritterHexView> cr, variant<tuple<mpos, ipos16, int32_t>, mdir> pos_or_dir, int32_t speed)
{
    if (pos_or_dir.index() == 1 && speed != 0) {
        SteerDirectMove(cr, std::get<1>(pos_or_dir), numeric_cast<uint16_t>(speed));
        return;
    }

    // A local completion can end playback while the server still holds the outstanding lease
    bool had_direct_intent {_directMove.has_value() && _directMove->CritterId == cr->GetId()};

    if (had_direct_intent) {
        _directMove.reset();
    }

    if (cr->GetIsAttached()) {
        return;
    }

    if (cr->IsMoving()) {
        cr->SynchronizeMoving();
    }

    bool prev_moving {cr->IsMoving()};
    mpos ahead_hex {cr->GetHex()};
    uint16_t ahead_speed {};

    if (auto prev_plan {cr->GetMoving()}) {
        // A stopped critter that has to leave a taken hex is left to do so
        if (speed == 0 && prev_plan == _leaveHexPlan.as_nptr()) {
            return;
        }

        ahead_speed = prev_plan->GetSpeed();

        if (optional<MovingNextStep> next_step {prev_plan->EvaluateNextStep()}) {
            ahead_hex = next_step->Hex;
        }
    }

    cr->StopMoving();
    ident_t blocker_id {};

    if (speed != 0) {
        mpos hex {std::get<0>(std::get<0>(pos_or_dir))};
        auto target_hex_offset {std::get<1>(std::get<0>(pos_or_dir))};
        auto cut {std::get<2>(std::get<0>(pos_or_dir))};
        uint16_t move_speed {numeric_cast<uint16_t>(speed)};
        LocalWay way {FindLocalWay(cr, hex, cut, target_hex_offset, EvaluateFirstStepLookAhead(move_speed))};
        blocker_id = way.BlockerId;

        if (way.Path && !way.Path->DirSteps.empty()) {
            mpos ordered_hex {GeometryHelper::CheckDist(way.EndHex, hex, std::max(cut, 0)) ? way.EndHex : hex};
            StartLocalWay(cr, move_speed, std::move(way), ordered_hex);
        }
    }

    if ((prev_moving || had_direct_intent) && !cr->IsMoving()) {
        EndLocalMove(cr, ahead_hex, ahead_speed);
    }

    ReportCritterInWay(cr, blocker_id);
}

static auto EvaluateHalfStepTime(uint16_t speed) -> timespan
{
    float64_t half_step_distance {numeric_cast<float64_t>(GameSettings::MAP_HEX_WIDTH) / 2.0};

    return timespan {iround<int64_t>(half_step_distance / numeric_cast<float64_t>(std::max(speed, uint16_t {1})) * 1000000000.0)};
}

// How long from now the server takes the first step of a plan made now, on the clock the others are seen by: the plan
// gets there an uplink later, and what is seen of them is a downlink old
auto ClientEngine::EvaluateFirstStepLookAhead(uint16_t speed) const -> timespan
{
    return EvaluateHalfStepTime(speed) + std::chrono::milliseconds {std::max(_conn.GetPing(), 0)};
}

// A way for the player's critter past the others. Where one who comes the other way holds its first step and nothing
// leads round, the two pass through each other, which the server allows them for the same reasons
auto ClientEngine::FindLocalWay(ptr<CritterHexView> cr, mpos to_hex, int32_t cut, ipos16 to_hex_offset, timespan look_ahead, int32_t max_length, vector<ident_t> met_blockers) -> LocalWay
{
    cr->SetPassingCritterId({});

    auto map {cr->GetMap()};
    MapView::CritterWay critter_way {.LookAhead = look_ahead, .MetBlockers = std::move(met_blockers)};
    LocalWay way {.EndHex = to_hex};
    way.Path = map->FindPath(cr, cr->GetHex(), way.EndHex, cut, to_hex_offset, {}, &critter_way, max_length);
    way.MetBlockers = std::move(critter_way.MetBlockers);

    if (!Settings->Geometry.CritterBlockPass || (way.Path && GeometryHelper::CheckDist(way.EndHex, to_hex, std::max(cut, 0)))) {
        return way;
    }

    mpos open_end_hex {to_hex};
    auto open_path {map->FindPath(cr, cr->GetHex(), open_end_hex, cut, to_hex_offset, {}, nullptr, max_length)};

    if (!open_path || open_path->DirSteps.empty()) {
        return way;
    }

    mpos first_hex {cr->GetHex()};
    bool step_ok {GeometryHelper::MoveHexByDir(first_hex, open_path->DirSteps.front(), map->GetSize())};
    FO_VERIFY_AND_THROW(step_ok, "Found way leaves the map", cr->GetId(), cr->GetHex());
    auto blocker {map->FindPassBlocker(cr, first_hex, cr->GetMultihex(), look_ahead)};

    if (!blocker) {
        return way;
    }

    // On the last step the two swap places, which takes both walking, and a hex beside the ordered one is no way round
    bool last_step {open_path->DirSteps.size() == 1};
    bool leads_round {way.Path && !way.Path->DirSteps.empty()};

    if (blocker->HeadOn && (last_step ? !blocker->Resting : !leads_round)) {
        cr->SetPassingCritterId(blocker->CritterId);
        way.Path = std::move(open_path);
        way.EndHex = open_end_hex;
    }
    else if (!way.Path && blocker->Resting) {
        way.BlockerId = blocker->CritterId;
    }

    return way;
}

void ClientEngine::StartLocalWay(ptr<CritterHexView> cr, uint16_t speed, LocalWay way, mpos ordered_hex)
{
    FO_VERIFY_AND_THROW(way.Path.has_value(), "No way to start", cr->GetId());

    refcount_ptr<MovingContext> plan {safe_alloc::make_refcounted<MovingContext>(cr->GetMap()->GetSize(), speed, std::move(way.Path->DirSteps), std::move(way.Path->ControlSteps), GameTime.GetFrameTime(), timespan::zero, cr->GetHex(), cr->GetHexOffset(), way.Path->EndHexOffset)};
    plan->ValidateRuntimeState();
    plan->SetMetBlockers(std::move(way.MetBlockers));
    cr->SetMoving(std::move(plan));
    cr->RefreshView();
    Net_SendMove(cr, ordered_hex);
}

// Ends the player's own plan. Where another critter rests this one may not stay, so it walks on to the nearest free hex,
// although the order was to stay here
void ClientEngine::EndLocalMove(ptr<CritterHexView> cr, mpos ahead_hex, uint16_t speed)
{
    constexpr int32_t max_leave_steps {6};

    if (speed != 0 && Settings->Geometry.CritterBlockStop && cr->GetMap()->FindStopBlocker(cr, cr->GetHex(), timespan::zero).has_value()) {
        LocalWay way {FindLocalWay(cr, ahead_hex, 0, {}, EvaluateFirstStepLookAhead(speed), max_leave_steps)};

        if (way.Path && !way.Path->DirSteps.empty()) {
            StartLocalWay(cr, speed, std::move(way), cr->GetHex());
            _leaveHexPlan = cr->GetMoving().hold_ref();
            return;
        }
    }

    cr->StopMoving();

    if (Settings->Geometry.CritterBlockStop || Settings->Geometry.CritterBlockPass) {
        cr->PullOffsetIntoHex();
    }

    cr->RefreshView();
    Net_SendStopMove(cr);
}

// The server never sees a way this client has ended or refused, so it is told who closes it: that one may be asked to
// step aside, and may itself pass through the critter it holds up. Repeated now and then while the way is still asked for
void ClientEngine::ReportCritterInWay(ptr<CritterHexView> cr, ident_t blocker_id)
{
    constexpr timespan repeat_period {std::chrono::milliseconds {1000}};

    if (blocker_id == ident_t {} || cr->IsMoving()) {
        return;
    }
    if (blocker_id == _reportedBlockerId && GameTime.GetFrameTime() - _reportedBlockerTime < repeat_period) {
        return;
    }

    _reportedBlockerId = blocker_id;
    _reportedBlockerTime = GameTime.GetFrameTime();
    Net_SendCritterInWay(cr, blocker_id);
}

// Turns the player's plan before the server has to correct it. Others are seen a downlink late and the plan is played
// an uplink later, so what counts is who holds the hex a round trip after this client gets there
void ClientEngine::ProcessCritterInWay()
{
    FO_TRACE_ZONE(Map);

    if (!Settings->Geometry.CritterBlockStop && !Settings->Geometry.CritterBlockPass) {
        return;
    }

    auto map {GetCurMap()};

    if (!map || _localMoveCritterId == ident_t {}) {
        return;
    }

    auto found_cr {map->GetCritter(_localMoveCritterId)};

    if (!found_cr) {
        return;
    }

    ptr<CritterHexView> cr {found_cr.as_ptr()};
    auto moving {cr->GetMoving()};

    if (!moving) {
        cr->SetPassingCritterId({});
        return;
    }

    optional<MovingNextStep> next_step {moving->EvaluateNextStep()};

    // The two have passed each other once this one walks away from where the other is
    if (cr->GetPassingCritterId() != ident_t {}) {
        auto passing_cr {map->GetCritter(cr->GetPassingCritterId())};

        if (!passing_cr || !next_step.has_value() || GeometryHelper::GetDistance(passing_cr->GetHex(), next_step->Hex) > GeometryHelper::GetDistance(passing_cr->GetHex(), cr->GetHex())) {
            cr->SetPassingCritterId({});
        }
    }

    // A plan that came from the server is the server's to turn, even when it is the player's own one cut short
    if (cr->GetMovingServerRevision() != 0 || !next_step.has_value()) {
        return;
    }

    timespan grace_time {std::chrono::milliseconds {Settings->Geometry.CritterBlockGraceMs}};
    timespan look_ahead {next_step->TimeLeft + std::chrono::milliseconds {std::max(_conn.GetPing(), 0)}};

    auto find_blocker {[&](timespan time) {
        auto blocker {map->FindPassBlocker(cr, next_step->Hex, cr->GetMultihex(), time)};

        if (!blocker && next_step->IsLast) {
            blocker = map->FindStopBlocker(cr, next_step->Hex, time);
        }

        return blocker;
    }};

    // The server waits a grace for the hex, so one that is about to come free is no reason to turn
    auto blocker {find_blocker(look_ahead)};

    if (!blocker || !find_blocker(look_ahead + std::chrono::milliseconds {Settings->Geometry.CritterBlockGraceMs / 2})) {
        return;
    }

    // One who walks may still turn away, so it is judged by just before the border, and one at rest from the middle of the
    // hex, where the critter stands well if its way ends there
    if (next_step->TimeLeft > (blocker->Resting ? std::max(EvaluateHalfStepTime(moving->GetSpeed()), grace_time) : grace_time)) {
        return;
    }
    if (GameTime.GetFrameTime() - _critterInWayTime < std::chrono::milliseconds {Settings->Client.DirectMoveRetargetMinMs}) {
        return;
    }

    _critterInWayTime = GameTime.GetFrameTime();

    if (Settings->Network.MoveSyncTrace) {
        mpos hex {cr->GetHex()};

        TraceMoveSync("in_way", strex("cr={} blocker={} resting={} head_on={} hex={},{} next={},{} left_ms={}", cr->GetId(), blocker->CritterId, blocker->Resting ? 1 : 0, blocker->HeadOn ? 1 : 0, hex.x, hex.y, next_step->Hex.x, next_step->Hex.y, iround<int32_t>(next_step->TimeLeft.to_ms<float64_t>())).strv());
    }

    if (IsDirectPlanPlaying(cr)) {
        PlanDirectMove(cr, "in_way", _directMove->Speed, false);
        return;
    }

    mpos end_hex {moving->GetEndHex()};
    ipos16 end_hex_offset {moving->GetEndHexOffset()};
    uint16_t speed {moving->GetSpeed()};
    int32_t max_length {numeric_cast<int32_t>(moving->GetSteps().size() - moving->EvaluateStepsTaken()) + Settings->Geometry.PathFindCritterDetour};
    vector<ident_t> met_blockers {moving->GetMetBlockers().begin(), moving->GetMetBlockers().end()};

    // The two pass through each other on the plan as it is
    if (blocker->HeadOn) {
        (void)FindLocalWay(cr, end_hex, 0, end_hex_offset, look_ahead, max_length, met_blockers);

        if (cr->GetPassingCritterId() != ident_t {}) {
            return;
        }
    }

    if (blocker->Resting) {
        vec_safe_add_unique_value(met_blockers, blocker->CritterId);
    }

    // A stop may settle the critter on a neighbour hex, so the way is looked for after it
    cr->StopMoving();
    LocalWay way {FindLocalWay(cr, end_hex, 0, end_hex_offset, look_ahead, max_length, std::move(met_blockers))};

    if (way.Path && !way.Path->DirSteps.empty()) {
        StartLocalWay(cr, speed, std::move(way), _orderedHex);
    }
    else {
        EndLocalMove(cr, next_step->Hex, speed);
        ReportCritterInWay(cr, way.BlockerId);
    }
}

auto ClientEngine::IsDirectPlanPlaying(ptr<CritterHexView> cr) const -> bool
{
    if (!_directMove.has_value() || !_directMove->Plan || !cr->IsMoving()) {
        return false;
    }

    return cr->GetMoving() == _directMove->Plan.as_nptr();
}

void ClientEngine::SteerDirectMove(ptr<CritterHexView> cr, mdir dir, uint16_t speed)
{
    if (!_directMove.has_value() || _directMove->CritterId != cr->GetId()) {
        _directMove = DirectMoveIntent {.CritterId = cr->GetId(), .Dir = dir, .Speed = speed};
        PlanDirectMove(cr, "start", speed, false);
        return;
    }

    DirectMoveIntent& intent {_directMove.value()};
    intent.Dir = dir;
    intent.Speed = speed;

    // A key change turns at least 45 degrees and lands at once; a stick's small turns wait out the re-plan interval
    float32_t turn {GeometryHelper::GetDirAngleDiff(numeric_cast<float32_t>(dir.angle()), numeric_cast<float32_t>(intent.PlanDir.angle()))};
    bool immediate {speed != intent.PlanSpeed || turn >= numeric_cast<float32_t>(Settings->Client.DirectMoveRetargetImmediateAngle)};
    bool interval_passed {GameTime.GetFrameTime() - intent.PlanTime >= std::chrono::milliseconds {Settings->Client.DirectMoveRetargetMinMs}};

    if (IsDirectPlanPlaying(cr)) {
        if (immediate || (dir != intent.PlanDir && interval_passed)) {
            PlanDirectMove(cr, "turn", speed, false);
        }

        return;
    }

    if (!cr->IsMoving() && (immediate || interval_passed)) {
        PlanDirectMove(cr, "resume", speed, false);
    }
}

void ClientEngine::ProcessDirectMove()
{
    FO_TRACE_ZONE(Map);

    if (!_directMove.has_value()) {
        return;
    }

    nptr<MapView> map {GetCurMap()};
    nptr<CritterHexView> cr {};

    if (map) {
        cr = map->GetCritter(_directMove->CritterId);
    }

    if (!cr) {
        _directMove.reset();
        return;
    }

    DirectMoveIntent& intent {_directMove.value()};
    bool interval_passed {GameTime.GetFrameTime() - intent.PlanTime >= std::chrono::milliseconds {Settings->Client.DirectMoveRetargetMinMs}};

    // A plan the server sent for the critter plays out first; the held direction resumes when it ends, and a blocked
    // direction is retried at the re-plan interval rather than every frame
    if (!IsDirectPlanPlaying(cr)) {
        if (!cr->IsMoving() && interval_passed) {
            PlanDirectMove(cr, "resume", intent.Speed, false);
        }

        return;
    }

    auto moving {cr->GetMoving()};
    FO_VERIFY_AND_THROW(moving, "Missing active movement state");

    if (intent.Dir != intent.PlanDir && interval_passed) {
        PlanDirectMove(cr, "turn", intent.Speed, false);
        return;
    }

    // The server and the other players run the plan only as far as the lease; it is renewed while the direction is
    // held, a few steps ahead of the critter, so a stall on the player's link stops them there instead of a trace ahead
    float32_t step_distance {moving->GetWholeDist() / numeric_cast<float32_t>(moving->GetSteps().size())};
    float32_t elapsed_distance {moving->GetElapsedTime().to_sec<float32_t>() * numeric_cast<float32_t>(moving->GetSpeed())};

    if (intent.LeaseDistance < moving->GetWholeDist() && intent.LeaseDistance - elapsed_distance <= step_distance * numeric_cast<float32_t>(Settings->Client.DirectMoveLeaseRenewSteps)) {
        intent.LeaseDistance = std::min(elapsed_distance + step_distance * numeric_cast<float32_t>(Settings->Client.DirectMoveLeaseSteps), moving->GetWholeDist());
        Net_SendMoveLease(cr, intent.PlanSeq, intent.LeaseDistance);
    }

    // A plan cut short by an obstacle ends where it ends; only a full one is followed by the next, at the speed the
    // server has left it at, before its last steps are walked, so the move never stops between plans
    if (intent.PlanReachedHorizon) {
        timespan remaining_time {moving->GetWholeTime() - moving->GetElapsedTime()};

        if (remaining_time.div<float64_t>(moving->GetWholeTime()) <= numeric_cast<float64_t>(Settings->Client.DirectMoveExtendAheadSteps) / numeric_cast<float64_t>(moving->GetSteps().size())) {
            PlanDirectMove(cr, "extend", moving->GetSpeed(), true);
        }
    }
}

static auto EvaluateTraceEndHex(mpos start_hex, const_span<mdir> steps, msize map_size) -> mpos
{
    mpos hex {start_hex};

    for (mdir step : steps) {
        bool step_ok {GeometryHelper::MoveHexByDir(hex, step, map_size)};
        FO_VERIFY_AND_THROW(step_ok, "Traced step leaves the map", start_hex, hex);
    }

    return hex;
}

void ClientEngine::PlanDirectMove(ptr<CritterHexView> cr, string_view reason, uint16_t speed, bool extends_run)
{
    FO_TRACE_ZONE(Map);

    int32_t horizon {Settings->Client.DirectMoveTraceSteps};
    int32_t extend_ahead {Settings->Client.DirectMoveExtendAheadSteps};
    int32_t lease_steps {Settings->Client.DirectMoveLeaseSteps};
    int32_t lease_renew_steps {Settings->Client.DirectMoveLeaseRenewSteps};
    FO_VERIFY_AND_THROW(horizon >= 1, "Client.DirectMoveTraceSteps must plan at least one step ahead", horizon);
    FO_VERIFY_AND_THROW(extend_ahead >= 0 && extend_ahead < horizon, "Client.DirectMoveExtendAheadSteps must leave part of a plan to walk before it is extended", extend_ahead, horizon);
    FO_VERIFY_AND_THROW(lease_steps >= 1 && lease_renew_steps >= 0 && lease_renew_steps < lease_steps, "Client.DirectMoveLeaseRenewSteps must renew a lease before it runs out", lease_steps, lease_renew_steps);
    FO_VERIFY_AND_THROW(_directMove.has_value(), "Direct movement plan requested without a held direction", cr->GetId());

    DirectMoveIntent& intent {_directMove.value()};
    bool continues_run {extends_run && !intent.PlanSlid};
    intent.Plan.reset();
    intent.PlanDir = intent.Dir;
    intent.PlanSpeed = speed;
    intent.PlanTime = GameTime.GetFrameTime();
    intent.PlanReachedHorizon = false;
    intent.PlanSlid = false;

    if (cr->GetIsAttached()) {
        return;
    }

    if (cr->IsMoving()) {
        cr->SynchronizeMoving();
    }

    bool prev_moving {cr->IsMoving()};

    cr->StopMoving();

    auto map {cr->GetMap()};
    mpos start_hex {cr->GetHex()};
    ipos16 start_hex_offset {cr->GetHexOffset()};

    // An extension of a straight run is projected onto the line the run began on, so rounding does not accumulate from
    // plan to plan; anything else starts a new line where the critter stands
    if (!continues_run) {
        intent.RayHex = start_hex;
        intent.RayHexOffset = start_hex_offset;
    }

    auto make_trace_input {[&]() -> TraceDirectionInput {
        TraceDirectionInput trace_input {};
        trace_input.StartHex = start_hex;
        trace_input.StartHexOffset = start_hex_offset;
        trace_input.RayHex = intent.RayHex;
        trace_input.RayHexOffset = intent.RayHexOffset;
        trace_input.Dir = intent.Dir;
        trace_input.MaxSteps = horizon;
        trace_input.Multihex = cr->GetMultihex();
        trace_input.Slide = Settings->Client.DirectMoveSlide;
        return trace_input;
    }};

    cr->SetPassingCritterId({});
    ident_t blocker_id {};
    timespan look_ahead {EvaluateFirstStepLookAhead(speed)};
    TraceDirectionOutput trace {map->TraceMoveWay(make_trace_input(), cr, look_ahead)};

    // Nothing leads along the one ahead either: when it comes the other way and no way leads round, the two pass
    // through each other
    if (trace.Steps.empty() && Settings->Geometry.CritterBlockPass) {
        TraceDirectionOutput open_trace {map->TraceMoveWay(make_trace_input())};

        if (!open_trace.Steps.empty()) {
            mpos open_end_hex {EvaluateTraceEndHex(start_hex, open_trace.Steps, map->GetSize())};
            int32_t max_length {numeric_cast<int32_t>(open_trace.Steps.size()) + Settings->Geometry.PathFindCritterDetour};
            (void)FindLocalWay(cr, open_end_hex, 0, {}, look_ahead, max_length);

            // A held direction does not turn into a way round, so the one at rest ahead holds it up even where there is one
            if (cr->GetPassingCritterId() != ident_t {}) {
                trace = std::move(open_trace);
            }
            else {
                mpos first_hex {EvaluateTraceEndHex(start_hex, const_span<mdir> {open_trace.Steps}.first(1), map->GetSize())};
                auto blocker {map->FindPassBlocker(cr, first_hex, cr->GetMultihex(), look_ahead)};

                if (blocker && blocker->Resting) {
                    blocker_id = blocker->CritterId;
                }
            }
        }
    }

    // A walk that ends short of its horizon does not end where another critter rests
    if (std::cmp_less(trace.Steps.size(), horizon)) {
        size_t free_steps {trace.Steps.size()};

        while (free_steps != 0 && map->FindStopBlocker(cr, EvaluateTraceEndHex(start_hex, const_span<mdir> {trace.Steps}.first(free_steps), map->GetSize()), look_ahead).has_value()) {
            free_steps--;
        }

        if (free_steps != trace.Steps.size()) {
            trace.EndHexOffset = {};
            trace.Steps.resize(free_steps);

            while (!trace.ControlSteps.empty() && trace.ControlSteps.back() >= free_steps) {
                trace.ControlSteps.pop_back();
            }

            if (free_steps != 0) {
                trace.ControlSteps.emplace_back(numeric_cast<uint16_t>(free_steps));
            }
        }
    }

    size_t steps_count {trace.Steps.size()};
    intent.PlanSlid = trace.Slid;

    if (Settings->Network.MoveSyncTrace) {
        TraceMoveSync("dir_plan", strex("cr={} reason={} dir={} speed={} steps={} slid={} hex={},{}", cr->GetId(), reason, intent.Dir.angle(), speed, steps_count, trace.Slid ? 1 : 0, start_hex.x, start_hex.y).strv());
    }

    if (steps_count == 0) {
        if (prev_moving) {
            EndLocalMove(cr, start_hex, speed);
        }

        ReportCritterInWay(cr, blocker_id);
        return;
    }

    refcount_ptr<MovingContext> plan {safe_alloc::make_refcounted<MovingContext>(map->GetSize(), speed, std::move(trace.Steps), std::move(trace.ControlSteps), GameTime.GetFrameTime(), timespan::zero, start_hex, start_hex_offset, trace.EndHexOffset)};
    plan->ValidateRuntimeState();

    // A fresh plan is leased a few steps ahead; ProcessDirectMove renews the lease while the direction is held
    float32_t step_distance {plan->GetWholeDist() / numeric_cast<float32_t>(steps_count)};
    intent.Plan = plan;
    intent.PlanSeq = ++_directPlanSeq;
    intent.LeaseDistance = std::min(step_distance * numeric_cast<float32_t>(lease_steps), plan->GetWholeDist());
    intent.PlanReachedHorizon = std::cmp_equal(steps_count, horizon);
    mpos end_hex {plan->GetEndHex()};
    cr->SetMoving(std::move(plan));
    cr->RefreshView();
    Net_SendMove(cr, end_hex);
}

// Once a second: how many frames the client drew and its longest frame. Movement is processed once a frame, so a
// client drawing a few frames a second measures its host, not the synchronization
void ClientEngine::TraceFrameHealth()
{
    // The trace line carries the synchronized time, which exists only once the server has sent it
    if (!GameTime.IsTimeSynchronized()) {
        return;
    }

    nanotime frame_time {GameTime.GetFrameTime()};

    if (_frameHealthLast) {
        _frameHealthMaxGap = std::max(_frameHealthMaxGap, frame_time - _frameHealthLast);
    }
    else {
        _frameHealthStart = frame_time;
    }

    _frameHealthLast = frame_time;
    _frameHealthFrames++;

    if (frame_time - _frameHealthStart >= FRAME_HEALTH_REPORT_INTERVAL) {
        TraceMoveSync("frames", strex("n={} ms={} max_ms={}", _frameHealthFrames, (frame_time - _frameHealthStart).milliseconds(), _frameHealthMaxGap.milliseconds()).strv());

        _frameHealthStart = frame_time;
        _frameHealthFrames = 0;
        _frameHealthMaxGap = timespan::zero;
    }
}

void ClientEngine::CritterMovingFinished(ptr<CritterHexView> cr, mpos end_hex)
{
    // The caller preserves chosen arrivals and locally predicted indirect plans before StopMoving clears
    // their origin. Playback of another entity's server plan never reaches this path
    if (!IsConnected()) {
        return;
    }

    // A walk finishing on the departed map has no server counterpart: the server already moved the critter away
    if (!_curMap || cr->GetMap() != _curMap) {
        return;
    }

    Net_SendMoveFinished(cr, end_hex);
}

void ClientEngine::TraceMoveSync(string_view event, string_view details)
{
    ident_t viewer {};

    if (auto chosen {GetMapChosen()}) {
        viewer = chosen->GetId();
    }

    WriteMoveSyncTrace("cl", event, GameTime.GetSynchronizedTime(), strex("viewer={} {}", viewer, details).strv());
}

void ClientEngine::CritterLookTo(ptr<CritterHexView> cr, mdir dir)
{
    auto prev_dir {cr->GetDir()};

    cr->ChangeLookDir(dir);

    if (cr->GetDir() != prev_dir) {
        Net_SendDir(cr);
    }
}

void ClientEngine::PlayVideo(string_view video_name, bool can_interrupt, bool enqueue)
{
    FO_TRACE_ZONE(Render);

    if (_video && enqueue) {
        _videoQueue.emplace_back(string(video_name), can_interrupt);
        return;
    }

    _video.reset();
    _videoQueue.clear();
    _videoCanInterrupt = can_interrupt;

    if (video_name.empty()) {
        return;
    }

    auto names {strex(video_name).split('|')};
    FO_VERIFY_AND_THROW(!names.empty(), "Video playback request produced no resource candidates after splitting the video name", video_name, can_interrupt);
    auto file {Resources.ReadFile(names.front())};

    if (!file) {
        return;
    }

    VideoClip video_clip {file.GetData()};
    auto video_tex {SprMngr.GetRender().CreateTexture(video_clip.GetSize(), true, false)};
    _video.emplace(std::move(video_clip), std::move(video_tex));

    if (names.size() > 1) {
        AudioMngr.StopMusic();

        if (!names[1].empty()) {
            AudioMngr.PlayMusic(names[1], timespan::zero);
        }
    }
}

void ClientEngine::ProcessVideo()
{
    FO_TRACE_ZONE(Render);

    if (_video) {
        _video->Tex->UpdateTextureRegion({}, _video->Tex->Size, _video->Clip.RenderFrame());
        SprMngr.DrawTexture(_video->Tex, false);

        if (_video->Clip.IsStopped()) {
            _video.reset();
            AudioMngr.StopMusic();
        }
    }

    if (!_video && !_videoQueue.empty()) {
        auto queue {copy(_videoQueue)};

        PlayVideo(std::get<0>(queue.front()), std::get<1>(queue.front()), false);

        queue.erase(queue.begin());
        _videoQueue = queue;
    }
}

void ClientEngine::ReleaseAbandonedOffscreenSurfaces() noexcept
{
    // Hands a surface the frame could not present back to the pool and unbinds it, so the render-target stack and this
    // list end the frame agreeing; unbinding is reported rather than raised because this also runs while unwinding
    while (!ActiveOffscreenSurfaces.empty()) {
        ptr<RenderTarget> rt {ActiveOffscreenSurfaces.back()};

        ActiveOffscreenSurfaces.pop_back();
        OffscreenSurfaces.emplace_back(rt);

        if (SprMngr.GetRtMngr().GetCurrentRenderTarget() == rt) {
            safe_call([this] { SprMngr.GetRtMngr().PopRenderTarget(); });
        }
    }
}

void ClientEngine::SetEffect(EffectType effectType, int64_t effectSubtype, string_view effectPath)
{
    auto reload_effect {[this, effectPath](ptr<RenderEffect> def_effect) -> ptr<RenderEffect> { return EffectMngr.ResolveEffect(def_effect, effectPath); }};

    uint32_t eff_type {static_cast<uint32_t>(effectType)};

    // An item chooses its own effect through the SpriteEffect property; only the shared slots are rebound here
    if (((eff_type & (static_cast<uint32_t>(EffectType::GenericSprite) | static_cast<uint32_t>(EffectType::CritterSprite))) != 0) && effectSubtype != 0) {
        throw ScriptException("Sprite effects of one entity are set through its SpriteEffect property, only the shared slot with subtype 0 can be rebound", effectType, effectSubtype);
    }

    if (((eff_type & static_cast<uint32_t>(EffectType::GenericSprite)) != 0) && effectSubtype == 0) {
        EffectMngr.Effects.Generic = EffectMngr.ResolveEffect(EffectMngr.Effects.GenericDefault, effectPath);
    }
    if (((eff_type & static_cast<uint32_t>(EffectType::CritterSprite)) != 0) && effectSubtype == 0) {
        EffectMngr.Effects.Critter = EffectMngr.ResolveEffect(EffectMngr.Effects.CritterDefault, effectPath);
    }
    if ((eff_type & static_cast<uint32_t>(EffectType::TileSprite)) != 0) {
        EffectMngr.Effects.Tile = EffectMngr.ResolveEffect(EffectMngr.Effects.TileDefault, effectPath);
    }
    if ((eff_type & static_cast<uint32_t>(EffectType::RoofSprite)) != 0) {
        EffectMngr.Effects.Roof = EffectMngr.ResolveEffect(EffectMngr.Effects.RoofDefault, effectPath);
    }
    if ((eff_type & static_cast<uint32_t>(EffectType::RainSprite)) != 0) {
        EffectMngr.Effects.Rain = EffectMngr.ResolveEffect(EffectMngr.Effects.RainDefault, effectPath);
    }

#if FO_ENABLE_3D
    if ((eff_type & static_cast<uint32_t>(EffectType::SkinnedMesh)) != 0) {
        EffectMngr.Effects.SkinnedModel = EffectMngr.ResolveEffect(EffectMngr.Effects.SkinnedModelDefault, effectPath);
    }
#endif

    if ((eff_type & static_cast<uint32_t>(EffectType::Interface)) != 0) {
        EffectMngr.Effects.Iface = EffectMngr.ResolveEffect(EffectMngr.Effects.IfaceDefault, effectPath);
    }

    if (((eff_type & static_cast<uint32_t>(EffectType::Font)) != 0) && effectSubtype == -1) {
        EffectMngr.Effects.Font = EffectMngr.ResolveEffect(EffectMngr.Effects.FontDefault, effectPath);
    }
    if (((eff_type & static_cast<uint32_t>(EffectType::Font)) != 0) && effectSubtype >= 0) {
        FontMngr.SetFontEffect(static_cast<FontType>(effectSubtype), reload_effect(EffectMngr.Effects.Font));
    }

    if ((eff_type & static_cast<uint32_t>(EffectType::Primitive)) != 0) {
        EffectMngr.Effects.Primitive = EffectMngr.ResolveEffect(EffectMngr.Effects.PrimitiveDefault, effectPath);
    }
    if ((eff_type & static_cast<uint32_t>(EffectType::Light)) != 0) {
        EffectMngr.Effects.Light = EffectMngr.ResolveEffect(EffectMngr.Effects.LightDefault, effectPath);
    }
    if ((eff_type & static_cast<uint32_t>(EffectType::Fog)) != 0) {
        EffectMngr.Effects.Fog = EffectMngr.ResolveEffect(EffectMngr.Effects.FogDefault, effectPath);
    }

    if ((eff_type & static_cast<uint32_t>(EffectType::FlushRenderTarget)) != 0) {
        EffectMngr.Effects.FlushRenderTarget = EffectMngr.ResolveEffect(EffectMngr.Effects.FlushRenderTargetDefault, effectPath);
    }
    if ((eff_type & static_cast<uint32_t>(EffectType::FlushPrimitive)) != 0) {
        EffectMngr.Effects.FlushPrimitive = EffectMngr.ResolveEffect(EffectMngr.Effects.FlushPrimitiveDefault, effectPath);
    }
    if ((eff_type & static_cast<uint32_t>(EffectType::FlushMap)) != 0) {
        EffectMngr.Effects.FlushMap = EffectMngr.ResolveEffect(EffectMngr.Effects.FlushMapDefault, effectPath);
    }
    if ((eff_type & static_cast<uint32_t>(EffectType::FlushLight)) != 0) {
        EffectMngr.Effects.FlushLight = EffectMngr.ResolveEffect(EffectMngr.Effects.FlushLightDefault, effectPath);
    }
    if ((eff_type & static_cast<uint32_t>(EffectType::FlushFog)) != 0) {
        EffectMngr.Effects.FlushFog = EffectMngr.ResolveEffect(EffectMngr.Effects.FlushFogDefault, effectPath);
    }

    if ((eff_type & static_cast<uint32_t>(EffectType::Offscreen)) != 0) {
        if (effectSubtype < 0) {
            throw ScriptException("Negative effect subtype");
        }

        OffscreenEffects.resize(std::max(OffscreenEffects.size(), numeric_cast<size_t>(effectSubtype) + 1));
        OffscreenEffects[numeric_cast<size_t>(effectSubtype)] = reload_effect(EffectMngr.Effects.GenericDefault);
    }
}

void ClientEngine::SetEffectScriptValue(EffectType effectType, int64_t effectSubtype, int32_t valueIndex, float32_t value)
{
    SetEffectScriptValues(effectType, effectSubtype, valueIndex, const_span<float32_t> {&value, 1});
}

void ClientEngine::SetEffectScriptValues(EffectType effectType, int64_t effectSubtype, int32_t valueStartIndex, const_span<float32_t> values, int32_t valuesOffset, int32_t valuesCount)
{
    int32_t values_size {numeric_cast<int32_t>(values.size())};

    if (valuesOffset < 0 || valuesOffset > values_size) {
        throw ScriptException("Effect script values offset is out of range", valuesOffset, values_size);
    }

    int32_t actual_values_count {valuesCount};

    if (actual_values_count < 0) {
        actual_values_count = values_size - valuesOffset;
    }
    if (actual_values_count < 0 || actual_values_count > values_size - valuesOffset) {
        throw ScriptException("Effect script values count is out of range", actual_values_count, values_size, valuesOffset);
    }
    if (valueStartIndex < 0 || valueStartIndex > numeric_cast<int32_t>(EFFECT_SCRIPT_VALUES)) {
        throw ScriptException("Effect script value index is out of range", valueStartIndex);
    }
    if (actual_values_count > numeric_cast<int32_t>(EFFECT_SCRIPT_VALUES) - valueStartIndex) {
        throw ScriptException("Effect script value range is out of range", valueStartIndex, actual_values_count);
    }

    auto effect {ResolveRequiredEffectScriptValueTarget(effectType, effectSubtype)};

    const_span<float32_t> selected_values {};

    if (actual_values_count != 0) {
        selected_values = values.subspan(numeric_cast<size_t>(valuesOffset), numeric_cast<size_t>(actual_values_count));
    }

    EffectMngr.SetEffectScriptValues(effect, valueStartIndex, selected_values);
}

void ClientEngine::ClearEffectScriptValues(EffectType effectType, int64_t effectSubtype)
{
    auto effect {ResolveRequiredEffectScriptValueTarget(effectType, effectSubtype)};

    EffectMngr.ClearEffectScriptValues(effect);
}

auto ClientEngine::GetOffscreenEffect(int32_t effectSubtype) -> ptr<RenderEffect>
{
    if (effectSubtype < 0 || effectSubtype >= numeric_cast<int32_t>(OffscreenEffects.size()) || !OffscreenEffects[numeric_cast<size_t>(effectSubtype)]) {
        throw ScriptException("Invalid effect subtype");
    }

    return OffscreenEffects[numeric_cast<size_t>(effectSubtype)];
}

auto ClientEngine::ResolveEffectScriptValueTarget(EffectType effectType, int64_t effectSubtype) -> nptr<RenderEffect>
{
    switch (effectType) {
    case EffectType::GenericSprite:
        if (effectSubtype != 0) {
            if (effectSubtype < 0 || effectSubtype > std::numeric_limits<uint32_t>::max()) {
                throw ScriptException("Invalid generic sprite effect subtype", effectSubtype);
            }

            auto map {GetCurMap()};
            if (!map) {
                throw ScriptException("Current map is not available");
            }

            auto item {map->GetItem(ident_t {numeric_cast<uint32_t>(effectSubtype)})};
            if (!item) {
                throw ScriptException("Generic sprite effect target item not found", effectSubtype);
            }

            return item->GetResolvedDrawEffect();
        }

        return EffectMngr.Effects.Generic;

    case EffectType::CritterSprite:
        if (effectSubtype != 0) {
            if (effectSubtype < 0 || effectSubtype > std::numeric_limits<uint32_t>::max()) {
                throw ScriptException("Invalid critter sprite effect subtype", effectSubtype);
            }

            auto map {GetCurMap()};
            if (!map) {
                throw ScriptException("Current map is not available");
            }

            auto cr {map->GetCritter(ident_t {numeric_cast<uint32_t>(effectSubtype)})};
            if (!cr) {
                throw ScriptException("Critter sprite effect target critter not found", effectSubtype);
            }

            return cr->GetResolvedDrawEffect();
        }

        return EffectMngr.Effects.Critter;

    case EffectType::TileSprite:
        return EffectMngr.Effects.Tile;

    case EffectType::RoofSprite:
        return EffectMngr.Effects.Roof;

    case EffectType::RainSprite:
        return EffectMngr.Effects.Rain;

#if FO_ENABLE_3D
    case EffectType::SkinnedMesh:
        return EffectMngr.Effects.SkinnedModel;
#endif

    case EffectType::Interface:
        return EffectMngr.Effects.Iface;

    case EffectType::Font:
        if (effectSubtype != -1) {
            throw ScriptException("Per-font script values are not supported");
        }

        return EffectMngr.Effects.Font;

    case EffectType::Primitive:
        return EffectMngr.Effects.Primitive;

    case EffectType::Light:
        return EffectMngr.Effects.Light;

    case EffectType::Fog:
        return EffectMngr.Effects.Fog;

    case EffectType::FlushRenderTarget:
        return EffectMngr.Effects.FlushRenderTarget;

    case EffectType::FlushPrimitive:
        return EffectMngr.Effects.FlushPrimitive;

    case EffectType::FlushMap:
        return EffectMngr.Effects.FlushMap;

    case EffectType::FlushLight:
        return EffectMngr.Effects.FlushLight;

    case EffectType::FlushFog:
        return EffectMngr.Effects.FlushFog;

    case EffectType::Offscreen:
        if (effectSubtype < 0 || effectSubtype > std::numeric_limits<int32_t>::max()) {
            throw ScriptException("Invalid offscreen effect subtype", effectSubtype);
        }

        return GetOffscreenEffect(numeric_cast<int32_t>(effectSubtype));

    default:
        throw ScriptException("Unsupported effect script value target", static_cast<uint32_t>(effectType), effectSubtype);
    }
}

auto ClientEngine::ResolveRequiredEffectScriptValueTarget(EffectType effectType, int64_t effectSubtype) -> ptr<RenderEffect>
{
    auto effect {ResolveEffectScriptValueTarget(effectType, effectSubtype)};

    if (!effect) {
        throw ScriptException("Effect script value target is not loaded", static_cast<uint32_t>(effectType), effectSubtype);
    }

    if (!effect->IsNeedScriptValueBuf()) {
        throw ScriptException("Effect does not declare ScriptValueBuf", static_cast<uint32_t>(effectType), effectSubtype);
    }

    return effect;
}

// Averages every factor x factor block into one pixel; edge blocks average only the pixels that exist
static auto DownscalePixels(const_span<ucolor> pixels, isize32 size, int32_t factor, isize32 result_size) -> vector<ucolor>
{
    vector<ucolor> result {vector<ucolor>(numeric_cast<size_t>(result_size.width) * numeric_cast<size_t>(result_size.height))};

    for (int32_t y {0}; y < result_size.height; y++) {
        for (int32_t x {0}; x < result_size.width; x++) {
            uint32_t r {0};
            uint32_t g {0};
            uint32_t b {0};
            uint32_t a {0};
            uint32_t count {0};

            for (int32_t sy {y * factor}; sy < std::min((y + 1) * factor, size.height); sy++) {
                for (int32_t sx {x * factor}; sx < std::min((x + 1) * factor, size.width); sx++) {
                    ucolor pixel {pixels[numeric_cast<size_t>(sy) * numeric_cast<size_t>(size.width) + numeric_cast<size_t>(sx)]};
                    r += pixel.comp.r;
                    g += pixel.comp.g;
                    b += pixel.comp.b;
                    a += pixel.comp.a;
                    count++;
                }
            }

            result[numeric_cast<size_t>(y) * numeric_cast<size_t>(result_size.width) + numeric_cast<size_t>(x)] = ucolor {numeric_cast<uint8_t>(r / count), numeric_cast<uint8_t>(g / count), numeric_cast<uint8_t>(b / count), numeric_cast<uint8_t>(a / count)};
        }
    }

    return result;
}

FO_END_NAMESPACE
