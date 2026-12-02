// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Player.h"

#include "Critter.h"
#include "CritterManager.h"
#include "Item.h"
#include "Location.h"
#include "Map.h"
#include "MapManager.h"
#include "PropertiesSerializer.h"
#include "Server.h"
#include "Settings.h"

FO_BEGIN_NAMESPACE

Player::Player(ptr<ServerEngine> engine, ident_t id, shared_ptr<ServerConnection> connection, nptr<const Properties> props) noexcept :
    ServerEntity(engine, id, engine->GetPropertyRegistrar(ENTITY_TYPE_NAME), props, nullptr),
    PlayerProperties(*GetInitRef()),
    _connection {std::move(connection)},
    _movementControlRevision {engine->NextRevision()}
{
    FO_VALIDATE_ENTITY(NONE);
    FO_STRONG_ASSERT(_connection, "Player must have a connection");
    SetEntityLock(&_ownedLock);
}

Player::~Player()
{
    FO_VALIDATE_ENTITY(NONE);

    FO_VERIFY_AND_CONTINUE(!_controlledCr.load(std::memory_order_relaxed), "Player still controls a critter during destruction", GetId());
    FO_VERIFY_AND_CONTINUE(!_viewMap, "Player still has view map context during destruction", GetId());
    FO_VERIFY_AND_CONTINUE(!_viewMapTarget, "Player still has view map target during destruction", GetId());
    FO_VERIFY_AND_CONTINUE(!_sendIgnoreEntity.load(std::memory_order_relaxed), "Player still has send-ignore entity during destruction", GetId());
    FO_VERIFY_AND_CONTINUE(!_sendIgnoreProperty.load(std::memory_order_relaxed), "Player still has send-ignore property during destruction", GetId());
}

void Player::ClearAllAssociations() noexcept
{
    FO_VALIDATE_ENTITY(NONE);

    {
        scoped_lock locker {_controlledCrLinkLocker};

        _controlledCr.store(nullptr, std::memory_order_release);
    }

    _viewMap.reset();
    _viewMapTarget = nullptr;
    _sendIgnoreEntity.store(nullptr, std::memory_order_release);
    _sendIgnoreProperty.store(nullptr, std::memory_order_release);
}

auto Player::GetName() const noexcept -> string_view
{
    FO_VALIDATE_ENTITY(NONE);
    return _name;
}

auto Player::GetControlledCritter() noexcept -> nptr<Critter>
{
    FO_VALIDATE_ENTITY(NONE);
    return _controlledCr.load(std::memory_order_acquire);
}

auto Player::GetControlledCritter() const noexcept -> nptr<const Critter>
{
    FO_VALIDATE_ENTITY(NONE);
    return _controlledCr.load(std::memory_order_acquire);
}

ptr<ServerConnection> Player::GetConnection() noexcept FO_TSA_NO_ANALYSIS
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _connection;
}

ptr<const ServerConnection> Player::GetConnection() const noexcept FO_TSA_NO_ANALYSIS
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _connection;
}

auto Player::HoldConnection() -> shared_ptr<ServerConnection>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    scoped_lock conn_lock {_connectionLock};
    return _connection;
}

auto Player::GetViewMap() const noexcept -> nptr<const ViewMapContext>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _viewMap ? make_nptr(&*_viewMap) : nullptr;
}

auto Player::GetViewMapTarget() const noexcept -> nptr<const Map>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _viewMapTarget;
}

auto Player::GetViewMapTarget() noexcept -> nptr<Map>
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    return _viewMapTarget;
}

void Player::SetName(string_view name)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);

    string new_name {name};

    // A player with a database record restores its name from the record at the next login, so the record changes first
    // and a failed write leaves both names as they were
    if (IsPersistent() && GetId()) {
        _engine->DbStorage.Update(_engine->PlayersCollectionName, GetId(), PropertiesSerializer::NAME_DOCUMENT_KEY, AnyData::Value {new_name});
    }

    _name = std::move(new_name);
}

void Player::SetControlledCritter(nptr<Critter> cr)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);

    scoped_lock locker {_controlledCrLinkLocker};

    _movementControlRevision = _engine->NextRevision();
    _controlledCr.store(cr.get(), std::memory_order_release);
}

auto Player::GetSyncWidenEntity() noexcept -> refcount_nptr<ServerEntity>
{
    FO_VALIDATE_ENTITY(NONE);

    // The link is non-owning, so the pin is what keeps the critter alive for the caller; SetControlledCritter
    // clears it under the same lock before the critter can reach destruction
    scoped_lock locker {_controlledCrLinkLocker};

    return nptr<ServerEntity>(_controlledCr.load(std::memory_order_acquire)).try_hold_ref();
}

