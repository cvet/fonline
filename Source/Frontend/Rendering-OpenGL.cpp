// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Rendering.h"

#if FO_HAVE_OPENGL

#include "Application.h"
#include "WebRelated.h"

#include "SDL3/SDL.h"
#include "SDL3/SDL_video.h"

#if !FO_OPENGL_ES
#define SDL_OPENGL_1_NO_PROTOTYPES
#define SDL_OPENGL_1_FUNCTION_TYPEDEFS
#include "SDL3/SDL_opengl.h"
#endif

#if FO_OPENGL_ES

#if FO_IOS
// ForceOpenGL and the automatic fallback retain Apple's OpenGLES declarations
#define GLES_SILENCE_DEPRECATION
#include <OpenGLES/ES3/gl.h>
#include <OpenGLES/ES3/glext.h>
#else
#include <GLES3/gl3.h>
#include <GLES3/gl3platform.h>
#endif

#endif

FO_BEGIN_NAMESPACE

#if !FO_OPENGL_ES
#define FO_GL_FUNCTIONS(X) \
    X(glActiveTexture, PFNGLACTIVETEXTUREPROC); \
    X(glAttachShader, PFNGLATTACHSHADERPROC); \
    X(glBindBuffer, PFNGLBINDBUFFERPROC); \
    X(glBindBufferBase, PFNGLBINDBUFFERBASEPROC); \
    X(glBindBufferRange, PFNGLBINDBUFFERRANGEPROC); \
    X(glBufferSubData, PFNGLBUFFERSUBDATAPROC); \
    X(glBindFramebuffer, PFNGLBINDFRAMEBUFFERPROC); \
    X(glBindFramebufferEXT, PFNGLBINDFRAMEBUFFEREXTPROC); \
    X(glBindRenderbuffer, PFNGLBINDRENDERBUFFERPROC); \
    X(glBindRenderbufferEXT, PFNGLBINDRENDERBUFFEREXTPROC); \
    X(glBindTexture, PFNGLBINDTEXTUREPROC); \
    X(glBindVertexArray, PFNGLBINDVERTEXARRAYPROC); \
    X(glBindVertexArrayAPPLE, PFNGLBINDVERTEXARRAYAPPLEPROC); \
    X(glBlendEquation, PFNGLBLENDEQUATIONPROC); \
    X(glBlendFunc, PFNGLBLENDFUNCPROC); \
    X(glBufferData, PFNGLBUFFERDATAPROC); \
    X(glCheckFramebufferStatus, PFNGLCHECKFRAMEBUFFERSTATUSPROC); \
    X(glCheckFramebufferStatusEXT, PFNGLCHECKFRAMEBUFFERSTATUSEXTPROC); \
    X(glClear, PFNGLCLEARPROC); \
    X(glClearColor, PFNGLCLEARCOLORPROC); \
    X(glClearDepthf, PFNGLCLEARDEPTHFPROC); \
    X(glClearStencil, PFNGLCLEARSTENCILPROC); \
    X(glCompileShader, PFNGLCOMPILESHADERPROC); \
    X(glCreateProgram, PFNGLCREATEPROGRAMPROC); \
    X(glCreateShader, PFNGLCREATESHADERPROC); \
    X(glCullFace, PFNGLCULLFACEPROC); \
    X(glDeleteBuffers, PFNGLDELETEBUFFERSPROC); \
    X(glDeleteFramebuffers, PFNGLDELETEFRAMEBUFFERSPROC); \
    X(glDeleteFramebuffersEXT, PFNGLDELETEFRAMEBUFFERSEXTPROC); \
    X(glDeleteProgram, PFNGLDELETEPROGRAMPROC); \
    X(glDeleteRenderbuffers, PFNGLDELETERENDERBUFFERSPROC); \
    X(glDeleteRenderbuffersEXT, PFNGLDELETERENDERBUFFERSEXTPROC); \
    X(glDeleteShader, PFNGLDELETESHADERPROC); \
    X(glDeleteTextures, PFNGLDELETETEXTURESPROC); \
    X(glDeleteVertexArrays, PFNGLDELETEVERTEXARRAYSPROC); \
    X(glDeleteVertexArraysAPPLE, PFNGLDELETEVERTEXARRAYSAPPLEPROC); \
    X(glDepthFunc, PFNGLDEPTHFUNCPROC); \
    X(glDepthMask, PFNGLDEPTHMASKPROC); \
    X(glDetachShader, PFNGLDETACHSHADERPROC); \
    X(glDisable, PFNGLDISABLEPROC); \
    X(glDisableVertexAttribArray, PFNGLDISABLEVERTEXATTRIBARRAYPROC); \
    X(glDrawElements, PFNGLDRAWELEMENTSPROC); \
    X(glEnable, PFNGLENABLEPROC); \
    X(glEnableVertexAttribArray, PFNGLENABLEVERTEXATTRIBARRAYPROC); \
    X(glFramebufferRenderbuffer, PFNGLFRAMEBUFFERRENDERBUFFERPROC); \
    X(glFramebufferRenderbufferEXT, PFNGLFRAMEBUFFERRENDERBUFFEREXTPROC); \
    X(glFramebufferTexture2D, PFNGLFRAMEBUFFERTEXTURE2DPROC); \
    X(glFramebufferTexture2DEXT, PFNGLFRAMEBUFFERTEXTURE2DEXTPROC); \
    X(glGenBuffers, PFNGLGENBUFFERSPROC); \
    X(glGenFramebuffers, PFNGLGENFRAMEBUFFERSPROC); \
    X(glGenFramebuffersEXT, PFNGLGENFRAMEBUFFERSEXTPROC); \
    X(glGenRenderbuffers, PFNGLGENRENDERBUFFERSPROC); \
    X(glGenRenderbuffersEXT, PFNGLGENRENDERBUFFERSEXTPROC); \
    X(glGenTextures, PFNGLGENTEXTURESPROC); \
    X(glGenVertexArrays, PFNGLGENVERTEXARRAYSPROC); \
    X(glGenVertexArraysAPPLE, PFNGLGENVERTEXARRAYSAPPLEPROC); \
    X(glGetError, PFNGLGETERRORPROC); \
    X(glGetIntegerv, PFNGLGETINTEGERVPROC); \
    X(glGetProgramInfoLog, PFNGLGETPROGRAMINFOLOGPROC); \
    X(glGetProgramiv, PFNGLGETPROGRAMIVPROC); \
    X(glGetShaderInfoLog, PFNGLGETSHADERINFOLOGPROC); \
    X(glGetShaderiv, PFNGLGETSHADERIVPROC); \
    X(glGetString, PFNGLGETSTRINGPROC); \
    X(glGetUniformBlockIndex, PFNGLGETUNIFORMBLOCKINDEXPROC); \
    X(glGetUniformLocation, PFNGLGETUNIFORMLOCATIONPROC); \
    X(glLinkProgram, PFNGLLINKPROGRAMPROC); \
    X(glPixelStorei, PFNGLPIXELSTOREIPROC); \
    X(glPolygonMode, PFNGLPOLYGONMODEPROC); \
    X(glReadPixels, PFNGLREADPIXELSPROC); \
    X(glRenderbufferStorage, PFNGLRENDERBUFFERSTORAGEPROC); \
    X(glRenderbufferStorageEXT, PFNGLRENDERBUFFERSTORAGEEXTPROC); \
    X(glScissor, PFNGLSCISSORPROC); \
    X(glShaderSource, PFNGLSHADERSOURCEPROC); \
    X(glTexImage2D, PFNGLTEXIMAGE2DPROC); \
    X(glTexParameteri, PFNGLTEXPARAMETERIPROC); \
    X(glTexSubImage2D, PFNGLTEXSUBIMAGE2DPROC); \
    X(glUniform1i, PFNGLUNIFORM1IPROC); \
    X(glUniformBlockBinding, PFNGLUNIFORMBLOCKBINDINGPROC); \
    X(glUseProgram, PFNGLUSEPROGRAMPROC); \
    X(glVertexAttribPointer, PFNGLVERTEXATTRIBPOINTERPROC); \
    X(glViewport, PFNGLVIEWPORTPROC)

// Loaded like the required ones, but a context without them only loses the non-blocking texture readback
#define FO_GL_OPTIONAL_FUNCTIONS(X) \
    X(glClientWaitSync, PFNGLCLIENTWAITSYNCPROC); \
    X(glDeleteSync, PFNGLDELETESYNCPROC); \
    X(glFenceSync, PFNGLFENCESYNCPROC); \
    X(glMapBufferRange, PFNGLMAPBUFFERRANGEPROC); \
    X(glUnmapBuffer, PFNGLUNMAPBUFFERPROC)

#define FO_GL_FUNCTION_DEF(name, type) \
    static type name \
    { \
        nullptr \
    }
FO_GL_FUNCTIONS(FO_GL_FUNCTION_DEF);
FO_GL_OPTIONAL_FUNCTIONS(FO_GL_FUNCTION_DEF);
#undef FO_GL_FUNCTION_DEF

template<typename T>
static auto LoadOpenGlFunction(const char* name) noexcept -> T
{
    SDL_FunctionPointer function {SDL_GL_GetProcAddress(name)};
    return reinterpret_cast<T>(function); // NOLINT(clang-diagnostic-cast-function-type-strict)
}

static void LoadOpenGLFunctions() noexcept
{
#define FO_GL_FUNCTION_LOAD(name, type) name = LoadOpenGlFunction<type>(#name)
    FO_GL_FUNCTIONS(FO_GL_FUNCTION_LOAD);
    FO_GL_OPTIONAL_FUNCTIONS(FO_GL_FUNCTION_LOAD);
#undef FO_GL_FUNCTION_LOAD
}
#endif

#if FO_MAC && !FO_OPENGL_ES
#undef glGenVertexArrays
#undef glBindVertexArray
#undef glDeleteVertexArrays
#define glGenVertexArrays glGenVertexArraysAPPLE
#define glBindVertexArray glBindVertexArrayAPPLE
#define glDeleteVertexArrays glDeleteVertexArraysAPPLE
#endif

