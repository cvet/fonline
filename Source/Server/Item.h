// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "EntityProperties.h"
#include "EntityProtos.h"
#include "EntitySync.h"
#include "ScriptSystem.h"
#include "ServerEntity.h"

FO_BEGIN_NAMESPACE

class Item;
class Critter;
class StaticItem;

class Item : public ServerEntity, public EntityWithProto, public ItemProperties
{
    friend class Entity;

public:
    Item() = delete;
    Item(ptr<ServerEngine> engine, ident_t id, ptr<const ProtoItem> proto, nptr<const Properties> props = nullptr) noexcept;
    Item(const Item&) = delete;
    Item(Item&&) noexcept = delete;
    auto operator=(const Item&) = delete;
    auto operator=(Item&&) noexcept = delete;
    ~Item() override;

    [[nodiscard]] auto GetName() const noexcept -> string_view override;
    [[nodiscard]] auto GetProtoItem() const noexcept -> ptr<const ProtoItem>;
    [[nodiscard]] auto GetInnerItem(ident_t item_id) noexcept -> nptr<Item>;
    [[nodiscard]] FO_LTA_PROVIDES_COVER auto GetInnerItems() -> vector<ptr<Item>>;
    [[nodiscard]] auto GetInnerItems() const -> vector<ptr<const Item>>;
    [[nodiscard]] auto HasInnerItems() const noexcept -> bool;
    [[nodiscard]] auto CanSendItem(bool as_public) const noexcept -> bool;
    [[nodiscard]] auto HasMultihexEntries() const noexcept -> bool;
    [[nodiscard]] auto GetMultihexEntries() const noexcept -> nptr<const vector<mpos>>;
    [[nodiscard]] auto GetFootprintHexes() const -> vector<mpos>;
    [[nodiscard]] auto GetOwnedLock() noexcept -> ptr<EntityLock>;
    [[nodiscard]] auto IsInsideContainer(ptr<const Item> container) -> bool;

    void ValidateCanContain(ptr<const Item> item);
    auto TakeAllInnerItems() -> vector<refcount_ptr<Item>>;
    FO_LTA_BEFORE_DESTRUCTION FO_LTA_PROVIDES_COVER auto AddItemToContainer(FO_LTA_REQUIRES_COVER ptr<Item> item) -> ptr<Item>;
    void RemoveItemFromContainer(ptr<Item> item);
    FO_LTA_BEFORE_DESTRUCTION void SetItemToContainer(FO_LTA_BEFORE_DESTRUCTION ptr<Item> item);
    void SetMultihexEntries(vector<mpos> entries);
    void ClearAllAssociations() noexcept;

    // Runs while this item is being finished
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnFinish);
    // Runs when a critter crosses this item's trigger footprint; `isIn` distinguishes entry from exit
    ///@ ExportEvent
    FO_ENTITY_EVENT(OnCritterWalk, ptr<Critter> /*critter*/, bool /*isIn*/, mdir /*dir*/);

    ScriptFunc<bool, ptr<Critter>, ptr<StaticItem>, nptr<Item>, any_t> StaticScriptFunc {};
    ScriptFunc<void, ptr<Critter>, ptr<StaticItem>, bool, mdir> TriggerScriptFunc {};

private:
    const ptr<const ProtoItem> _protoItem;
    FO_LTA_PROVIDES_COVER optional<vector<refcount_ptr<Item>>> _innerItems {};
    optional<vector<mpos>> _multihexEntries {};
    EntityLock _ownedLock {this};
};

// One object stands for the item on every copy of its map, so it never changes after the map is loaded
class FO_LTA_NEVER_DESTROYED StaticItem final : public Item
{
public:
    using Item::Item;

    StaticItem(ptr<ServerEngine> engine, ident_t id, ptr<const ProtoItem> proto, nptr<const Properties> props, hstring source_map) noexcept;

    // The map whose content the placement belongs to; empty for a copy that one map loaded while the game runs
    [[nodiscard]] auto GetSourceMap() const noexcept -> hstring { return _sourceMap; }

    // Every map of the prototype shares one placement, so a script write would silently change them all
    void LockForPropertyAccess() override;
    void LockForPropertyAccessShared() override { }
    void UnlockForPropertyAccessShared() noexcept override { }

private:
    const hstring _sourceMap {};
};

// Scripts know only writable handles. The item behind one stays as it is: StaticItem::LockForPropertyAccess, EnsureEntitySynced
// and EntityManager::MakePersistent refuse every change that a script asks for
auto MakeMutableScriptHandle(ptr<const StaticItem> item) noexcept -> ptr<StaticItem>;
auto MakeMutableScriptHandle(nptr<const StaticItem> item) noexcept -> nptr<StaticItem>;

FO_END_NAMESPACE
