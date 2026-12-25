// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "AgentHost.h"
#include "Application.h"
#include "AudioManager.h"
#include "CacheStorage.h"
#include "ClientConnection.h"
#include "CritterFramesCache.h"
#include "CritterHexView.h"
#include "CritterView.h"
#include "EffectManager.h"
#include "EngineBase.h"
#include "Entity.h"
#include "FontManager.h"
#include "Geometry.h"
#include "ImGuiStuff.h"
#include "ItemHexView.h"
#include "ItemView.h"
#include "LocationView.h"
#include "MapView.h"
#include "ModelInstance.h"
#include "ModelSprites.h"
#include "NetBuffer.h"
#include "PlayerView.h"
#include "ProtoManager.h"
#include "ResourceManager.h"
#include "ScriptSystem.h"
#include "Settings.h"
#include "SpriteManager.h"
#include "TextPack.h"
#include "VideoClip.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(ResourcesOutdatedException);

struct VideoPlaybackResources
{
    VideoClip Clip;
    unique_ptr<RenderTexture> Tex;
};

// Script-owned controller for a video clip and render texture created by Game.CreateVideoPlayback and advanced by Game.DrawVideoPlayback
///@ ExportRefType Client RefCounted Export = Stopped
class VideoPlayback : public refcounted<VideoPlayback>
{
public:
    optional<VideoPlaybackResources> PlaybackResources {};
    // Becomes true after DrawVideoPlayback observes that the underlying clip has stopped and releases its playback resources
    bool Stopped {};
};

auto GetClientResources(const ClientSettings& settings) -> FileSystem;
auto GetClientResourceIndexPath(const ClientSettings& settings) -> string;

// Application an engine reports to agents: the standalone viewers run on the client constructor for content services only
enum class ClientAgentRole : uint8_t
{
    Client,
    Viewer,
};

class ClientEngine : public BaseEngine, public AnimationResolver
{
    friend class ClientScriptSystem;
    friend class ClientEntity;

public:
    explicit ClientEngine(ptr<GlobalSettings> settings, FileSystem&& resources, ptr<IAppWindow> window, ClientAgentRole agent_role = ClientAgentRole::Client); // For client and viewers
    explicit ClientEngine(ptr<GlobalSettings> settings, FileSystem&& resources, ptr<IAppWindow> window, const MetadataRegistrar& mapper_registrar); // For mapper
    ClientEngine(const ClientEngine&) = delete;
    ClientEngine(ClientEngine&&) noexcept = delete;
    auto operator=(const ClientEngine&) = delete;
    auto operator=(ClientEngine&&) noexcept = delete;
    ~ClientEngine() override;

    [[nodiscard]] auto GetEngine() -> ptr<ClientEngine> { return this; }
    [[nodiscard]] auto IsConnecting() const noexcept -> bool;
    [[nodiscard]] auto IsConnected() const noexcept -> bool;
    [[nodiscard]] auto GetConnection() noexcept -> ptr<ClientConnection> { return &_conn; }
    [[nodiscard]] auto GetChosen() noexcept -> nptr<CritterView>;
    [[nodiscard]] auto GetMapChosen() noexcept -> nptr<CritterHexView>;
    [[nodiscard]] auto GetOffMapCritter(ident_t cr_id) -> nptr<CritterView>;
    [[nodiscard]] auto GetOffMapCritters() const noexcept -> const_span<refcount_ptr<CritterView>> { return _offMapCritters; }
    [[nodiscard]] auto GetOffMapCritters() noexcept -> span<refcount_ptr<CritterView>> { return _offMapCritters; }
    [[nodiscard]] auto GetCurLang() const noexcept -> const TextPack& { return _curLang; }
    [[nodiscard]] auto GetDeliveredTexts() const noexcept -> const TextPack& { return _deliveredTexts; }
    [[nodiscard]] auto GetCurLangPack(TextPackKey key) const -> const TextPack&;
    [[nodiscard]] auto GetLangPack(string_view lang_name) -> const TextPack&;
    [[nodiscard]] auto IsVideoPlaying() const noexcept -> bool { return !!_video || !_videoQueue.empty(); }
    [[nodiscard]] auto GetCurPlayer() noexcept -> nptr<PlayerView> { return _curPlayer; }
    [[nodiscard]] auto GetCurLocation() noexcept -> nptr<LocationView> { return _curLocation; }
    [[nodiscard]] auto GetCurMap() noexcept -> nptr<MapView> { return _curMap; }
    [[nodiscard]] auto GetCurMap() const noexcept -> nptr<const MapView> { return _curMap; }
    [[nodiscard]] auto GetDepartedMap() noexcept -> nptr<MapView> { return _departedMap; }
#if FO_HAVE_AGENT_CLIENT
    [[nodiscard]] auto GetAgentHost() noexcept -> nptr<AgentHost> { return _agentHost; }
#endif
#if FO_HAVE_AGENT_VIEWERS
    // A viewer host appears after the engine scripts initialized, so it carries only engine and viewer tools;
    // the viewer dispatches main-loop calls in its own frame, and frontend.capture reads its preview target
    void StartViewerAgentHost(const function<void(AgentHost&)>& register_tools, function<nptr<const RenderTexture>()> capture_source);
#endif