auto Player::GetSyncWidenEntity() const noexcept -> refcount_nptr<const ServerEntity>
{
    FO_VALIDATE_ENTITY(NONE);

    scoped_lock locker {_controlledCrLinkLocker};

    return nptr<const ServerEntity>(_controlledCr.load(std::memory_order_acquire)).try_hold_ref();
}

void Player::DetachCritter()
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);

    if (auto controlled_cr {_controlledCr.load(std::memory_order_acquire)}) {
        controlled_cr->DetachPlayer();
    }
}

// FO_TSA_NO_ANALYSIS: TSA cannot express the deliberate cross-object connection swap
void Player::SwapConnection(ptr<Player> other) noexcept FO_TSA_NO_ANALYSIS
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(other);
    FO_STRONG_ASSERT(other != this, "Player connection swap target is the same player");

    // Exclude lock-free sends while swapping this player's connection.
    // The not-yet-visible reconnect player cannot be a send target and needs no guard
    scoped_lock conn_lock {_connectionLock};

    _movementControlRevision = _engine->NextRevision();
    other->_movementControlRevision = _engine->NextRevision();
    std::swap(_connection, other->_connection);
    std::swap(_sentMapId, other->_sentMapId);
}

void Player::SetIgnoreSendEntityProperty(nptr<const Entity> entity, nptr<const Property> prop) noexcept
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);
    _sendIgnoreEntity.store(entity.get(), std::memory_order_release);
    _sendIgnoreProperty.store(prop.get(), std::memory_order_release);
}

void Player::SetViewMap(ptr<Map> map, mpos hex, int32_t radius, nptr<Entity> context)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    auto controlled_cr {GetControlledCritter()};
    FO_VERIFY_AND_THROW(!controlled_cr || (radius > 0 && !controlled_cr->GetMapId()), "Map view requires a detached or global-map critter");
    ValidateEntityAccess(map);
    FO_VERIFY_AND_THROW(!map->IsDestroyed() && !map->IsDestroying(), "Cannot view an unavailable map", map->GetId());

    FO_VERIFY_AND_THROW(radius >= 0 && radius <= std::numeric_limits<int16_t>::max() && map->GetSize().is_valid_pos(hex), "Invalid map view area", hex, radius);

    if (context) {
        context->ValidateAccess();
        FO_VERIFY_AND_THROW(!context->IsDestroyed() && !context->IsDestroying(), "Map view context is unavailable");

        if (auto server_context {context.dyn_cast<ServerEntity>()}) {
            FO_VERIFY_AND_THROW(server_context->GetEngine() == _engine, "Map view context belongs to another engine");
        }
    }

    map->SetSpectatorArea(this, hex, radius, context);

    if (_viewMapTarget != map) {
        if (_viewMapTarget) {
            _viewMapTarget->RemoveSpectatorPlayer(this);
        }

        _viewMapTarget = map;
        _viewMapTarget->AddSpectatorPlayer(this);
    }

    _viewMap.emplace(ViewMapContext {.MapId = map->GetId(), .Hex = hex, .Radius = radius});
    _viewMapRadius.store(radius, std::memory_order_release);
}

bool Player::IsAreaView() const noexcept
{
    FO_VALIDATE_ENTITY(NONE);
    return _viewMapRadius.load(std::memory_order_acquire) > 0;
}

void Player::RefreshViewMapVisibility(ptr<Map> map)
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);

    FO_VERIFY_AND_THROW(_viewMap.has_value() && static_cast<bool>(_viewMapTarget), "Map view visibility refresh requires an active view", GetId());
    FO_VERIFY_AND_THROW(_viewMapTarget == map && _viewMap->MapId == map->GetId(), "Map view visibility refresh targets another map", GetId(), map->GetId());

    ValidateEntityAccess(map);
    map->RefreshSpectatorVisibility(this);
}

void Player::ResetViewMap() noexcept
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED);

    if (_viewMapTarget) {
        _viewMapTarget->RemoveSpectatorPlayer(this);
        _viewMapTarget = nullptr;
    }

    _viewMap.reset();
    _viewMapRadius.store(0, std::memory_order_release);
}

