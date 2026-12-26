// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Rendering.h"

#if FO_HAVE_SDL_GPU

#include "Application.h"
#include "ConfigFile.h"

#include "SDL3/SDL_gpu.h"
#include "SDL3/SDL_video.h"

FO_BEGIN_NAMESPACE

// Texture uploads are submitted in batches of this many copies and packed into staging rings of this many bytes (offsets
// aligned to the given byte count); the CPU waits for the GPU once this many rings are in flight
static constexpr int32_t MAX_UPLOADS_PER_SUBMIT {256};
static constexpr size_t UPLOAD_RING_SIZE {32 * 1024 * 1024};
static constexpr size_t UPLOAD_RING_ALIGN {256};
static constexpr int32_t MAX_UPLOAD_RINGS_IN_FLIGHT {4};

// SDL_GPU records explicit passes while the engine renderer contract is immediate-mode, so this backend
// adds a lazy pass state machine and a backbuffer proxy

class SDLGpu_Texture final : public RenderTexture
{
public:
    SDLGpu_Texture(isize32 size, bool linear_filtered, bool with_depth, ptr<SDLGpu_Renderer::Context> ctx) :
        RenderTexture(size, linear_filtered, with_depth),
        _ctx {ctx}
    {
    }
    SDLGpu_Texture(const SDLGpu_Texture&) = delete;
    SDLGpu_Texture(SDLGpu_Texture&&) noexcept = delete;
    auto operator=(const SDLGpu_Texture&) -> SDLGpu_Texture& = delete;
    auto operator=(SDLGpu_Texture&&) noexcept -> SDLGpu_Texture& = delete;
    ~SDLGpu_Texture() override;

    [[nodiscard]] auto GetTextureRegion(ipos32 pos, isize32 size) const -> vector<ucolor> override;

    auto RequestTextureRegion(ipos32 pos, isize32 size) const -> unique_ptr<RenderTextureReadback> override;
    void UpdateTextureRegion(ipos32 pos, isize32 size, const_span<ucolor> data, bool use_dest_pitch) override;

    nptr<SDL_GPUTexture> TexHandle {};
    nptr<SDL_GPUTexture> DepthTexHandle {};

private:
    mutable ptr<SDLGpu_Renderer::Context> _ctx;
};

// The fence of one submitted command buffer, shared by every readback recorded into it. Until the buffer is
// submitted there is no fence yet, and the readbacks riding on it are simply not ready
class SDLGpu_SubmitFence final
{
public:
    explicit SDLGpu_SubmitFence(ptr<SDL_GPUDevice> device);
    SDLGpu_SubmitFence(const SDLGpu_SubmitFence&) = delete;
    SDLGpu_SubmitFence(SDLGpu_SubmitFence&&) noexcept = delete;
    auto operator=(const SDLGpu_SubmitFence&) = delete;
    auto operator=(SDLGpu_SubmitFence&&) noexcept = delete;
    ~SDLGpu_SubmitFence();

    [[nodiscard]] auto IsSignaled() -> bool;

    void SetSubmitted(ptr<SDL_GPUFence> fence);
    void SetFinished() noexcept;
    void SetFailed() noexcept;

private:
    ptr<SDL_GPUDevice> _device;
    nptr<SDL_GPUFence> _fence {};
    bool _finished {};
    bool _failed {};
};

// The copy lands in a download transfer buffer, mapped once the fence of its command buffer has signaled
class SDLGpu_TextureReadback final : public RenderTextureReadback
{
public:
    SDLGpu_TextureReadback(ptr<SDLGpu_Renderer::Context> ctx, ptr<SDL_GPUTransferBuffer> transfer_buf, shared_ptr<SDLGpu_SubmitFence> fence, isize32 size);
    SDLGpu_TextureReadback(const SDLGpu_TextureReadback&) = delete;
    SDLGpu_TextureReadback(SDLGpu_TextureReadback&&) noexcept = delete;
    auto operator=(const SDLGpu_TextureReadback&) = delete;
    auto operator=(SDLGpu_TextureReadback&&) noexcept = delete;
    ~SDLGpu_TextureReadback() override;

    auto TakePixels() -> optional<vector<ucolor>> override;

private:
    ptr<SDLGpu_Renderer::Context> _ctx;
    nptr<SDL_GPUTransferBuffer> _transferBuf;
    shared_ptr<SDLGpu_SubmitFence> _fence;
    isize32 _size;
};

class SDLGpu_DrawBuffer final : public RenderDrawBuffer
{
public:
    SDLGpu_DrawBuffer(bool is_static, ptr<SDLGpu_Renderer::Context> ctx) :
        RenderDrawBuffer(is_static),
        _ctx {ctx}
    {
    }
    SDLGpu_DrawBuffer(const SDLGpu_DrawBuffer&) = delete;
    SDLGpu_DrawBuffer(SDLGpu_DrawBuffer&&) noexcept = delete;
    auto operator=(const SDLGpu_DrawBuffer&) -> SDLGpu_DrawBuffer& = delete;
    auto operator=(SDLGpu_DrawBuffer&&) noexcept -> SDLGpu_DrawBuffer& = delete;
    ~SDLGpu_DrawBuffer() override;

    void Upload(EffectUsage usage, optional<size_t> custom_vertices_size, optional<size_t> custom_indices_size) override;

    nptr<SDL_GPUBuffer> VertexBuf {};
    nptr<SDL_GPUBuffer> IndexBuf {};
    size_t VertexBufSize {};
    size_t IndexBufSize {};
    nptr<SDL_GPUTransferBuffer> TransferBuf {};
    size_t TransferBufSize {};

private:
    ptr<SDLGpu_Renderer::Context> _ctx;
};

class SDLGpu_Effect final : public RenderEffect
{
    friend class SDLGpu_Renderer;

public:
    // Per-stage SDL_GPU binding slots and resource counts of one pass, parsed from the baked [EffectInfoSdl] section
    struct SdlPassSlots
    {
        uint32_t VertSamplers {};
        uint32_t VertUniformBufs {};
        uint32_t FragSamplers {};
        uint32_t FragUniformBufs {};

        int32_t VertMainTex {-1};
        int32_t FragMainTex {-1};
        int32_t VertIndoorMaskTex {-1};
        int32_t FragIndoorMaskTex {-1};
        int32_t VertBackgroundTex {-1};
        int32_t FragBackgroundTex {-1};

        int32_t VertProjBuf {-1};
        int32_t FragProjBuf {-1};
        int32_t VertMainTexBuf {-1};
        int32_t FragMainTexBuf {-1};
        int32_t VertEggBuf {-1};
        int32_t FragEggBuf {-1};
        int32_t VertSpriteBorderBuf {-1};
        int32_t FragSpriteBorderBuf {-1};
        int32_t VertParticleSamplingBuf {-1};
        int32_t FragParticleSamplingBuf {-1};
        int32_t VertTimeBuf {-1};
        int32_t FragTimeBuf {-1};
        int32_t VertRandomValueBuf {-1};
        int32_t FragRandomValueBuf {-1};
        int32_t VertScriptValueBuf {-1};
        int32_t FragScriptValueBuf {-1};
        int32_t VertCameraBuf {-1};
        int32_t FragCameraBuf {-1};
#if FO_ENABLE_3D
        int32_t VertModelBuf {-1};
        int32_t FragModelBuf {-1};
        int32_t VertModelTexBuf {-1};
        int32_t FragModelTexBuf {-1};
        int32_t VertModelAnimBuf {-1};
        int32_t FragModelAnimBuf {-1};
        int32_t VertModelTex[MODEL_MAX_TEXTURES] {};
        int32_t FragModelTex[MODEL_MAX_TEXTURES] {};
#endif
    };

    SDLGpu_Effect(EffectUsage usage, string_view name, const RenderEffectLoader& loader, ptr<SDLGpu_Renderer::Context> ctx) :
        RenderEffect(usage, name, loader),
        _ctx {ctx}
    {
    }
    SDLGpu_Effect(const SDLGpu_Effect&) = delete;
    SDLGpu_Effect(SDLGpu_Effect&&) noexcept = delete;
    auto operator=(const SDLGpu_Effect&) -> SDLGpu_Effect& = delete;
    auto operator=(SDLGpu_Effect&&) noexcept -> SDLGpu_Effect& = delete;
    ~SDLGpu_Effect() override;

    void DrawBuffer(ptr<RenderDrawBuffer> dbuf, size_t start_index, optional<size_t> indices_to_draw, nptr<const RenderTexture> custom_tex) override;

    nptr<SDL_GPUShader> VertShader[EFFECT_MAX_PASSES] {};
    nptr<SDL_GPUShader> FragShader[EFFECT_MAX_PASSES] {};
    SdlPassSlots PassSlots[EFFECT_MAX_PASSES] {};

private:
    auto GetOrCreatePipeline(size_t pass, SDL_GPUPrimitiveType topology, bool with_depth) -> ptr<SDL_GPUGraphicsPipeline>;

    ptr<SDLGpu_Renderer::Context> _ctx;
    unordered_map<uint32_t, nptr<SDL_GPUGraphicsPipeline>> _pipelines {};
};

struct SDLGpu_Renderer::Context
{
    nptr<GlobalSettings> Settings {};
    nptr<const AppScreenState> Screen {};
    bool VSync {};
    nptr<SDL_Window> SdlWindow {};
    nptr<SDL_GPUDevice> Device {};
    SDL_GPUShaderFormat ShaderFormat {};
    SDL_GPUTextureFormat DepthFormat {};
    nptr<SDL_GPUCommandBuffer> CmdBuf {};
    nptr<SDL_GPURenderPass> RenderPass {};
    nptr<SDL_GPUCopyPass> CopyPass {};
    nptr<SDLGpu_Texture> CurRenderTarget {}; // Null means the backbuffer proxy
    nptr<SDL_GPUTexture> BackbufferProxyTex {};
    nptr<SDL_GPUSampler> PointSampler {};
    nptr<SDL_GPUSampler> LinearSampler {};
    nptr<SDL_GPUTransferBuffer> UploadRing {};
    size_t UploadRingOffset {};
    int32_t UploadRingsInFlight {};
    int32_t PendingUploads {};
    nptr<SDL_GPUTransferBuffer> DownloadTransferBuf {};
    size_t DownloadTransferBufSize {};
    shared_ptr<SDLGpu_SubmitFence> CmdBufFence {}; // Present once a readback rides on the command buffer being recorded
    unique_nptr<RenderTexture> DummyTexture {};
    optional<ucolor> PendingClearColor {};
    bool PendingClearDepth {};
    mat44 ProjMatrix {};
    float32_t OrthoNear {ORTHO_DEPTH_DEFAULT_NEAR};
    float32_t OrthoFar {ORTHO_DEPTH_DEFAULT_FAR};
    bool ScissorEnabled {};
    SDL_Rect ScissorRect {};
    SDL_Rect DisabledScissorRect {};
    SDL_GPUViewport ViewPort {};
    irect32 ViewPortRect {};
    isize32 BackBufSize {};
    isize32 TargetSize {};
};

static auto ConvertClearColor(ucolor color) -> SDL_FColor
{
    SDL_FColor fcolor {};
    fcolor.r = numeric_cast<float32_t>(color.comp.r) / 255.0f;
    fcolor.g = numeric_cast<float32_t>(color.comp.g) / 255.0f;
    fcolor.b = numeric_cast<float32_t>(color.comp.b) / 255.0f;
    fcolor.a = numeric_cast<float32_t>(color.comp.a) / 255.0f;
    return fcolor;
}