#if FO_DEBUG
#define GL_CTX(expr, ctx) \
    do { \
        expr; \
        if ((ctx)->RenderDebug) { \
            GLenum err__ {glGetError()}; \
            FO_VERIFY_AND_THROW(err__ == GL_NO_ERROR, #expr " produced OpenGL error", ErrCodeToString(err__)); \
        } \
    } while (0)

#define GL(expr) GL_CTX(expr, GetOpenGlContext(_ctx).get())

static auto ErrCodeToString(GLenum err_code) -> string
{
#define ERR_CODE_CASE(err_code_variant) \
    case err_code_variant: \
        return #err_code_variant

    switch (err_code) {
        ERR_CODE_CASE(GL_INVALID_ENUM);
        ERR_CODE_CASE(GL_INVALID_VALUE);
        ERR_CODE_CASE(GL_INVALID_OPERATION);
        ERR_CODE_CASE(GL_INVALID_FRAMEBUFFER_OPERATION);
        ERR_CODE_CASE(GL_OUT_OF_MEMORY);
#if !FO_OPENGL_ES
        ERR_CODE_CASE(GL_STACK_OVERFLOW);
        ERR_CODE_CASE(GL_STACK_UNDERFLOW);
#endif
    default:
        return strex("{:#X}", err_code);
    }

#undef ERR_CODE_CASE
}
#else
#define GL_CTX(expr, ctx) expr
#define GL(expr) expr
#endif

#define GL_HAS_CTX(extension, ctx) ((ctx)->OGL_##extension)
#define GL_HAS(extension) GL_HAS_CTX(extension, GetOpenGlContext(_ctx).get())

struct OpenGL_Renderer::Context
{
    nptr<GlobalSettings> Settings {};
    nptr<const AppScreenState> Screen {};
    bool RenderDebug {};
    bool ForceGlslEsProfile {};
    nptr<SDL_Window> SdlWindow {};
    SDL_GLContext GlContext {};
    GLint BaseFrameBufObj {};
    bool BaseFrameBufObjBinded {};
    isize32 BaseFrameBufSize {};
    isize32 TargetSize {};
    int32_t TargetPixelHeight {};
    mat44 ProjMatrix {};
    float32_t OrthoNear {ORTHO_DEPTH_DEFAULT_NEAR};
    float32_t OrthoFar {ORTHO_DEPTH_DEFAULT_FAR};
    unique_nptr<RenderTexture> DummyTexture {};
    irect32 ViewPortRect {};

    // SetRenderTarget elision cache; invalidated on resize and on destruction of the cached texture
    nptr<RenderTexture> CurrentRenderTarget {};
    bool CurrentRenderTargetValid {};

#if FO_WEB
    // A browser may copy a uniform buffer whole for each draw that follows its update, so every draw takes a small
    // buffer of its own; Present() returns to the start of the pool
    vector<GLuint> UniformDrawBufs {};
    size_t UniformDrawBufIndex {};
    int32_t PresentsToErrorCheck {};
#else
    // Shared bump-allocated uniform buffer: blocks upload per draw with one glBufferSubData and
    // bind via glBindBufferRange; orphaned once per frame in Present()
    GLuint UniformBumpBuf {};
    size_t UniformBumpOffset {};
    size_t UniformBumpCapacity {};
#endif
    GLint UniformOffsetAlignment {1};
    vector<uint8_t> UniformScratch {};

    bool OGL_version_2_0 {};
    bool OGL_vertex_buffer_object {};
    bool OGL_framebuffer_object {};
    bool OGL_framebuffer_object_ext {};
    bool OGL_vertex_array_object {};
    bool OGL_uniform_buffer_object {};
    bool OGL_async_readback {};
};

static auto GetOpenGlContext(nptr<OpenGL_Renderer::Context> ctx) -> ptr<OpenGL_Renderer::Context>
{
    FO_VERIFY_AND_THROW(ctx, "OpenGL renderer context is not initialized");
    return ctx;
}

class OpenGL_Texture final : public RenderTexture
{
public:
    OpenGL_Texture(isize32 size, bool linear_filtered, bool with_depth, ptr<OpenGL_Renderer::Context> ctx) :
        RenderTexture(size, linear_filtered, with_depth),
        _ctx {ctx}
    {
    }
    ~OpenGL_Texture() override;

    [[nodiscard]] auto GetTextureRegion(ipos32 pos, isize32 size) const -> vector<ucolor> override;

    auto RequestTextureRegion(ipos32 pos, isize32 size) const -> unique_ptr<RenderTextureReadback> override;
    void UpdateTextureRegion(ipos32 pos, isize32 size, const_span<ucolor> data, bool use_dest_pitch) override;

    GLuint FramebufObj {};
    GLuint TexId {};
    GLuint DepthBuffer {};

private:
    ptr<OpenGL_Renderer::Context> _ctx;
};

#if !FO_WEB
// The read lands in a pixel buffer behind a fence, and the buffer is mapped only once the fence has signaled
class OpenGL_TextureReadback final : public RenderTextureReadback
{
public:
    OpenGL_TextureReadback(ptr<OpenGL_Renderer::Context> ctx, GLuint pixel_buf, GLsync fence, isize32 size);
    OpenGL_TextureReadback(const OpenGL_TextureReadback&) = delete;
    OpenGL_TextureReadback(OpenGL_TextureReadback&&) noexcept = delete;
    auto operator=(const OpenGL_TextureReadback&) = delete;
    auto operator=(OpenGL_TextureReadback&&) noexcept = delete;
    ~OpenGL_TextureReadback() override;

    auto TakePixels() -> optional<vector<ucolor>> override;

private:
    void ReleaseObjects() noexcept;

    ptr<OpenGL_Renderer::Context> _ctx;
    GLuint _pixelBuf;
    GLsync _fence;
    isize32 _size;
    bool _flushed {};
};
#endif

class OpenGL_DrawBuffer final : public RenderDrawBuffer
{
public:
    OpenGL_DrawBuffer(bool is_static, ptr<OpenGL_Renderer::Context> ctx);
    ~OpenGL_DrawBuffer() override;

    void Upload(EffectUsage usage, optional<size_t> custom_vertices_size, optional<size_t> custom_indices_size) override;

    GLuint VertexBufObj {};
    GLuint IndexBufObj {};
    GLuint VertexArrObj {};

private:
    ptr<OpenGL_Renderer::Context> _ctx;
};

class OpenGL_Effect final : public RenderEffect
{
    friend class OpenGL_Renderer;

public:
    OpenGL_Effect(EffectUsage usage, string_view name, const RenderEffectLoader& loader, ptr<OpenGL_Renderer::Context> ctx) :
        RenderEffect(usage, name, loader),
        _ctx {ctx}
    {
    }
    ~OpenGL_Effect() override;

    void DrawBuffer(ptr<RenderDrawBuffer> dbuf, size_t start_index, optional<size_t> indices_to_draw, nptr<const RenderTexture> custom_tex) override;

    GLuint Program[EFFECT_MAX_PASSES] {};

private:
    ptr<OpenGL_Renderer::Context> _ctx;
};

static auto GetOpenGlString(GLenum name) noexcept -> nptr<const char>
{
    auto chars {make_nptr(glGetString(name))};

    if (!chars) {
        return nullptr;
    }

    return chars.reinterpret_as<char>();
}

static auto OpenGlBufferOffset(size_t offset) noexcept -> nptr<const GLvoid>
{
    return reinterpret_cast<const GLvoid*>(offset);
}

#if FO_WEB
static auto WebGlContextHandleAsSdlContext(EMSCRIPTEN_WEBGL_CONTEXT_HANDLE context) noexcept -> SDL_GLContext
{
    return reinterpret_cast<SDL_GLContext>(context);
}
#endif

OpenGL_Renderer::OpenGL_Renderer() = default;

void OpenGL_Renderer::Init(GlobalSettings& settings, ptr<const AppScreenState> screen, nptr<WindowInternalHandle> window)
{
    FO_TRACE_ZONE(Render);

    FO_VERIFY_AND_THROW(window, "Frontend window handle is null");
    FO_VERIFY_AND_THROW(!_ctx, "Frontend context is already initialized");
    _ctx = safe_alloc::make_unique<Context>();
    FO_VERIFY_AND_THROW(_ctx, "Context is null");

    logging::write("Used OpenGL rendering");

    _ctx->Settings = &settings;
    _ctx->Screen = screen;
    _ctx->RenderDebug = settings.Render.RenderDebug;
    _ctx->ForceGlslEsProfile = settings.Render.ForceGlslEsProfile;
    _ctx->SdlWindow = window.reinterpret_as<SDL_Window>();

    // Create context
#if !FO_WEB
    _ctx->GlContext = SDL_GL_CreateContext(_ctx->SdlWindow.get());
    FO_VERIFY_AND_THROW(_ctx->GlContext, "OpenGL context was not created", SDL_GetError());

    bool make_current {SDL_GL_MakeCurrent(_ctx->SdlWindow.get(), _ctx->GlContext)};
    FO_VERIFY_AND_THROW(make_current, "OpenGL context could not be made current", SDL_GetError());

    if (settings.Render.VSync) {
        if (!SDL_GL_SetSwapInterval(-1)) {
            SDL_GL_SetSwapInterval(1);
        }
    }
    else {
        SDL_GL_SetSwapInterval(0);
    }

#else
    EmscriptenWebGLContextAttributes attr;
    emscripten_webgl_init_context_attributes(&attr);
    attr.alpha = EM_FALSE;
    attr.depth = EM_FALSE;
    attr.stencil = EM_FALSE;
    attr.antialias = EM_TRUE;
    attr.premultipliedAlpha = EM_TRUE;
    attr.preserveDrawingBuffer = EM_FALSE;
    attr.powerPreference = EM_WEBGL_POWER_PREFERENCE_HIGH_PERFORMANCE;
    attr.failIfMajorPerformanceCaveat = EM_FALSE;
    attr.enableExtensionsByDefault = EM_TRUE;
    attr.explicitSwapControl = EM_FALSE;
    attr.renderViaOffscreenBackBuffer = EM_FALSE;

    attr.majorVersion = 2;
    attr.minorVersion = 0;
    auto canvas_selector {make_ptr(WebRelated::CanvasSelector.c_str())};
    EMSCRIPTEN_WEBGL_CONTEXT_HANDLE gl_context {emscripten_webgl_create_context(canvas_selector.get(), &attr)};
    FO_VERIFY_AND_THROW(gl_context > 0, "WebGL2 context creation failed", static_cast<int32_t>(gl_context));

    EMSCRIPTEN_RESULT r {emscripten_webgl_make_context_current(gl_context)};
    FO_VERIFY_AND_THROW(r >= 0, "WebGL context could not be made current", r);

    _ctx->GlContext = WebGlContextHandleAsSdlContext(gl_context);
#endif

    // Load OpenGL function pointers via SDL and detect capabilities from GL_VERSION + extension strings
#if !FO_OPENGL_ES
    LoadOpenGLFunctions();

    // Validate required functions
    {
        string missing_funcs {};

        auto check_loaded {[&](const char* fn_name, bool is_null) {
            string_view sv {fn_name};
            if (is_null && !sv.ends_with("EXT") && !sv.ends_with("APPLE")) {
                if (!missing_funcs.empty()) {
                    missing_funcs += ", ";
                }

                missing_funcs += fn_name;
            }
        }};

#define FO_GL_FUNCTION_VALIDATE(name, type) check_loaded(#name, (name) == nullptr)
        FO_GL_FUNCTIONS(FO_GL_FUNCTION_VALIDATE);
#undef FO_GL_FUNCTION_VALIDATE

        FO_VERIFY_AND_THROW(missing_funcs.empty(), "Required OpenGL entry points are missing", missing_funcs);
    }

    int32_t gl_major {0};
    int32_t gl_minor {0};

    auto version_str {GetOpenGlString(GL_VERSION)};

    if (version_str) {
        auto parts {strvex(version_str.get()).split('.')};

        if (parts.size() >= 1) {
            gl_major = numeric_cast<int32_t>(strvex(parts[0]).to_int64());
        }
        if (parts.size() >= 2) {
            gl_minor = numeric_cast<int32_t>(strvex(parts[1]).to_int64());
        }
    }

    auto has_extension {[](const char* name) noexcept -> bool { return SDL_GL_ExtensionSupported(name); }};
    auto at_least {[&](int32_t major, int32_t minor) noexcept -> bool { return gl_major > major || (gl_major == major && gl_minor >= minor); }};

    _ctx->OGL_version_2_0 = at_least(2, 0);
    _ctx->OGL_vertex_buffer_object = at_least(2, 0) || has_extension("GL_ARB_vertex_buffer_object");
    _ctx->OGL_framebuffer_object = at_least(3, 0) || has_extension("GL_ARB_framebuffer_object");
    _ctx->OGL_framebuffer_object_ext = has_extension("GL_EXT_framebuffer_object");
#if FO_MAC
    _ctx->OGL_vertex_array_object = has_extension("GL_APPLE_vertex_array_object");
#else
    _ctx->OGL_vertex_array_object = at_least(3, 0) || has_extension("GL_ARB_vertex_array_object");
#endif
    _ctx->OGL_uniform_buffer_object = at_least(3, 1) || has_extension("GL_ARB_uniform_buffer_object");
    bool has_sync {at_least(3, 2) || has_extension("GL_ARB_sync")};
    bool has_pixel_buffer {at_least(2, 1) || has_extension("GL_ARB_pixel_buffer_object")};
    bool has_map_range {at_least(3, 0) || has_extension("GL_ARB_map_buffer_range")};
    bool has_readback_entries {glClientWaitSync != nullptr && glDeleteSync != nullptr && glFenceSync != nullptr && glMapBufferRange != nullptr && glUnmapBuffer != nullptr};
    _ctx->OGL_async_readback = has_sync && has_pixel_buffer && has_map_range && has_readback_entries;
#endif

    // OpenGL ES extensions
#if FO_OPENGL_ES
    _ctx->OGL_version_2_0 = true;
    _ctx->OGL_vertex_buffer_object = true;
    _ctx->OGL_framebuffer_object = true;
    _ctx->OGL_framebuffer_object_ext = false;
    _ctx->OGL_vertex_array_object = true; // No in es 2 / webgl 1
    _ctx->OGL_uniform_buffer_object = true; // No in es 2 / webgl 1
    // WebGL exposes fences, but a pixel buffer cannot be mapped there, so the browser keeps the blocking read
    _ctx->OGL_async_readback = !FO_WEB;
#endif

    // Name the GPU and driver so a client log can explain a rendering problem
    {
        auto gl_info {[](GLenum name) -> string_view {
            auto chars {GetOpenGlString(name)};
            return chars ? string_view(chars.get()) : string_view("unknown");
        }};

        logging::write("Render device: {}, vendor {}, driver {}, GLSL {}", gl_info(GL_RENDERER), gl_info(GL_VENDOR), gl_info(GL_VERSION), gl_info(GL_SHADING_LANGUAGE_VERSION));
    }

    // Check OpenGL extensions
    size_t extension_errors {0};

    auto check_extension {[&extension_errors](string_view ext_name, bool has_ext, bool critical) {
        if (!has_ext) {
            string msg {critical ? "Critical" : "Not critical"};
            logging::write(logging::type::warning, "OpenGL extension '{}' not supported. {}", ext_name, msg);

            if (critical) {
                extension_errors++;
            }
        }
    }};

    check_extension("version_2_0", GL_HAS_CTX(version_2_0, _ctx.get()), true);
    check_extension("vertex_buffer_object", GL_HAS_CTX(vertex_buffer_object, _ctx.get()), true);
    check_extension("uniform_buffer_object", GL_HAS_CTX(uniform_buffer_object, _ctx.get()), true);
    check_extension("vertex_array_object", GL_HAS_CTX(vertex_array_object, _ctx.get()), false);
    check_extension("async_readback", GL_HAS_CTX(async_readback, _ctx.get()), false);
    check_extension("framebuffer_object", GL_HAS_CTX(framebuffer_object, _ctx.get()), false);

    if (!GL_HAS_CTX(framebuffer_object, _ctx.get())) {
        check_extension("framebuffer_object_ext", GL_HAS_CTX(framebuffer_object_ext, _ctx.get()), true);
    }

    FO_VERIFY_AND_THROW(!extension_errors, "Extension errors is already set");

    // Map framebuffer_object_ext to framebuffer_object
#if !FO_OPENGL_ES
    if (GL_HAS_CTX(framebuffer_object_ext, _ctx.get()) && !GL_HAS_CTX(framebuffer_object, _ctx.get())) {
        logging::write("Map framebuffer_object_ext pointers");
        _ctx->OGL_framebuffer_object = true;
        glGenFramebuffers = glGenFramebuffersEXT;
        glGenRenderbuffers = glGenRenderbuffersEXT;
        glBindFramebuffer = glBindFramebufferEXT;
        glBindRenderbuffer = glBindRenderbufferEXT;
        glDeleteFramebuffers = glDeleteFramebuffersEXT;
        glDeleteRenderbuffers = glDeleteRenderbuffersEXT;
        glFramebufferTexture2D = glFramebufferTexture2DEXT;
        glFramebufferRenderbuffer = glFramebufferRenderbufferEXT;
        glRenderbufferStorage = glRenderbufferStorageEXT;
        glCheckFramebufferStatus = glCheckFramebufferStatusEXT;
    }
#endif

    // Render states
    GL(glClearColor(0.0f, 0.0f, 0.0f, 1.0f));
    GL(glDisable(GL_DEPTH_TEST));
    GL(glEnable(GL_BLEND));
    GL(glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA));
    GL(glDisable(GL_CULL_FACE));
    GL(glActiveTexture(GL_TEXTURE0));
    GL(glPixelStorei(GL_PACK_ALIGNMENT, 1));
    GL(glPixelStorei(GL_UNPACK_ALIGNMENT, 1));
#if !FO_OPENGL_ES
    GL(glEnable(GL_TEXTURE_2D));
    GL(glDisable(GL_LIGHTING));
    GL(glDisable(GL_COLOR_MATERIAL));
    GL(glPolygonMode(GL_FRONT_AND_BACK, GL_FILL));
#endif

    GL(glGetIntegerv(GL_FRAMEBUFFER_BINDING, &_ctx->BaseFrameBufObj));
    _ctx->BaseFrameBufSize = screen->Size;

    // Uniform storage (see the Context field comments)
    if (GL_HAS_CTX(uniform_buffer_object, _ctx.get())) {
        GL(glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &_ctx->UniformOffsetAlignment));
        _ctx->UniformOffsetAlignment = std::max(_ctx->UniformOffsetAlignment, 1);
#if !FO_WEB
        _ctx->UniformBumpCapacity = numeric_cast<size_t>(4 * 1024 * 1024); // 4 MB
        GL(glGenBuffers(1, &_ctx->UniformBumpBuf));
        GL(glBindBuffer(GL_UNIFORM_BUFFER, _ctx->UniformBumpBuf));
        GL(glBufferData(GL_UNIFORM_BUFFER, numeric_cast<GLsizeiptr>(_ctx->UniformBumpCapacity), nullptr, GL_DYNAMIC_DRAW));
        GL(glBindBuffer(GL_UNIFORM_BUFFER, 0));
#endif
    }

    // Calculate atlas size
    GLint max_texture_size {};
    GL(glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_texture_size));
    GLint max_viewport_size[2] {};
    GL(glGetIntegerv(GL_MAX_VIEWPORT_DIMS, max_viewport_size));
    int32_t atlas_w {std::min(max_texture_size, AppRender::MAX_ATLAS_SIZE)};
    int32_t atlas_h {atlas_w};
    atlas_w = std::min(max_viewport_size[0], atlas_w);
    atlas_h = std::min(max_viewport_size[1], atlas_h);
    FO_VERIFY_AND_THROW(atlas_w >= AppRender::MIN_ATLAS_SIZE, "OpenGL texture atlas width is below the required minimum", AppRender::MIN_ATLAS_SIZE);
    FO_VERIFY_AND_THROW(atlas_h >= AppRender::MIN_ATLAS_SIZE, "OpenGL texture atlas height is below the required minimum", AppRender::MIN_ATLAS_SIZE);
    AppRender::MAX_ATLAS_WIDTH = atlas_w;
    AppRender::MAX_ATLAS_HEIGHT = atlas_h;

    // Check max bones