// The Game lock ranks above the connection: a Game property write sends to players while it holds the Game lock, so
// the global values are encoded here, before the connection is taken, and written into the message as ready bytes
auto Player::CaptureGlobalVars(vector<hstring>& hashes) -> NetOutBuffer
{
    NetOutBuffer global_vars {numeric_cast<size_t>(_engine->Settings->Network.NetBufferSize)};

    _engine->LockForPropertyAccess();
    auto unlock_global_vars {scope_exit([this]() noexcept { _engine->UnlockForPropertyAccess(); })};

    auto global_vars_data {_engine->StoreData(false)};
    global_vars.WritePropsData(*global_vars_data.Data, *global_vars_data.Sizes);
    _engine->GetOutboundHashes().CollectEntityHashes(*_engine->GetProperties(), false, hashes);

    return global_vars;
}

void Player::Send_LoginSuccess()
{
    FO_TRACE_ZONE(Entity);

    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);

    auto player_data {StoreData(true)};
    vector<hstring> hashes {};
    NetOutBuffer global_vars {CaptureGlobalVars(hashes)};
    _engine->GetOutboundHashes().CollectEntityHashes(*GetProperties(), true, hashes);

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::LoginSuccess};

    NoteHashes(*out_buf, hashes);
    out_buf->Write(GetId());
    out_buf->Push(global_vars.GetData());
    out_buf->WritePropsData(*player_data.Data, *player_data.Sizes);
    SendInnerEntities(*out_buf, _engine, false);
}

void Player::Send_AddCritter(ptr<const Critter> cr)
{
    FO_TRACE_ZONE(Entity);

    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(cr);

    auto controlled_cr {GetControlledCritter()};
    nptr<const Critter> cr_lookup {cr};
    bool is_chosen {controlled_cr == cr_lookup};

    CritterVisibilityMode vis_mode {controlled_cr ? controlled_cr->GetVisibleCritterMode(cr->GetId()) : CritterVisibilityMode::Full};
    SendCritter(cr, is_chosen, vis_mode != CritterVisibilityMode::None ? vis_mode : CritterVisibilityMode::Full, true);
}

void Player::Send_AddObservedCritter(ptr<const Critter> cr, CritterVisibilityMode mode)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(cr);
    SendCritter(cr, false, mode, !IsAreaView());
}

void Player::SendCritter(ptr<const Critter> cr, bool is_chosen, CritterVisibilityMode vis_mode, bool send_movement)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(cr);

    auto cr_data {cr->StoreData(is_chosen)};
    vector<hstring> cr_hashes {};
    _engine->GetOutboundHashes().CollectEntityHashes(*cr->GetProperties(), is_chosen, cr_hashes);

    auto inv_items {cr->GetInvItems()};
    vector<ptr<const Item>> send_items {};
    send_items.reserve(inv_items.size());

    for (ptr<const Item> item : inv_items) {
        if (item->CanSendItem(!is_chosen)) {
            send_items.emplace_back(item);
        }
    }

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::AddCritter};

    NoteHashes(*out_buf, cr_hashes);
    out_buf->Write(cr->GetId());
    out_buf->Write(cr->GetProtoId());
    out_buf->Write(cr->GetHex());
    out_buf->Write(cr->GetHexOffset());
    out_buf->Write(cr->GetDir());
    out_buf->Write(cr->GetCondition());
    out_buf->Write(cr->GetControlledByPlayer());
    out_buf->Write(cr->GetControlledByPlayer() && !cr->GetPlayer());
    out_buf->Write(is_chosen);
    out_buf->WritePropsData(*cr_data.Data, *cr_data.Sizes);

    SendInnerEntities(*out_buf, cr, is_chosen);

    out_buf->Write(numeric_cast<uint32_t>(send_items.size()));

    for (ptr<const Item> item : send_items) {
        SendItem(*out_buf, item, is_chosen, true, true);
    }

    out_buf->Write(vis_mode);

    auto cr_attached {cr->GetAttachedCritters()};

    out_buf->Write(cr->GetIsAttached());
    out_buf->Write(numeric_cast<uint16_t>(cr_attached.size()));

    for (ptr<const Critter> attached_cr : cr_attached) {
        out_buf->Write(attached_cr->GetId());
    }

    if (send_movement && cr->IsMoving()) {
        out_buf->Write(true);
        SendCritterMoving(*out_buf, cr);
    }
    else {
        out_buf->Write(false);
    }
}

void Player::Send_RemoveCritter(ptr<const Critter> cr)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(cr);

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::RemoveCritter};

    out_buf->Write(cr->GetId());
}

