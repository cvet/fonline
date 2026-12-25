// FOnline Engine
// SPDX-License-Identifier: MIT

#include "RenderTarget.h"

#include "Application.h"
#include "ImageWriter.h"

FO_BEGIN_NAMESPACE

RenderTarget::RenderTarget(isize32 size, float32_t pixel_scale, unique_ptr<RenderTexture> texture) :
    _texture {std::move(texture)},
    _size {size},
    _pixelScale {pixel_scale}
{
}

RenderTargetManager::RenderTargetManager(ptr<IAppRender> render, FlushCallback flush) :
    _render {render},
    _flush {std::move(flush)}
{
    FO_VERIFY_AND_THROW(_flush, "Flush callback is null");
}

auto RenderTargetManager::GetRenderTargetStack() const -> const_span<ptr<RenderTarget>>
{
    return _rtStack;
}

auto RenderTargetManager::GetCurrentRenderTarget() -> nptr<RenderTarget>
{
    if (_rtStack.empty()) {
        return nullptr;
    }

    return _rtStack.back();
}

auto RenderTargetManager::GetCurrentRenderTarget() const -> nptr<const RenderTarget>
{
    if (_rtStack.empty()) {
        return nullptr;
    }

    return _rtStack.back();
}

auto RenderTargetManager::CreateRenderTarget(bool with_depth, isize32 size, bool linear_filtered, float32_t pixel_scale) -> ptr<RenderTarget>
{
    FO_TRACE_ZONE(Render);

    FO_VERIFY_AND_THROW(size.width >= 0, "Size width is negative", size.width);
    FO_VERIFY_AND_THROW(size.height >= 0, "Size height is negative", size.height);
    FO_VERIFY_AND_THROW(size.width <= AppRender::MAX_ATLAS_WIDTH && size.height <= AppRender::MAX_ATLAS_HEIGHT, "Render target exceeds the device texture limit", size.width, size.height, AppRender::MAX_ATLAS_WIDTH, AppRender::MAX_ATLAS_HEIGHT);
    FO_VERIFY_AND_THROW(pixel_scale > 0.0f, "Render target pixel scale must be positive", pixel_scale);

    _flush();

    auto rt {safe_alloc::make_unique<RenderTarget>(size, pixel_scale, CreateRenderTargetTexture(size, pixel_scale, linear_filtered, with_depth))};

    _rtAll.push_back(std::move(rt));
    return _rtAll.back();
}

void RenderTargetManager::ResizeRenderTarget(ptr<RenderTarget> rt, isize32 size, float32_t pixel_scale)
{
    FO_TRACE_ZONE(Render);

    FO_VERIFY_AND_THROW(size.width >= 0, "Size width is negative", size.width);
    FO_VERIFY_AND_THROW(size.height >= 0, "Size height is negative", size.height);
    FO_VERIFY_AND_THROW(pixel_scale > 0.0f, "Render target pixel scale must be positive", pixel_scale);

    if (rt->_size == size && is_float_equal(rt->_pixelScale, pixel_scale)) {
        return;
    }

    _flush();

    bool linear_filtered {rt->_texture->LinearFiltered};
    bool with_depth {rt->_texture->WithDepth};

    rt->_texture = CreateRenderTargetTexture(size, pixel_scale, linear_filtered, with_depth);
    rt->_size = size;
    rt->_pixelScale = pixel_scale;
}