#if FO_ENABLE_3D

#if !FO_OPENGL_ES
    GLint max_uniform_components {};
    GL(glGetIntegerv(GL_MAX_VERTEX_UNIFORM_COMPONENTS, &max_uniform_components));

    if (max_uniform_components < 1024) {
        logging::write(logging::type::warning, "Warning! GL_MAX_VERTEX_UNIFORM_COMPONENTS is {}", max_uniform_components);
    }
#endif

#endif

    // Dummy texture
    constexpr ucolor dummy_pixel[1] {ucolor {255, 0, 255, 255}};
    _ctx->DummyTexture = CreateTexture({1, 1}, false, false);
    _ctx->DummyTexture->UpdateTextureRegion({}, {1, 1}, dummy_pixel);

    // Init render target
    SetRenderTarget(nullptr);
}

OpenGL_Renderer::~OpenGL_Renderer()
{
    if (!_ctx) {
        return;
    }

    _ctx->DummyTexture.reset();

    // The GL context must still be current for this delete
#if FO_WEB
    for (GLuint buf : _ctx->UniformDrawBufs) {
        glDeleteBuffers(1, &buf);
    }

    _ctx->UniformDrawBufs.clear();
#else
    if (_ctx->UniformBumpBuf != 0) {
        glDeleteBuffers(1, &_ctx->UniformBumpBuf);
        _ctx->UniformBumpBuf = 0;
    }
#endif

#if !FO_WEB
    if (_ctx->GlContext) {
        if (_ctx->SdlWindow) {
            SDL_GL_MakeCurrent(_ctx->SdlWindow.get(), _ctx->GlContext);
        }

        SDL_GL_DestroyContext(_ctx->GlContext);
        _ctx->GlContext = nullptr;
    }
#else
    _ctx->GlContext = nullptr;
#endif

    _ctx->Settings = nullptr;
    _ctx->SdlWindow = nullptr;
    _ctx->BaseFrameBufObj = 0;
    _ctx->BaseFrameBufObjBinded = false;
    _ctx->BaseFrameBufSize = {};
    _ctx->TargetSize = {};
    _ctx->TargetPixelHeight = {};
    _ctx->ProjMatrix = {};
    _ctx->ViewPortRect = {};
    _ctx->CurrentRenderTarget = nullptr;
    _ctx->CurrentRenderTargetValid = false;
#if FO_WEB
    _ctx->UniformDrawBufIndex = 0;
    _ctx->PresentsToErrorCheck = 0;
#else
    _ctx->UniformBumpOffset = 0;
    _ctx->UniformBumpCapacity = 0;
#endif
    _ctx->UniformScratch.clear();
    _ctx->OGL_version_2_0 = false;
    _ctx->OGL_vertex_buffer_object = false;
    _ctx->OGL_framebuffer_object = false;
    _ctx->OGL_framebuffer_object_ext = false;
    _ctx->OGL_vertex_array_object = false;
    _ctx->OGL_uniform_buffer_object = false;
    _ctx->OGL_async_readback = false;

    _ctx.reset();
}

void OpenGL_Renderer::Present()
{
    FO_TRACE_ZONE(Render);

    FO_VERIFY_AND_THROW(_ctx, "Context is null");

#if FO_WEB
    // The query stalls the page until the browser has executed the frame, and GL keeps an error until it is read
    constexpr int32_t presents_per_error_check {60};
    bool check_errors {_ctx->RenderDebug || _ctx->PresentsToErrorCheck == 0};
    _ctx->PresentsToErrorCheck = check_errors ? presents_per_error_check - 1 : _ctx->PresentsToErrorCheck - 1;
#else
    SDL_GL_SwapWindow(_ctx->SdlWindow.get());
    bool check_errors {true};
#endif

    if (check_errors) {
        if (auto err {glGetError()}; err != GL_NO_ERROR) {
            throw RenderingException("OpenGL error", err);
        }
    }

#if FO_WEB
    _ctx->UniformDrawBufIndex = 0;
#else
    // Rewind the bump buffer with fresh (orphaned) storage; the driver keeps the old one alive
    if (_ctx->UniformBumpBuf != 0) {
        GL(glBindBuffer(GL_UNIFORM_BUFFER, _ctx->UniformBumpBuf));
        GL(glBufferData(GL_UNIFORM_BUFFER, numeric_cast<GLsizeiptr>(_ctx->UniformBumpCapacity), nullptr, GL_DYNAMIC_DRAW));
        GL(glBindBuffer(GL_UNIFORM_BUFFER, 0));
        _ctx->UniformBumpOffset = 0;
    }
#endif
}