void Player::Send_CritterVisibilityMode(ptr<const Critter> cr, CritterVisibilityMode mode)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(cr);

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::CritterVisibilityMode};

    out_buf->Write(cr->GetId());
    out_buf->Write(mode);
}

void Player::Send_LoadMap(nptr<const Map> map)
{
    FO_TRACE_ZONE(Map);

    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(map);

    nptr<const Location> loc {};
    hstring pid_map {};
    hstring pid_loc {};
    ident_t loc_id {};
    ident_t map_id {};
    int32_t map_index_in_loc {0};

    if (map) {
        loc = map->GetLocation();
        FO_VERIFY_AND_THROW(loc, "Map has no owning location");

        FO_VALIDATE_ENTITY_ACCESS_VALUE(loc);
        pid_map = map->GetProtoId();
        pid_loc = loc->GetProtoId();
        loc_id = loc->GetId();
        map_id = map->GetId();
        map_index_in_loc = numeric_cast<int32_t>(loc->GetMapIndex(pid_map));
    }

    scoped_lock conn_lock {_connectionLock};

    _sentMapId.reset();

    {
        ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::LoadMap};

        out_buf->Write(loc_id);
        out_buf->Write(map_id);
        out_buf->Write(pid_loc);
        out_buf->Write(pid_map);
        out_buf->Write(map_index_in_loc);

        if (map) {
            FO_VERIFY_AND_THROW(loc, "Map has no owning location");

            auto map_data {map->StoreData(false)};
            auto loc_data {loc->StoreData(false)};
            NoteEntityHashes(*out_buf, map, false);
            NoteEntityHashes(*out_buf, loc, false);
            out_buf->WritePropsData(*map_data.Data, *map_data.Sizes);
            out_buf->WritePropsData(*loc_data.Data, *loc_data.Sizes);
            SendInnerEntities(*out_buf, loc, false);
            SendInnerEntities(*out_buf, map, false);
        }
    }

    // The accessor can throw while finalizing or dispatching; publish the context only after it completes
    _sentMapId = map_id;
}

void Player::Send_Property(NetProperty type, ptr<const Property> prop, ptr<const Entity> entity)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(entity);

    if (entity == _sendIgnoreEntity.load(std::memory_order_acquire) && prop == _sendIgnoreProperty.load(std::memory_order_acquire)) {
        return;
    }

    auto props {entity->GetProperties()};
    props->ValidateForRawData(prop);
    auto prop_raw_data {props->GetRawData(prop)};
    vector<hstring> hashes {};
    _engine->GetOutboundHashes().CollectPropertyHashes(prop, prop_raw_data, hashes);

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::Property};

    NoteHashes(*out_buf, hashes);
    out_buf->Write(numeric_cast<uint32_t>(prop_raw_data.size()));
    out_buf->Write(type);

    switch (type) {
    case NetProperty::CritterItem: {
        auto item {entity.dyn_cast<Item>()};
        auto server_entity {entity.dyn_cast<ServerEntity>()};
        FO_VERIFY_AND_THROW(item, "Missing item instance");
        FO_VERIFY_AND_THROW(server_entity, "Missing server entity instance");
        out_buf->Write(item->GetCritterId());
        out_buf->Write(server_entity->GetId());
    } break;
    case NetProperty::Critter: {
        auto server_entity {entity.dyn_cast<ServerEntity>()};
        FO_VERIFY_AND_THROW(server_entity, "Missing server entity instance");
        out_buf->Write(server_entity->GetId());
    } break;
    case NetProperty::MapItem: {
        auto server_entity {entity.dyn_cast<ServerEntity>()};
        FO_VERIFY_AND_THROW(server_entity, "Missing server entity instance");
        out_buf->Write(server_entity->GetId());
    } break;
    case NetProperty::ChosenItem: {
        auto server_entity {entity.dyn_cast<ServerEntity>()};
        FO_VERIFY_AND_THROW(server_entity, "Missing server entity instance");
        out_buf->Write(server_entity->GetId());
    } break;
    case NetProperty::CustomEntity: {
        auto custom_entity {entity.dyn_cast<CustomEntity>()};
        FO_VERIFY_AND_THROW(custom_entity, "Missing custom entity instance");
        out_buf->Write(custom_entity->GetId());
    } break;
    default:
        break;
    }

    out_buf->Write(prop->GetRegIndex());
    out_buf->Push(prop_raw_data);
}

