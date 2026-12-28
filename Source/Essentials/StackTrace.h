// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "BasicCore.h"

// Script entries keep a register context instead of an eager unwind wherever native frames are walked: libunwind on Linux
// and macOS, the function tables of 64-bit Windows, the frame pointer chain of 32-bit Windows
#if (FO_LINUX || FO_MAC || FO_WINDOWS) && !FO_MEMORY_SANITIZER && !FO_THREAD_SANITIZER
#define FO_STACK_TRACE_RESUME_CONTEXT 1
#else
#define FO_STACK_TRACE_RESUME_CONTEXT 0
#endif

FO_BEGIN_NAMESPACE

namespace stack_trace
{
    inline constexpr size_t MAX_NATIVE_FRAMES {128};
#if FO_MAC
    // System libunwind uses its universal 167-word context on macOS, including native Intel and ARM64 builds
    inline constexpr size_t RESUME_CONTEXT_WORDS {167};
#else
    inline constexpr size_t RESUME_CONTEXT_WORDS {72};
#endif
    inline constexpr size_t RESOLVE_CACHE_MAX_ENTRIES {4096};

    using native_frame_address = uintptr_t;

    struct frame
    {
        enum class frame_type : uint8_t
        {
            native,
            script,
        };

        frame_type type {frame_type::native};
        std::string function {};
        std::string file {};
        uint32_t line {};
        // A frame without symbols names its module and the build identity of that module, which locate it offline
        std::string module {};
        std::string module_id {};
    };

    struct script_layer
    {
        std::vector<frame> script_frames {};
        std::array<native_frame_address, MAX_NATIVE_FRAMES> birth_native_frames {};
        uint32_t birth_native_frame_count {};
        bool birth_native_truncated {};
        // Addresses inside code the script runtime generated (JIT output), which script_frames already describe
        std::vector<native_frame_address> runtime_native_frames {};
    };

    struct data
    {
        std::array<native_frame_address, MAX_NATIVE_FRAMES> native_frames {};
        uint32_t native_frame_count {};
        bool native_truncated {};
        // The first frame is the statement that asked for the trace, shown as the function it stands in rather than as
        // the code inlined there on the way to the capture
        bool native_head_is_request {};
        std::shared_ptr<const std::vector<script_layer>> script_layers {};
    };

    struct catched_data
    {
        optional<data> origin {};
        data catched {};
    };

    // Where a native frame entered script code, kept so a report can list the native frames below that entry. With a
    // saved register context the frames are unwound only when a report asks for them
    struct resume_point
    {
#if FO_STACK_TRACE_RESUME_CONTEXT
        alignas(16) std::array<uint64_t, RESUME_CONTEXT_WORDS> context {};
#else
        std::array<native_frame_address, MAX_NATIVE_FRAMES> frames {};
        uint32_t frame_count {};
        bool truncated {};
#endif
    };

    // A provider appends its layers innermost first and may inspect the native frames already captured for the same trace
    using script_provider = std::function<void(const data& st, std::vector<script_layer>& out_layers)>;

    void set_script_provider(std::string_view name, script_provider provider) noexcept;
    [[nodiscard]] auto has_script_provider(std::string_view name) noexcept -> bool;
    [[nodiscard]] auto get() noexcept -> data;
    // The stack of a crash: a POSIX signal's ucontext_t, or a Windows exception CONTEXT and the thread that raised it
    // when the walk runs on another one. The faulting instruction is the first frame
    [[nodiscard]] auto get_from_context(const void* os_context, void* os_thread) noexcept -> data;
    void add_unwound_script_frames(data& st, script_layer layer);
    void splice_caught_script_frames(data& st, script_layer layer);
    // Starts at the caller and leaves out the next skip frames; every frame but a faulting one is recorded at its call
    void capture_native_frames(std::array<native_frame_address, MAX_NATIVE_FRAMES>& out_frames, uint32_t& out_count, bool& out_truncated, uint32_t skip = 0) noexcept;
    void capture_native_frames_from_context(const void* os_context, void* os_thread, std::array<native_frame_address, MAX_NATIVE_FRAMES>& out_frames, uint32_t& out_count, bool& out_truncated) noexcept;
    // Records the registers of the calling frame, which must stay active until the point is resolved
#if FO_STACK_TRACE_RESUME_CONTEXT && FO_MAC
    extern "C" int save_resume_point(resume_point* point) noexcept __asm__("_unw_getcontext");
#elif FO_STACK_TRACE_RESUME_CONTEXT && !FO_WINDOWS
    extern "C" int save_resume_point(resume_point* point) noexcept __asm__("unw_getcontext");
#else
    [[nodiscard]] auto save_resume_point(resume_point* point) noexcept -> int;
#endif
    void resolve_resume_point(const resume_point& point, std::array<native_frame_address, MAX_NATIVE_FRAMES>& out_frames, uint32_t& out_count, bool& out_truncated) noexcept;
    void clear_resolved_cache() noexcept;
    [[nodiscard]] auto get_resolved_cache_size() noexcept -> size_t;
    [[nodiscard]] auto resolve(const data& st) -> std::vector<frame>;
    [[nodiscard]] auto get_entry(uint32_t deep) noexcept -> std::optional<frame>;
    // Whether the calling module resolves its own code to functions; a stripped build reports module offsets instead
    [[nodiscard]] auto has_own_symbols() noexcept -> bool;
    // The build identity of the calling module, as the "Modules:" table names it. Empty outside Linux and Windows, in a
    // Windows build without debug information, and under the memory and thread sanitizers
    [[nodiscard]] auto get_own_module_id() noexcept -> std::string;
    // The "Modules:" table that follows a trace: each module a frame without symbols points into, once, with its build identity
    [[nodiscard]] auto format_modules(const std::vector<frame>& frames) -> std::string;
    auto format(const data& st) -> std::string;
    auto format(const catched_data& st) -> std::string;
}

FO_END_NAMESPACE