    auto ResolveCritterAnimationSprite(hstring model_name, CritterStateAnim state_anim, CritterActionAnim action_anim) -> shared_ptr<SpriteSheet> override;
    auto ResolveCritterAnimationSubstitute(hstring base_model_name, CritterStateAnim base_state_anim, CritterActionAnim base_action_anim, hstring& model_name, CritterStateAnim& state_anim, CritterActionAnim& action_anim) -> bool override;

    void ScheduleDelayedCallback(timespan delay, function<void()> body) override;
    void ProcessScheduledCallbacks();
    // Script calls never destroy entities: removals and disconnects they request run here, between script calls
    void DeferTeardown(function<void()> teardown);
    void ProcessDeferredTeardown();

    void MainLoop();
    void ChangeLanguage(string_view lang_name);
    void ProcessInputEvent(const InputEvent& ev);
    // Last complete frame of the main render target with rows top to bottom, averaged down to max_side when positive
    auto CaptureScreen(int32_t max_side, isize32& size) -> vector<ucolor>;
    auto CaptureTexture(ptr<const RenderTexture> texture, int32_t max_side, isize32& size) const -> vector<ucolor>;
    void SetEffect(EffectType effectType, int64_t effectSubtype, string_view effectPath);
    void SetEffectScriptValue(EffectType effectType, int64_t effectSubtype, int32_t valueIndex, float32_t value);
    void SetEffectScriptValues(EffectType effectType, int64_t effectSubtype, int32_t valueStartIndex, const_span<float32_t> values, int32_t valuesOffset = 0, int32_t valuesCount = -1);
    void ClearEffectScriptValues(EffectType effectType, int64_t effectSubtype);
    auto GetOffscreenEffect(int32_t effectSubtype) -> ptr<RenderEffect>;

    auto AnimLoad(hstring name, AtlasType atlas_type) -> uint32_t;
    auto AnimLoad(hstring name, AtlasType atlas_type, mdir dir) -> uint32_t;
    auto AnimAdd(shared_ptr<Sprite> sprite) -> uint32_t;
    void AnimFree(uint32_t anim_id);
    auto AnimGetSpr(uint32_t anim_id) -> nptr<Sprite>;
    auto AnimGetScreenShift(uint32_t anim_id) const -> ipos32;

    void Connect();
    void Disconnect();
    void RequestDisconnect();
    // Ends the retention of the departed map; it is destroyed before its next processing
    void ReleaseDepartedMap();

