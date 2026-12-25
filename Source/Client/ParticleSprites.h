// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "DefaultSprites.h"
#include "ResourceManager.h"
#include "SpriteManager.h"

FO_BEGIN_NAMESPACE

class ParticleSpriteFactory;

class ParticleSprite final : public AtlasSprite
{
public:
    explicit ParticleSprite(ptr<SpriteManager> spr_mngr, isize32 size, ipos32 offset, ptr<TextureAtlas> atlas, unique_del_ptr<TextureAtlasLayout::Allocation> atlas_allocation, frect32 atlas_rect, ptr<ParticleSpriteFactory> factory, unique_ptr<ParticleSystem>&& particle, bool draw_in_scene);
    ParticleSprite(const ParticleSprite&) = delete;
    ParticleSprite(ParticleSprite&&) noexcept = default;
    auto operator=(const ParticleSprite&) = delete;
    auto operator=(ParticleSprite&&) noexcept -> ParticleSprite& = delete;
    ~ParticleSprite() override = default;

    [[nodiscard]] auto IsHitTest(ipos32 pos) const -> bool override;
    [[nodiscard]] auto IsCopyable() const -> bool override { return false; }
    [[nodiscard]] auto IsDirectDraw() const -> bool override { return _drawInScene; }
    [[nodiscard]] auto GetParticle() -> ptr<ParticleSystem> { return _particle; }
    [[nodiscard]] auto CanUpdateParticleCpu() const noexcept -> bool;
    [[nodiscard]] auto IsPlaying() const -> bool override { return _particle->IsActive(); }

    auto PlayWithSeed(int32_t seed) -> bool;
    void SetDrawInScene(bool draw_in_scene);
    void Prewarm() override;
    void SetPhase(float32_t normalized_phase) override;
    void SetDirection(mdir dir) override;
    void Play(hstring anim_name, bool looped, bool reversed) override;
    void Stop() override;
    auto Update() -> bool override;
    void DrawToAtlas();
    void DrawInScene(fpos32 scene_pos, float32_t depth) const override;

private:
    void ApplyAtlasSetup() const;

    ptr<ParticleSpriteFactory> _factory;
    bool _drawInScene {};
    mutable bool _prewarmPending {};
    float32_t _lookDirAngle {};
    mutable unique_ptr<ParticleSystem> _particle;
};

class ParticleSpriteFactory : public SpriteFactory
{
    friend class ParticleSprite;

public:
    ParticleSpriteFactory(ptr<SpriteManager> spr_mngr, ptr<ResourceManager> res_mngr, ptr<RenderSettings> settings, ptr<EffectManager> effect_mngr, ptr<GameTimer> game_time, ptr<hash_resolver> hashes);
    ParticleSpriteFactory(const ParticleSpriteFactory&) = delete;
    ParticleSpriteFactory(ParticleSpriteFactory&&) noexcept = delete;
    auto operator=(const ParticleSpriteFactory&) = delete;
    auto operator=(ParticleSpriteFactory&&) noexcept -> ParticleSpriteFactory& = delete;
    ~ParticleSpriteFactory() override = default;

    [[nodiscard]] auto GetExtensions() const -> vector<string> override;
    [[nodiscard]] auto GetParticleMngr() -> ptr<ParticleManager> { return &_particleMngr; }

    auto LoadSprite(hstring path, AtlasType atlas_type) -> shared_ptr<Sprite> override;
    void RetryFailedLoads() override;
    void InvalidateResource(hstring path) override;

private:
    auto LoadTexture(hstring path) -> pair<nptr<RenderTexture>, frect32>;
    void DrawParticleToAtlas(ptr<ParticleSprite> particle_spr);

    ptr<SpriteManager> _sprMngr;
    ptr<ResourceManager> _resMngr;
    ptr<RenderSettings> _settings;
    ParticleManager _particleMngr;
    unordered_map<hstring, shared_ptr<AtlasSprite>> _loadedParticleTextures {};
    vector<ptr<RenderTarget>> _rtIntermediate {};
};

FO_END_NAMESPACE