static auto ConvertBlendFactor(BlendFuncType blend, bool is_alpha) -> SDL_GPUBlendFactor
{
    switch (blend) {
    case BlendFuncType::Zero:
        return SDL_GPU_BLENDFACTOR_ZERO;
    case BlendFuncType::One:
        return SDL_GPU_BLENDFACTOR_ONE;
    case BlendFuncType::SrcColor:
        return !is_alpha ? SDL_GPU_BLENDFACTOR_SRC_COLOR : SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    case BlendFuncType::InvSrcColor:
        return !is_alpha ? SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_COLOR : SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    case BlendFuncType::DstColor:
        return !is_alpha ? SDL_GPU_BLENDFACTOR_DST_COLOR : SDL_GPU_BLENDFACTOR_DST_ALPHA;
    case BlendFuncType::InvDstColor:
        return !is_alpha ? SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_COLOR : SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA;
    case BlendFuncType::SrcAlpha:
        return SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    case BlendFuncType::InvSrcAlpha:
        return SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    case BlendFuncType::DstAlpha:
        return SDL_GPU_BLENDFACTOR_DST_ALPHA;
    case BlendFuncType::InvDstAlpha:
        return SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA;
    case BlendFuncType::ConstantColor:
        return SDL_GPU_BLENDFACTOR_CONSTANT_COLOR;
    case BlendFuncType::InvConstantColor:
        return SDL_GPU_BLENDFACTOR_ONE_MINUS_CONSTANT_COLOR;
    case BlendFuncType::SrcAlphaSaturate:
        return SDL_GPU_BLENDFACTOR_SRC_ALPHA_SATURATE;
    }

    FO_UNREACHABLE_PLACE();
}

static auto ConvertBlendOpToSdlGpu(BlendEquationType blend_op) -> SDL_GPUBlendOp
{
    switch (blend_op) {
    case BlendEquationType::FuncAdd:
        return SDL_GPU_BLENDOP_ADD;
    case BlendEquationType::FuncSubtract:
        return SDL_GPU_BLENDOP_SUBTRACT;
    case BlendEquationType::FuncReverseSubtract:
        return SDL_GPU_BLENDOP_REVERSE_SUBTRACT;
    case BlendEquationType::Max:
        return SDL_GPU_BLENDOP_MAX;
    case BlendEquationType::Min:
        return SDL_GPU_BLENDOP_MIN;
    }

    FO_UNREACHABLE_PLACE();
}

static auto ConvertCullModeToSdlGpu(CullModeType cull_mode) -> SDL_GPUCullMode
{
    switch (cull_mode) {
    case CullModeType::None:
        return SDL_GPU_CULLMODE_NONE;
    case CullModeType::Back:
        return SDL_GPU_CULLMODE_BACK;
    case CullModeType::Front:
        return SDL_GPU_CULLMODE_FRONT;
    }

    FO_UNREACHABLE_PLACE();
}

static auto ConvertCompareOp(DepthFuncType depth_func) -> SDL_GPUCompareOp
{
    switch (depth_func) {
    case DepthFuncType::Always:
        return SDL_GPU_COMPAREOP_ALWAYS;
    case DepthFuncType::Never:
        return SDL_GPU_COMPAREOP_NEVER;
    case DepthFuncType::Less:
        return SDL_GPU_COMPAREOP_LESS;
    case DepthFuncType::LessEqual:
        return SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    case DepthFuncType::Equal:
        return SDL_GPU_COMPAREOP_EQUAL;
    case DepthFuncType::GreaterEqual:
        return SDL_GPU_COMPAREOP_GREATER_OR_EQUAL;
    case DepthFuncType::Greater:
        return SDL_GPU_COMPAREOP_GREATER;
    case DepthFuncType::NotEqual:
        return SDL_GPU_COMPAREOP_NOT_EQUAL;
    }

    FO_UNREACHABLE_PLACE();
}

static auto ConvertPrimitiveType(RenderPrimitiveType prim_type) -> SDL_GPUPrimitiveType
{
    switch (prim_type) {
    case RenderPrimitiveType::PointList:
        // The effect vertex shaders never write gl_PointSize, so point lists are unusable here; content uses
        // none, and the native Vulkan backend remaps them the same way
        return SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    case RenderPrimitiveType::LineList:
        return SDL_GPU_PRIMITIVETYPE_LINELIST;
    case RenderPrimitiveType::LineStrip:
        return SDL_GPU_PRIMITIVETYPE_LINESTRIP;
    case RenderPrimitiveType::TriangleList:
        return SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    case RenderPrimitiveType::TriangleStrip:
        return SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP;
    }

    FO_UNREACHABLE_PLACE();
}

static auto GetTargetTexHandle(ptr<SDLGpu_Renderer::Context> ctx) -> ptr<SDL_GPUTexture>
{
    if (ctx->CurRenderTarget) {
        FO_VERIFY_AND_THROW(ctx->CurRenderTarget->TexHandle, "SDL_GPU render target texture handle is null");
        auto target_tex {ctx->CurRenderTarget->TexHandle};
        FO_VERIFY_AND_THROW(target_tex, "Target texture is null");
        return target_tex;
    }

    FO_VERIFY_AND_THROW(ctx->BackbufferProxyTex, "SDL_GPU backbuffer proxy texture is not created");
    auto proxy_tex {ctx->BackbufferProxyTex};
    FO_VERIFY_AND_THROW(proxy_tex, "Proxy texture is null");
    return proxy_tex;
}

static auto IsTargetWithDepth(ptr<SDLGpu_Renderer::Context> ctx) noexcept -> bool
{
    return ctx->CurRenderTarget && ctx->CurRenderTarget->WithDepth;
}

static void EnsureCmdBuf(ptr<SDLGpu_Renderer::Context> ctx)
{
    if (ctx->CmdBuf) {
        return;
    }

    ctx->CmdBuf = SDL_AcquireGPUCommandBuffer(ctx->Device.get());
    FO_VERIFY_AND_THROW(ctx->CmdBuf, "SDL_AcquireGPUCommandBuffer failed", SDL_GetError());
}

static void EndAnyPass(ptr<SDLGpu_Renderer::Context> ctx) noexcept
{
    if (ctx->RenderPass) {
        SDL_EndGPURenderPass(ctx->RenderPass.get());
        ctx->RenderPass = nullptr;
    }
    if (ctx->CopyPass) {
        SDL_EndGPUCopyPass(ctx->CopyPass.get());
        ctx->CopyPass = nullptr;
    }
}

static auto EnsureRenderPass(ptr<SDLGpu_Renderer::Context> ctx) -> ptr<SDL_GPURenderPass>
{
    if (ctx->RenderPass) {
        auto open_render_pass {ctx->RenderPass};
        FO_VERIFY_AND_THROW(open_render_pass, "Open render pass is null");
        return open_render_pass;
    }

    EnsureCmdBuf(ctx);

    if (ctx->CopyPass) {
        SDL_EndGPUCopyPass(ctx->CopyPass.get());
        ctx->CopyPass = nullptr;
    }

    SDL_GPUColorTargetInfo color_target {};
    color_target.texture = GetTargetTexHandle(ctx).get();
    color_target.load_op = ctx->PendingClearColor.has_value() ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
    color_target.store_op = SDL_GPU_STOREOP_STORE;

    if (ctx->PendingClearColor.has_value()) {
        color_target.clear_color = ConvertClearColor(ctx->PendingClearColor.value());
    }

    SDL_GPUDepthStencilTargetInfo depth_target {};
    bool with_depth {IsTargetWithDepth(ctx)};

    if (with_depth) {
        FO_VERIFY_AND_THROW(ctx->CurRenderTarget->DepthTexHandle, "SDL_GPU render target depth texture handle is null");
        depth_target.texture = ctx->CurRenderTarget->DepthTexHandle.get();
        depth_target.load_op = ctx->PendingClearDepth ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
        depth_target.store_op = SDL_GPU_STOREOP_STORE;
        depth_target.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        depth_target.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        depth_target.clear_depth = 1.0f;
    }

    ctx->PendingClearColor.reset();
    ctx->PendingClearDepth = false;

    ctx->RenderPass = SDL_BeginGPURenderPass(ctx->CmdBuf.get(), &color_target, 1, with_depth ? &depth_target : nullptr);
    FO_VERIFY_AND_THROW(ctx->RenderPass, "SDL_BeginGPURenderPass failed", SDL_GetError());

    // Render state resets at pass end, so re-apply the tracked viewport and scissor on every pass begin
    SDL_SetGPUViewport(ctx->RenderPass.get(), &ctx->ViewPort);
    SDL_SetGPUScissor(ctx->RenderPass.get(), ctx->ScissorEnabled ? &ctx->ScissorRect : &ctx->DisabledScissorRect);

    auto render_pass {ctx->RenderPass};
    FO_VERIFY_AND_THROW(render_pass, "Render pass is null");
    return render_pass;
}

static auto EnsureCopyPass(ptr<SDLGpu_Renderer::Context> ctx) -> ptr<SDL_GPUCopyPass>
{
    if (ctx->CopyPass) {
        auto open_copy_pass {ctx->CopyPass};
        FO_VERIFY_AND_THROW(open_copy_pass, "Open copy pass is null");
        return open_copy_pass;
    }

    EnsureCmdBuf(ctx);

    if (ctx->RenderPass) {
        SDL_EndGPURenderPass(ctx->RenderPass.get());
        ctx->RenderPass = nullptr;
    }

    ctx->CopyPass = SDL_BeginGPUCopyPass(ctx->CmdBuf.get());
    FO_VERIFY_AND_THROW(ctx->CopyPass, "SDL_BeginGPUCopyPass failed", SDL_GetError());

    auto copy_pass {ctx->CopyPass};
    FO_VERIFY_AND_THROW(copy_pass, "Copy pass is null");
    return copy_pass;
}

// Materialize deferred clears of the current target before leaving it (target switch, present, flush):
// a clear with no subsequent draw still must reach the texture, so run a clear-only render pass
static void FlushPendingClears(ptr<SDLGpu_Renderer::Context> ctx)
{
    if (ctx->PendingClearColor.has_value() || ctx->PendingClearDepth) {
        (void)EnsureRenderPass(ctx);
    }

    EndAnyPass(ctx);
}

// Submit everything recorded so far and block until the GPU has finished it (used before texture readbacks)
static void SubmitAndWait(ptr<SDLGpu_Renderer::Context> ctx)
{
    FO_TRACE_ZONE(Render);

    FlushPendingClears(ctx);

    if (!ctx->CmdBuf) {
        return;
    }

    shared_ptr<SDLGpu_SubmitFence> readback_fence {std::exchange(ctx->CmdBufFence, {})};
    auto fail_readbacks {scope_fail([&readback_fence]() noexcept {
        if (readback_fence) {
            readback_fence->SetFailed();
        }
    })};

    auto fence {make_nptr(SDL_SubmitGPUCommandBufferAndAcquireFence(ctx->CmdBuf.get()))};
    ctx->CmdBuf = nullptr;
    ctx->PendingUploads = 0;
    FO_VERIFY_AND_THROW(fence, "SDL_SubmitGPUCommandBufferAndAcquireFence failed", SDL_GetError());

    SDL_GPUFence* fence_handles[] {fence.get()};
    bool wait_ok {SDL_WaitForGPUFences(ctx->Device.get(), true, fence_handles, 1)};
    SDL_ReleaseGPUFence(ctx->Device.get(), fence.get());
    FO_VERIFY_AND_THROW(wait_ok, "SDL_WaitForGPUFences failed", SDL_GetError());

    if (readback_fence) {
        readback_fence->SetFinished();
    }
}

// Hand everything recorded so far to the GPU without waiting; a command buffer carrying readbacks still waits for its fence
static void SubmitPending(ptr<SDLGpu_Renderer::Context> ctx)
{
    if (ctx->CmdBufFence) {
        SubmitAndWait(ctx);
        return;
    }

    FlushPendingClears(ctx);

    if (!ctx->CmdBuf) {
        return;
    }

    bool submit_ok {SDL_SubmitGPUCommandBuffer(ctx->CmdBuf.get())};
    ctx->CmdBuf = nullptr;
    ctx->PendingUploads = 0;
    FO_VERIFY_AND_THROW(submit_ok, "SDL_SubmitGPUCommandBuffer failed", SDL_GetError());
}

