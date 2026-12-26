// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ResourceManager.h"

#include "Application.h"
#include "DefaultSprites.h"
#include "EngineBase.h"

FO_BEGIN_NAMESPACE

static constexpr timespan DUMMY_ANIMATION_FRAME_DURATION {std::chrono::milliseconds {100}};

ResourceManager::ResourceManager(ptr<FileSystem> resources, ptr<SpriteManager> spr_mngr, nptr<const EngineMetadata> metadata) :
    _resources {resources},
    _sprMngr {spr_mngr},
    _metadata {metadata}
{
    _eventUnsubscriber += (*_sprMngr->GetOnBeginScene()) += [this]() FO_DEFERRED { UpdateFactories(); };
    _eventUnsubscriber += (*_sprMngr->GetWindow()->GetOnLowMemory()) += [this]() FO_DEFERRED { CleanupSpriteCache(); };
}

void ResourceManager::UnsubscribeEvents() noexcept
{
    _eventUnsubscriber.Unsubscribe();
}

void ResourceManager::UpdateFactories()
{
    for (size_t i {0}; i < _spriteFactories.size(); ++i) {
        _spriteFactories[i]->Update();
    }
}

void ResourceManager::RegisterSpriteFactory(unique_ptr<SpriteFactory> factory)
{
    for (const auto& ext : factory->GetExtensions()) {
        _spriteFactoryMap.insert_or_assign(ext, factory);
    }

    _spriteFactories.emplace_back(std::move(factory));
}

auto ResourceManager::GetSpriteFactory(std::type_index ti) -> nptr<SpriteFactory>
{
    for (size_t i {0}; i != _spriteFactories.size(); ++i) {
        auto factory {_spriteFactories[i].as_ptr()};
        SpriteFactory& factory_ref {*factory};

        if (std::type_index(typeid(factory_ref)) == ti) {
            return factory;
        }
    }

    return nullptr;
}

auto ResourceManager::LoadSpriteAsQuad(hstring path, AtlasType atlas_type) -> shared_ptr<AtlasSprite>
{
    auto factory {GetSpriteFactory(typeid(DefaultSpriteFactory)).dyn_cast<DefaultSpriteFactory>()};
    FO_VERIFY_AND_THROW(factory, "Default sprite factory is not registered", path);
    return factory->LoadSpriteAsQuad(path, atlas_type);
}

auto ResourceManager::CreateQuadSprite(AtlasType atlas_type, isize32 size, const_span<ucolor> pixels) -> shared_ptr<AtlasSprite>
{
    auto factory {GetSpriteFactory(typeid(DefaultSpriteFactory)).dyn_cast<DefaultSpriteFactory>()};
    FO_VERIFY_AND_THROW(factory, "Default sprite factory is not registered", size);
    return factory->CreateQuadSprite(atlas_type, size, pixels);
}

void ResourceManager::LoadDefaultSprites(const RenderSettings& settings)
{
    FO_TRACE_ZONE(Render);

    auto any_spr {!settings.Render.CritterStubSpriteName.empty() ? LoadSprite(settings.Render.CritterStubSpriteName, AtlasType::MapSprites, true) : shared_ptr<Sprite> {}};

    if (!any_spr) {
        any_spr = DefaultSpriteFactory::CreateDummySprite(_sprMngr, AtlasType::MapSprites);
    }

    auto atlas_spr {any_spr.dyn_cast<AtlasSprite>()};
    FO_VERIFY_AND_THROW(atlas_spr, "Missing required atlas sprite");
    _critterDummyAnimFrames = safe_alloc::make_shared<SpriteSheet>(_sprMngr, 1, DUMMY_ANIMATION_FRAME_DURATION, 1);
    ipos32 dummy_offset {atlas_spr->GetOffset()};

    _critterDummyAnimFrames->SetFrame(0, std::move(atlas_spr), dummy_offset, ipos32 {});
    FO_VERIFY_AND_THROW(_critterDummyAnimFrames, "Critter dummy animation frames are null");

    _itemHexDummyAnim = !settings.Render.ItemStubSpriteName.empty() ? LoadSprite(settings.Render.ItemStubSpriteName, AtlasType::MapSprites, true) : nullptr;

    if (!_itemHexDummyAnim) {
        _itemHexDummyAnim = DefaultSpriteFactory::CreateDummySprite(_sprMngr, AtlasType::MapSprites);
    }

    FO_VERIFY_AND_THROW(_itemHexDummyAnim, "Item hex dummy animation is null");
}

auto ResourceManager::GetItemDefaultSpr() -> shared_ptr<Sprite>
{
    return _itemHexDummyAnim;
}

auto ResourceManager::GetCritterDummyFrames() -> ptr<const SpriteSheet>
{
    return _critterDummyAnimFrames;
}