void Player::Send_Moving(ptr<const Critter> from_cr)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(from_cr);

    // Identity alone tells a correction of the recipient's own critter from an observer update, as every recipient
    // send does, so no recipient state is read
    if (_engine->Settings->Network.MoveSyncTrace) {
        bool is_own_critter {_controlledCr.load(std::memory_order_acquire) == from_cr.get()};
        mpos hex {from_cr->GetHex()};
        auto moving {from_cr->GetMoving()};

        if (moving) {
            mpos end_hex {moving->GetEndHex()};
            _engine->TraceMoveSync("send", strex("cr={} to={} own={} kind=move hex={},{} end={},{} offset_ms={}", from_cr->GetId(), GetName(), is_own_critter ? 1 : 0, hex.x, hex.y, end_hex.x, end_hex.y, iround<int32_t>(moving->GetRuntimeElapsedTime(_engine->GameTime.GetFrameTime()).to_ms<float64_t>())).strv());
        }
        else {
            ipos16 hex_offset {from_cr->GetHexOffset()};
            _engine->TraceMoveSync("send", strex("cr={} to={} own={} kind=pos hex={},{} off={},{}", from_cr->GetId(), GetName(), is_own_critter ? 1 : 0, hex.x, hex.y, hex_offset.x, hex_offset.y).strv());
        }
    }

    scoped_lock conn_lock {_connectionLock};

    if (!IsAreaView() && from_cr->IsMoving()) {
        ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::CritterMove};

        out_buf->Write(from_cr->GetId());
        SendCritterMoving(*out_buf, from_cr);
    }
    else {
        ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::CritterPos};

        out_buf->Write(from_cr->GetId());
        out_buf->Write(from_cr->GetHex());
        out_buf->Write(from_cr->GetHexOffset());
        out_buf->Write(from_cr->GetDir());
    }
}

void Player::Send_MovingSpeed(ptr<const Critter> from_cr)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(from_cr);

    if (IsAreaView()) {
        return;
    }

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::CritterMoveSpeed};

    out_buf->Write(from_cr->GetId());

    auto moving {from_cr->GetMoving()};
    FO_VERIFY_AND_THROW(moving, "Critter has no active movement state");
    out_buf->Write(moving->GetSpeed());
}

void Player::Send_MovingLease(ptr<const Critter> from_cr)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(from_cr);

    if (IsAreaView()) {
        return;
    }

    auto moving {from_cr->GetMoving()};

    if (!moving) {
        return;
    }

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::CritterMoveLease};

    out_buf->Write(from_cr->GetId());
    out_buf->Write(from_cr->GetMovingRevision());
    out_buf->Write(moving->GetLeaseTime().to_sec<float32_t>() * numeric_cast<float32_t>(moving->GetSpeed()));
    out_buf->Write(nanotime::now().milliseconds());
}

void Player::Send_Dir(ptr<const Critter> from_cr)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(from_cr);

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::CritterDir};

    out_buf->Write(from_cr->GetId());
    out_buf->Write(from_cr->GetDir());
}

void Player::Send_Action(ptr<const Critter> from_cr, CritterAction action, int32_t action_data, nptr<const Item> context_item)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(from_cr);

    auto controlled_cr {GetControlledCritter()};
    nptr<const Critter> source_cr {from_cr};
    bool is_chosen {controlled_cr == source_cr};

    // An observer learns of the item only as far as it can see it on the critter
    nptr<const Item> sent_item {context_item && (is_chosen || context_item->CanSendItem(true)) ? context_item : nullptr};

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::CritterAction};

    out_buf->Write(from_cr->GetId());
    out_buf->Write(action);
    out_buf->Write(action_data);
    out_buf->Write(!!sent_item);

    if (sent_item) {
        SendItem(*out_buf, sent_item, is_chosen, false, false);
    }
}

void Player::Send_MoveItem(ptr<const Critter> from_cr, nptr<const Item> moved_item, CritterAction action, CritterItemSlot prev_slot)
{
    FO_TRACE_ZONE(Entity);

    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(from_cr);

    auto controlled_cr {GetControlledCritter()};
    nptr<const Critter> source_cr {from_cr};
    bool is_chosen {controlled_cr == source_cr};

    vector<ptr<const Item>> send_items {};

    if (!is_chosen) {
        auto inv_items {from_cr->GetInvItems()};
        send_items.reserve(inv_items.size());

        for (ptr<const Item> item : inv_items) {
            if (item->CanSendItem(true)) {
                send_items.emplace_back(item);
            }
        }
    }

    CritterItemSlot moved_item_slot {CritterItemSlot::Inventory};

    if (moved_item) {
        moved_item_slot = moved_item->GetCritterSlot();
    }

    // The slot change itself stays public, the item only where an observer can see it
    nptr<const Item> sent_item {moved_item && (is_chosen || moved_item->CanSendItem(true)) ? moved_item : nullptr};

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::CritterMoveItem};

    out_buf->Write(from_cr->GetId());
    out_buf->Write(action);
    out_buf->Write(prev_slot);
    out_buf->Write(moved_item_slot);
    out_buf->Write(!!sent_item);

    if (sent_item) {
        SendItem(*out_buf, sent_item, is_chosen, false, false);
    }

    out_buf->Write(numeric_cast<uint32_t>(send_items.size()));

    for (ptr<const Item> item : send_items) {
        SendItem(*out_buf, item, false, true, true);
    }
}

