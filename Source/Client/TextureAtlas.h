// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "RenderTarget.h"
#include "Rendering.h"
#include "SpriteResource.h"

FO_BEGIN_NAMESPACE

enum class AtlasType : uint8_t
{
    IfaceSprites,
    MapSprites,
    MeshTextures,
    ParticleTextures,
    OneImage,
};

// Texels kept free around every sprite of a page; a linear sample at the edge of a magnified sprite reads them, so a sprite's own edge texels must fill them
inline constexpr int32_t ATLAS_SPRITES_PADDING {1};

// One quad of a texture copy: a source region in texels and a destination in pixels of the current target
struct TextureCopy
{
    frect32 From {}; // Empty covers the whole source
    irect32 To {}; // Empty covers the whole target
};

// A rendered frame written into its atlas place: the sprite first, then its edge texels replicated into the padding, so a magnified linear sample never leaves the sprite for what an earlier occupant of the place left
auto MakeAtlasPlaceCopies(ipos32 place_pos, isize32 size, frect32 frame) -> array<TextureCopy, 9>;

class TextureAtlasLayout final
{
public:
    struct FitScore
    {
        int32_t ShortSideFit {};
        int32_t LongSideFit {};
        size_t AreaWaste {};
        int32_t Y {};
        int32_t X {};
        int32_t FreeWidth {};
        int32_t FreeHeight {};
    };

    class Allocation final
    {
        friend class safe_alloc;
        friend class TextureAtlasLayout;

    public:
        Allocation(const Allocation&) = delete;
        Allocation(Allocation&&) noexcept = delete;
        auto operator=(const Allocation&) = delete;
        auto operator=(Allocation&&) noexcept -> Allocation& = delete;
        ~Allocation() = default;

        [[nodiscard]] auto GetPosition() const noexcept -> ipos32 { return _rectangle.pos(); }
        [[nodiscard]] auto GetSize() const noexcept -> isize32 { return _rectangle.size(); }
        [[nodiscard]] auto IsActive() const noexcept -> bool { return _active; }
        [[nodiscard]] auto GetSpriteMesh() const noexcept -> nptr<const SpriteMeshData> { return _spriteMesh; }

        void SetSpriteMesh(nptr<const SpriteMeshData> sprite_mesh) noexcept;

    private:
        explicit Allocation(ptr<TextureAtlasLayout> layout) noexcept;
        void Free() noexcept;

        ptr<TextureAtlasLayout> _layout;
        irect32 _rectangle {};
        nptr<const SpriteMeshData> _spriteMesh {};
        size_t _activeIndex {};
        bool _active {};
    };

    explicit TextureAtlasLayout(isize32 size) noexcept;
    TextureAtlasLayout(const TextureAtlasLayout&) = delete;
    TextureAtlasLayout(TextureAtlasLayout&&) noexcept = delete;
    auto operator=(const TextureAtlasLayout&) = delete;
    auto operator=(TextureAtlasLayout&&) noexcept -> TextureAtlasLayout& = delete;
    ~TextureAtlasLayout() = default;

    [[nodiscard]] auto GetSize() const noexcept -> isize32 { return _size; }
    [[nodiscard]] auto IsEmpty() const noexcept -> bool { return _usedArea == 0; }
    [[nodiscard]] auto GetUsedArea() const noexcept -> size_t { return _usedArea; }
    [[nodiscard]] auto GetPruneCount() const noexcept -> size_t { return _pruneCount; }

    auto FindBestFitScore(isize32 size) -> optional<FitScore>;
    auto Allocate(isize32 size) -> unique_del_nptr<Allocation>;
    void DrawDumpOverlay(span<ucolor> pixels) const;

private:
    struct Placement
    {
        irect32 Rectangle {};
        FitScore Score {};
    };