auto ResourceManager::LoadSprite(string_view path, AtlasType atlas_type, bool no_warn_if_not_exists) -> shared_ptr<Sprite>
{
    return LoadSprite(_sprMngr->ToHashedString(path), atlas_type, no_warn_if_not_exists);
}

auto ResourceManager::LoadSprite(hstring path, AtlasType atlas_type, bool no_warn_if_not_exists) -> shared_ptr<Sprite>
{
    return LoadSprite(path, atlas_type, mdir {}, no_warn_if_not_exists);
}

auto ResourceManager::LoadSprite(hstring path, AtlasType atlas_type, mdir dir, bool no_warn_if_not_exists) -> shared_ptr<Sprite>
{
    FO_TRACE_ZONE(Render);

    if (!path) {
        return nullptr;
    }

    nptr<const SpriteGeometry> geometry {_metadata ? _metadata->GetSpriteGeometry(path) : nullptr};
    int32_t direction {-1};

    if (geometry) {
        direction = numeric_cast<int32_t>(SpriteGeometryHelper::ResolveAngleIndex(*geometry, dir));
    }

    if (auto it {_copyableSpriteCache.find({path, atlas_type, direction})}; it != _copyableSpriteCache.end()) {
        return it->second->MakeCopy();
    }

    if (_nonFoundSprites.count(path) != 0) {
        return nullptr;
    }

    string ext {static_cast<string&&>(strex(path).get_file_extension())};

    if (ext.empty()) {
        break_into_debugger();
        logging::write(logging::type::warning, "Extension not found, file '{}'", path);
        _nonFoundSprites.emplace(path);
        return nullptr;
    }

    auto it {_spriteFactoryMap.find(ext)};

    if (it == _spriteFactoryMap.end()) {
        break_into_debugger();
        logging::write(logging::type::warning, "Unknown extension, file '{}'", path);
        _nonFoundSprites.emplace(path);
        return nullptr;
    }

    shared_ptr<Sprite> spr {};

    if (geometry) {
        // A sprite with geometry stores one direction per angle, and only the requested one is decoded
        auto default_factory {it->second.dyn_cast<DefaultSpriteFactory>()};
        FO_VERIFY_AND_THROW(default_factory, "Sprite with geometry requires the default sprite factory", path);

        spr = default_factory->LoadSpriteDirection(path, atlas_type, direction);
    }
    else {
        spr = it->second->LoadSprite(path, atlas_type);
    }

    if (!spr) {
        if (!no_warn_if_not_exists && _lateSpritesExpected) {
            _lateSprites.emplace_back(path);
        }
        else if (!no_warn_if_not_exists) {
            break_into_debugger();
            logging::write(logging::type::warning, "Sprite not found: '{}'", path);
        }

        _nonFoundSprites.emplace(path);
        return nullptr;
    }

    if (spr->IsCopyable()) {
        auto copy {spr->MakeCopy()};
        _copyableSpriteCache.emplace(tuple {path, atlas_type, direction}, spr);
        return copy;
    }

    return spr;
}

auto ResourceManager::TakeLateSprites() -> vector<hstring>
{
    return std::exchange(_lateSprites, {});
}

void ResourceManager::ForgetFailedSprite(string_view path)
{
    _nonFoundSprites.erase(_sprMngr->ToHashedString(path));
}

void ResourceManager::InvalidateSpriteResource(string_view path)
{
    FO_TRACE_ZONE(Render);

    hstring hashed_path {_sprMngr->ToHashedString(path)};
    _nonFoundSprites.erase(hashed_path);

    for (auto it {_copyableSpriteCache.begin()}; it != _copyableSpriteCache.end();) {
        if (std::get<0>(it->first) == hashed_path) {
            it = _copyableSpriteCache.erase(it);
        }
        else {
            ++it;
        }
    }

    for (auto& sprite_factory : _spriteFactories) {
        sprite_factory->InvalidateResource(hashed_path);
    }
}

void ResourceManager::RetryFailedSpriteLoads()
{
    for (auto& sprite_factory : _spriteFactories) {
        sprite_factory->RetryFailedLoads();
    }
}

void ResourceManager::CleanupSpriteCache()
{
    FO_TRACE_ZONE(Render);

    for (size_t i {0}; i != _spriteFactories.size(); ++i) {
        _spriteFactories[i]->ClenupCache();
    }

    for (auto it {_copyableSpriteCache.begin()}; it != _copyableSpriteCache.end();) {
        if (it->second.use_count() == 1) {
            it = _copyableSpriteCache.erase(it);
        }
        else {
            ++it;
        }
    }

    _sprMngr->GetAtlasMngr()->CleanupAtlases();
}

FO_END_NAMESPACE