    // A direction is held until a stop or another order and is walked as short plans extended on the fly, not as a
    // path to a point far ahead; see ProcessDirectMove
    void CritterMoveTo(ptr<CritterHexView> cr, variant<tuple<mpos, ipos16, int32_t>, mdir> pos_or_dir, int32_t speed);
    void CritterLookTo(ptr<CritterHexView> cr, mdir dir);
    void CritterMovingFinished(ptr<CritterHexView> cr, mpos end_hex);
    // Writes one client-side MOVESYNC line tagged with this client's chosen critter as the viewer, so several
    // clients writing into one log stay apart. Call sites test Network.MoveSyncTrace first
    void TraceMoveSync(string_view event, string_view details);
    void PlayVideo(string_view video_name, bool can_interrupt, bool enqueue);

    auto GetEntity(ident_t id) -> refcount_nptr<ClientEntity>;
    void RegisterEntity(ptr<ClientEntity> entity);
    void UnregisterEntity(ptr<ClientEntity> entity);

    void Shutdown() override;

    // Runs once after client initialization completes
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnStart);
    // Runs during client shutdown before script modules are finalized
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnFinish);
    // Runs immediately before a requested network connection attempt starts
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnConnecting);
    // Runs when a network connection attempt fails
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnConnectingFailed);
    // Runs when the client transport connection is established
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnConnected);
    // Runs after the client transport connection closes
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnDisconnected);
    // Runs when the server has replaced the texts it delivered with their translation into the language the client
    // switched to; text resolved from them earlier is in the previous language
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnServerTextsReplaced);
    // Runs when the server accepts login and the client receives the login-success message
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnLoginSuccess);
    // Runs for an informational message received from the server
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnInfoMessage, EngineInfoMessage /*infoMessage*/, string /*extraText*/);
    // Reports a bounded, drained script overrun summary before the next OnLoop callback
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnScriptOverrun, string /*entry*/, timespan /*execution*/, timespan /*lockWait*/, int32_t /*count*/);
    // Runs once per client frame after networking, input, scheduled callbacks, and time events, before map processing
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnLoop);
    // Runs when the map view's screen offset changes
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnScreenScroll);
    // Runs during the script drawing scope of each client frame, before queued video is processed
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnRenderIface);
    // Runs when the map render cache is rebuilt
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnRenderMap_Rebuild, ptr<MapView> /*map*/);
    // Runs immediately before the map tile pass for `drawArea`
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnRenderMap_BeforeTiles, ptr<MapView> /*map*/, irect32 /*drawArea*/);
    // Runs immediately after the map tile pass for `drawArea`
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnRenderMap_AfterTiles, ptr<MapView> /*map*/, irect32 /*drawArea*/);
    // Runs immediately before the flat-sprite pass for `drawArea`
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnRenderMap_BeforeFlatSprites, ptr<MapView> /*map*/, irect32 /*drawArea*/);
    // Runs immediately after the flat-sprite pass for `drawArea`
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnRenderMap_AfterFlatSprites, ptr<MapView> /*map*/, irect32 /*drawArea*/);
    // Runs immediately before the map lighting pass for `drawArea` when lighting is enabled
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnRenderMap_BeforeLighting, ptr<MapView> /*map*/, irect32 /*drawArea*/);
    // Runs immediately after the map lighting pass for `drawArea` when lighting is enabled
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnRenderMap_AfterLighting, ptr<MapView> /*map*/, irect32 /*drawArea*/);
    // Runs immediately before the regular map-sprite pass for `drawArea`
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnRenderMap_BeforeSprites, ptr<MapView> /*map*/, irect32 /*drawArea*/);
    // Runs immediately after the regular map-sprite pass for `drawArea`
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnRenderMap_AfterSprites, ptr<MapView> /*map*/, irect32 /*drawArea*/);
    // Runs immediately before the fog pass for `drawArea` when fog rendering is enabled
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnRenderMap_BeforeFog, ptr<MapView> /*map*/, irect32 /*drawArea*/);
    // Runs immediately after the fog pass for `drawArea` when fog rendering is enabled
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnRenderMap_AfterFog, ptr<MapView> /*map*/, irect32 /*drawArea*/);
    // Runs after regular sprites and the optional fog pass for `drawArea`
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnRenderMap_AfterSpritesAndFog, ptr<MapView> /*map*/, irect32 /*drawArea*/);
    // Runs before the map render target is flushed to the main scene for `drawArea`
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnRenderMap_BeforeFlushMap, ptr<MapView> /*map*/, irect32 /*drawArea*/);
    // Runs after the map render target is flushed to the main scene for `drawArea`
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnRenderMap_AfterFlushMap, ptr<MapView> /*map*/, irect32 /*drawArea*/);
    // Runs for a mouse-button press; wheel steps are exposed as paired virtual button presses and releases
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnMouseDown, MouseButton /*button*/);
    // Runs for a mouse-button release; wheel steps are exposed as paired virtual button presses and releases
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnMouseUp, MouseButton /*button*/);
    // Runs for mouse movement and reports the frame-relative delta in `offsetPos`
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnMouseMove, ipos32 /*offsetPos*/);
    // Runs when a touch contact begins at `screenPos`
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnTouchDown, int64_t /*fingerId*/, ipos32 /*screenPos*/);
    // Runs when a touch contact moves, with current screen position and movement delta
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnTouchMove, int64_t /*fingerId*/, ipos32 /*screenPos*/, ipos32 /*offsetPos*/);
    // Runs when a touch contact ends at `screenPos`
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnTouchUp, int64_t /*fingerId*/, ipos32 /*screenPos*/);
    // Runs for a recognized single tap at `screenPos`
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnTouchTap, ipos32 /*screenPos*/);
    // Runs for a recognized double tap at `screenPos`
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnTouchDoubleTap, ipos32 /*screenPos*/);
    // Runs for a touch-scroll gesture with current screen position and scroll delta
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnTouchScroll, ipos32 /*screenPos*/, ipos32 /*offsetPos*/);
    // Runs for a touch-zoom gesture with its center and multiplicative `factor`
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnTouchZoom, ipos32 /*screenPos*/, float32_t /*factor*/);
    // Runs for a key press and includes the associated text input when available
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnKeyDown, KeyCode /*key*/, string /*text*/);
    // Runs for a key release
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnKeyUp, KeyCode /*key*/);
    // Runs on frames where the application window is not focused and input polling is skipped
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnInputLost);
    // Runs when a critter enters the client's current visible entity set
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterIn, ptr<CritterView> /*cr*/);
    // Runs before a critter leaves the client's current visible entity set
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterOut, ptr<CritterView> /*cr*/);
    // Runs when a still-visible critter changes visibility mode
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterVisibilityModeChanged, ptr<CritterView> /*cr*/, CritterVisibilityMode /*mode*/);
    // Runs when an item enters the client's current map-item set
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnItemMapIn, ptr<ItemView> /*item*/);
    // Runs before an item leaves the client's current map-item set
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnItemMapOut, ptr<ItemView> /*item*/);
    // Runs when an item enters the chosen critter's inventory
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnItemInvIn, ptr<ItemView> /*item*/);
    // Runs when an item leaves the chosen critter's inventory, using a detached snapshot of the removed item
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnItemInvOut, ptr<ItemView> /*item*/);
    // Runs when a custom entity enters the client's replicated entity set
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCustomEntityIn, ptr<ClientEntity> /*entity*/);
    // Runs before a custom entity leaves the client's replicated entity set
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCustomEntityOut, ptr<ClientEntity> /*entity*/);
    // Runs before a local map view is created; handlers may replace `screenSize` for that map
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnPreLoadMap, hstring /*locPid*/, hstring /*mapPid*/, isize32& /*screenSize*/);
    // Runs after a map or off-map load message has established the new client map context
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnMapLoad);
    // Runs when the server confirms map placement and the client marks the map fully loaded
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnMapLoaded);
    // Runs while the current map context is being unloaded
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnMapUnload);
    // Runs for a server-delivered item batch reconstructed as detached client item views with project-defined context
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnReceiveItems, vector<ptr<ItemView>> /*items*/, any_t /*contextParam*/);
    // Runs after an item of a critter moves between slots, `Outside` meaning a local drop; the item is null where this client cannot see it, and `localCall` marks a local prediction
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterItemMoved, ptr<CritterView> /*cr*/, nptr<ItemView> /*item*/, CritterItemSlot /*fromSlot*/, CritterItemSlot /*toSlot*/, bool /*localCall*/);
    // Selects project animation identifiers and playback for a context and effective movement speed; normalizedPosition is a mode-dependent 2D frame position/phase or 3D clip start in [0,1], speed must be finite and positive
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterAnimationPlaybackInit, ptr<CritterView> /*cr*/, CritterStateAnim& /*stateAnim*/, CritterActionAnim& /*actionAnim*/, nptr<AbstractItem> /*contextItem*/, CritterAnimationContext /*context*/, int32_t /*movingSpeed*/, CritterAnimationFlags& /*flags*/, float32_t& /*normalizedPosition*/, float32_t& /*speed*/);
    // Runs after animation selection and before playback; `refreshAnim` distinguishes view refresh from a queued action
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterAnimationProcess, ptr<CritterView> /*cr*/, CritterStateAnim /*stateAnim*/, CritterActionAnim /*actionAnim*/, nptr<AbstractItem> /*contextItem*/, bool /*refreshAnim*/);
    // Runs when a playing 3D clip reaches an event authored in it; `boneName` is the event point, empty for an event without one
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterAnimationEvent, ptr<CritterView> /*cr*/, hstring /*eventName*/, hstring /*boneName*/);
    // Resolves a project-owned 2D animation; a nonzero sprId transfers a loaded sprite handle to the engine, while StopChain reports failure
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterAnimationSprite, hstring /*modelName*/, CritterStateAnim /*stateAnim*/, CritterActionAnim /*actionAnim*/, uint32_t& /*sprId*/);
    // Resolves an animation substitution; handlers may replace the model and animation pair, while `StopChain` reports resolution failure
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterAnimationSubstitute, hstring /*baseModelName*/, CritterStateAnim /*baseStateAnim*/, CritterActionAnim /*baseActionAnim*/, hstring& /*modelName*/, CritterStateAnim& /*stateAnim*/, CritterActionAnim& /*actionAnim*/);
    // Runs after the application reports a screen-size change
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnScreenSizeChanged);
    // Runs when the server requests that the client view map around `hex`
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnMapView, mpos /*hex*/);

    EffectManager EffectMngr;
    SpriteManager SprMngr;
    ResourceManager ResMngr;
    CritterFramesCache CritterFrames;
    FontManager FontMngr;
    AudioManager AudioMngr;
    CacheStorage Cache;

    ipos32 MousePos {};
    ipos32 ForcedMousePos {};
    bool HasForcedMousePos {};
    bool MouseGrabRequested {};

    bool CanDrawInScripts {};

    vector<nptr<RenderEffect>> OffscreenEffects {};
    vector<ptr<RenderTarget>> OffscreenSurfaces {};
    vector<ptr<RenderTarget>> ActiveOffscreenSurfaces {};
    vector<ptr<RenderTarget>> PreDirtyOffscreenSurfaces {};
    vector<ptr<RenderTarget>> DirtyOffscreenSurfaces {};