static auto EnsureTransferBuffer(ptr<SDLGpu_Renderer::Context> ctx, nptr<SDL_GPUTransferBuffer>& transfer_buf, size_t& transfer_buf_size, size_t required_size, bool download) -> ptr<SDL_GPUTransferBuffer>
{
    if (!transfer_buf || required_size > transfer_buf_size) {
        if (transfer_buf) {
            // Recorded copies still read the old buffer, so they must reach the GPU before it is released
            if (ctx->CmdBuf) {
                SubmitAndWait(ctx);
            }

            SDL_ReleaseGPUTransferBuffer(ctx->Device.get(), transfer_buf.get());
            transfer_buf = nullptr;
        }

        transfer_buf_size = required_size + required_size / 2;

        SDL_GPUTransferBufferCreateInfo transfer_buf_info {};
        transfer_buf_info.usage = download ? SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD : SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        transfer_buf_info.size = numeric_cast<uint32_t>(transfer_buf_size);

        transfer_buf = SDL_CreateGPUTransferBuffer(ctx->Device.get(), &transfer_buf_info);
        FO_VERIFY_AND_THROW(transfer_buf, "SDL_CreateGPUTransferBuffer failed", SDL_GetError(), transfer_buf_size, download);
    }

    auto existing_transfer_buf {transfer_buf};
    FO_VERIFY_AND_THROW(existing_transfer_buf, "Existing transfer buffer is null");
    return existing_transfer_buf;
}

static auto MapTransferBuffer(ptr<SDLGpu_Renderer::Context> ctx, ptr<SDL_GPUTransferBuffer> transfer_buf, bool cycle) -> ptr<void>
{
    auto mapped {make_nptr(SDL_MapGPUTransferBuffer(ctx->Device.get(), transfer_buf.get(), cycle))};
    FO_VERIFY_AND_THROW(mapped, "SDL_MapGPUTransferBuffer failed", SDL_GetError());
    return mapped;
}

// Record a full clear of the backbuffer proxy so the first Present always blits defined content
static void RecordProxyClear(ptr<SDLGpu_Renderer::Context> ctx)
{
    EnsureCmdBuf(ctx);
    EndAnyPass(ctx);

    SDL_GPUColorTargetInfo color_target {};
    color_target.texture = ctx->BackbufferProxyTex.get();
    color_target.load_op = SDL_GPU_LOADOP_CLEAR;
    color_target.store_op = SDL_GPU_STOREOP_STORE;
    color_target.clear_color = SDL_FColor {0.0f, 0.0f, 0.0f, 1.0f};

    auto clear_pass {make_nptr(SDL_BeginGPURenderPass(ctx->CmdBuf.get(), &color_target, 1, nullptr))};
    FO_VERIFY_AND_THROW(clear_pass, "SDL_BeginGPURenderPass failed for the backbuffer proxy clear", SDL_GetError());
    SDL_EndGPURenderPass(clear_pass.get());
}

static void CreateBackbufferProxy(ptr<SDLGpu_Renderer::Context> ctx, isize32 size)
{
    FO_VERIFY_AND_THROW(!ctx->BackbufferProxyTex, "SDL_GPU backbuffer proxy texture is already created");

    SDL_GPUTextureCreateInfo tex_info {};
    tex_info.type = SDL_GPU_TEXTURETYPE_2D;
    tex_info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    tex_info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    tex_info.width = numeric_cast<uint32_t>(size.width);
    tex_info.height = numeric_cast<uint32_t>(size.height);
    tex_info.layer_count_or_depth = 1;
    tex_info.num_levels = 1;
    tex_info.sample_count = SDL_GPU_SAMPLECOUNT_1;

    ctx->BackbufferProxyTex = SDL_CreateGPUTexture(ctx->Device.get(), &tex_info);
    FO_VERIFY_AND_THROW(ctx->BackbufferProxyTex, "SDL_CreateGPUTexture failed for the backbuffer proxy", SDL_GetError(), size);

    ctx->BackBufSize = size;

    RecordProxyClear(ctx);
}

SDLGpu_Renderer::SDLGpu_Renderer() = default;

void SDLGpu_Renderer::Init(GlobalSettings& settings, ptr<const AppScreenState> screen, nptr<WindowInternalHandle> window)
{
    FO_TRACE_ZONE(Render);

    FO_VERIFY_AND_THROW(window, "Frontend window handle is null");
    FO_VERIFY_AND_THROW(!_ctx, "Frontend context is already initialized");
    _ctx = safe_alloc::make_unique<Context>();
    FO_VERIFY_AND_THROW(_ctx, "Context is null");

    _ctx->Settings = &settings;
    _ctx->Screen = screen;
    _ctx->VSync = settings.Render.VSync;
    _ctx->SdlWindow = window.reinterpret_as<SDL_Window>();

    // Device
    constexpr SDL_GPUShaderFormat requested_formats {SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL};
    auto gpu_driver_name {make_ptr(&settings.Render.SDLGpuDriver)};
    _ctx->Device = SDL_CreateGPUDevice(requested_formats, settings.Render.RenderDebug, gpu_driver_name->empty() ? nullptr : gpu_driver_name->c_str());

    if (!_ctx->Device) {
        throw AppInitException("SDL_CreateGPUDevice failed", SDL_GetError(), settings.Render.SDLGpuDriver);
    }

    logging::write("Used SDL_GPU rendering ({})", SDL_GetGPUDeviceDriver(_ctx->Device.get()));

    // Name the GPU and driver so a client log can explain a rendering problem; SDL fills only what the backend reports
    {
        auto or_unknown {[](string_view value) -> string_view { return !value.empty() ? value : string_view("unknown"); }};
        SDL_PropertiesID device_props {SDL_GetGPUDeviceProperties(_ctx->Device.get())};
        string_view device_name {or_unknown(SDL_GetStringProperty(device_props, SDL_PROP_GPU_DEVICE_NAME_STRING, ""))};
        string_view driver_name {or_unknown(SDL_GetStringProperty(device_props, SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING, ""))};
        string_view driver_version {or_unknown(SDL_GetStringProperty(device_props, SDL_PROP_GPU_DEVICE_DRIVER_VERSION_STRING, ""))};
        auto backend {make_nptr(SDL_GetGPUDeviceDriver(_ctx->Device.get()))};
        string driver_info {strex(SDL_GetStringProperty(device_props, SDL_PROP_GPU_DEVICE_DRIVER_INFO_STRING, "")).normalize_line_endings().trim().replace("\n", "; ").str()};
        string info_pair {!driver_info.empty() ? strex(", info {}", driver_info).str() : string()};

        logging::write("Render device: {}, vendor {}, driver {}, backend {}{}", device_name, driver_name, driver_version, backend ? string_view(backend.get()) : string_view("unknown"), info_pair);
    }

    // Shader format: prefer the SPIR-V flavor (Vulkan), fall back to MSL (Metal)
    SDL_GPUShaderFormat device_formats {SDL_GetGPUShaderFormats(_ctx->Device.get())};

    if ((device_formats & SDL_GPU_SHADERFORMAT_SPIRV) != 0) {
        _ctx->ShaderFormat = SDL_GPU_SHADERFORMAT_SPIRV;
    }
    else if ((device_formats & SDL_GPU_SHADERFORMAT_MSL) != 0) {
        _ctx->ShaderFormat = SDL_GPU_SHADERFORMAT_MSL;
    }
    else {
        throw AppInitException("SDL_GPU device supports neither SPIR-V nor MSL shaders", device_formats);
    }

    // Swapchain
    bool claim_ok {SDL_ClaimWindowForGPUDevice(_ctx->Device.get(), _ctx->SdlWindow.get())};

    if (!claim_ok) {
        throw AppInitException("SDL_ClaimWindowForGPUDevice failed", SDL_GetError());
    }

    if (!_ctx->VSync) {
        if (SDL_WindowSupportsGPUPresentMode(_ctx->Device.get(), _ctx->SdlWindow.get(), SDL_GPU_PRESENTMODE_IMMEDIATE)) {
            bool swapchain_params_ok {SDL_SetGPUSwapchainParameters(_ctx->Device.get(), _ctx->SdlWindow.get(), SDL_GPU_SWAPCHAINCOMPOSITION_SDR, SDL_GPU_PRESENTMODE_IMMEDIATE)};
            FO_VERIFY_AND_THROW(swapchain_params_ok, "SDL_SetGPUSwapchainParameters failed", SDL_GetError());
        }
        else {
            logging::write(logging::type::warning, "SDL_GPU immediate present mode is not supported, VSync stays enabled");
        }
    }

    // Depth format for render targets created with depth
    if (SDL_GPUTextureSupportsFormat(_ctx->Device.get(), SDL_GPU_TEXTUREFORMAT_D24_UNORM, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET)) {
        _ctx->DepthFormat = SDL_GPU_TEXTUREFORMAT_D24_UNORM;
    }
    else {
        _ctx->DepthFormat = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
    }

    // Samplers
    auto create_sampler {[&](SDL_GPUFilter filter) {
        SDL_GPUSamplerCreateInfo sampler_info {};
        sampler_info.min_filter = filter;
        sampler_info.mag_filter = filter;
        sampler_info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        sampler_info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        sampler_info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        sampler_info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;

        auto sampler {make_nptr(SDL_CreateGPUSampler(_ctx->Device.get(), &sampler_info))};
        FO_VERIFY_AND_THROW(sampler, "SDL_CreateGPUSampler failed", SDL_GetError());
        return sampler;
    }};

    _ctx->PointSampler = create_sampler(SDL_GPU_FILTER_NEAREST);
    _ctx->LinearSampler = create_sampler(SDL_GPU_FILTER_LINEAR);

    // SDL_GPU has no query for the maximum texture dimension; 4096 is guaranteed by every Vulkan / Metal / D3D12 device
    static_assert(AppRender::MIN_ATLAS_SIZE <= 4096, "SDL_GPU texture atlas size is below the required minimum");
    AppRender::MAX_ATLAS_WIDTH = 4096;
    AppRender::MAX_ATLAS_HEIGHT = 4096;

    // Backbuffer proxy: all backbuffer rendering goes here and Present() blits it to the swapchain
    CreateBackbufferProxy(_ctx, screen->Size);

    // Dummy texture
    constexpr ucolor dummy_pixel[1] {ucolor {255, 0, 255, 255}};
    _ctx->DummyTexture = CreateTexture({1, 1}, false, false);
    _ctx->DummyTexture->UpdateTextureRegion({}, {1, 1}, dummy_pixel);

    // Init render target
    SetRenderTarget(nullptr);
    DisableScissor();
}

