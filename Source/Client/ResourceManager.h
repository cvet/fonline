// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "FileSystem.h"
#include "ResourcePreparation.h"
#include "SpriteManager.h"

FO_BEGIN_NAMESPACE

class EngineMetadata;
class SpriteSheet;

class SpriteFactory
{
public:
    SpriteFactory() = default;
    SpriteFactory(const SpriteFactory&) = delete;
    SpriteFactory(SpriteFactory&&) noexcept = default;
    auto operator=(const SpriteFactory&) = delete;
    auto operator=(SpriteFactory&&) noexcept -> SpriteFactory& = delete;
    virtual ~SpriteFactory() = default;

    [[nodiscard]] virtual auto GetExtensions() const -> vector<string> = 0;

    virtual auto LoadSprite(hstring path, AtlasType atlas_type) -> shared_ptr<Sprite> = 0;
    virtual void Update() { }
    virtual void RetryFailedLoads() { }
    virtual void InvalidateResource(hstring path) { ignore_unused(path); }
    virtual void ClenupCache() { }
};

// What a sprite load would meet right now: Unavailable reads the file on the spot, Busy is worth asking again later,
// Pending is still being prepared by a worker, and Ready publishes the result or rethrows the failure of the worker
enum class SpritePreparation : uint8_t
{
    Unavailable,
    Busy,
    Pending,
    Ready,
};

class ResourceManager final
{
public:
    ResourceManager() = delete;
    ResourceManager(ptr<FileSystem> resources, ptr<SpriteManager> spr_mngr, nptr<const EngineMetadata> metadata, nptr<WorkScheduler> work_scheduler = nullptr, ResourcePreparation::Decoder resource_decoder = ReadSpriteResource);
    ResourceManager(const ResourceManager&) = delete;
    ResourceManager(ResourceManager&&) noexcept = delete;
    auto operator=(const ResourceManager&) = delete;
    auto operator=(ResourceManager&&) noexcept = delete;
    ~ResourceManager();

    [[nodiscard]] auto GetResources() noexcept -> ptr<FileSystem> { return _resources; }
    [[nodiscard]] auto GetItemDefaultSpr() -> shared_ptr<Sprite>;
    [[nodiscard]] auto GetCritterDummyFrames() -> ptr<const SpriteSheet>;
    [[nodiscard]] auto GetSpriteFactory(std::type_index ti) -> nptr<SpriteFactory>;
    [[nodiscard]] auto GetCachedSpriteCount() const noexcept -> size_t { return _copyableSpriteCache.size(); }

    void RegisterSpriteFactory(unique_ptr<SpriteFactory> factory);
    auto LoadSprite(string_view path, AtlasType atlas_type, bool no_warn_if_not_exists = false) -> shared_ptr<Sprite>;
    auto LoadSprite(hstring path, AtlasType atlas_type, bool no_warn_if_not_exists = false) -> shared_ptr<Sprite>;
    auto LoadSprite(hstring path, AtlasType atlas_type, mdir dir, bool no_warn_if_not_exists = false) -> shared_ptr<Sprite>;
    auto LoadSpriteAsQuad(hstring path, AtlasType atlas_type) -> shared_ptr<AtlasSprite>;
    auto CreateQuadSprite(AtlasType atlas_type, isize32 size, const_span<ucolor> pixels) -> shared_ptr<AtlasSprite>;
    [[nodiscard]] auto CanPrepareSpriteResources() const -> bool;
    [[nodiscard]] auto GetResourcePreparationDiagnostics() const -> ResourcePreparation::Diagnostics;
    // Asks workers to read and decode the sprite ahead of its load; repeat the call to follow the progress
    auto PrepareSprite(hstring path, AtlasType atlas_type, bool as_quad = false) -> SpritePreparation;
    // Completes a pending preparation before its load; false means that a worker still runs it at the deadline
    auto FinishSpritePreparation(hstring path, AtlasType atlas_type, nanotime deadline, bool as_quad = false) -> bool;
    // Gives up a preparation nobody waits for any more, so that its storage goes to the next one
    void CancelSpritePreparation(hstring path, AtlasType atlas_type, bool as_quad = false);
    auto ConsumePreparedSpriteResource(hstring path, AtlasType atlas_type, bool as_quad, const function<void(SpriteResourceData&&)>& publish) -> bool;
    void DrainPreparedSpriteResources();
    void DiscardPreparedSpriteResources();
    void AdvanceResourcePreparationGeneration();
    void ShutdownResourcePreparation();

    void LoadDefaultSprites(const RenderSettings& settings);
    void ForgetFailedSprite(string_view path);
    void InvalidateSpriteResource(string_view path);
    // Reindexing replaces what workers read from, so it goes through here rather than straight to the file system
    auto ReindexResources() -> bool;
    void RetryFailedSpriteLoads();
    void CleanupSpriteCache();
    // Frees the sprites nobody holds and keeps the preparations, which CleanupSpriteCache gives up as well
    void TrimSpriteCache();
    void UnsubscribeEvents() noexcept;

private:
    [[nodiscard]] auto MakePreparationKey(hstring path, AtlasType atlas_type, bool as_quad) const -> ResourcePreparation::Key;
    void UpdateFactories();

    ptr<FileSystem> _resources;
    ptr<SpriteManager> _sprMngr;
    nptr<const EngineMetadata> _metadata;
    nptr<WorkScheduler> _workScheduler;
    vector<unique_ptr<SpriteFactory>> _spriteFactories {};
    unordered_map<string, ptr<SpriteFactory>> _spriteFactoryMap {};
    unordered_set<hstring> _nonFoundSprites {};
    // Direction is the baked direction index of a sprite with geometry; -1 is the whole sprite
    unordered_map<tuple<hstring, AtlasType, int32_t>, shared_ptr<Sprite>> _copyableSpriteCache {};
    shared_ptr<SpriteSheet> _critterDummyAnimFrames {};
    shared_ptr<Sprite> _itemHexDummyAnim {};
    EventUnsubscriber _eventUnsubscriber {};

    uint64_t _resourceGeneration {1};
    uint64_t _resourceEpoch {1};
    ResourcePreparation::Decoder _resourceDecoder;
    bool _resourcePreparationStopped {};
    // Last member drains first during constructor unwind, before factories, atlases and provider borrows
    unique_nptr<ResourcePreparation> _resourcePreparation {};
};

FO_END_NAMESPACE