    auto FindBestPlacement(isize32 size) const noexcept -> optional<Placement>;
    auto AcquireAllocation() -> ptr<Allocation>;
    void Release(ptr<Allocation> allocation) noexcept;
    void DefragmentFreeRectangles();
    auto CanDefragment() const noexcept -> bool;
    void PruneFreeRectangles(vector<irect32>& free_rectangles);
    void DrawAllocationOverlay(const Allocation& allocation, span<ucolor> pixels) const;

    static void SplitFreeRectangles(vector<irect32>& free_rectangles, irect32 used_rectangle);
    static void DrawAtlasDumpLine(span<ucolor> pixels, isize32 atlas_size, ipos32 from, ipos32 to, ucolor color) noexcept;
    static auto Intersects(irect32 first, irect32 second) noexcept -> bool;
    static auto Contains(irect32 outer, irect32 inner) noexcept -> bool;
    static auto GetArea(isize32 size) noexcept -> size_t;

    isize32 _size {};
    vector<irect32> _freeRectangles {};
    vector<unique_ptr<Allocation>> _allocations {};
    vector<ptr<Allocation>> _activeAllocations {};
    vector<ptr<Allocation>> _availableAllocations {};
    size_t _usedArea {};
    size_t _freeRectanglesAtLastPrune {};
    size_t _pruneCount {};
    bool _freeRectanglesDirty {};
};

class TextureAtlas final
{
public:
    explicit TextureAtlas(AtlasType type, ptr<RenderTarget> rt) noexcept;
    TextureAtlas(const TextureAtlas&) = delete;
    TextureAtlas(TextureAtlas&&) noexcept = delete;
    auto operator=(const TextureAtlas&) = delete;
    auto operator=(TextureAtlas&&) noexcept -> TextureAtlas& = delete;
    ~TextureAtlas() = default;

    [[nodiscard]] auto GetType() const noexcept -> AtlasType { return _type; }
    [[nodiscard]] auto GetSize() const noexcept -> isize32 { return _rt->GetSize(); }
    [[nodiscard]] auto GetRenderTarget() const noexcept -> ptr<const RenderTarget> { return _rt; }
    [[nodiscard]] auto GetRenderTarget() noexcept -> ptr<RenderTarget> { return _rt; }
    [[nodiscard]] auto GetTexture() const noexcept -> ptr<const RenderTexture> { return _rt->GetTexture(); }
    [[nodiscard]] auto GetTexture() noexcept -> ptr<RenderTexture> { return _rt->GetTexture(); }
    [[nodiscard]] auto GetLayout() const noexcept -> ptr<const TextureAtlasLayout> { return &_layout; }
    [[nodiscard]] auto GetLayout() noexcept -> ptr<TextureAtlasLayout> { return &_layout; }

private:
    AtlasType _type {};
    ptr<RenderTarget> _rt;
    TextureAtlasLayout _layout;
};

class TextureAtlasManager
{
public:
    TextureAtlasManager(ptr<RenderSettings> settings, ptr<RenderTargetManager> rt_mngr);
    TextureAtlasManager(const TextureAtlasManager&) = delete;
    TextureAtlasManager(TextureAtlasManager&&) noexcept = default;
    auto operator=(const TextureAtlasManager&) = delete;
    auto operator=(TextureAtlasManager&&) noexcept -> TextureAtlasManager& = delete;
    ~TextureAtlasManager() = default;

    auto FindAtlasPlace(AtlasType atlas_type, isize32 size) -> tuple<ptr<TextureAtlas>, unique_del_ptr<TextureAtlasLayout::Allocation>, ipos32>;
    // The writable root comes from the caller: this manager holds render settings, which say nothing
    // about where the process may write
    void DumpAtlases(string_view writable_root) const;
    void CleanupAtlases();

private:
    auto CreateAtlas(AtlasType atlas_type, isize32 request_size) -> ptr<TextureAtlas>;

    ptr<RenderSettings> _settings;
    ptr<RenderTargetManager> _rtMngr;
    vector<unique_ptr<TextureAtlas>> _allAtlases {};
};

FO_END_NAMESPACE