SDLGpu_Renderer::~SDLGpu_Renderer()
{
    if (!_ctx) {
        return;
    }

    EndAnyPass(_ctx);

    // No swapchain texture is ever held outside Present, so the recorded but unsubmitted work can be dropped
    if (_ctx->CmdBuf) {
        (void)SDL_CancelGPUCommandBuffer(_ctx->CmdBuf.get());
        _ctx->CmdBuf = nullptr;
    }

    _ctx->CmdBufFence.reset();

    if (_ctx->Device) {
        (void)SDL_WaitForGPUIdle(_ctx->Device.get());

        _ctx->DummyTexture.reset();

        if (_ctx->UploadRing) {
            SDL_ReleaseGPUTransferBuffer(_ctx->Device.get(), _ctx->UploadRing.get());
            _ctx->UploadRing = nullptr;
        }
        if (_ctx->DownloadTransferBuf) {
            SDL_ReleaseGPUTransferBuffer(_ctx->Device.get(), _ctx->DownloadTransferBuf.get());
            _ctx->DownloadTransferBuf = nullptr;
        }
        if (_ctx->PointSampler) {
            SDL_ReleaseGPUSampler(_ctx->Device.get(), _ctx->PointSampler.get());
            _ctx->PointSampler = nullptr;
        }
        if (_ctx->LinearSampler) {
            SDL_ReleaseGPUSampler(_ctx->Device.get(), _ctx->LinearSampler.get());
            _ctx->LinearSampler = nullptr;
        }
        if (_ctx->BackbufferProxyTex) {
            SDL_ReleaseGPUTexture(_ctx->Device.get(), _ctx->BackbufferProxyTex.get());
            _ctx->BackbufferProxyTex = nullptr;
        }

        SDL_ReleaseWindowFromGPUDevice(_ctx->Device.get(), _ctx->SdlWindow.get());
        SDL_DestroyGPUDevice(_ctx->Device.get());
        _ctx->Device = nullptr;
    }

    _ctx->Settings = nullptr;
    _ctx->SdlWindow = nullptr;
    _ctx->CurRenderTarget = nullptr;

    _ctx.reset();
}

void SDLGpu_Renderer::Present()
{
    FO_TRACE_ZONE(Render);

    FO_VERIFY_AND_THROW(_ctx, "Context is null");

    FlushPendingClears(_ctx);
    EnsureCmdBuf(_ctx);

    nptr<SDL_GPUTexture> swapchain_tex {};
    uint32_t swapchain_width {0};
    uint32_t swapchain_height {0};
    bool acquire_ok {SDL_WaitAndAcquireGPUSwapchainTexture(_ctx->CmdBuf.get(), _ctx->SdlWindow.get(), swapchain_tex.get_pp(), &swapchain_width, &swapchain_height)};
    FO_VERIFY_AND_THROW(acquire_ok, "SDL_WaitAndAcquireGPUSwapchainTexture failed", SDL_GetError(), _ctx->BackBufSize);

    // A null swapchain texture is not an error (window is minimized or otherwise unavailable); skip the blit
    if (swapchain_tex) {
        SDL_GPUBlitInfo blit_info {};
        blit_info.source.texture = _ctx->BackbufferProxyTex.get();
        blit_info.source.w = numeric_cast<uint32_t>(_ctx->BackBufSize.width);
        blit_info.source.h = numeric_cast<uint32_t>(_ctx->BackBufSize.height);
        blit_info.destination.texture = swapchain_tex.get();
        blit_info.destination.w = swapchain_width;
        blit_info.destination.h = swapchain_height;
        blit_info.load_op = SDL_GPU_LOADOP_DONT_CARE;
        blit_info.filter = SDL_GPU_FILTER_LINEAR;

        SDL_BlitGPUTexture(_ctx->CmdBuf.get(), &blit_info);
    }

    // A fence costs a little per submit, so only a command buffer that carries readbacks asks for one
    if (_ctx->CmdBufFence) {
        shared_ptr<SDLGpu_SubmitFence> readback_fence {std::exchange(_ctx->CmdBufFence, {})};
        auto fail_readbacks {scope_fail([&readback_fence]() noexcept { readback_fence->SetFailed(); })};

        auto fence {make_nptr(SDL_SubmitGPUCommandBufferAndAcquireFence(_ctx->CmdBuf.get()))};
        _ctx->CmdBuf = nullptr;
        _ctx->PendingUploads = 0;
        FO_VERIFY_AND_THROW(fence, "SDL_SubmitGPUCommandBufferAndAcquireFence failed", SDL_GetError());
        readback_fence->SetSubmitted(fence);
    }
    else {
        bool submit_ok {SDL_SubmitGPUCommandBuffer(_ctx->CmdBuf.get())};
        _ctx->CmdBuf = nullptr;
        _ctx->PendingUploads = 0;
        FO_VERIFY_AND_THROW(submit_ok, "SDL_SubmitGPUCommandBuffer failed", SDL_GetError());
    }
}

auto SDLGpu_Renderer::CreateTexture(isize32 size, bool linear_filtered, bool with_depth) -> unique_ptr<RenderTexture>
{
    FO_TRACE_ZONE(Render);

    FO_VERIFY_AND_THROW(_ctx, "Context is null");
    auto sdl_tex {safe_alloc::make_unique<SDLGpu_Texture>(size, linear_filtered, with_depth, _ctx)};

    SDL_GPUTextureCreateInfo tex_info {};
    tex_info.type = SDL_GPU_TEXTURETYPE_2D;
    tex_info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    tex_info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    tex_info.width = numeric_cast<uint32_t>(size.width);
    tex_info.height = numeric_cast<uint32_t>(size.height);
    tex_info.layer_count_or_depth = 1;
    tex_info.num_levels = 1;
    tex_info.sample_count = SDL_GPU_SAMPLECOUNT_1;

    sdl_tex->TexHandle = SDL_CreateGPUTexture(_ctx->Device.get(), &tex_info);
    FO_VERIFY_AND_THROW(sdl_tex->TexHandle, "SDL_CreateGPUTexture failed for a render texture", SDL_GetError(), size, linear_filtered, with_depth);

    if (with_depth) {
        SDL_GPUTextureCreateInfo depth_tex_info {};
        depth_tex_info.type = SDL_GPU_TEXTURETYPE_2D;
        depth_tex_info.format = _ctx->DepthFormat;
        depth_tex_info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
        depth_tex_info.width = numeric_cast<uint32_t>(size.width);
        depth_tex_info.height = numeric_cast<uint32_t>(size.height);
        depth_tex_info.layer_count_or_depth = 1;
        depth_tex_info.num_levels = 1;
        depth_tex_info.sample_count = SDL_GPU_SAMPLECOUNT_1;

        sdl_tex->DepthTexHandle = SDL_CreateGPUTexture(_ctx->Device.get(), &depth_tex_info);
        FO_VERIFY_AND_THROW(sdl_tex->DepthTexHandle, "SDL_CreateGPUTexture failed for a depth texture", SDL_GetError(), size);
    }

    return sdl_tex;
}

auto SDLGpu_Renderer::CreateDrawBuffer(bool is_static) -> unique_ptr<RenderDrawBuffer>
{
    FO_TRACE_ZONE(Render);

    FO_VERIFY_AND_THROW(_ctx, "Context is null");
    auto sdl_dbuf {safe_alloc::make_unique<SDLGpu_DrawBuffer>(is_static, _ctx)};

    return sdl_dbuf;
}

auto SDLGpu_Renderer::CreateEffect(EffectUsage usage, string_view name, const RenderEffectLoader& loader) -> unique_ptr<RenderEffect>
{
    FO_TRACE_ZONE(Render);

    FO_VERIFY_AND_THROW(_ctx, "Context is null");
    auto sdl_effect {safe_alloc::make_unique<SDLGpu_Effect>(usage, name, loader, _ctx)};

    // The SDL_GPU backend consumes the SDL-convention baked flavors (per-stage descriptor sets), not the native
    // `-spv` that Rendering-Vulkan uses: `-spv_sdl` for the Vulkan driver, SDL-remapped `-msl_*` for the Metal driver
    bool spirv {_ctx->ShaderFormat == SDL_GPU_SHADERFORMAT_SPIRV};
#if FO_IOS
    string_view shader_flavor {spirv ? "spv_sdl" : "msl_ios"};
#else
    string_view shader_flavor {spirv ? "spv_sdl" : "msl_mac"};
#endif
    // SPIR-V keeps the default entry point, SPIRV-Cross renames it for MSL (matches the SDL Metal driver default)
    string_view entry_point {spirv ? "main" : "main0"};

    for (size_t pass {0}; pass < sdl_effect->_passCount; pass++) {
        // Per-stage SDL binding slots and resource counts from the baked [EffectInfoSdl] section
        string pass_info_fname {static_cast<string&&>(strex("{}.fofx-{}-info", strex(name).erase_file_extension(), pass + 1))};
        string pass_info_content {loader(pass_info_fname)};
        auto pass_info {ConfigFile(pass_info_content)};

        if (!pass_info.HasSection("EffectInfoSdl")) {
            throw EffectLoadException("Effect info has no EffectInfoSdl section, rebake resources", name, pass_info_fname);
        }

        auto& slots {sdl_effect->PassSlots[pass]};
        slots.VertSamplers = numeric_cast<uint32_t>(pass_info.GetAsInt("EffectInfoSdl", "VertexSamplers", 0));
        slots.VertUniformBufs = numeric_cast<uint32_t>(pass_info.GetAsInt("EffectInfoSdl", "VertexUniformBuffers", 0));
        slots.FragSamplers = numeric_cast<uint32_t>(pass_info.GetAsInt("EffectInfoSdl", "FragmentSamplers", 0));
        slots.FragUniformBufs = numeric_cast<uint32_t>(pass_info.GetAsInt("EffectInfoSdl", "FragmentUniformBuffers", 0));

        auto read_slot_pair {[&pass_info](string_view res_name, int32_t& vert_slot, int32_t& frag_slot) {
            vert_slot = pass_info.GetAsInt("EffectInfoSdl", strex("Vert{}", res_name), -1);
            frag_slot = pass_info.GetAsInt("EffectInfoSdl", strex("Frag{}", res_name), -1);
        }};

        read_slot_pair("MainTex", slots.VertMainTex, slots.FragMainTex);
        read_slot_pair("IndoorMaskTex", slots.VertIndoorMaskTex, slots.FragIndoorMaskTex);
        read_slot_pair("BackgroundTex", slots.VertBackgroundTex, slots.FragBackgroundTex);
        read_slot_pair("ProjBuf", slots.VertProjBuf, slots.FragProjBuf);
        read_slot_pair("MainTexBuf", slots.VertMainTexBuf, slots.FragMainTexBuf);
        read_slot_pair("EggBuf", slots.VertEggBuf, slots.FragEggBuf);
        read_slot_pair("SpriteBorderBuf", slots.VertSpriteBorderBuf, slots.FragSpriteBorderBuf);
        read_slot_pair("ParticleSamplingBuf", slots.VertParticleSamplingBuf, slots.FragParticleSamplingBuf);
        read_slot_pair("TimeBuf", slots.VertTimeBuf, slots.FragTimeBuf);
        read_slot_pair("RandomValueBuf", slots.VertRandomValueBuf, slots.FragRandomValueBuf);
        read_slot_pair("ScriptValueBuf", slots.VertScriptValueBuf, slots.FragScriptValueBuf);
        read_slot_pair("CameraBuf", slots.VertCameraBuf, slots.FragCameraBuf);
#if FO_ENABLE_3D
        read_slot_pair("ModelBuf", slots.VertModelBuf, slots.FragModelBuf);
        read_slot_pair("ModelTexBuf", slots.VertModelTexBuf, slots.FragModelTexBuf);
        read_slot_pair("ModelAnimBuf", slots.VertModelAnimBuf, slots.FragModelAnimBuf);

        for (size_t i {0}; i < MODEL_MAX_TEXTURES; i++) {
            read_slot_pair(strex("ModelTex{}", i), slots.VertModelTex[i], slots.FragModelTex[i]);
        }
#endif

        // Shaders
        auto create_shader {[&](bool is_vertex) {
            string shader_fname {static_cast<string&&>(strex("{}.fofx-{}-{}-{}", strex(name).erase_file_extension(), pass + 1, is_vertex ? "vert" : "frag", shader_flavor))};
            string shader_content {loader(shader_fname)};
            FO_VERIFY_AND_THROW(!shader_content.empty(), "SDL_GPU effect shader content is empty after loading", name, pass + 1, shader_fname);

            SDL_GPUShaderCreateInfo shader_info {};
            shader_info.code_size = shader_content.size();
            auto shader_content_data {make_ptr(shader_content.data())};
            shader_info.code = shader_content_data.reinterpret_as<uint8_t>().get();
            shader_info.entrypoint = entry_point.data();
            shader_info.format = _ctx->ShaderFormat;
            shader_info.stage = is_vertex ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT;
            shader_info.num_samplers = is_vertex ? slots.VertSamplers : slots.FragSamplers;
            shader_info.num_storage_textures = 0;
            shader_info.num_storage_buffers = 0;
            shader_info.num_uniform_buffers = is_vertex ? slots.VertUniformBufs : slots.FragUniformBufs;

            auto shader {make_nptr(SDL_CreateGPUShader(_ctx->Device.get(), &shader_info))};

            if (!shader) {
                throw EffectLoadException("SDL_CreateGPUShader failed", SDL_GetError(), shader_fname);
            }

            return shader;
        }};

        sdl_effect->VertShader[pass] = create_shader(true);
        sdl_effect->FragShader[pass] = create_shader(false);
    }

    return sdl_effect;
}