auto OpenGL_Renderer::CreateTexture(isize32 size, bool linear_filtered, bool with_depth) -> unique_ptr<RenderTexture>
{
    FO_TRACE_ZONE(Render);

    FO_VERIFY_AND_THROW(_ctx, "Context is null");
    auto opengl_tex {safe_alloc::make_unique<OpenGL_Texture>(size, linear_filtered, with_depth, _ctx)};

    GL(glGenFramebuffers(1, &opengl_tex->FramebufObj));
    GL(glBindFramebuffer(GL_FRAMEBUFFER, opengl_tex->FramebufObj));
    auto invalidate_target_cache {scope_fail([this]() noexcept { _ctx->CurrentRenderTargetValid = false; })};
    GL(glGenTextures(1, &opengl_tex->TexId));

    GL(glBindTexture(GL_TEXTURE_2D, opengl_tex->TexId));
    GL(glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear_filtered ? GL_LINEAR : GL_NEAREST));
    GL(glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear_filtered ? GL_LINEAR : GL_NEAREST));
#if FO_OPENGL_ES
    GL(glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE));
    GL(glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE));
#else
    GL(glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP));
    GL(glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP));
#endif
    GL(glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, size.width, size.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr));
    GL(glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, opengl_tex->TexId, 0));

    if (with_depth) {
        GLint cur_rb {};
        GL(glGetIntegerv(GL_RENDERBUFFER_BINDING, &cur_rb));
        GL(glGenRenderbuffers(1, &opengl_tex->DepthBuffer));
        GL(glBindRenderbuffer(GL_RENDERBUFFER, opengl_tex->DepthBuffer));
        GL(glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, size.width, size.height));
        GL(glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, opengl_tex->DepthBuffer));
        GL(glBindRenderbuffer(GL_RENDERBUFFER, numeric_cast<GLuint>(cur_rb)));
    }

    GLenum status {};
    GL(status = glCheckFramebufferStatus(GL_FRAMEBUFFER));
    FO_VERIFY_AND_THROW(status == GL_FRAMEBUFFER_COMPLETE, "OpenGL framebuffer is incomplete", status);

    // Restore the actual current target's framebuffer (creation can happen mid-frame while a
    // texture target is selected)
    if (_ctx->CurrentRenderTargetValid && _ctx->CurrentRenderTarget) {
        auto cur_target {_ctx->CurrentRenderTarget.dyn_cast<OpenGL_Texture>()};
        FO_VERIFY_AND_THROW(cur_target, "OpenGL render target texture is not of the expected backend type");
        GL(glBindFramebuffer(GL_FRAMEBUFFER, cur_target->FramebufObj));
    }
    else {
        GL(glBindFramebuffer(GL_FRAMEBUFFER, numeric_cast<GLuint>(_ctx->BaseFrameBufObj)));
    }

    return opengl_tex;
}

auto OpenGL_Renderer::CreateDrawBuffer(bool is_static) -> unique_ptr<RenderDrawBuffer>
{
    FO_TRACE_ZONE(Render);

    FO_VERIFY_AND_THROW(_ctx, "Context is null");
    auto opengl_dbuf {safe_alloc::make_unique<OpenGL_DrawBuffer>(is_static, _ctx)};

    return opengl_dbuf;
}

auto OpenGL_Renderer::CreateEffect(EffectUsage usage, string_view name, const RenderEffectLoader& loader) -> unique_ptr<RenderEffect>
{
    FO_TRACE_ZONE(Render);

    FO_VERIFY_AND_THROW(_ctx, "Context is null");
    auto opengl_effect {safe_alloc::make_unique<OpenGL_Effect>(usage, name, loader, _ctx)};

    for (size_t pass {0}; pass < opengl_effect->_passCount; pass++) {
        string ext {"glsl"};

        if constexpr (FO_OPENGL_ES) {
            ext = "glsl_es";
        }
        if (_ctx->ForceGlslEsProfile) {
            ext = "glsl_es";
        }

        string vert_fname {static_cast<string&&>(strex("{}.fofx-{}-vert-{}", strex(name).erase_file_extension(), pass + 1, ext))};
        string vert_content {loader(vert_fname)};
        FO_VERIFY_AND_THROW(!vert_content.empty(), "OpenGL effect vertex shader content is empty after loading", name, pass + 1, vert_fname);
        string frag_fname {static_cast<string&&>(strex("{}.fofx-{}-frag-{}", strex(name).erase_file_extension(), pass + 1, ext))};
        string frag_content {loader(frag_fname)};
        FO_VERIFY_AND_THROW(!frag_content.empty(), "OpenGL effect fragment shader content is empty after loading", name, pass + 1, frag_fname);

        // Create shaders
        GLuint vs {};
        GL(vs = glCreateShader(GL_VERTEX_SHADER));
        auto vs_source {make_nptr(vert_content.c_str())};
        GL(glShaderSource(vs, 1, vs_source.get_pp(), nullptr));

        GLuint fs {};
        GL(fs = glCreateShader(GL_FRAGMENT_SHADER));
        auto fs_source {make_nptr(frag_content.c_str())};
        GL(glShaderSource(fs, 1, fs_source.get_pp(), nullptr));

        // Info parser
        auto get_shader_compile_log {[](GLuint shader) -> string {
            string result {"(no info)"};
            int32_t len {0};
            glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &len);

            if (len > 0) {
                vector<GLchar> buf {};
                buf.resize(numeric_cast<size_t>(len));
                auto log_buf {make_nptr(buf.data())};
                int32_t chars {0};
                glGetShaderInfoLog(shader, len, &chars, log_buf.get());
                result.assign(log_buf.get(), numeric_cast<size_t>(len));
            }

            return result;
        }};

        auto get_program_compile_log {[](GLuint program) -> string {
            string result {"(no info)"};
            int32_t len {0};
            glGetProgramiv(program, GL_INFO_LOG_LENGTH, &len);

            if (len > 0) {
                vector<GLchar> buf {};
                buf.resize(numeric_cast<size_t>(len));
                auto log_buf {make_nptr(buf.data())};
                int32_t chars {0};
                glGetProgramInfoLog(program, len, &chars, log_buf.get());
                result.assign(log_buf.get(), numeric_cast<size_t>(len));
            }

            return result;
        }};

        // Compile vs
        GLint compiled {};
        GL(glCompileShader(vs));
        GL(glGetShaderiv(vs, GL_COMPILE_STATUS, &compiled));

        if (compiled == 0) {
            string vert_log {get_shader_compile_log(vs)};
            GL(glDeleteShader(vs));
            GL(glDeleteShader(fs));
            throw EffectLoadException("Vertex shader not compiled", vert_fname, vert_content, vert_log);
        }

        // Compile fs
        GL(glCompileShader(fs));
        GL(glGetShaderiv(fs, GL_COMPILE_STATUS, &compiled));

        if (compiled == 0) {
            string frag_log {get_shader_compile_log(fs)};
            GL(glDeleteShader(vs));
            GL(glDeleteShader(fs));
            throw EffectLoadException("Fragment shader not compiled", frag_fname, frag_content, frag_log);
        }

        // Make program
        GLuint program {};
        GL(program = glCreateProgram());
        GL(glAttachShader(program, vs));
        GL(glAttachShader(program, fs));

        GL(glLinkProgram(program));
        GLint linked {};
        GL(glGetProgramiv(program, GL_LINK_STATUS, &linked));

        if (linked == 0) {
            string program_log {get_program_compile_log(program)};
            string vert_log {get_shader_compile_log(vs)};
            string frag_log {get_shader_compile_log(fs)};
            GL(glDetachShader(program, vs));
            GL(glDetachShader(program, fs));
            GL(glDeleteShader(vs));
            GL(glDeleteShader(fs));
            GL(glDeleteProgram(program));
            throw EffectLoadException("Failed to link shader program", vert_fname, frag_fname, vert_content, frag_content, vert_log, frag_log, program_log);
        }

        opengl_effect->Program[pass] = program;

        // GLSL 330 and ES 300 link every sampler to unit zero. Assign the other units once per program
        auto bind_sampler {[&](const char* uniform_name, int32_t unit) {
            if (unit <= 0) {
                return;
            }

            GLint location {glGetUniformLocation(program, uniform_name)};

            if (location == -1) {
                return;
            }

            GLint previous_program {};
            GL(glGetIntegerv(GL_CURRENT_PROGRAM, &previous_program));
            auto restore_program {scope_exit([previous = numeric_cast<GLuint>(previous_program)]() noexcept { glUseProgram(previous); })};

            GL(glUseProgram(program));
            GL(glUniform1i(location, unit));
        }};

        bind_sampler("MainTex", opengl_effect->_posMainTex[pass]);
        bind_sampler("IndoorMaskTex", opengl_effect->_posIndoorMaskTex[pass]);
        bind_sampler("BackgroundTex", opengl_effect->_posBackgroundTex[pass]);

#if FO_ENABLE_3D
        for (size_t i {0}; i < MODEL_MAX_TEXTURES; i++) {
            if (opengl_effect->_posModelTex[pass][i] > 0) {
                string uniform_name {static_cast<string&&>(strex("ModelTex{}", i))};
                bind_sampler(uniform_name.c_str(), opengl_effect->_posModelTex[pass][i]);
            }
        }
#endif

        if (GL_HAS(uniform_buffer_object)) {
            auto bind_ubo_block {[&](const char* block_name, int32_t block_pos) {
                if (block_pos != -1) {
                    if (GLuint index {glGetUniformBlockIndex(program, block_name)}; index != GL_INVALID_INDEX) {
                        GL(glUniformBlockBinding(program, index, numeric_cast<GLuint>(block_pos)));
                    }
                }
            }};

            bind_ubo_block("ProjBuf", opengl_effect->_posProjBuf[pass]);
            bind_ubo_block("MainTexBuf", opengl_effect->_posMainTexBuf[pass]);
            bind_ubo_block("SpriteBorderBuf", opengl_effect->_posSpriteBorderBuf[pass]);
            bind_ubo_block("ParticleSamplingBuf", opengl_effect->_posParticleSamplingBuf[pass]);
            bind_ubo_block("TimeBuf", opengl_effect->_posTimeBuf[pass]);
            bind_ubo_block("RandomValueBuf", opengl_effect->_posRandomValueBuf[pass]);
            bind_ubo_block("ScriptValueBuf", opengl_effect->_posScriptValueBuf[pass]);
            bind_ubo_block("CameraBuf", opengl_effect->_posCameraBuf[pass]);
#if FO_ENABLE_3D
            bind_ubo_block("ModelBuf", opengl_effect->_posModelBuf[pass]);
            bind_ubo_block("ModelTexBuf", opengl_effect->_posModelTexBuf[pass]);
            bind_ubo_block("ModelAnimBuf", opengl_effect->_posModelAnimBuf[pass]);
#endif
        }
    }

    return opengl_effect;
}