#if FO_ENABLE_3D
    vector<shared_ptr<ModelSprite>> DrawCritterModel {};
    vector<hstring> DrawCritterModelCrType {};
    vector<bool> DrawCritterModelFailedToLoad {};
    int32_t DrawCritterModelLayers[MODEL_LAYERS_COUNT] {};
#endif

protected:
    // Direction is the baked angle index of a directed geometry load, or -1 for every other load
    struct IfaceAnim
    {
        hstring Name {};
        AtlasType Atlas {};
        int32_t Direction {-1};
        ipos32 ScreenShift {};
        shared_ptr<Sprite> Anim {};
    };

    // A direction the player holds. Plan is the last plan made for it, which tells it apart from one the server sent;
    // RayHex/RayHexOffset is where the current straight run began, the line every extension of it stays on
    struct DirectMoveIntent
    {
        ident_t CritterId {};
        mdir Dir {};
        uint16_t Speed {};
        refcount_nptr<MovingContext> Plan {};
        mdir PlanDir {};
        uint16_t PlanSpeed {};
        nanotime PlanTime {};
        // The number the server knows the plan by, and how far into it the server and other players may run it
        uint32_t PlanSeq {};
        float32_t LeaseDistance {};
        bool PlanReachedHorizon {};
        bool PlanSlid {};
        mpos RayHex {};
        ipos16 RayHexOffset {};
    };

    // A way for the player's critter past the others
    struct LocalWay
    {
        optional<MapView::FindPathResult> Path {}; // Nothing when no way leads there
        vector<ident_t> MetBlockers {}; // See MovingContext::GetMetBlockers
        mpos EndHex {}; // Beside the ordered hex when that one is taken
        ident_t BlockerId {}; // The critter at rest that closes the way at its first step
    };

    auto IsDirectPlanPlaying(ptr<CritterHexView> cr) const -> bool;
    void SteerDirectMove(ptr<CritterHexView> cr, mdir dir, uint16_t speed);
    void ProcessDirectMove();
    void PlanDirectMove(ptr<CritterHexView> cr, string_view reason, uint16_t speed, bool extends_run);
    void ProcessCritterInWay();
    auto EvaluateFirstStepLookAhead(uint16_t speed) const -> timespan;
    auto FindLocalWay(ptr<CritterHexView> cr, mpos to_hex, int32_t cut, ipos16 to_hex_offset, timespan look_ahead, int32_t max_length = 0, vector<ident_t> met_blockers = {}) -> LocalWay;
    void StartLocalWay(ptr<CritterHexView> cr, uint16_t speed, LocalWay way, mpos ordered_hex);
    void EndLocalMove(ptr<CritterHexView> cr, mpos ahead_hex, uint16_t speed);
    void ReportCritterInWay(ptr<CritterHexView> cr, ident_t blocker_id);
    void TraceFrameHealth();