auto SDLGpu_Renderer::CreateOrthoMatrix(float32_t left, float32_t right, float32_t bottom, float32_t top, float32_t nearp, float32_t farp) const -> mat44
{
    // SDL_GPU normalizes clip-space depth to [0,1] across all drivers, same as Direct3D
    const float32_t& l {left};
    const float32_t& t {top};
    const float32_t& r {right};
    const float32_t& b {bottom};
    const float32_t& zn {nearp};
    const float32_t& zf {farp};

    mat44 result {1.0f};

    result[0][0] = 2.0f / (r - l);
    result[1][0] = 0.0f;
    result[2][0] = 0.0f;
    result[3][0] = (l + r) / (l - r);

    result[0][1] = 0.0f;
    result[1][1] = 2.0f / (t - b);
    result[2][1] = 0.0f;
    result[3][1] = (t + b) / (b - t);

    result[0][2] = 0.0f;
    result[1][2] = 0.0f;
    result[2][2] = 1.0f / (zn - zf);
    result[3][2] = zn / (zn - zf);

    result[0][3] = 0.0f;
    result[1][3] = 0.0f;
    result[2][3] = 0.0f;
    result[3][3] = 1.0f;

    return result;
}

auto SDLGpu_Renderer::GetViewPort() const -> irect32
{
    FO_VERIFY_AND_THROW(_ctx, "Context is null");
    return _ctx->ViewPortRect;
}

void SDLGpu_Renderer::SetRenderTarget(nptr<RenderTexture> tex)
{
    FO_TRACE_ZONE(Render);

    FO_VERIFY_AND_THROW(_ctx, "Context is null");

    // Deferred clears belong to the target being left, so materialize them before switching
    FlushPendingClears(_ctx);

    int32_t vp_ox {};
    int32_t vp_oy {};
    int32_t vp_width {};
    int32_t vp_height {};
    int32_t screen_width {};
    int32_t screen_height {};

    nptr<SDLGpu_Texture> new_render_target {};

    if (tex) {
        auto sdl_tex {tex.dyn_cast<SDLGpu_Texture>()};
        FO_VERIFY_AND_THROW(sdl_tex, "SDL_GPU render target texture is not of the expected backend type");
        new_render_target = sdl_tex;

        vp_ox = 0;
        vp_oy = 0;
        vp_width = sdl_tex->Size.width;
        vp_height = sdl_tex->Size.height;
        screen_width = sdl_tex->GetProjectedSize().width;
        screen_height = sdl_tex->GetProjectedSize().height;
    }
    else {
        float32_t back_buf_aspect {checked_div(numeric_cast<float32_t>(_ctx->BackBufSize.width), numeric_cast<float32_t>(_ctx->BackBufSize.height))};
        float32_t screen_aspect {checked_div(numeric_cast<float32_t>(_ctx->Screen->Size.width), numeric_cast<float32_t>(_ctx->Screen->Size.height))};
        int32_t fit_width {iround<int32_t>(screen_aspect <= back_buf_aspect ? numeric_cast<float32_t>(_ctx->BackBufSize.height) * screen_aspect : numeric_cast<float32_t>(_ctx->BackBufSize.height) * back_buf_aspect)};
        int32_t fit_height {iround<int32_t>(screen_aspect <= back_buf_aspect ? numeric_cast<float32_t>(_ctx->BackBufSize.width) / back_buf_aspect : numeric_cast<float32_t>(_ctx->BackBufSize.width) / screen_aspect)};

        vp_ox = (_ctx->BackBufSize.width - fit_width) / 2;
        vp_oy = (_ctx->BackBufSize.height - fit_height) / 2;
        vp_width = fit_width;
        vp_height = fit_height;
        screen_width = _ctx->Screen->Size.width;
        screen_height = _ctx->Screen->Size.height;
    }

    _ctx->CurRenderTarget = new_render_target;

    _ctx->ViewPortRect = irect32 {vp_ox, vp_oy, vp_width, vp_height};

    _ctx->ViewPort.x = numeric_cast<float32_t>(vp_ox);
    _ctx->ViewPort.y = numeric_cast<float32_t>(vp_oy);
    _ctx->ViewPort.w = numeric_cast<float32_t>(vp_width);
    _ctx->ViewPort.h = numeric_cast<float32_t>(vp_height);
    _ctx->ViewPort.min_depth = 0.0f;
    _ctx->ViewPort.max_depth = 1.0f;

    _ctx->ProjMatrix = CreateOrthoMatrix(0.0f, numeric_cast<float32_t>(screen_width), numeric_cast<float32_t>(screen_height), 0.0f, _ctx->OrthoNear, _ctx->OrthoFar);

    _ctx->DisabledScissorRect.x = vp_ox;
    _ctx->DisabledScissorRect.y = vp_oy;
    _ctx->DisabledScissorRect.w = vp_width;
    _ctx->DisabledScissorRect.h = vp_height;

    _ctx->TargetSize = {screen_width, screen_height};
}

void SDLGpu_Renderer::SetOrthoDepthRange(float32_t nearp, float32_t farp) noexcept
{
    _ctx->OrthoNear = nearp;
    _ctx->OrthoFar = farp;
    _ctx->ProjMatrix = CreateOrthoMatrix(0.0f, numeric_cast<float32_t>(_ctx->TargetSize.width), numeric_cast<float32_t>(_ctx->TargetSize.height), 0.0f, nearp, farp);
}

auto SDLGpu_Renderer::GetProjMatrix() const -> mat44
{
    FO_VERIFY_AND_THROW(_ctx, "Context is null");
    return _ctx->ProjMatrix;
}

void SDLGpu_Renderer::ClearRenderTarget(optional<ucolor> color, bool depth, bool stencil)
{
    ignore_unused(stencil); // Depth textures are created without a stencil aspect and the engine never clears stencil

    FO_VERIFY_AND_THROW(_ctx, "Context is null");

    // Defer the clear into the load-op of the next render pass on the current target
    EndAnyPass(_ctx);

    if (color.has_value()) {
        _ctx->PendingClearColor = color;
    }
    if (depth && IsTargetWithDepth(_ctx)) {
        _ctx->PendingClearDepth = true;
    }
}

void SDLGpu_Renderer::EnableScissor(irect32 rect)
{
    FO_VERIFY_AND_THROW(_ctx, "Context is null");

    int32_t left {};
    int32_t top {};
    int32_t right {};
    int32_t bottom {};

    if (_ctx->ViewPortRect.width != _ctx->TargetSize.width || _ctx->ViewPortRect.height != _ctx->TargetSize.height) {
        float32_t x_ratio {numeric_cast<float32_t>(_ctx->ViewPortRect.width) / numeric_cast<float32_t>(_ctx->TargetSize.width)};
        float32_t y_ratio {numeric_cast<float32_t>(_ctx->ViewPortRect.height) / numeric_cast<float32_t>(_ctx->TargetSize.height)};

        left = _ctx->ViewPortRect.x + iround<int32_t>(numeric_cast<float32_t>(rect.x) * x_ratio);
        top = _ctx->ViewPortRect.y + iround<int32_t>(numeric_cast<float32_t>(rect.y) * y_ratio);
        right = _ctx->ViewPortRect.x + iround<int32_t>(numeric_cast<float32_t>(rect.x + rect.width) * x_ratio);
        bottom = _ctx->ViewPortRect.y + iround<int32_t>(numeric_cast<float32_t>(rect.y + rect.height) * y_ratio);
    }
    else {
        left = _ctx->ViewPortRect.x + rect.x;
        top = _ctx->ViewPortRect.y + rect.y;
        right = _ctx->ViewPortRect.x + rect.x + rect.width;
        bottom = _ctx->ViewPortRect.y + rect.y + rect.height;
    }

    _ctx->ScissorRect.x = left;
    _ctx->ScissorRect.y = top;
    _ctx->ScissorRect.w = right - left;
    _ctx->ScissorRect.h = bottom - top;

    _ctx->ScissorEnabled = true;

    // Scissor is render-pass state, so apply it right away when a pass is already open
    if (_ctx->RenderPass) {
        SDL_SetGPUScissor(_ctx->RenderPass.get(), &_ctx->ScissorRect);
    }
}

void SDLGpu_Renderer::DisableScissor()
{
    FO_VERIFY_AND_THROW(_ctx, "Context is null");
    _ctx->ScissorEnabled = false;

    if (_ctx->RenderPass) {
        SDL_SetGPUScissor(_ctx->RenderPass.get(), &_ctx->DisabledScissorRect);
    }
}

void SDLGpu_Renderer::OnResizeWindow(isize32 size)
{
    FO_TRACE_ZONE(Render);

    FO_VERIFY_AND_THROW(_ctx, "Context is null");
    bool is_backbuffer_target {!_ctx->CurRenderTarget};

    // The proxy may be referenced by recorded work, so finish everything before recreating it
    SubmitAndWait(_ctx);
    bool wait_idle_ok {SDL_WaitForGPUIdle(_ctx->Device.get())};
    FO_VERIFY_AND_THROW(wait_idle_ok, "SDL_WaitForGPUIdle failed during window resize", SDL_GetError(), size);

    SDL_ReleaseGPUTexture(_ctx->Device.get(), _ctx->BackbufferProxyTex.get());
    _ctx->BackbufferProxyTex = nullptr;

    CreateBackbufferProxy(_ctx, size);

    if (is_backbuffer_target) {
        SetRenderTarget(nullptr);
    }
}

SDLGpu_Texture::~SDLGpu_Texture()
{
    if (TexHandle) {
        SDL_ReleaseGPUTexture(_ctx->Device.get(), TexHandle.get());
        TexHandle = nullptr;
    }
    if (DepthTexHandle) {
        SDL_ReleaseGPUTexture(_ctx->Device.get(), DepthTexHandle.get());
        DepthTexHandle = nullptr;
    }
}