auto OpenGL_Renderer::CreateOrthoMatrix(float32_t left, float32_t right, float32_t bottom, float32_t top, float32_t nearp, float32_t farp) const -> mat44
{
    float32_t r_l {right - left};
    float32_t t_b {top - bottom};
    float32_t f_n {farp - nearp};
    float32_t tx {-(right + left) / (right - left)};
    float32_t ty {-(top + bottom) / (top - bottom)};
    float32_t tz {-(farp + nearp) / (farp - nearp)};

    mat44 result {1.0f};

    result[0][0] = 2.0f / r_l;
    result[1][0] = 0.0f;
    result[2][0] = 0.0f;
    result[3][0] = tx;

    result[0][1] = 0.0f;
    result[1][1] = 2.0f / t_b;
    result[2][1] = 0.0f;
    result[3][1] = ty;

    result[0][2] = 0.0f;
    result[1][2] = 0.0f;
    result[2][2] = -2.0f / f_n;
    result[3][2] = tz;

    result[0][3] = 0.0f;
    result[1][3] = 0.0f;
    result[2][3] = 0.0f;
    result[3][3] = 1.0f;

    return result;
}

auto OpenGL_Renderer::GetViewPort() const -> irect32
{
    FO_VERIFY_AND_THROW(_ctx, "Context is null");
    return _ctx->ViewPortRect;
}

void OpenGL_Renderer::SetRenderTarget(nptr<RenderTexture> tex)
{
    FO_TRACE_ZONE(Render);

    FO_VERIFY_AND_THROW(_ctx, "Context is null");

    // The requested target is already fully applied (bind, viewport, projection); the projection
    // stays valid across the skip because SetOrthoDepthRange keeps OrthoNear/OrthoFar in sync
    if (_ctx->CurrentRenderTargetValid && tex == _ctx->CurrentRenderTarget) {
        return;
    }

    auto invalidate_target_cache {scope_fail([this]() noexcept { _ctx->CurrentRenderTargetValid = false; })};

    int32_t vp_ox {};
    int32_t vp_oy {};
    int32_t vp_width {};
    int32_t vp_height {};
    int32_t screen_width {};
    int32_t screen_height {};
    int32_t target_pixel_height {};

    if (tex) {
        auto opengl_tex {tex.dyn_cast<OpenGL_Texture>()};
        FO_VERIFY_AND_THROW(opengl_tex, "OpenGL render target texture is not of the expected backend type");
        GL(glBindFramebuffer(GL_FRAMEBUFFER, opengl_tex->FramebufObj));
        _ctx->BaseFrameBufObjBinded = false;

        vp_ox = 0;
        vp_oy = 0;
        vp_width = opengl_tex->Size.width;
        vp_height = opengl_tex->Size.height;
        screen_width = opengl_tex->LogicalSize.width;
        screen_height = opengl_tex->LogicalSize.height;
        target_pixel_height = opengl_tex->Size.height;
    }
    else {
        GL(glBindFramebuffer(GL_FRAMEBUFFER, numeric_cast<GLuint>(_ctx->BaseFrameBufObj)));
        _ctx->BaseFrameBufObjBinded = true;

        float32_t back_buf_aspect {checked_div(numeric_cast<float32_t>(_ctx->BaseFrameBufSize.width), numeric_cast<float32_t>(_ctx->BaseFrameBufSize.height))};
        float32_t screen_aspect {checked_div(numeric_cast<float32_t>(_ctx->Screen->Size.width), numeric_cast<float32_t>(_ctx->Screen->Size.height))};
        int32_t fit_width {iround<int32_t>(screen_aspect <= back_buf_aspect ? numeric_cast<float32_t>(_ctx->BaseFrameBufSize.height) * screen_aspect : numeric_cast<float32_t>(_ctx->BaseFrameBufSize.height) * back_buf_aspect)};
        int32_t fit_height {iround<int32_t>(screen_aspect <= back_buf_aspect ? numeric_cast<float32_t>(_ctx->BaseFrameBufSize.width) / back_buf_aspect : numeric_cast<float32_t>(_ctx->BaseFrameBufSize.width) / screen_aspect)};

        vp_ox = (_ctx->BaseFrameBufSize.width - fit_width) / 2;
        vp_oy = (_ctx->BaseFrameBufSize.height - fit_height) / 2;
        vp_width = fit_width;
        vp_height = fit_height;
        screen_width = _ctx->Screen->Size.width;
        screen_height = _ctx->Screen->Size.height;
        target_pixel_height = _ctx->BaseFrameBufSize.height;
    }

    _ctx->ViewPortRect = irect32 {vp_ox, vp_oy, vp_width, vp_height};
    GL(glViewport(vp_ox, vp_oy, vp_width, vp_height));

    _ctx->ProjMatrix = CreateOrthoMatrix(0.0f, numeric_cast<float32_t>(screen_width), numeric_cast<float32_t>(screen_height), 0.0f, _ctx->OrthoNear, _ctx->OrthoFar);

    _ctx->TargetSize = {screen_width, screen_height};
    _ctx->TargetPixelHeight = target_pixel_height;
    _ctx->CurrentRenderTarget = tex;
    _ctx->CurrentRenderTargetValid = true;
}

void OpenGL_Renderer::SetOrthoDepthRange(float32_t nearp, float32_t farp) noexcept
{
    _ctx->OrthoNear = nearp;
    _ctx->OrthoFar = farp;
    _ctx->ProjMatrix = CreateOrthoMatrix(0.0f, numeric_cast<float32_t>(_ctx->TargetSize.width), numeric_cast<float32_t>(_ctx->TargetSize.height), 0.0f, nearp, farp);
}

auto OpenGL_Renderer::GetProjMatrix() const -> mat44
{
    FO_VERIFY_AND_THROW(_ctx, "Context is null");
    return _ctx->ProjMatrix;
}

void OpenGL_Renderer::ClearRenderTarget(optional<ucolor> color, bool depth, bool stencil)
{
    GLbitfield clear_flags {0};

    if (color.has_value()) {
        float32_t r {numeric_cast<float32_t>(color.value().comp.r) / 255.0f};
        float32_t g {numeric_cast<float32_t>(color.value().comp.g) / 255.0f};
        float32_t b {numeric_cast<float32_t>(color.value().comp.b) / 255.0f};
        float32_t a {numeric_cast<float32_t>(color.value().comp.a) / 255.0f};
        GL(glClearColor(r, g, b, a));
        clear_flags |= GL_COLOR_BUFFER_BIT;
    }

    if (depth) {
        GL(glClearDepthf(1.0f));
        clear_flags |= GL_DEPTH_BUFFER_BIT;
    }

    if (stencil) {
        GL(glClearStencil(0));
        clear_flags |= GL_STENCIL_BUFFER_BIT;
    }

    if (clear_flags != 0) {
        GL(glClear(clear_flags));
    }
}

void OpenGL_Renderer::EnableScissor(irect32 rect)
{
    FO_VERIFY_AND_THROW(_ctx, "Context is null");

    int32_t l {};
    int32_t t {};
    int32_t r {};
    int32_t b {};

    if (_ctx->ViewPortRect.width != _ctx->TargetSize.width || _ctx->ViewPortRect.height != _ctx->TargetSize.height) {
        float32_t x_ratio {numeric_cast<float32_t>(_ctx->ViewPortRect.width) / numeric_cast<float32_t>(_ctx->TargetSize.width)};
        float32_t y_ratio {numeric_cast<float32_t>(_ctx->ViewPortRect.height) / numeric_cast<float32_t>(_ctx->TargetSize.height)};

        l = _ctx->ViewPortRect.x + iround<int32_t>(numeric_cast<float32_t>(rect.x) * x_ratio);
        t = _ctx->ViewPortRect.y + iround<int32_t>(numeric_cast<float32_t>(rect.y) * y_ratio);
        r = _ctx->ViewPortRect.x + iround<int32_t>(numeric_cast<float32_t>(rect.x + rect.width) * x_ratio);
        b = _ctx->ViewPortRect.y + iround<int32_t>(numeric_cast<float32_t>(rect.y + rect.height) * y_ratio);
    }
    else {
        l = _ctx->ViewPortRect.x + rect.x;
        t = _ctx->ViewPortRect.y + rect.y;
        r = _ctx->ViewPortRect.x + rect.x + rect.width;
        b = _ctx->ViewPortRect.y + rect.y + rect.height;
    }

    GL(glEnable(GL_SCISSOR_TEST));
    GL(glScissor(l, _ctx->TargetPixelHeight - b, r - l, b - t));
}

void OpenGL_Renderer::DisableScissor()
{
    GL(glDisable(GL_SCISSOR_TEST));
}

void OpenGL_Renderer::OnResizeWindow(isize32 size)
{
    FO_TRACE_ZONE(Render);

    FO_VERIFY_AND_THROW(_ctx, "Context is null");

    _ctx->BaseFrameBufSize = size;

    // The back-buffer viewport math depends on the new size; drop the elision cache
    _ctx->CurrentRenderTargetValid = false;

    if (_ctx->BaseFrameBufObjBinded) {
        SetRenderTarget(nullptr);
    }
}

OpenGL_Texture::~OpenGL_Texture()
{
    // A new texture may reuse this address; a stale cache entry would elide its first select
    if (_ctx->CurrentRenderTargetValid && _ctx->CurrentRenderTarget.get() == static_cast<RenderTexture*>(this)) {
        _ctx->CurrentRenderTargetValid = false;
    }

    if (DepthBuffer != 0) {
        glDeleteRenderbuffers(1, &DepthBuffer);
    }
    if (TexId != 0) {
        glDeleteTextures(1, &TexId);
    }
    if (FramebufObj != 0) {
        glDeleteFramebuffers(1, &FramebufObj);
    }
}

auto OpenGL_Texture::GetTextureRegion(ipos32 pos, isize32 size) const -> vector<ucolor>
{
    FO_TRACE_ZONE(Render);

    FO_VERIFY_AND_THROW(size.width > 0, "Size width must be positive", size.width);
    FO_VERIFY_AND_THROW(size.height > 0, "Size height must be positive", size.height);
    FO_VERIFY_AND_THROW(pos.x >= 0, "Position x is negative", pos.x);
    FO_VERIFY_AND_THROW(pos.y >= 0, "Position y is negative", pos.y);
    FO_VERIFY_AND_THROW(pos.x + size.width <= Size.width, "Requested texture read rectangle right edge is outside texture bounds", pos.x, size.width, Size.width);
    FO_VERIFY_AND_THROW(pos.y + size.height <= Size.height, "Requested texture read rectangle bottom edge is outside texture bounds", pos.y, size.height, Size.height);

    vector<ucolor> result {};
    result.resize(numeric_cast<size_t>(size.width) * numeric_cast<size_t>(size.height));

    GLint prev_fbo {};
    GL(glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fbo));

    GL(glBindFramebuffer(GL_FRAMEBUFFER, FramebufObj));
    GL(glReadPixels(pos.x, pos.y, size.width, size.height, GL_RGBA, GL_UNSIGNED_BYTE, result.data()));

    GL(glBindFramebuffer(GL_FRAMEBUFFER, numeric_cast<GLuint>(prev_fbo)));

    return result;
}

