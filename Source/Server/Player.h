// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "EntityProperties.h"
#include "EntityProtos.h"
#include "EntitySync.h"
#include "Geometry.h"
#include "ServerConnection.h"
#include "ServerEntity.h"

FO_BEGIN_NAMESPACE

class Item;
class Critter;
class Map;
class Location;
class MapManager;
struct OutboundRefs;

struct ViewMapContext
{
    ident_t MapId {};
    mpos Hex {};
    int32_t Radius {};
};

class Player final : public ServerEntity, public PlayerProperties
{
public:
    Player() = delete;
    Player(ptr<ServerEngine> engine, ident_t id, shared_ptr<ServerConnection> connection, nptr<const Properties> props = nullptr) noexcept;
    Player(const Player&) = delete;
    Player(Player&&) noexcept = delete;
    auto operator=(const Player&) = delete;
    auto operator=(Player&&) noexcept = delete;
    ~Player() override;

    [[nodiscard]] auto GetName() const noexcept -> string_view override;
    [[nodiscard]] FO_LTA_PROVIDES_COVER auto GetControlledCritter() noexcept -> nptr<Critter>;
    [[nodiscard]] FO_LTA_PROVIDES_COVER auto GetControlledCritter() const noexcept -> nptr<const Critter>;
    [[nodiscard]] auto GetMovementControlRevision() const noexcept -> uint64_t { return _movementControlRevision; }
    [[nodiscard]] auto GetLastMoveOrder() const noexcept -> uint32_t { return _lastMoveOrder.load(std::memory_order_acquire); }
    [[nodiscard]] auto GetMoveRefusals() const noexcept -> uint32_t { return _moveRefusals; }
    [[nodiscard]] auto GetSyncWidenEntity() noexcept -> refcount_nptr<ServerEntity> override;
    [[nodiscard]] auto GetSyncWidenEntity() const noexcept -> refcount_nptr<const ServerEntity> override;
    // The connection changes only under both the player's lock and the connection mutex, so the first is enough to read it
    [[nodiscard]] ptr<ServerConnection> GetConnection() noexcept FO_TSA_NO_ANALYSIS;
    [[nodiscard]] ptr<const ServerConnection> GetConnection() const noexcept FO_TSA_NO_ANALYSIS;
    [[nodiscard]] auto HoldConnection() -> shared_ptr<ServerConnection>;
    [[nodiscard]] auto GetViewMap() const noexcept -> nptr<const ViewMapContext>;
    [[nodiscard]] auto GetViewMapTarget() const noexcept -> nptr<const Map>;
    [[nodiscard]] auto GetViewMapTarget() noexcept -> nptr<Map>;
    [[nodiscard]] auto IsAreaView() const noexcept -> bool;
    [[nodiscard]] auto IsLoggingOut() const noexcept -> bool { return _loggingOut; }

    // A logout ends with the destruction of the player, so from here on no login takes the player over
    void MarkAsLoggingOut() noexcept { _loggingOut = true; }
    void SetName(string_view name);
    FO_LTA_BEFORE_DESTRUCTION void SetControlledCritter(ptr<Critter> cr) noexcept FO_TSA_EXCLUDES(_controlledCrLinkLocker);
    void ResetControlledCritter() noexcept FO_TSA_EXCLUDES(_controlledCrLinkLocker);
    // Every movement state sent to the player names the newest of its orders the state takes into account, so its client
    // passes over one that an order still on its way is about to change
    void SetLastMoveOrder(uint32_t order_seq) noexcept { _lastMoveOrder.store(order_seq, std::memory_order_release); }
    void DetachCritter();
    void SwapConnection(ptr<Player> other) noexcept;
    void SetIgnoreSendEntityProperty(nptr<const Entity> entity, nptr<const Property> prop) noexcept;
    FO_LTA_BEFORE_DESTRUCTION void SetViewMap(ptr<Map> map, mpos hex, int32_t radius = 0, nptr<Entity> context = nullptr);
    void RefreshViewMapVisibility(ptr<Map> map);
    void ResetViewMap() noexcept;
    void ClearAllAssociations() noexcept;