auto RenderTargetManager::CreateRenderTargetTexture(isize32 size, float32_t pixel_scale, bool linear_filtered, bool with_depth) -> unique_ptr<RenderTexture>
{
    isize32 logical_size {std::max(size.width, 1), std::max(size.height, 1)};
    isize32 tex_size {logical_size};

    if (!is_float_equal(pixel_scale, 1.0f)) {
        tex_size.width = std::max(iround<int32_t>(numeric_cast<float32_t>(logical_size.width) * pixel_scale), 1);
        tex_size.height = std::max(iround<int32_t>(numeric_cast<float32_t>(logical_size.height) * pixel_scale), 1);
    }

    auto texture {_render->CreateTexture(tex_size, linear_filtered, with_depth)};
    texture->FlippedHeight = _render->IsRenderTargetFlipped();
    texture->LogicalSize = logical_size;

    auto prev_tex {_render->GetRenderTarget()};
    auto restore_target {scope_fail([&]() noexcept { safe_call([&] { _render->SetRenderTarget(prev_tex); }); })};
    _render->SetRenderTarget(texture);
    _render->ClearRenderTarget(ucolor::clear, with_depth);
    _render->SetRenderTarget(prev_tex);

    return texture;
}

void RenderTargetManager::PushRenderTarget(ptr<RenderTarget> rt)
{
    bool redundant {!_rtStack.empty() && _rtStack.back() == rt};

    if (!redundant) {
        _flush();
        _render->SetRenderTarget(rt->_texture);
    }

    _rtStack.emplace_back(rt);
}

void RenderTargetManager::PopRenderTarget()
{
    bool redundant {_rtStack.size() > 2 && _rtStack.back() == _rtStack[_rtStack.size() - 2]};

    if (!redundant) {
        _flush();

        // Bind the target that will become the new stack top (the entry under the current top) before
        // the pop, so a SetRenderTarget throw leaves both _rtStack and the backend unchanged
        if (_rtStack.size() >= 2) {
            _render->SetRenderTarget(_rtStack[_rtStack.size() - 2]->_texture);
        }
        else {
            _render->SetRenderTarget(nullptr);
        }
    }

    _rtStack.pop_back();
}

void RenderTargetManager::ClearCurrentRenderTarget(ucolor color, bool with_depth)
{
    _render->ClearRenderTarget(color, with_depth);
}

void RenderTargetManager::DeleteRenderTarget(nptr<RenderTarget> rt)
{
    if (!rt) {
        return;
    }

    auto it {std::ranges::find_if(_rtAll, [&rt](auto&& check_rt) {
        auto check_rt_ptr {check_rt.as_ptr()};
        return check_rt_ptr == rt;
    })};

    FO_VERIFY_AND_THROW(it != _rtAll.end(), "Lookup failed in rt all");
    _rtAll.erase(it);
}

void RenderTargetManager::ClearStack()
{
    _rtStack.clear();
}

void RenderTargetManager::DumpTextures(string_view writable_root) const
{
    FO_TRACE_ZONE(Render);

    size_t atlases_memory_size {0};

    for (size_t i {0}; i < _rtAll.size(); i++) {
        auto rt {_rtAll[i].as_ptr()};
        atlases_memory_size += numeric_cast<size_t>(rt->_texture->Size.width) * numeric_cast<size_t>(rt->_texture->Size.height) * 4;
    }

    time_desc_t time {nanotime::now().desc(true)};
    string dir {fs::make_writable_path(writable_root,
        strex("TexDump_{:04}.{:02}.{:02}_{:02}-{:02}-{:02}_{}.{:03}mb", //
            time.year, time.month, time.day, time.hour, time.minute, time.second, //
            atlases_memory_size / 1000000, atlases_memory_size % 1000000 / 1000))};

    auto write_rt {[&dir](string_view name, ptr<const RenderTarget> rt) {
        string fname {static_cast<string&&>(strex("{}/{}_{}x{}.png", dir, name, rt->_texture->Size.width, rt->_texture->Size.height))};
        auto tex_data {rt->_texture->GetTextureRegion({0, 0}, rt->_texture->Size)};
        ImageWriter::WritePng(fname, rt->_texture->Size, tex_data);
    }};

    size_t num {1};

    for (size_t i {0}; i < _rtAll.size(); i++) {
        write_rt(strex("All_{}", num), _rtAll[i]);
        num++;
    }
}

FO_END_NAMESPACE