auto OpenGL_Texture::RequestTextureRegion(ipos32 pos, isize32 size) const -> unique_ptr<RenderTextureReadback>
{
    FO_TRACE_ZONE(Render);

#if FO_WEB
    return safe_alloc::make_unique<ImmediateTextureReadback>(GetTextureRegion(pos, size));

#else
    // Without fences and mappable pixel buffers there is no way to read without waiting, so such a context reads now
    if (!_ctx->OGL_async_readback) {
        return safe_alloc::make_unique<ImmediateTextureReadback>(GetTextureRegion(pos, size));
    }

    FO_VERIFY_AND_THROW(size.width > 0, "Size width must be positive", size.width);
    FO_VERIFY_AND_THROW(size.height > 0, "Size height must be positive", size.height);
    FO_VERIFY_AND_THROW(pos.x >= 0, "Position x is negative", pos.x);
    FO_VERIFY_AND_THROW(pos.y >= 0, "Position y is negative", pos.y);
    FO_VERIFY_AND_THROW(pos.x + size.width <= Size.width, "Requested texture read rectangle right edge is outside texture bounds", pos.x, size.width, Size.width);
    FO_VERIFY_AND_THROW(pos.y + size.height <= Size.height, "Requested texture read rectangle bottom edge is outside texture bounds", pos.y, size.height, Size.height);

    GLuint pixel_buf {0};
    GL(glGenBuffers(1, &pixel_buf));
    auto delete_pixel_buf {scope_fail([&pixel_buf]() noexcept { glDeleteBuffers(1, &pixel_buf); })};

    GL(glBindBuffer(GL_PIXEL_PACK_BUFFER, pixel_buf));
    auto unbind_pixel_buf {scope_exit([]() noexcept { glBindBuffer(GL_PIXEL_PACK_BUFFER, 0); })};
    GL(glBufferData(GL_PIXEL_PACK_BUFFER, numeric_cast<GLsizeiptr>(size.square<size_t>() * sizeof(ucolor)), nullptr, GL_STREAM_READ));

    GLint prev_fbo {};
    GL(glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fbo));
    GLuint prev_fbo_id {numeric_cast<GLuint>(prev_fbo)};
    GL(glBindFramebuffer(GL_FRAMEBUFFER, FramebufObj));
    auto restore_fbo {scope_exit([prev_fbo_id]() noexcept { glBindFramebuffer(GL_FRAMEBUFFER, prev_fbo_id); })};

    // With a pack buffer bound the last argument is an offset into it, and the call returns before the pixels exist
    GL(glReadPixels(pos.x, pos.y, size.width, size.height, GL_RGBA, GL_UNSIGNED_BYTE, nullptr));

    GLsync fence {glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0)};
    FO_VERIFY_AND_THROW(fence != nullptr, "OpenGL glFenceSync failed for a texture readback", pos, size);
    auto delete_fence {scope_fail([fence]() noexcept { glDeleteSync(fence); })};

    return safe_alloc::make_unique<OpenGL_TextureReadback>(_ctx, pixel_buf, fence, size);
#endif
}

#if !FO_WEB
OpenGL_TextureReadback::OpenGL_TextureReadback(ptr<OpenGL_Renderer::Context> ctx, GLuint pixel_buf, GLsync fence, isize32 size) :
    _ctx {ctx},
    _pixelBuf {pixel_buf},
    _fence {fence},
    _size {size}
{
}

OpenGL_TextureReadback::~OpenGL_TextureReadback()
{
    ReleaseObjects();
}

auto OpenGL_TextureReadback::TakePixels() -> optional<vector<ucolor>>
{
    FO_VERIFY_AND_THROW(_pixelBuf != 0, "OpenGL texture readback pixels were already taken");

    // The first poll also flushes, so a fence still sitting in the command queue is sure to be reached
    GLenum wait_result {glClientWaitSync(_fence, _flushed ? 0 : GL_SYNC_FLUSH_COMMANDS_BIT, 0)};
    _flushed = true;

    if (wait_result == GL_TIMEOUT_EXPIRED) {
        return std::nullopt;
    }

    FO_VERIFY_AND_THROW(wait_result == GL_ALREADY_SIGNALED || wait_result == GL_CONDITION_SATISFIED, "OpenGL glClientWaitSync failed for a texture readback", wait_result);

    size_t data_size {_size.square<size_t>() * sizeof(ucolor)};
    vector<ucolor> pixels {};
    pixels.resize(_size.square<size_t>());

    GL(glBindBuffer(GL_PIXEL_PACK_BUFFER, _pixelBuf));
    auto unbind_pixel_buf {scope_exit([]() noexcept { glBindBuffer(GL_PIXEL_PACK_BUFFER, 0); })};

    auto mapped {make_nptr(glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, numeric_cast<GLsizeiptr>(data_size), GL_MAP_READ_BIT))};
    FO_VERIFY_AND_THROW(mapped, "OpenGL glMapBufferRange failed for a texture readback", _size);
    memory::copy(pixels.data(), mapped, data_size);
    GL(glUnmapBuffer(GL_PIXEL_PACK_BUFFER));

    ReleaseObjects();

    return pixels;
}

void OpenGL_TextureReadback::ReleaseObjects() noexcept
{
    if (_fence != nullptr) {
        glDeleteSync(_fence);
        _fence = nullptr;
    }
    if (_pixelBuf != 0) {
        glDeleteBuffers(1, &_pixelBuf);
        _pixelBuf = 0;
    }
}
#endif

void OpenGL_Texture::UpdateTextureRegion(ipos32 pos, isize32 size, const_span<ucolor> data, bool use_dest_pitch)
{
    FO_TRACE_ZONE(Render);

    FO_VERIFY_AND_THROW(pos.x >= 0, "Position x is negative", pos.x);
    FO_VERIFY_AND_THROW(pos.y >= 0, "Position y is negative", pos.y);
    FO_VERIFY_AND_THROW(pos.x + size.width <= Size.width, "Texture update rectangle right edge is outside texture bounds", pos.x, size.width, Size.width);
    FO_VERIFY_AND_THROW(pos.y + size.height <= Size.height, "Texture update rectangle bottom edge is outside texture bounds", pos.y, size.height, Size.height);

    size_t src_pitch {numeric_cast<size_t>(use_dest_pitch ? Size.width : size.width)};
    size_t required_size {size.height != 0 ? (numeric_cast<size_t>(size.height - 1) * src_pitch + numeric_cast<size_t>(size.width)) : 0};
    FO_VERIFY_AND_THROW(data.size() >= required_size, "Texture update source data is smaller than the required region size");

    if (use_dest_pitch) {
        GL(glPixelStorei(GL_UNPACK_ROW_LENGTH, Size.width));
    }

    auto source_data {make_nptr(data.data())};
    FO_VERIFY_AND_THROW(required_size == 0 || source_data, "Texture update source data is null for a non-empty region");

    GL(glBindTexture(GL_TEXTURE_2D, TexId));
    GL(glTexSubImage2D(GL_TEXTURE_2D, 0, pos.x, pos.y, size.width, size.height, GL_RGBA, GL_UNSIGNED_BYTE, source_data.get()));
    GL(glBindTexture(GL_TEXTURE_2D, 0));

    if (use_dest_pitch) {
        GL(glPixelStorei(GL_UNPACK_ROW_LENGTH, 0));
    }
}

static void EnableVertAtribs(ptr<OpenGL_Renderer::Context> ctx, EffectUsage usage)
{
    ignore_unused(ctx, usage);

#if FO_ENABLE_3D
    if (usage == EffectUsage::Model) {
        GL_CTX(glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex3D), OpenGlBufferOffset(offsetof(Vertex3D, Position)).get()), ctx.get());
        GL_CTX(glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex3D), OpenGlBufferOffset(offsetof(Vertex3D, Normal)).get()), ctx.get());
        GL_CTX(glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex3D), OpenGlBufferOffset(offsetof(Vertex3D, TexCoord)).get()), ctx.get());
        GL_CTX(glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex3D), OpenGlBufferOffset(offsetof(Vertex3D, TexCoordBase)).get()), ctx.get());
        GL_CTX(glVertexAttribPointer(4, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex3D), OpenGlBufferOffset(offsetof(Vertex3D, Tangent)).get()), ctx.get());
        GL_CTX(glVertexAttribPointer(5, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex3D), OpenGlBufferOffset(offsetof(Vertex3D, Bitangent)).get()), ctx.get());
        GL_CTX(glVertexAttribPointer(6, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex3D), OpenGlBufferOffset(offsetof(Vertex3D, BlendWeights)).get()), ctx.get());
        GL_CTX(glVertexAttribPointer(7, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex3D), OpenGlBufferOffset(offsetof(Vertex3D, BlendIndices)).get()), ctx.get());
        GL_CTX(glVertexAttribPointer(8, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex3D), OpenGlBufferOffset(offsetof(Vertex3D, Color)).get()), ctx.get());

        for (GLuint i {0}; i <= 8; i++) {
            GL_CTX(glEnableVertexAttribArray(i), ctx.get());
        }

        return;
    }
#endif

    GL_CTX(glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex2D), OpenGlBufferOffset(offsetof(Vertex2D, PosX)).get()), ctx.get());
    GL_CTX(glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex2D), OpenGlBufferOffset(offsetof(Vertex2D, Color)).get()), ctx.get());
    GL_CTX(glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex2D), OpenGlBufferOffset(offsetof(Vertex2D, TexU)).get()), ctx.get());
    GL_CTX(glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex2D), OpenGlBufferOffset(offsetof(Vertex2D, EggFlags)).get()), ctx.get());

    for (GLuint i {0}; i <= 3; i++) {
        GL_CTX(glEnableVertexAttribArray(i), ctx.get());
    }
}

static void DisableVertAtribs(ptr<OpenGL_Renderer::Context> ctx, EffectUsage usage)
{
    ignore_unused(ctx, usage);

#if FO_ENABLE_3D
    if (usage == EffectUsage::Model) {
        for (GLuint i {0}; i <= 8; i++) {
            GL_CTX(glDisableVertexAttribArray(i), ctx.get());
        }

        return;
    }
#endif

    for (GLuint i {0}; i <= 3; i++) {
        GL_CTX(glDisableVertexAttribArray(i), ctx.get());
    }
}

OpenGL_DrawBuffer::OpenGL_DrawBuffer(bool is_static, ptr<OpenGL_Renderer::Context> ctx) :
    RenderDrawBuffer(is_static),
    _ctx {ctx}
{
    GL(glGenBuffers(1, &VertexBufObj));
    GL(glGenBuffers(1, &IndexBufObj));
}

OpenGL_DrawBuffer::~OpenGL_DrawBuffer()
{
    if (VertexArrObj != 0) {
        glDeleteVertexArrays(1, &VertexArrObj);
    }

    glDeleteBuffers(1, &VertexBufObj);
    glDeleteBuffers(1, &IndexBufObj);
}