auto SDLGpu_Texture::GetTextureRegion(ipos32 pos, isize32 size) const -> vector<ucolor>
{
    FO_TRACE_ZONE(Render);

    FO_VERIFY_AND_THROW(size.width > 0, "Size width must be positive", size.width);
    FO_VERIFY_AND_THROW(size.height > 0, "Size height must be positive", size.height);
    FO_VERIFY_AND_THROW(pos.x >= 0, "Position x is negative", pos.x);
    FO_VERIFY_AND_THROW(pos.y >= 0, "Position y is negative", pos.y);
    FO_VERIFY_AND_THROW(pos.x + size.width <= Size.width, "Requested texture read rectangle right edge is outside texture bounds", pos.x, size.width, Size.width);
    FO_VERIFY_AND_THROW(pos.y + size.height <= Size.height, "Requested texture read rectangle bottom edge is outside texture bounds", pos.y, size.height, Size.height);

    // Reads must observe everything drawn so far, so flush the recorded work first
    FlushPendingClears(_ctx);

    size_t read_size {numeric_cast<size_t>(size.width) * numeric_cast<size_t>(size.height) * sizeof(ucolor)};
    auto transfer_buf {EnsureTransferBuffer(_ctx, _ctx->DownloadTransferBuf, _ctx->DownloadTransferBufSize, read_size, true)};

    auto copy_pass {EnsureCopyPass(_ctx)};

    SDL_GPUTextureRegion src_region {};
    src_region.texture = TexHandle.get_no_const();
    src_region.x = numeric_cast<uint32_t>(pos.x);
    src_region.y = numeric_cast<uint32_t>(pos.y);
    src_region.w = numeric_cast<uint32_t>(size.width);
    src_region.h = numeric_cast<uint32_t>(size.height);
    src_region.d = 1;

    SDL_GPUTextureTransferInfo transfer_info {};
    transfer_info.transfer_buffer = transfer_buf.get();

    SDL_DownloadFromGPUTexture(copy_pass.get(), &src_region, &transfer_info);

    SubmitAndWait(_ctx);

    vector<ucolor> result {};
    result.resize(numeric_cast<size_t>(size.width) * numeric_cast<size_t>(size.height));

    auto mapped {MapTransferBuffer(_ctx, transfer_buf, false)};
    memory::copy(result.data(), mapped, read_size);
    SDL_UnmapGPUTransferBuffer(_ctx->Device.get(), transfer_buf.get());

    return result;
}

auto SDLGpu_Texture::RequestTextureRegion(ipos32 pos, isize32 size) const -> unique_ptr<RenderTextureReadback>
{
    FO_TRACE_ZONE(Render);

    FO_VERIFY_AND_THROW(size.width > 0, "Size width must be positive", size.width);
    FO_VERIFY_AND_THROW(size.height > 0, "Size height must be positive", size.height);
    FO_VERIFY_AND_THROW(pos.x >= 0, "Position x is negative", pos.x);
    FO_VERIFY_AND_THROW(pos.y >= 0, "Position y is negative", pos.y);
    FO_VERIFY_AND_THROW(pos.x + size.width <= Size.width, "Requested texture read rectangle right edge is outside texture bounds", pos.x, size.width, Size.width);
    FO_VERIFY_AND_THROW(pos.y + size.height <= Size.height, "Requested texture read rectangle bottom edge is outside texture bounds", pos.y, size.height, Size.height);
    FO_VERIFY_AND_THROW(TexHandle, "SDL_GPU texture handle is null");

    // The copy must observe a clear still pending on this texture, as the blocking read does
    FlushPendingClears(_ctx);

    SDL_GPUTransferBufferCreateInfo transfer_buf_info {};
    transfer_buf_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    transfer_buf_info.size = numeric_cast<uint32_t>(size.square<size_t>() * sizeof(ucolor));

    auto transfer_buf {make_nptr(SDL_CreateGPUTransferBuffer(_ctx->Device.get(), &transfer_buf_info))};
    FO_VERIFY_AND_THROW(transfer_buf, "SDL_CreateGPUTransferBuffer failed for a texture readback", SDL_GetError(), size);

    if (!_ctx->CmdBufFence) {
        _ctx->CmdBufFence = safe_alloc::make_shared<SDLGpu_SubmitFence>(_ctx->Device);
    }

    auto readback {safe_alloc::make_unique<SDLGpu_TextureReadback>(_ctx, transfer_buf, _ctx->CmdBufFence, size)};

    SDL_GPUTextureRegion src_region {};
    src_region.texture = TexHandle.get_no_const();
    src_region.x = numeric_cast<uint32_t>(pos.x);
    src_region.y = numeric_cast<uint32_t>(pos.y);
    src_region.w = numeric_cast<uint32_t>(size.width);
    src_region.h = numeric_cast<uint32_t>(size.height);
    src_region.d = 1;

    SDL_GPUTextureTransferInfo transfer_info {};
    transfer_info.transfer_buffer = transfer_buf.get();

    auto copy_pass {EnsureCopyPass(_ctx)};
    SDL_DownloadFromGPUTexture(copy_pass.get(), &src_region, &transfer_info);

    return readback;
}

SDLGpu_SubmitFence::SDLGpu_SubmitFence(ptr<SDL_GPUDevice> device) :
    _device {device}
{
}

SDLGpu_SubmitFence::~SDLGpu_SubmitFence()
{
    SetFinished();
}

auto SDLGpu_SubmitFence::IsSignaled() -> bool
{
    FO_VERIFY_AND_THROW(!_failed, "SDL_GPU texture readback command buffer failed");

    if (_finished) {
        return true;
    }
    if (!_fence) {
        return false;
    }

    if (SDL_QueryGPUFence(_device.get(), _fence.get())) {
        SetFinished();
        return true;
    }

    return false;
}

void SDLGpu_SubmitFence::SetSubmitted(ptr<SDL_GPUFence> fence)
{
    FO_VERIFY_AND_THROW(!_fence && !_finished && !_failed, "SDL_GPU readback fence is already submitted");

    _fence = fence;
}

void SDLGpu_SubmitFence::SetFinished() noexcept
{
    if (_fence) {
        SDL_ReleaseGPUFence(_device.get(), _fence.get());
        _fence = nullptr;
    }

    _finished = true;
}

void SDLGpu_SubmitFence::SetFailed() noexcept
{
    _failed = true;
}

SDLGpu_TextureReadback::SDLGpu_TextureReadback(ptr<SDLGpu_Renderer::Context> ctx, ptr<SDL_GPUTransferBuffer> transfer_buf, shared_ptr<SDLGpu_SubmitFence> fence, isize32 size) :
    _ctx {ctx},
    _transferBuf {transfer_buf},
    _fence {std::move(fence)},
    _size {size}
{
}

SDLGpu_TextureReadback::~SDLGpu_TextureReadback()
{
    // The GPU releases a transfer buffer only after the work using it, so dropping one in flight is safe
    if (_transferBuf) {
        SDL_ReleaseGPUTransferBuffer(_ctx->Device.get(), _transferBuf.get());
    }
}

auto SDLGpu_TextureReadback::TakePixels() -> optional<vector<ucolor>>
{
    FO_VERIFY_AND_THROW(_transferBuf, "SDL_GPU texture readback pixels were already taken");

    if (!_fence->IsSignaled()) {
        return std::nullopt;
    }

    size_t data_size {_size.square<size_t>() * sizeof(ucolor)};
    vector<ucolor> pixels {};
    pixels.resize(_size.square<size_t>());

    auto mapped {MapTransferBuffer(_ctx, _transferBuf, false)};
    memory::copy(pixels.data(), mapped, data_size);
    SDL_UnmapGPUTransferBuffer(_ctx->Device.get(), _transferBuf.get());

    SDL_ReleaseGPUTransferBuffer(_ctx->Device.get(), _transferBuf.get());
    _transferBuf = nullptr;

    return pixels;
}

void SDLGpu_Texture::UpdateTextureRegion(ipos32 pos, isize32 size, const_span<ucolor> data, bool use_dest_pitch)
{
    FO_TRACE_ZONE(Render);

    FO_VERIFY_AND_THROW(pos.x >= 0, "Position x is negative", pos.x);
    FO_VERIFY_AND_THROW(pos.y >= 0, "Position y is negative", pos.y);
    FO_VERIFY_AND_THROW(pos.x + size.width <= Size.width, "Texture update rectangle right edge is outside texture bounds", pos.x, size.width, Size.width);
    FO_VERIFY_AND_THROW(pos.y + size.height <= Size.height, "Texture update rectangle bottom edge is outside texture bounds", pos.y, size.height, Size.height);
    size_t src_pitch_size {numeric_cast<size_t>(use_dest_pitch ? Size.width : size.width)};
    size_t required_size {size.height != 0 ? (numeric_cast<size_t>(size.height - 1) * src_pitch_size + numeric_cast<size_t>(size.width)) : 0};
    FO_VERIFY_AND_THROW(data.size() >= required_size, "Texture update source data is smaller than the required region size", data.size(), required_size, size, use_dest_pitch);

    if (required_size == 0) {
        return;
    }

    size_t upload_size {required_size * sizeof(ucolor)};

    nptr<SDL_GPUTransferBuffer> dedicated_buf {};
    ptr<SDL_GPUTransferBuffer> transfer_buf {[&]() -> ptr<SDL_GPUTransferBuffer> {
        if (upload_size > UPLOAD_RING_SIZE / 2) {
            SDL_GPUTransferBufferCreateInfo info {};
            info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
            info.size = numeric_cast<uint32_t>(upload_size);
            dedicated_buf = SDL_CreateGPUTransferBuffer(_ctx->Device.get(), &info);
            FO_VERIFY_AND_THROW(dedicated_buf, "SDL_CreateGPUTransferBuffer failed for a large texture upload", SDL_GetError(), upload_size);
            return dedicated_buf;
        }

        if (!_ctx->UploadRing) {
            SDL_GPUTransferBufferCreateInfo info {};
            info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
            info.size = numeric_cast<uint32_t>(UPLOAD_RING_SIZE);
            _ctx->UploadRing = SDL_CreateGPUTransferBuffer(_ctx->Device.get(), &info);
            FO_VERIFY_AND_THROW(_ctx->UploadRing, "SDL_CreateGPUTransferBuffer failed for the upload ring", SDL_GetError());
            _ctx->UploadRingOffset = 0;
        }

        if (_ctx->UploadRingOffset != 0 && _ctx->UploadRingOffset + upload_size > UPLOAD_RING_SIZE) {
            SubmitPending(_ctx);

            if (++_ctx->UploadRingsInFlight >= MAX_UPLOAD_RINGS_IN_FLIGHT) {
                bool wait_idle_ok {SDL_WaitForGPUIdle(_ctx->Device.get())};
                FO_VERIFY_AND_THROW(wait_idle_ok, "SDL_WaitForGPUIdle failed while recycling texture upload rings", SDL_GetError());
                _ctx->UploadRingsInFlight = 0;
            }

            _ctx->UploadRingOffset = 0;
        }

        return _ctx->UploadRing;
    }()};

    // SDL defers the release until recorded copies complete, so the guard also serves the normal path
    auto release_dedicated_buf {scope_exit([this, &dedicated_buf]() noexcept {
        if (dedicated_buf) {
            SDL_ReleaseGPUTransferBuffer(_ctx->Device.get(), dedicated_buf.get());
        }
    })};

    size_t upload_offset {dedicated_buf ? 0 : _ctx->UploadRingOffset};
    bool cycle_ring {!dedicated_buf && upload_offset == 0};

    auto mapped {MapTransferBuffer(_ctx, transfer_buf, cycle_ring)};
    memory::copy(mapped.reinterpret_as<uint8_t>().get() + upload_offset, data.data(), upload_size);
    SDL_UnmapGPUTransferBuffer(_ctx->Device.get(), transfer_buf.get());

    if (!dedicated_buf) {
        _ctx->UploadRingOffset = (upload_offset + upload_size + UPLOAD_RING_ALIGN - 1) / UPLOAD_RING_ALIGN * UPLOAD_RING_ALIGN;
    }

    auto copy_pass {EnsureCopyPass(_ctx)};

    SDL_GPUTextureTransferInfo transfer_info {};
    transfer_info.transfer_buffer = transfer_buf.get();
    transfer_info.offset = numeric_cast<uint32_t>(upload_offset);
    transfer_info.pixels_per_row = use_dest_pitch ? numeric_cast<uint32_t>(Size.width) : 0;

    SDL_GPUTextureRegion dest_region {};
    dest_region.texture = TexHandle.get();
    dest_region.x = numeric_cast<uint32_t>(pos.x);
    dest_region.y = numeric_cast<uint32_t>(pos.y);
    dest_region.w = numeric_cast<uint32_t>(size.width);
    dest_region.h = numeric_cast<uint32_t>(size.height);
    dest_region.d = 1;

    // No cycle: partial updates must preserve the rest of the texture (the transfer-buffer cycle above covers the CPU hazard)
    SDL_UploadToGPUTexture(copy_pass.get(), &transfer_info, &dest_region, false);

    if (++_ctx->PendingUploads >= MAX_UPLOADS_PER_SUBMIT) {
        SubmitPending(_ctx);
    }
}