    FO_LTA_BEFORE_DESTRUCTION void Send_LoginSuccess();
    void Send_Moving(ptr<const Critter> from_cr);
    // Answers an order that is not carried out with what the critter does instead. The client takes it over even when it
    // has given a newer order since, and that one, given without knowing, is then answered too
    void Send_MovingRefusal(ptr<const Critter> from_cr);
    void Send_MovingSpeed(ptr<const Critter> from_cr);
    void Send_MovingLease(ptr<const Critter> from_cr);
    void Send_Dir(ptr<const Critter> from_cr);
    void Send_AddCritter(ptr<const Critter> cr);
    void Send_AddObservedCritter(ptr<const Critter> cr, CritterVisibilityMode mode = CritterVisibilityMode::Full);
    void Send_RemoveCritter(FO_LTA_ACCEPTS_DESTROYED ptr<const Critter> cr);
    void Send_CritterVisibilityMode(ptr<const Critter> cr, CritterVisibilityMode mode);
    void Send_LoadMap(nptr<const Map> map);
    void Send_Property(NetProperty type, ptr<const Property> prop, ptr<const Entity> entity);
    void Send_AddItemOnMap(ptr<const Item> item);
    void Send_RemoveItemFromMap(FO_LTA_ACCEPTS_DESTROYED ptr<const Item> item);
    void Send_ChosenAddItem(ptr<const Item> item);
    void Send_ChosenRemoveItem(ptr<const Item> item);
    void Send_Teleport(ptr<const Critter> cr, mpos to_hex);
    void Send_TimeSync();
    void Send_InfoMessage(EngineInfoMessage info_message, string_view extra_text = "");
    void Send_RemoteCall(hstring rpc_name, const_span<uint8_t> rpc_data);
    void Send_Ping(bool answer);
    void Send_HandshakeAnswer(bool compatibility_outdated, bool updater_outdated, bool metadata_outdated, string_view metadata_version);
    void Send_InitData(const_span<uint8_t> update_desc);
    auto Send_UpdateFileData(const_span<uint8_t> update_data, size_t max_portion_size) -> bool;
    void Send_Inventory(ptr<const Critter> from_cr, const_span<ptr<const Item>> items);
    void Send_ViewMap();
    void Send_PlaceToGameComplete();
    void Send_SomeItems(const_span<ptr<const Item>> items, bool owned, bool with_inner_entities, const any_t& context_param);
    void Send_Attachments(ptr<const Critter> from_cr, FO_LTA_ACCEPTS_DESTROYED nptr<const Critter> global_recipient = nullptr);
    void Send_AddCustomEntity(ptr<CustomEntity> entity, bool owned);
    void Send_RemoveCustomEntity(ident_t id);

    // Runs after a hard disconnect is observed, right after the global logout event and before this player's critter and view map are detached
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnLogout);
    // Runs after this player started controlling another critter instead of the one it controlled before
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterSwitched, ptr<Critter> /*cr*/, ptr<Critter> /*prevCr*/);

private:
    void SendCritter(ptr<const Critter> cr, bool is_chosen, CritterVisibilityMode vis_mode, bool send_movement);
    void SendItem(NetOutBuffer& out_buf, ptr<const Item> item, bool owned, bool with_inner_entities);
    void SendInnerEntities(NetOutBuffer& out_buf, ptr<const Entity> holder, bool owned);
    void SendMovingState(ptr<const Critter> from_cr, uint32_t refusal_seq);
    void SendCritterMoving(NetOutBuffer& out_buf, ptr<const Critter> cr, uint32_t refusal_seq);
    void NoteEntityRefs(NetOutBuffer& out_buf, ptr<const Entity> entity, bool owned) const;

    mutex _connectionLock {};
    FO_LTA_ENTITY_STORAGE shared_ptr<ServerConnection> _connection FO_TSA_GUARDED_BY(_connectionLock);
    // Unknown while a LoadMap attempt is incomplete or has failed
    optional<ident_t> _sentMapId FO_TSA_GUARDED_BY(_connectionLock) {};
    // Interned, so a sender without cover of this player reads a name that nothing frees or rewrites
    std::atomic<hstring> _name {};
    mutable atomic_mutex _controlledCrLinkLocker {};
    FO_LTA_PROVIDES_COVER std::atomic<Critter*> _controlledCr {};
    uint64_t _movementControlRevision {};
    std::atomic<uint32_t> _lastMoveOrder {};
    uint32_t _moveRefusals {};
    std::atomic<const void*> _sendIgnoreEntity {}; // Only compared, so nothing has to keep the entity in memory
    std::atomic<const Property*> _sendIgnoreProperty {};
    optional<ViewMapContext> _viewMap {};
    std::atomic<int32_t> _viewMapRadius {};
    refcount_nptr<Map> _viewMapTarget {};
    bool _loggingOut {};
    EntityLock _ownedLock {this};
};

FO_END_NAMESPACE