void OpenGL_DrawBuffer::Upload(EffectUsage usage, optional<size_t> custom_vertices_size, optional<size_t> custom_indices_size)
{
    FO_TRACE_ZONE(Render);

    if (IsStatic && !StaticDataChanged) {
        return;
    }

    GLenum buf_type {numeric_cast<GLenum>(IsStatic ? GL_STATIC_DRAW : GL_DYNAMIC_DRAW)};

    // Fill vertex buffer
    GL(glBindBuffer(GL_ARRAY_BUFFER, VertexBufObj));

    size_t upload_vertices {};

#if FO_ENABLE_3D
    if (usage == EffectUsage::Model) {
        FO_VERIFY_AND_THROW(Vertices.empty(), "Vertices must be empty before this operation");
        upload_vertices = custom_vertices_size.value_or(VertCount);
        auto source_vertices {make_nptr(Vertices3D.data())};
        FO_VERIFY_AND_THROW(upload_vertices == 0 || source_vertices, "Vertex upload source pointer is null for a non-empty buffer");
        GL(glBufferData(GL_ARRAY_BUFFER, numeric_cast<GLsizeiptr>(upload_vertices * sizeof(Vertex3D)), source_vertices.get(), buf_type));
    }
    else {
        FO_VERIFY_AND_THROW(Vertices3D.empty(), "Vertices3 d must be empty before this operation");
        upload_vertices = custom_vertices_size.value_or(VertCount);
        auto source_vertices {make_nptr(Vertices.data())};
        FO_VERIFY_AND_THROW(upload_vertices == 0 || source_vertices, "Vertex upload source pointer is null for a non-empty buffer");
        GL(glBufferData(GL_ARRAY_BUFFER, numeric_cast<GLsizeiptr>(upload_vertices * sizeof(Vertex2D)), source_vertices.get(), buf_type));
    }
#else
    upload_vertices = custom_vertices_size.value_or(VertCount);
    auto source_vertices {make_nptr(Vertices.data())};
    FO_VERIFY_AND_THROW(upload_vertices == 0 || source_vertices, "Vertex upload source pointer is null for a non-empty buffer");
    GL(glBufferData(GL_ARRAY_BUFFER, numeric_cast<GLsizeiptr>(upload_vertices * sizeof(Vertex2D)), source_vertices.get(), buf_type));
#endif

    GL(glBindBuffer(GL_ARRAY_BUFFER, 0));

    // Fill index buffer
    auto upload_indices {custom_indices_size.value_or(IndCount)};

    GL(glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, IndexBufObj));
    auto source_indices {make_nptr(Indices.data())};
    FO_VERIFY_AND_THROW(upload_indices == 0 || source_indices, "Index upload source pointer is null for a non-empty buffer");
    GL(glBufferData(GL_ELEMENT_ARRAY_BUFFER, numeric_cast<GLsizeiptr>(upload_indices * sizeof(vindex_t)), source_indices.get(), buf_type));
    GL(glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0));

    // Vertex array
    if (VertexArrObj == 0 && GL_HAS(vertex_array_object)) {
        GL(glGenVertexArrays(1, &VertexArrObj));
        GL(glBindVertexArray(VertexArrObj));
        GL(glBindBuffer(GL_ARRAY_BUFFER, VertexBufObj));
        GL(glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, IndexBufObj));
        EnableVertAtribs(_ctx, usage);
        GL(glBindVertexArray(0));
        GL(glBindBuffer(GL_ARRAY_BUFFER, 0));
        GL(glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0));
    }

    StaticDataChanged = false;
}

// Stores the uniform blocks of one draw and returns the buffer and the offset they start at
static auto UploadUniforms(ptr<OpenGL_Renderer::Context> ctx, const_span<uint8_t> data) -> pair<GLuint, size_t>
{
    FO_TRACE_ZONE(Render);

#if FO_WEB
    // Past the limit the pool starts over: re-specified storage does not disturb the draws already issued
    constexpr size_t max_draw_bufs {1024};

    if (ctx->UniformDrawBufIndex == max_draw_bufs) {
        ctx->UniformDrawBufIndex = 0;
    }

    if (ctx->UniformDrawBufIndex == ctx->UniformDrawBufs.size()) {
        GLuint& new_buf {ctx->UniformDrawBufs.emplace_back()};
        GL_CTX(glGenBuffers(1, &new_buf), ctx);
    }

    GLuint buf {ctx->UniformDrawBufs[ctx->UniformDrawBufIndex]};
    ctx->UniformDrawBufIndex++;

    GL_CTX(glBindBuffer(GL_UNIFORM_BUFFER, buf), ctx);
    GL_CTX(glBufferData(GL_UNIFORM_BUFFER, numeric_cast<GLsizeiptr>(data.size()), data.data(), GL_DYNAMIC_DRAW), ctx);
    GL_CTX(glBindBuffer(GL_UNIFORM_BUFFER, 0), ctx);

    return {buf, 0};
#else
    // Rewind and re-specify (orphan) the bump storage when the draw does not fit — the
    // driver keeps the old storage alive for the already-issued draws that reference it
    size_t alignment {numeric_cast<size_t>(ctx->UniformOffsetAlignment)};
    size_t offset {(ctx->UniformBumpOffset + alignment - 1) & ~(alignment - 1)};

    GL_CTX(glBindBuffer(GL_UNIFORM_BUFFER, ctx->UniformBumpBuf), ctx);

    if (offset + data.size() > ctx->UniformBumpCapacity) {
        GL_CTX(glBufferData(GL_UNIFORM_BUFFER, numeric_cast<GLsizeiptr>(ctx->UniformBumpCapacity), nullptr, GL_DYNAMIC_DRAW), ctx);
        offset = 0;
    }

    GL_CTX(glBufferSubData(GL_UNIFORM_BUFFER, numeric_cast<GLintptr>(offset), numeric_cast<GLsizeiptr>(data.size()), data.data()), ctx);
    GL_CTX(glBindBuffer(GL_UNIFORM_BUFFER, 0), ctx);
    ctx->UniformBumpOffset = offset + data.size();

    return {ctx->UniformBumpBuf, offset};
#endif
}

static auto ConvertBlendFunc(BlendFuncType name) -> GLenum
{
    switch (name) {
    case BlendFuncType::Zero:
        return 0;
    case BlendFuncType::One:
        return 1;
    case BlendFuncType::SrcColor:
        return 0x0300;
    case BlendFuncType::InvSrcColor:
        return 0x0301;
    case BlendFuncType::DstColor:
        return 0x0306;
    case BlendFuncType::InvDstColor:
        return 0x0307;
    case BlendFuncType::SrcAlpha:
        return 0x0302;
    case BlendFuncType::InvSrcAlpha:
        return 0x0303;
    case BlendFuncType::DstAlpha:
        return 0x0304;
    case BlendFuncType::InvDstAlpha:
        return 0x0305;
    case BlendFuncType::ConstantColor:
        return 0x8001;
    case BlendFuncType::InvConstantColor:
        return 0x8002;
    case BlendFuncType::SrcAlphaSaturate:
        return 0x0308;
    }

    FO_UNREACHABLE_PLACE();
}

static auto ConvertBlendEquation(BlendEquationType name) -> GLenum
{
    switch (name) {
    case BlendEquationType::FuncAdd:
        return 0x8006;
    case BlendEquationType::FuncSubtract:
        return 0x800A;
    case BlendEquationType::FuncReverseSubtract:
        return 0x800B;
    case BlendEquationType::Max:
        return 0x8008;
    case BlendEquationType::Min:
        return 0x8007;
    }

    FO_UNREACHABLE_PLACE();
}

static auto ConvertDepthFuncToOpenGL(DepthFuncType name) -> GLenum
{
    switch (name) {
    case DepthFuncType::Always:
        return GL_ALWAYS;
    case DepthFuncType::Never:
        return GL_NEVER;
    case DepthFuncType::Less:
        return GL_LESS;
    case DepthFuncType::LessEqual:
        return GL_LEQUAL;
    case DepthFuncType::Equal:
        return GL_EQUAL;
    case DepthFuncType::GreaterEqual:
        return GL_GEQUAL;
    case DepthFuncType::Greater:
        return GL_GREATER;
    case DepthFuncType::NotEqual:
        return GL_NOTEQUAL;
    }

    FO_UNREACHABLE_PLACE();
}

OpenGL_Effect::~OpenGL_Effect()
{
    for (size_t i {0}; i < _passCount; i++) {
        if (Program[i] != 0) {
            glDeleteProgram(Program[i]);
        }
    }
}

void OpenGL_Effect::DrawBuffer(ptr<RenderDrawBuffer> dbuf, size_t start_index, optional<size_t> indices_to_draw, nptr<const RenderTexture> custom_tex)
{
    FO_TRACE_ZONE(Render);

    auto opengl_dbuf {dbuf.dyn_cast<OpenGL_DrawBuffer>()};
    FO_VERIFY_AND_THROW(opengl_dbuf, "OpenGL draw buffer is not of the expected backend type");

#if FO_ENABLE_3D
    if (!custom_tex && ModelTex[0]) {
        custom_tex = ModelTex[0];
    }
#endif
    if (!custom_tex && MainTex) {
        custom_tex = MainTex;
    }

    nptr<const RenderTexture> main_tex_source {custom_tex ? custom_tex : _ctx->DummyTexture};
    FO_VERIFY_AND_THROW(main_tex_source, "OpenGL dummy texture is not created");
    auto main_tex {main_tex_source.dyn_cast<const OpenGL_Texture>()};
    FO_VERIFY_AND_THROW(main_tex, "OpenGL main texture is not of the expected backend type");

    GLenum draw_mode {GL_TRIANGLES};

    if (_usage == EffectUsage::Primitive) {
        switch (opengl_dbuf->PrimType) {
        case RenderPrimitiveType::PointList:
            draw_mode = GL_POINTS;
            break;
        case RenderPrimitiveType::LineList:
            draw_mode = GL_LINES;
            break;
        case RenderPrimitiveType::LineStrip:
            draw_mode = GL_LINE_STRIP;
            break;
        case RenderPrimitiveType::TriangleList:
            draw_mode = GL_TRIANGLES;
            break;
        case RenderPrimitiveType::TriangleStrip:
            draw_mode = GL_TRIANGLE_STRIP;
            break;
        }
    }

    if (DisableBlending) {
        GL(glDisable(GL_BLEND));
    }

#if FO_ENABLE_3D
    if (_usage == EffectUsage::Model) {
        GL(glEnable(GL_DEPTH_TEST));
    }
#endif

    if (_usage == EffectUsage::QuadSprite) {
        GL(glEnable(GL_DEPTH_TEST));
    }

    CullModeType cull_mode {ResolveCullMode()};

    if (cull_mode != CullModeType::None) {
        GL(glEnable(GL_CULL_FACE));
        GL(glCullFace(cull_mode == CullModeType::Front ? GL_FRONT : GL_BACK));
    }

    if (opengl_dbuf->VertexArrObj != 0) {
        GL(glBindVertexArray(opengl_dbuf->VertexArrObj));
    }
    else {
        GL(glBindBuffer(GL_ARRAY_BUFFER, opengl_dbuf->VertexBufObj));
        GL(glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, opengl_dbuf->IndexBufObj));
        EnableVertAtribs(_ctx, _usage);
    }

    // Uniforms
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

    // Every shader-required block must be rewritten each draw: a stale binding points into uniform storage
    // that later draws and frames replace
    if (_needEggBuf && !EggBuf.has_value()) {
        EggBuf = EggBuffer();
    }
    if (_needParticleSamplingBuf && !ParticleSamplingBuf.has_value()) {
        ParticleSamplingBuf = ParticleSamplingBuffer();
    }
    if (_needSpriteBorderBuf && !SpriteBorderBuf.has_value()) {
        SpriteBorderBuf = SpriteBorderBuffer();
    }
    if (_needTimeBuf && !TimeBuf.has_value()) {
        TimeBuf = TimeBuffer();
    }
    if (_needRandomValueBuf && !RandomValueBuf.has_value()) {
        RandomValueBuf = RandomValueBuffer();
    }
    if (_needScriptValueBuf && !ScriptValueBuf.has_value()) {
        ScriptValueBuf = ScriptValueBuffer();
    }
    if (_needCameraBuf && !CameraBuf.has_value()) {
        CameraBuf = CameraBuffer();
    }