SDLGpu_DrawBuffer::~SDLGpu_DrawBuffer()
{
    if (VertexBuf) {
        SDL_ReleaseGPUBuffer(_ctx->Device.get(), VertexBuf.get());
        VertexBuf = nullptr;
    }
    if (IndexBuf) {
        SDL_ReleaseGPUBuffer(_ctx->Device.get(), IndexBuf.get());
        IndexBuf = nullptr;
    }
    if (TransferBuf) {
        SDL_ReleaseGPUTransferBuffer(_ctx->Device.get(), TransferBuf.get());
        TransferBuf = nullptr;
    }
}

void SDLGpu_DrawBuffer::Upload(EffectUsage usage, optional<size_t> custom_vertices_size, optional<size_t> custom_indices_size)
{
    FO_TRACE_ZONE(Render);

    if (IsStatic && !StaticDataChanged) {
        return;
    }

    size_t upload_vertices {};
    size_t vert_size {};

#if FO_ENABLE_3D
    if (usage == EffectUsage::Model) {
        FO_VERIFY_AND_THROW(Vertices.empty(), "SDL_GPU model draw buffer upload received 2D vertices alongside 3D vertices", Vertices.size(), Vertices3D.size(), VertCount);
        upload_vertices = custom_vertices_size.value_or(VertCount);
        vert_size = sizeof(Vertex3D);
    }
    else {
        FO_VERIFY_AND_THROW(Vertices3D.empty(), "SDL_GPU 2D draw buffer upload received 3D vertices alongside 2D vertices", Vertices3D.size(), Vertices.size(), VertCount);
        upload_vertices = custom_vertices_size.value_or(VertCount);
        vert_size = sizeof(Vertex2D);
    }
#else
    ignore_unused(usage);
    upload_vertices = custom_vertices_size.value_or(VertCount);
    vert_size = sizeof(Vertex2D);
#endif

    size_t upload_indices {custom_indices_size.value_or(IndCount)};
    size_t vertices_data_size {upload_vertices * vert_size};
    size_t indices_data_size {upload_indices * sizeof(vindex_t)};

    if (vertices_data_size == 0 && indices_data_size == 0) {
        StaticDataChanged = false;
        return;
    }

    // (Re)create GPU buffers with some slack
    if (!VertexBuf || upload_vertices > VertexBufSize) {
        if (VertexBuf) {
            SDL_ReleaseGPUBuffer(_ctx->Device.get(), VertexBuf.get());
            VertexBuf = nullptr;
        }

        VertexBufSize = upload_vertices + 1024;

        SDL_GPUBufferCreateInfo vbuf_info {};
        vbuf_info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        vbuf_info.size = numeric_cast<uint32_t>(VertexBufSize * vert_size);

        VertexBuf = SDL_CreateGPUBuffer(_ctx->Device.get(), &vbuf_info);
        FO_VERIFY_AND_THROW(VertexBuf, "SDL_CreateGPUBuffer failed for a vertex buffer", SDL_GetError(), upload_vertices, vert_size, VertexBufSize, usage);
    }

    if (!IndexBuf || upload_indices > IndexBufSize) {
        if (IndexBuf) {
            SDL_ReleaseGPUBuffer(_ctx->Device.get(), IndexBuf.get());
            IndexBuf = nullptr;
        }

        IndexBufSize = upload_indices + 1024;

        SDL_GPUBufferCreateInfo ibuf_info {};
        ibuf_info.usage = SDL_GPU_BUFFERUSAGE_INDEX;
        ibuf_info.size = numeric_cast<uint32_t>(IndexBufSize * sizeof(vindex_t));

        IndexBuf = SDL_CreateGPUBuffer(_ctx->Device.get(), &ibuf_info);
        FO_VERIFY_AND_THROW(IndexBuf, "SDL_CreateGPUBuffer failed for an index buffer", SDL_GetError(), upload_indices, sizeof(vindex_t), IndexBufSize);
    }

    // Stage vertices and indices through the per-buffer transfer buffer
    size_t total_data_size {vertices_data_size + indices_data_size};
    auto transfer_buf {EnsureTransferBuffer(_ctx, TransferBuf, TransferBufSize, total_data_size, false)};

    auto mapped {MapTransferBuffer(_ctx, transfer_buf, true)};
    auto mapped_bytes {mapped.reinterpret_as<uint8_t>()};

    if (vertices_data_size != 0) {
#if FO_ENABLE_3D
        if (usage == EffectUsage::Model) {
            memory::copy(mapped_bytes, Vertices3D.data(), vertices_data_size);
        }
        else {
            memory::copy(mapped_bytes, Vertices.data(), vertices_data_size);
        }
#else
        memory::copy(mapped_bytes, Vertices.data(), vertices_data_size);
#endif
    }
    if (indices_data_size != 0) {
        memory::copy(mapped_bytes.get() + vertices_data_size, Indices.data(), indices_data_size);
    }

    SDL_UnmapGPUTransferBuffer(_ctx->Device.get(), transfer_buf.get());

    auto copy_pass {EnsureCopyPass(_ctx)};

    // Cycle the GPU buffers: draws already recorded in this command buffer keep the pre-cycle contents
    if (vertices_data_size != 0) {
        SDL_GPUTransferBufferLocation vert_src {};
        vert_src.transfer_buffer = transfer_buf.get();
        vert_src.offset = 0;

        SDL_GPUBufferRegion vert_dest {};
        vert_dest.buffer = VertexBuf.get();
        vert_dest.offset = 0;
        vert_dest.size = numeric_cast<uint32_t>(vertices_data_size);

        SDL_UploadToGPUBuffer(copy_pass.get(), &vert_src, &vert_dest, true);
    }

    if (indices_data_size != 0) {
        SDL_GPUTransferBufferLocation ind_src {};
        ind_src.transfer_buffer = transfer_buf.get();
        ind_src.offset = numeric_cast<uint32_t>(vertices_data_size);

        SDL_GPUBufferRegion ind_dest {};
        ind_dest.buffer = IndexBuf.get();
        ind_dest.offset = 0;
        ind_dest.size = numeric_cast<uint32_t>(indices_data_size);

        SDL_UploadToGPUBuffer(copy_pass.get(), &ind_src, &ind_dest, true);
    }

    StaticDataChanged = false;
}

SDLGpu_Effect::~SDLGpu_Effect()
{
    for (auto& [key, pipeline] : _pipelines) {
        ignore_unused(key);

        if (pipeline) {
            SDL_ReleaseGPUGraphicsPipeline(_ctx->Device.get(), pipeline.get());
        }
    }

    _pipelines.clear();

    for (size_t i {0}; i < EFFECT_MAX_PASSES; i++) {
        if (VertShader[i]) {
            SDL_ReleaseGPUShader(_ctx->Device.get(), VertShader[i].get());
            VertShader[i] = nullptr;
        }
        if (FragShader[i]) {
            SDL_ReleaseGPUShader(_ctx->Device.get(), FragShader[i].get());
            FragShader[i] = nullptr;
        }
    }
}

auto SDLGpu_Effect::GetOrCreatePipeline(size_t pass, SDL_GPUPrimitiveType topology, bool with_depth) -> ptr<SDL_GPUGraphicsPipeline>
{
    FO_TRACE_ZONE(Render);

    size_t depth_slot {ResolveDepthVariantSlot(pass)};
    CullModeType cull_mode {ResolveCullMode()};
    uint32_t key {numeric_cast<uint32_t>(pass) | (static_cast<uint32_t>(topology) << 3) | (with_depth ? 1u << 6 : 0u) | (DisableBlending ? 1u << 7 : 0u) | (static_cast<uint32_t>(cull_mode) << 8) | (numeric_cast<uint32_t>(depth_slot) << 10)};

    auto pipeline_it {_pipelines.find(key)};

    if (pipeline_it != _pipelines.end()) {
        FO_VERIFY_AND_THROW(pipeline_it->second, "SDL_GPU cached pipeline is null");
        auto cached_pipeline {pipeline_it->second};
        FO_VERIFY_AND_THROW(cached_pipeline, "Cached pipeline is null");
        return cached_pipeline;
    }

    SDL_GPUGraphicsPipelineCreateInfo pipeline_info {};
    pipeline_info.vertex_shader = VertShader[pass].get();
    pipeline_info.fragment_shader = FragShader[pass].get();
    pipeline_info.primitive_type = topology;

    // Vertex input layout
    SDL_GPUVertexBufferDescription vertex_buf_desc {};
    vertex_buf_desc.slot = 0;
    vertex_buf_desc.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;

    constexpr size_t max_attributes {9};
    SDL_GPUVertexAttribute vertex_attributes[max_attributes] {};

    auto set_attribute {[&vertex_attributes](uint32_t location, SDL_GPUVertexElementFormat format, size_t offset) {
        vertex_attributes[location].location = location;
        vertex_attributes[location].buffer_slot = 0;
        vertex_attributes[location].format = format;
        vertex_attributes[location].offset = numeric_cast<uint32_t>(offset);
    }};

#if FO_ENABLE_3D
    if (_usage == EffectUsage::Model) {
        static_assert(MODEL_BONES_PER_VERTEX == 4);

        vertex_buf_desc.pitch = sizeof(Vertex3D);
        set_attribute(0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(Vertex3D, Position));
        set_attribute(1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(Vertex3D, Normal));
        set_attribute(2, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(Vertex3D, TexCoord));
        set_attribute(3, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(Vertex3D, TexCoordBase));
        set_attribute(4, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(Vertex3D, Tangent));
        set_attribute(5, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(Vertex3D, Bitangent));
        set_attribute(6, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(Vertex3D, BlendWeights));
        set_attribute(7, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(Vertex3D, BlendIndices));
        set_attribute(8, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, offsetof(Vertex3D, Color));
        pipeline_info.vertex_input_state.num_vertex_attributes = 9;
    }
    else
#endif
    {
        vertex_buf_desc.pitch = sizeof(Vertex2D);
        set_attribute(0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(Vertex2D, PosX));
        set_attribute(1, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, offsetof(Vertex2D, Color));
        set_attribute(2, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(Vertex2D, TexU));
        set_attribute(3, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(Vertex2D, EggFlags));
        pipeline_info.vertex_input_state.num_vertex_attributes = 4;
    }

    pipeline_info.vertex_input_state.vertex_buffer_descriptions = &vertex_buf_desc;
    pipeline_info.vertex_input_state.num_vertex_buffers = 1;
    pipeline_info.vertex_input_state.vertex_attributes = vertex_attributes;

    // Rasterizer
    pipeline_info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pipeline_info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    pipeline_info.rasterizer_state.enable_depth_clip = true;

    pipeline_info.rasterizer_state.cull_mode = ConvertCullModeToSdlGpu(cull_mode);

    pipeline_info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;

    // Depth: only sprite and model usages test depth, and only when the current target carries a depth texture
    bool depth_usage {_usage == EffectUsage::QuadSprite};

#if FO_ENABLE_3D
    depth_usage = depth_usage || _usage == EffectUsage::Model;
#endif

    if (with_depth && depth_usage) {
        pipeline_info.depth_stencil_state.enable_depth_test = true;
        pipeline_info.depth_stencil_state.enable_depth_write = GetDepthVariantWrite(depth_slot);
        pipeline_info.depth_stencil_state.compare_op = ConvertCompareOp(GetDepthVariantFunc(pass, depth_slot));
    }

    // Color target: always RGBA8 (offscreen textures and the backbuffer proxy share the format)
    SDL_GPUColorTargetDescription color_target_desc {};
    color_target_desc.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

    if (!DisableBlending) {
        color_target_desc.blend_state.enable_blend = true;
        color_target_desc.blend_state.src_color_blendfactor = ConvertBlendFactor(_srcBlendFunc[pass], false);
        color_target_desc.blend_state.dst_color_blendfactor = ConvertBlendFactor(_destBlendFunc[pass], false);
        color_target_desc.blend_state.color_blend_op = ConvertBlendOpToSdlGpu(_blendEquation[pass]);
        color_target_desc.blend_state.src_alpha_blendfactor = ConvertBlendFactor(_srcBlendFunc[pass], true);
        color_target_desc.blend_state.dst_alpha_blendfactor = ConvertBlendFactor(_destBlendFunc[pass], true);
        color_target_desc.blend_state.alpha_blend_op = ConvertBlendOpToSdlGpu(_blendEquation[pass]);
    }

    pipeline_info.target_info.color_target_descriptions = &color_target_desc;
    pipeline_info.target_info.num_color_targets = 1;

    if (with_depth) {
        pipeline_info.target_info.depth_stencil_format = _ctx->DepthFormat;
        pipeline_info.target_info.has_depth_stencil_target = true;
    }

    auto pipeline {make_nptr(SDL_CreateGPUGraphicsPipeline(_ctx->Device.get(), &pipeline_info))};

    if (!pipeline) {
        throw EffectLoadException("SDL_CreateGPUGraphicsPipeline failed", SDL_GetError(), _name, pass, with_depth);
    }

    _pipelines.emplace(key, pipeline);

    return pipeline;
}