void Player::Send_AddItemOnMap(ptr<const Item> item)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(item);

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::AddItemOnMap};

    out_buf->Write(item->GetHex());
    SendItem(*out_buf, item, false, false, true);
}

void Player::Send_RemoveItemFromMap(ptr<const Item> item)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(item);

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::RemoveItemFromMap};

    out_buf->Write(item->GetId());
}

void Player::Send_ChosenAddItem(ptr<const Item> item)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(item);

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::ChosenAddItem};

    SendItem(*out_buf, item, true, true, true);
}

void Player::Send_ChosenRemoveItem(ptr<const Item> item)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(item);

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::ChosenRemoveItem};

    out_buf->Write(item->GetId());
}

void Player::Send_Teleport(ptr<const Critter> cr, mpos to_hex)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(cr);

    if (_engine->Settings->Network.MoveSyncTrace) {
        bool is_own_critter {_controlledCr.load(std::memory_order_acquire) == cr.get()};

        _engine->TraceMoveSync("send", strex("cr={} to={} own={} kind=teleport hex={},{} moving={}", cr->GetId(), GetName(), is_own_critter ? 1 : 0, to_hex.x, to_hex.y, cr->IsMoving() ? 1 : 0).strv());
    }

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::CritterTeleport};

    out_buf->Write(cr->GetId());
    out_buf->Write(to_hex);
}

void Player::Send_TimeSync()
{
    FO_VALIDATE_ENTITY(NONE);

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::TimeSync};

    out_buf->Write(_engine->GameTime.GetSynchronizedTime());
}

void Player::Send_InfoMessage(EngineInfoMessage info_message, string_view extra_text)
{
    FO_VALIDATE_ENTITY(NONE);

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::InfoMessage};

    out_buf->Write(info_message);
    out_buf->Write(extra_text);
}

void Player::Send_RemoteCall(hstring rpc_name, const_span<uint8_t> rpc_data)
{
    FO_VALIDATE_ENTITY(NONE);

    auto remote_calls {_engine->GetOutboundRemoteCalls()};
    auto remote_call_it {remote_calls->find(rpc_name)};
    FO_VERIFY_AND_THROW(remote_call_it != remote_calls->end(), "Outbound remote call is not declared", rpc_name);
    vector<hstring> hashes {};
    _engine->GetOutboundHashes().CollectRemoteCallHashes(remote_call_it->second, rpc_data, hashes);

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::RemoteCall};

    NoteHashes(*out_buf, hashes);
    out_buf->Write<hstring>(rpc_name);
    out_buf->Write<int32_t>(numeric_cast<int32_t>(rpc_data.size()));
    out_buf->Push(rpc_data);
}

void Player::Send_Ping(bool answer)
{
    FO_VALIDATE_ENTITY(NONE);

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::Ping};

    out_buf->Write(answer);
    out_buf->Write(nanotime::now().milliseconds());
}

void Player::Send_HandshakeAnswer(bool compatibility_outdated, bool updater_outdated, bool metadata_outdated, string_view metadata_version)
{
    FO_VALIDATE_ENTITY(NONE);

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::HandshakeAnswer};

    out_buf->Write(compatibility_outdated);
    out_buf->Write(updater_outdated);
    out_buf->Write(metadata_outdated);
    out_buf->Write(metadata_version);
}

void Player::Send_InitData(const_span<uint8_t> update_desc)
{
    FO_TRACE_ZONE(Entity);

    FO_VALIDATE_ENTITY(NONE);

    vector<hstring> hashes {};
    NetOutBuffer global_vars {CaptureGlobalVars(hashes)};

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::InitData};

    NoteHashes(*out_buf, hashes);

    out_buf->Write(numeric_cast<uint32_t>(update_desc.size()));
    out_buf->Push(update_desc);
    out_buf->Push(global_vars.GetData());
    out_buf->Write(_engine->GameTime.GetSynchronizedTime());
}