#if FO_HAVE_AGENT_CLIENT
    void CreateAgentHost(string_view app_role, AgentScope build_scope_cap);
    void RegisterClientAgentTools(bool with_input);
    void StartAgentHost();
#endif

    auto AnimLoadResolved(hstring name, AtlasType atlas_type, mdir dir, int32_t direction, ipos32 screen_shift) -> uint32_t;
    void CleanupSpriteCache();
    void DestroyInnerEntities();

    void ProcessInputEvents();
    void ProcessVideo();
    void ReleaseAbandonedOffscreenSurfaces() noexcept;

    void UnloadMap(bool keep_departed);
    void DepartMap(ptr<MapView> map);
    void DestroyDepartedMap();
    void ContinueMapArrival();
    auto ResolveEffectScriptValueTarget(EffectType effectType, int64_t effectSubtype) -> nptr<RenderEffect>;
    auto ResolveRequiredEffectScriptValueTarget(EffectType effectType, int64_t effectSubtype) -> ptr<RenderEffect>;

    void HandleOutboundRemoteCall(hstring name, ptr<Entity> caller, const_span<uint8_t> data, RemoteCallAudience audience) override;
    void HandleUnresolvedHash(hstring::hash_t hash);

    void Net_SendProperty(NetProperty type, ptr<const Property> prop, ptr<const Entity> entity);
    void Net_SendLanguage();
    void Net_SendDir(ptr<CritterHexView> cr);
    void Net_SendMove(ptr<CritterHexView> cr, mpos ordered_hex);
    void Net_SendMoveLease(ptr<CritterHexView> cr, uint32_t plan_seq, float32_t lease_distance);
    void Net_SendCritterInWay(ptr<CritterHexView> cr, ident_t blocker_id);
    void Net_SendStopMove(ptr<CritterHexView> cr);
    void Net_SendMoveFinished(ptr<CritterHexView> cr, mpos end_hex);

    void Net_OnConnect(ClientConnection::ConnectResult result);
    void Net_OnDisconnect();
    void Net_OnInitData();
    void Net_OnHashList();
    void Net_OnTextList();
    void Net_OnLoginSuccess();
    void Net_OnAddCritter();
    void Net_OnRemoveCritter();
    void Net_OnCritterVisibilityMode();
    void Net_OnInfoMessage();
    void Net_OnAddItemOnMap();
    void Net_OnRemoveItemFromMap();
    void Net_OnPlaceToGameComplete();
    void Net_OnProperty();
    void Net_OnCritterDir();
    void Net_OnCritterMove();
    void Net_OnCritterMoveSpeed();
    void Net_OnCritterMoveItem();
    void Net_OnCritterTeleport();
    void Net_OnCritterPos();
    void Net_OnCritterMoveLease();
    void Net_OnCritterAttachments();
    void Net_OnChosenAddItem();
    void Net_OnChosenRemoveItem();
    void Net_OnTimeSync();
    void Net_OnLoadMap();
    void Net_OnSomeItems();
    void Net_OnViewMap();
    void Net_OnRemoteCall();
    void Net_OnAddCustomEntity();
    void Net_OnRemoveCustomEntity();

    auto ReceiveDetachedItem() -> refcount_ptr<ItemView>;
    void ReceiveCustomEntities(nptr<Entity> holder);
    auto CreateCustomEntityView(ptr<Entity> holder, hstring entry, ident_t id, hstring pid, const vector<vector<uint8_t>>& data) -> ptr<CustomEntityView>;
    void ReceiveMoveCorrection();
    void ReceiveCritterMoving(nptr<CritterHexView> cr);

    void OnSendGlobalValue(ptr<Entity> entity, ptr<const Property> prop);
    void OnSendPlayerValue(ptr<Entity> entity, ptr<const Property> prop);
    void OnSendCritterValue(ptr<Entity> entity, ptr<const Property> prop);
    void OnSendItemValue(ptr<Entity> entity, ptr<const Property> prop);
    void OnSendMapValue(ptr<Entity> entity, ptr<const Property> prop);
    void OnSendLocationValue(ptr<Entity> entity, ptr<const Property> prop);

    void OnSetMapRemovedStaticItems(ptr<Entity> entity, ptr<const Property> prop);
    void OnSetCritterLookDistance(ptr<Entity> entity, ptr<const Property> prop);
    void OnSetCritterModelName(ptr<Entity> entity, ptr<const Property> prop);
    void OnSetCritterHideSprite(ptr<Entity> entity, ptr<const Property> prop);
    void OnSetCritterElevation(ptr<Entity> entity, ptr<const Property> prop);
    void OnSetCritterVisualOffset(ptr<Entity> entity, ptr<const Property> prop);
    void OnSetCritterDrawFlatten(ptr<Entity> entity, ptr<const Property> prop);
    void OnSetCritterLight(ptr<Entity> entity, ptr<const Property> prop);
    void OnSetItemFlags(ptr<Entity> entity, ptr<const Property> prop);
    void OnSetItemSomeLight(ptr<Entity> entity, ptr<const Property> prop);
    void OnSetItemPicMap(ptr<Entity> entity, ptr<const Property> prop);
    void OnSetItemOffsetCoords(ptr<Entity> entity, ptr<const Property> prop);
    void OnSetItemDrawOrderSubLayer(ptr<Entity> entity, ptr<const Property> prop);
    void OnSetItemHideSprite(ptr<Entity> entity, ptr<const Property> prop);
    void OnSetItemElevation(ptr<Entity> entity, ptr<const Property> prop);
    void OnSetItemSpriteEffect(ptr<Entity> entity, ptr<const Property> prop);

    ClientConnection _conn;
    bool _connectionRequest {};
    EventUnsubscriber _eventUnsubscriber {};
    TextPack _curLang {make_ptr(&Hashes)};
    string _reportedLangName {};
    // Entries of the collections the server keeps to itself, in the language this connection reads
    TextPack _deliveredTexts {make_ptr(&Hashes)};
    vector<pair<string, TextPack>> _langPackCache {};

    atomic_mutex _allEntitiesLocker {};
    unordered_map<ident_t, ptr<ClientEntity>> _allEntities FO_TSA_GUARDED_BY(_allEntitiesLocker) {};
    std::atomic<int32_t> _liveEntityCount {};
    vector<refcount_ptr<CritterView>> _offMapCritters {};
    refcount_nptr<PlayerView> _curPlayer {};
    refcount_nptr<LocationView> _curLocation {};
    refcount_nptr<MapView> _curMap {};
    // The map the player has just left, still processed so a transition can show it living
    refcount_nptr<MapView> _departedMap {};
    optional<nanotime> _departedMapReleaseTime {};
    refcount_nptr<CritterView> _chosen {};
    optional<DirectMoveIntent> _directMove {};
    uint32_t _directPlanSeq {};
    // The critter whose plan this client made last, the hex that plan was ordered to, when it was last turned by a critter
    // in its way, and the plan that leads it off a hex it may not stay on
    ident_t _localMoveCritterId {};
    mpos _orderedHex {};
    // The last correction the server numbered; orders name it, and one given before a correction arrived is known by that
    uint32_t _seenMoveCorrection {};
    nanotime _critterInWayTime {};
    refcount_nptr<MovingContext> _leaveHexPlan {};
    // The resting critter the server was last told of as the one that holds the player's critter up, and when
    ident_t _reportedBlockerId {};
    nanotime _reportedBlockerTime {};
    // Frames per trace window, so a movement measurement taken on a starved machine can tell itself apart
    nanotime _frameHealthStart {};
    nanotime _frameHealthLast {};
    int32_t _frameHealthFrames {};
    timespan _frameHealthMaxGap {};

    hstring _curMapLocPid {};
    int32_t _curMapIndexInLoc {};
    bool _mapLoaded {};
    bool _mapArriving {};
    timespan _mapArrivalFrameWork {};

    nptr<const Entity> _sendIgnoreEntity {};
    nptr<const Property> _sendIgnoreProperty {};

    vector<vector<uint8_t>> _globalsPropertiesData {};
    vector<vector<uint8_t>> _playerPropertiesData {};
    vector<vector<uint8_t>> _tempPropertiesData {};
    vector<vector<uint8_t>> _tempPropertiesDataExt {};
    vector<vector<uint8_t>> _tempPropertiesDataCustomEntity {};
    vector<uint8_t> _remoteCallData {};

    uint32_t _ifaceAnimCounter {};
    unordered_map<uint32_t, unique_ptr<IfaceAnim>> _ifaceAnimations {};
    unordered_multimap<tuple<hstring, AtlasType, int32_t>, unique_ptr<IfaceAnim>> _ifaceAnimationsCache {};

    struct ActiveVideoPlayback
    {
        VideoClip Clip;
        unique_ptr<RenderTexture> Tex;
    };

    optional<ActiveVideoPlayback> _video {};
    bool _videoCanInterrupt {};
    vector<tuple<string, bool>> _videoQueue {};

    // Sorted ascending by `FireTime`. Per-frame dispatch in `MainLoop` only needs to peek
    // the front and pop entries whose deadline passed; nothing scanned every frame
    struct ScheduledCallback
    {
        nanotime FireTime {};
        function<void()> Body {};
    };
    vector<ScheduledCallback> _scheduledCallbacks {};
    vector<function<void()>> _deferredTeardown {};

#if FO_HAVE_AGENT_CLIENT
    // Exists only when Agent.Enabled; released on shutdown after OnFinish so tool handlers never outlive the state they borrow
    unique_nptr<AgentHost> _agentHost {};
    string _agentRole {};
    function<nptr<const RenderTexture>()> _agentCaptureSource {};
#endif
};

FO_END_NAMESPACE