void SDLGpu_Effect::DrawBuffer(ptr<RenderDrawBuffer> dbuf, size_t start_index, optional<size_t> indices_to_draw, nptr<const RenderTexture> custom_tex)
{
    FO_TRACE_ZONE(Render);

    auto sdl_dbuf {dbuf.dyn_cast<SDLGpu_DrawBuffer>()};
    FO_VERIFY_AND_THROW(sdl_dbuf, "SDL_GPU draw buffer is not of the expected backend type");

#if FO_ENABLE_3D
    if (!custom_tex && ModelTex[0]) {
        custom_tex = ModelTex[0];
    }
#endif
    if (!custom_tex && MainTex) {
        custom_tex = MainTex;
    }

    nptr<const RenderTexture> main_tex_source {custom_tex ? custom_tex : _ctx->DummyTexture};
    FO_VERIFY_AND_THROW(main_tex_source, "SDL_GPU dummy texture is not created");
    auto main_tex {main_tex_source.dyn_cast<const SDLGpu_Texture>()};
    FO_VERIFY_AND_THROW(main_tex, "SDL_GPU main texture is not of the expected backend type");

    auto topology {SDL_GPU_PRIMITIVETYPE_TRIANGLELIST};

    if (_usage == EffectUsage::Primitive) {
        topology = ConvertPrimitiveType(sdl_dbuf->PrimType);
    }

    auto draw_count {numeric_cast<uint32_t>(indices_to_draw.value_or(sdl_dbuf->IndCount))};

    if (draw_count == 0) {
        return;
    }

    // Derived only when the caller supplied nothing: a 3D draw sets ProjBuf to its own model projection,
    // and overwriting it with the renderer's 2D ortho would push the skinned mesh off-screen
    if (_needProjBuf && !ProjBuf.has_value()) {
        auto& proj_buf {ProjBuf = ProjBuffer()};
        float32_t* projection_matrix {proj_buf->ProjMatrix};
        auto projection_matrix_values {make_ptr(glm::value_ptr(_ctx->ProjMatrix))};
        memory::copy(projection_matrix, projection_matrix_values, 16 * sizeof(float32_t));
    }

    if (_needMainTexBuf && !MainTexBuf.has_value()) {
        auto& main_tex_buf {MainTexBuf = MainTexBuffer()};
        float32_t* main_texture_size {main_tex_buf->MainTexSize};
        const float32_t* main_texture_size_data {main_tex->SizeData};
        memory::copy(main_texture_size, main_texture_size_data, 4 * sizeof(float32_t));
    }

    // Derived buffers are per-draw: if the draw throws before the end-of-function reset, clear them here so
    // a caught exception does not leave a stale projection / main-texture-size uniform for the next draw
    auto reset_derived_on_fail {scope_fail([this]() noexcept {
        ProjBuf.reset();
        MainTexBuf.reset();
    })};

    bool with_depth {IsTargetWithDepth(_ctx)};

    auto render_pass {EnsureRenderPass(_ctx)};
    auto cmd_buf {_ctx->CmdBuf};
    FO_VERIFY_AND_THROW(cmd_buf, "Command buffer is null");

    for (size_t pass {0}; pass < _passCount; pass++) {
        if (!IsPassDrawn(pass)) {
            continue;
        }

        const auto& slots {PassSlots[pass]};

        auto pipeline {GetOrCreatePipeline(pass, topology, with_depth)};
        SDL_BindGPUGraphicsPipeline(render_pass.get(), pipeline.get());

        // Vertex and index buffers
        SDL_GPUBufferBinding vertex_binding {};
        vertex_binding.buffer = sdl_dbuf->VertexBuf.get();
        SDL_BindGPUVertexBuffers(render_pass.get(), 0, &vertex_binding, 1);

        SDL_GPUBufferBinding index_binding {};
        index_binding.buffer = sdl_dbuf->IndexBuf.get();

        if constexpr (sizeof(vindex_t) == 2) {
            SDL_BindGPUIndexBuffer(render_pass.get(), &index_binding, SDL_GPU_INDEXELEMENTSIZE_16BIT);
        }
        else {
            SDL_BindGPUIndexBuffer(render_pass.get(), &index_binding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
        }

        // Samplers
        auto bind_sampler {[&](int32_t vert_slot, int32_t frag_slot, ptr<const SDLGpu_Texture> tex) {
            SDL_GPUTextureSamplerBinding sampler_binding {};
            sampler_binding.texture = tex->TexHandle.get_no_const();
            sampler_binding.sampler = tex->LinearFiltered ? _ctx->LinearSampler.get() : _ctx->PointSampler.get();

            if (vert_slot != -1) {
                SDL_BindGPUVertexSamplers(render_pass.get(), numeric_cast<uint32_t>(vert_slot), &sampler_binding, 1);
            }
            if (frag_slot != -1) {
                SDL_BindGPUFragmentSamplers(render_pass.get(), numeric_cast<uint32_t>(frag_slot), &sampler_binding, 1);
            }
        }};

        if (slots.VertMainTex != -1 || slots.FragMainTex != -1) {
            bind_sampler(slots.VertMainTex, slots.FragMainTex, main_tex);
        }

        if (slots.VertIndoorMaskTex != -1 || slots.FragIndoorMaskTex != -1) {
            nptr<const RenderTexture> indoor_tex_source {IndoorMaskTex ? IndoorMaskTex : _ctx->DummyTexture};
            FO_VERIFY_AND_THROW(indoor_tex_source, "SDL_GPU dummy texture is not created");
            auto indoor_tex {indoor_tex_source.dyn_cast<const SDLGpu_Texture>()};
            FO_VERIFY_AND_THROW(indoor_tex, "SDL_GPU indoor mask texture is not of the expected backend type");
            bind_sampler(slots.VertIndoorMaskTex, slots.FragIndoorMaskTex, indoor_tex);
        }

        if (slots.VertBackgroundTex != -1 || slots.FragBackgroundTex != -1) {
            nptr<const RenderTexture> background_tex_source {BackgroundTex ? BackgroundTex : _ctx->DummyTexture};
            FO_VERIFY_AND_THROW(background_tex_source, "SDL_GPU dummy texture is not created");
            auto background_tex {background_tex_source.dyn_cast<const SDLGpu_Texture>()};
            FO_VERIFY_AND_THROW(background_tex, "SDL_GPU background texture is not of the expected backend type");
            bind_sampler(slots.VertBackgroundTex, slots.FragBackgroundTex, background_tex);
        }

#if FO_ENABLE_3D
        if (_needModelTex[pass]) {
            for (size_t i {0}; i < MODEL_MAX_TEXTURES; i++) {
                if (slots.VertModelTex[i] != -1 || slots.FragModelTex[i] != -1) {
                    nptr<const RenderTexture> model_tex_source {ModelTex[i] ? ModelTex[i] : _ctx->DummyTexture};
                    FO_VERIFY_AND_THROW(model_tex_source, "SDL_GPU dummy texture is not created");
                    auto model_tex {model_tex_source.dyn_cast<const SDLGpu_Texture>()};
                    FO_VERIFY_AND_THROW(model_tex, "SDL_GPU model texture is not of the expected backend type");
                    bind_sampler(slots.VertModelTex[i], slots.FragModelTex[i], model_tex);
                }
            }
        }
#endif

        // Uniform buffers (push-style, re-recorded on every draw)
        auto push_uniform {[&](bool need_buf, const auto& opt_buf, int32_t vert_slot, int32_t frag_slot, optional<size_t> custom_size = std::nullopt) {
            if (!need_buf || !opt_buf.has_value()) {
                return;
            }

            auto data_size {numeric_cast<uint32_t>(custom_size.value_or(sizeof(*opt_buf)))};

            if (vert_slot != -1) {
                SDL_PushGPUVertexUniformData(cmd_buf.get(), numeric_cast<uint32_t>(vert_slot), &opt_buf.value(), data_size);
            }
            if (frag_slot != -1) {
                SDL_PushGPUFragmentUniformData(cmd_buf.get(), numeric_cast<uint32_t>(frag_slot), &opt_buf.value(), data_size);
            }
        }};

        push_uniform(_needProjBuf, ProjBuf, slots.VertProjBuf, slots.FragProjBuf);
        push_uniform(_needMainTexBuf, MainTexBuf, slots.VertMainTexBuf, slots.FragMainTexBuf);
        push_uniform(_needEggBuf, EggBuf, slots.VertEggBuf, slots.FragEggBuf);
        push_uniform(_needSpriteBorderBuf, SpriteBorderBuf, slots.VertSpriteBorderBuf, slots.FragSpriteBorderBuf);
        push_uniform(_needParticleSamplingBuf, ParticleSamplingBuf, slots.VertParticleSamplingBuf, slots.FragParticleSamplingBuf);
        push_uniform(_needTimeBuf, TimeBuf, slots.VertTimeBuf, slots.FragTimeBuf);
        push_uniform(_needRandomValueBuf, RandomValueBuf, slots.VertRandomValueBuf, slots.FragRandomValueBuf);
        push_uniform(_needScriptValueBuf, ScriptValueBuf, slots.VertScriptValueBuf, slots.FragScriptValueBuf);
        push_uniform(_needCameraBuf, CameraBuf, slots.VertCameraBuf, slots.FragCameraBuf);
#if FO_ENABLE_3D
        // The full ModelBuffer, not just the used matrices: SDL_GPU validates a push against the shader's
        // declared UBO size, and the shader reads only MatrixCount of them anyway
        push_uniform(_needModelBuf, ModelBuf, slots.VertModelBuf, slots.FragModelBuf, sizeof(ModelBuffer));
        push_uniform(_needModelTexBuf, ModelTexBuf, slots.VertModelTexBuf, slots.FragModelTexBuf);
        push_uniform(_needModelAnimBuf, ModelAnimBuf, slots.VertModelAnimBuf, slots.FragModelAnimBuf);
#endif

        SDL_DrawGPUIndexedPrimitives(render_pass.get(), draw_count, 1, numeric_cast<uint32_t>(start_index), 0, 0);
    }

    // Derived buffers are per-draw: clear them so the next draw re-derives ProjBuf/MainTexBuf from the
    // renderer state (or preserves a fresh externally-supplied ProjBuf, e.g. the next model's projection)
    ProjBuf.reset();
    MainTexBuf.reset();
}

FO_END_NAMESPACE

#endif