void Player::Send_UpdateFileData(const_span<uint8_t> update_data)
{
    FO_VALIDATE_ENTITY(NONE);

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::UpdateFileData};

    out_buf->Write(numeric_cast<int32_t>(update_data.size()));

    if (!update_data.empty()) {
        out_buf->Push(update_data);
    }
}

void Player::Send_ViewMap()
{
    FO_VALIDATE_ENTITY(LOCKED, NOT_DESTROYED, NOT_DESTROYING);
    FO_VERIFY_AND_THROW(_viewMap, "Player has no visible map");
    auto view_map {make_ptr(&*_viewMap)};

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::ViewMap};

    out_buf->Write(view_map->Hex);
    out_buf->Write(view_map->Radius);
}

void Player::Send_PlaceToGameComplete()
{
    FO_VALIDATE_ENTITY(NONE);

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor {_connection, NetMessage::PlaceToGameComplete};
}

void Player::Send_SomeItems(const_span<ptr<const Item>> items, bool owned, bool with_inner_entities, const any_t& context_param)
{
    FO_TRACE_ZONE(Entity);

    FO_VALIDATE_ENTITY(NONE);

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::SomeItems};

    out_buf->Write(string(context_param));
    out_buf->Write(numeric_cast<uint32_t>(items.size()));

    for (ptr<const Item> item : items) {
        SendItem(*out_buf, item, owned, false, with_inner_entities);
    }
}

void Player::Send_Attachments(ptr<const Critter> from_cr, nptr<const Critter> global_recipient)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(from_cr);

    scoped_lock conn_lock {_connectionLock};

    if (global_recipient && (!_sentMapId.has_value() || _sentMapId.value() != ident_t {} || GetControlledCritter() != global_recipient)) {
        return;
    }

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::CritterAttachments};

    out_buf->Write(from_cr->GetId());

    out_buf->Write(from_cr->GetIsAttached());
    out_buf->Write(from_cr->GetAttachMaster());

    auto from_cr_attached {from_cr->GetAttachedCritters()};
    out_buf->Write(numeric_cast<uint16_t>(from_cr_attached.size()));

    for (const auto& attached_cr : from_cr_attached) {
        out_buf->Write(attached_cr->GetId());
    }
}

void Player::Send_AddCustomEntity(ptr<CustomEntity> entity, bool owned)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(entity);

    auto data {entity->StoreData(owned)};
    vector<hstring> hashes {};
    _engine->GetOutboundHashes().CollectEntityHashes(*entity->GetProperties(), owned, hashes);

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::AddCustomEntity};

    NoteHashes(*out_buf, hashes);
    out_buf->Write(entity->GetCustomHolderId());
    out_buf->Write(entity->GetCustomHolderEntry());
    out_buf->Write(entity->GetId());

    if (auto entity_with_proto {entity.dyn_cast<CustomEntityWithProto>()}) {
        FO_VERIFY_AND_THROW(_engine->GetEntityType(entity->GetTypeName()).HasProtos, "Entity type has no prototypes but a proto entity was requested");
        out_buf->Write(entity_with_proto->GetProtoId());
    }
    else {
        FO_VERIFY_AND_THROW(!_engine->GetEntityType(entity->GetTypeName()).HasProtos, "Custom entity type requires a proto id but the entity is not proto-backed", entity->GetTypeName(), entity->GetId());
        out_buf->Write(hstring());
    }

    out_buf->WritePropsData(*data.Data, *data.Sizes);
}

void Player::Send_RemoveCustomEntity(ident_t id)
{
    FO_VALIDATE_ENTITY(NONE);

    scoped_lock conn_lock {_connectionLock};

    ServerConnection::OutBufAccessor out_buf {_connection, NetMessage::RemoveCustomEntity};

    out_buf->Write(id);
}

// The client resolves every hash it receives; the strings it lacks travel ahead of the message that needs them
void Player::NoteEntityHashes(NetOutBuffer& out_buf, ptr<const Entity> entity, bool owned) const
{
    vector<hstring> hashes {};
    _engine->GetOutboundHashes().CollectEntityHashes(*entity->GetProperties(), owned, hashes);
    NoteHashes(out_buf, hashes);
}

void Player::NoteHashes(NetOutBuffer& out_buf, const vector<hstring>& hashes)
{
    for (hstring value : hashes) {
        out_buf.NoteHash(value);
    }
}