#if FO_ENABLE_3D
    if (_needModelBuf && !ModelBuf.has_value()) {
        ModelBuf = ModelBuffer();
    }
    if (_needModelTexBuf && !ModelTexBuf.has_value()) {
        ModelTexBuf = ModelTexBuffer();
    }
    if (_needModelAnimBuf && !ModelAnimBuf.has_value()) {
        ModelAnimBuf = ModelAnimBuffer();
    }
#endif

    // One slot per standard uniform block the gather below walks, used or not: the counter advances for every
    // block so the indices stay stable across draws that declare different subsets
    constexpr size_t max_uniform_blocks {12};
    size_t block_offsets[max_uniform_blocks] {};
    size_t block_sizes[max_uniform_blocks] {};
    GLuint uniform_buf {};

    if (GL_HAS(uniform_buffer_object)) {
        size_t alignment {numeric_cast<size_t>(_ctx->UniformOffsetAlignment)};
        auto& scratch {_ctx->UniformScratch};
        scratch.clear();
        size_t block_index {0};

        auto gather_block {[&](bool need_buf, auto& buf, bool reset_buf) {
            FO_VERIFY_AND_THROW(block_index < max_uniform_blocks, "Too many OpenGL uniform blocks in draw");

            if (!need_buf || !buf.has_value()) {
                block_index++;
                return;
            }

            const auto& buf_value {buf.value()};
            size_t aligned_offset {(scratch.size() + alignment - 1) & ~(alignment - 1)};
            scratch.resize(aligned_offset + sizeof(buf_value));
            memory::copy(scratch.data() + aligned_offset, &buf_value, sizeof(buf_value));
            block_offsets[block_index] = aligned_offset;
            block_sizes[block_index] = sizeof(buf_value);
            block_index++;

            if (reset_buf) {
                buf.reset();
            }
        }};

        gather_block(_needProjBuf, ProjBuf, true);
        gather_block(_needMainTexBuf, MainTexBuf, true);
        gather_block(_needEggBuf, EggBuf, true);
        gather_block(_needSpriteBorderBuf, SpriteBorderBuf, true);
        gather_block(_needParticleSamplingBuf, ParticleSamplingBuf, true);
        gather_block(_needTimeBuf, TimeBuf, true);
        gather_block(_needRandomValueBuf, RandomValueBuf, true);
        gather_block(_needScriptValueBuf, ScriptValueBuf, false);
        gather_block(_needCameraBuf, CameraBuf, true);
#if FO_ENABLE_3D
        gather_block(_needModelBuf, ModelBuf, true);
        gather_block(_needModelTexBuf, ModelTexBuf, true);
        gather_block(_needModelAnimBuf, ModelAnimBuf, true);
#endif

        if (!scratch.empty()) {
            pair<GLuint, size_t> storage {UploadUniforms(_ctx, scratch)};
            uniform_buf = storage.first;
            size_t base_offset {storage.second};

            for (size_t i {0}; i < max_uniform_blocks; i++) {
                if (block_sizes[i] != 0) {
                    block_offsets[i] += base_offset;
                }
            }
        }
    }

    int32_t draw_count {numeric_cast<GLsizei>(indices_to_draw.value_or(opengl_dbuf->IndCount))};
    size_t start_offset {start_index * sizeof(vindex_t)};

    for (size_t pass {0}; pass < _passCount; pass++) {
        if (!IsPassDrawn(pass)) {
            continue;
        }

        size_t depth_slot {ResolveDepthVariantSlot(pass)};

        if (GL_HAS(uniform_buffer_object)) {
            size_t bind_block_index {0};

            auto bind_block {[&](int32_t pos) {
                size_t block_index {bind_block_index};
                bind_block_index++;

                if (block_sizes[block_index] != 0 && pos != -1) {
                    GL(glBindBufferRange(GL_UNIFORM_BUFFER, numeric_cast<GLuint>(pos), uniform_buf, numeric_cast<GLintptr>(block_offsets[block_index]), numeric_cast<GLsizeiptr>(block_sizes[block_index])));
                }
            }};

            bind_block(_posProjBuf[pass]);
            bind_block(_posMainTexBuf[pass]);
            bind_block(_posEggBuf[pass]);
            bind_block(_posSpriteBorderBuf[pass]);
            bind_block(_posParticleSamplingBuf[pass]);
            bind_block(_posTimeBuf[pass]);
            bind_block(_posRandomValueBuf[pass]);
            bind_block(_posScriptValueBuf[pass]);
            bind_block(_posCameraBuf[pass]);
#if FO_ENABLE_3D
            bind_block(_posModelBuf[pass]);
            bind_block(_posModelTexBuf[pass]);
            bind_block(_posModelAnimBuf[pass]);
#endif
        }

        GL(glUseProgram(Program[pass]));

        if (_posMainTex[pass] != -1) {
            GL(glActiveTexture(GL_TEXTURE0 + numeric_cast<GLenum>(_posMainTex[pass])));
            GL(glBindTexture(GL_TEXTURE_2D, main_tex->TexId));
            GL(glActiveTexture(GL_TEXTURE0));
        }

        if (_posIndoorMaskTex[pass] != -1) {
            nptr<const RenderTexture> indoor_tex_source {IndoorMaskTex ? IndoorMaskTex : _ctx->DummyTexture};
            FO_VERIFY_AND_THROW(indoor_tex_source, "OpenGL dummy texture is not created");
            auto indoor_tex {indoor_tex_source.dyn_cast<const OpenGL_Texture>()};
            FO_VERIFY_AND_THROW(indoor_tex, "OpenGL indoor mask texture is not of the expected backend type");
            GL(glActiveTexture(GL_TEXTURE0 + numeric_cast<GLenum>(_posIndoorMaskTex[pass])));
            GL(glBindTexture(GL_TEXTURE_2D, indoor_tex->TexId));
            GL(glActiveTexture(GL_TEXTURE0));
        }

        if (_posBackgroundTex[pass] != -1) {
            nptr<const RenderTexture> background_tex_source {BackgroundTex ? BackgroundTex : _ctx->DummyTexture};
            FO_VERIFY_AND_THROW(background_tex_source, "OpenGL dummy texture is not created");
            auto background_tex {background_tex_source.dyn_cast<const OpenGL_Texture>()};
            FO_VERIFY_AND_THROW(background_tex, "OpenGL background texture is not of the expected backend type");
            GL(glActiveTexture(GL_TEXTURE0 + numeric_cast<GLenum>(_posBackgroundTex[pass])));
            GL(glBindTexture(GL_TEXTURE_2D, background_tex->TexId));
            GL(glActiveTexture(GL_TEXTURE0));
        }

#if FO_ENABLE_3D
        if (_needAnyModelTex) {
            for (size_t i {0}; i < MODEL_MAX_TEXTURES; i++) {
                if (_posModelTex[pass][i] != -1) {
                    nptr<RenderTexture> model_tex_source {ModelTex[i] ? ModelTex[i] : _ctx->DummyTexture};
                    FO_VERIFY_AND_THROW(model_tex_source, "OpenGL dummy texture is not created");
                    auto model_tex {model_tex_source.dyn_cast<OpenGL_Texture>()};
                    FO_VERIFY_AND_THROW(model_tex, "OpenGL model texture is not of the expected backend type");
                    GL(glActiveTexture(GL_TEXTURE0 + numeric_cast<GLenum>(_posModelTex[pass][i])));
                    GL(glBindTexture(GL_TEXTURE_2D, model_tex->TexId));
                    GL(glActiveTexture(GL_TEXTURE0));
                }
            }
        }
#endif

        if (_srcBlendFunc[pass] != BlendFuncType::SrcAlpha || _destBlendFunc[pass] != BlendFuncType::InvSrcAlpha) {
            GL(glBlendFunc(ConvertBlendFunc(_srcBlendFunc[pass]), ConvertBlendFunc(_destBlendFunc[pass])));
        }
        if (_blendEquation[pass] != BlendEquationType::FuncAdd) {
            GL(glBlendEquation(ConvertBlendEquation(_blendEquation[pass])));
        }

        bool depth_write {GetDepthVariantWrite(depth_slot)};

        if (!depth_write) {
            GL(glDepthMask(GL_FALSE));
        }
        if (
#if FO_ENABLE_3D
            _usage == EffectUsage::Model ||
#endif
            _usage == EffectUsage::QuadSprite) {
            GL(glDepthFunc(ConvertDepthFuncToOpenGL(GetDepthVariantFunc(pass, depth_slot))));
        }

        if constexpr (sizeof(vindex_t) == 2) {
            GL(glDrawElements(draw_mode, draw_count, GL_UNSIGNED_SHORT, OpenGlBufferOffset(start_offset).get()));
        }
        else {
            GL(glDrawElements(draw_mode, draw_count, GL_UNSIGNED_INT, OpenGlBufferOffset(start_offset).get()));
        }

        if (_srcBlendFunc[pass] != BlendFuncType::SrcAlpha || _destBlendFunc[pass] != BlendFuncType::InvSrcAlpha) {
            GL(glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA));
        }
        if (_blendEquation[pass] != BlendEquationType::FuncAdd) {
            GL(glBlendEquation(GL_FUNC_ADD));
        }
        if (!depth_write) {
            GL(glDepthMask(GL_TRUE));
        }

        if (GL_HAS(uniform_buffer_object)) {
            size_t unbind_block_index {0};

            auto unbind_block {[&](int32_t pos) {
                size_t block_index {unbind_block_index};
                unbind_block_index++;

                if (block_sizes[block_index] != 0 && pos != -1) {
                    GL(glBindBufferBase(GL_UNIFORM_BUFFER, numeric_cast<GLuint>(pos), 0));
                }
            }};

            unbind_block(_posProjBuf[pass]);
            unbind_block(_posMainTexBuf[pass]);
            unbind_block(_posEggBuf[pass]);
            unbind_block(_posSpriteBorderBuf[pass]);
            unbind_block(_posParticleSamplingBuf[pass]);
            unbind_block(_posTimeBuf[pass]);
            unbind_block(_posRandomValueBuf[pass]);
            unbind_block(_posScriptValueBuf[pass]);
            unbind_block(_posCameraBuf[pass]);
#if FO_ENABLE_3D
            unbind_block(_posModelBuf[pass]);
            unbind_block(_posModelTexBuf[pass]);
            unbind_block(_posModelAnimBuf[pass]);
#endif
        }
    }

    GL(glUseProgram(0));

    if (opengl_dbuf->VertexArrObj != 0) {
        GL(glBindVertexArray(0));
    }
    else {
        DisableVertAtribs(_ctx, _usage);
        GL(glBindBuffer(GL_ARRAY_BUFFER, 0));
        GL(glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0));
    }

    if (DisableBlending) {
        GL(glEnable(GL_BLEND));
    }

#if FO_ENABLE_3D
    if (_usage == EffectUsage::Model) {
        GL(glDepthFunc(GL_LESS)); // Restore default depth comparison
        GL(glDisable(GL_DEPTH_TEST));
    }
#endif

    if (CullMode != CullModeType::None) {
        GL(glCullFace(GL_BACK)); // Restore the default culled face
        GL(glDisable(GL_CULL_FACE));
    }

    if (_usage == EffectUsage::QuadSprite) {
        GL(glDepthFunc(GL_LESS)); // Restore default depth comparison
        GL(glDisable(GL_DEPTH_TEST));
    }
}

FO_END_NAMESPACE

#endif