void Player::SendItem(NetOutBuffer& out_buf, ptr<const Item> item, bool owned, bool with_slot, bool with_inner_entities)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(item);

    out_buf.Write(item->GetId());
    out_buf.Write(item->GetProtoId());

    if (with_slot) {
        out_buf.Write(item->GetCritterSlot());
    }

    auto item_data {item->StoreData(owned)};
    NoteEntityHashes(out_buf, item, owned);
    out_buf.WritePropsData(*item_data.Data, *item_data.Sizes);

    if (with_inner_entities) {
        SendInnerEntities(out_buf, item, false);
    }
    else {
        out_buf.Write(numeric_cast<uint16_t>(0));
    }
}

void Player::SendInnerEntities(NetOutBuffer& out_buf, ptr<const Entity> holder, bool owned)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(holder);

    if (!holder->HasInnerEntities()) {
        out_buf.Write(numeric_cast<uint16_t>(0));
        return;
    }

    auto entries_entities {holder->GetInnerEntities()};
    FO_VERIFY_AND_THROW(entries_entities, "Entry entities collection is null");
    uint16_t entries_count {0};

    for (const auto& entry : *entries_entities | std::views::keys) {
        auto entry_sync {_engine->GetEntityType(holder->GetTypeName()).HolderEntries.at(entry).Sync};

        if (entry_sync == EntityHolderEntrySync::PublicSync || (entry_sync == EntityHolderEntrySync::OwnerSync && owned)) {
            entries_count++;
        }
    }

    out_buf.Write(entries_count);

    if (entries_count == 0) {
        return;
    }

    for (auto&& [entry, entities] : *entries_entities) {
        auto entry_sync {_engine->GetEntityType(holder->GetTypeName()).HolderEntries.at(entry).Sync};

        if (entry_sync == EntityHolderEntrySync::NoSync || (entry_sync == EntityHolderEntrySync::OwnerSync && !owned)) {
            continue;
        }

        out_buf.Write(entry);
        out_buf.Write(numeric_cast<uint32_t>(entities.size()));

        for (const auto& entity : entities) {
            auto custom_entity {require_refcount_ptr(entity.dyn_cast<CustomEntity>())};
            auto data {custom_entity->StoreData(owned)};
            NoteEntityHashes(out_buf, custom_entity, owned);

            out_buf.Write(custom_entity->GetId());

            if (auto custom_entity_with_proto {(nptr<const CustomEntity> {custom_entity}).dyn_cast<CustomEntityWithProto>()}) {
                out_buf.Write(custom_entity_with_proto->GetProtoId());
            }
            else {
                out_buf.Write(hstring());
            }

            out_buf.WritePropsData(*data.Data, *data.Sizes);

            SendInnerEntities(out_buf, entity, owned);
        }
    }
}

void Player::SendCritterMoving(NetOutBuffer& out_buf, ptr<const Critter> cr)
{
    FO_VALIDATE_ENTITY(NONE);
    FO_VALIDATE_ENTITY_ACCESS_VALUE(cr);

    FO_VERIFY_AND_THROW(cr->IsMoving(), "Critter is not moving");

    auto moving {cr->GetMoving()};
    FO_VERIFY_AND_THROW(moving, "Missing active movement state");

    out_buf.Write(iround<int32_t>(std::ceil(moving->GetWholeTime().to_ms<float64_t>())));
    out_buf.Write(iround<int32_t>(moving->GetRuntimeElapsedTime(_engine->GameTime.GetFrameTime()).to_ms<float64_t>()));
    out_buf.Write(moving->GetSpeed());
    out_buf.Write(moving->GetStartHex());
    out_buf.Write(numeric_cast<uint16_t>(moving->GetSteps().size()));

    for (auto step : moving->GetSteps()) {
        out_buf.Write(step.hex());
    }

    out_buf.Write(numeric_cast<uint16_t>(moving->GetControlSteps().size()));

    for (auto control_step : moving->GetControlSteps()) {
        out_buf.Write(control_step);
    }

    out_buf.Write(moving->GetEndHexOffset());
    // Which plan of the critter this is, so a later lease update finds it, and how far it may run
    out_buf.Write(cr->GetMovingRevision());
    out_buf.Write(moving->GetLeaseTime().to_sec<float32_t>() * numeric_cast<float32_t>(moving->GetSpeed()));

    // Transport delay shares ping's monotonic clock, independent of paused or clamped game time
    out_buf.Write(nanotime::now().milliseconds());
}

FO_END_NAMESPACE
