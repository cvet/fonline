// FOnline Engine
// SPDX-License-Identifier: MIT

#include "AngelScriptContext.h"

#if FO_ANGELSCRIPT_SCRIPTING

#include "AngelScriptBackend.h"
#include "AngelScriptHelpers.h"

#include <angelscript.h>
#include <preprocessor.h>

#if FO_TRACE_CATEGORY_ENABLED(Script)
#include <as_context.h> // For AngelScript::asCContext::BeginScriptCall / EndScriptCall hooks
#endif

#include "WinApiUndef.inc" // Remove garbage from includes above

FO_BEGIN_NAMESPACE

static constexpr timespan ACTIVE_CONTEXT_RESUME_RETRY_DELAY {std::chrono::milliseconds {1}};
// A resumed call can start the next one and so on without end, so the text of an outer stack keeps its innermost frames only
static constexpr size_t MAX_OUTER_SCRIPT_FRAMES {32};

static void DetachFromOuterContexts(ptr<AngelScript::asIScriptContext> ctx, ptr<AngelScriptContextExtendedData> ctx_ext) noexcept;
static auto BuildScriptFrameForContext(ptr<AngelScript::asIScriptContext> ctx, uint32_t stack_level) noexcept -> optional<stack_trace::frame>;
static void VisitScriptStackLayers(nptr<AngelScript::asIScriptContext> ctx, size_t max_frames, FO_LTA_NO_SCRIPTS const function<void(stack_trace::script_layer&)>& visitor);
static void CollectScriptStackLayers(const stack_trace::data& st, std::vector<stack_trace::script_layer>& out_layers) noexcept;

static auto IsSameScriptContext(ptr<const AngelScript::asIScriptContext> lhs, ptr<const AngelScript::asIScriptContext> rhs) noexcept -> bool
{
    return lhs == rhs;
}

class AngelScriptStackTraceInstaller
{
public:
    AngelScriptStackTraceInstaller() noexcept { stack_trace::set_script_provider("AngelScript", &CollectScriptStackLayers); }
};
FO_GLOBAL_DATA(AngelScriptStackTraceInstaller, AngelScriptStackTraceInstall);

static void AngelScriptTranslateAppException(AngelScript::asIScriptContext* raw_ctx, void* param) noexcept;
static void AngelScriptException(AngelScript::asIScriptContext* raw_ctx, void* param);

#if FO_TRACE_CATEGORY_ENABLED(Script)
struct AngelScriptTracyCallEntry
{
    static constexpr size_t FUNC_BUF_SIZE {64};
    static constexpr size_t FILE_BUF_SIZE {128};

    array<char, FUNC_BUF_SIZE> FuncBuf {};
    size_t FuncBufLen {};
    array<char, FILE_BUF_SIZE> FileBuf {};
    size_t FileBufLen {};
    uint32_t Line {};
};

struct AngelScriptTracyData
{
    mutex CacheLocker {};
    unordered_map<size_t, AngelScriptTracyCallEntry> CacheEntries FO_TSA_GUARDED_BY(CacheLocker) {};
};
FO_GLOBAL_DATA(AngelScriptTracyData, AngelScriptTracy);

static void AngelScriptBeginCall(AngelScript::asIScriptContext* raw_ctx, AngelScript::asIScriptFunction* raw_func);
static void AngelScriptEndCall(AngelScript::asIScriptContext* raw_ctx) noexcept;
#endif

static void CleanupScriptContextExtendedData(ptr<AngelScriptContextExtendedData> ctx_ext) noexcept
{
    auto owned_ctx_ext {adopt_unique_ptr(ctx_ext)};
    ignore_unused(owned_ctx_ext);
}

static void CleanupScriptContext(AngelScript::asIScriptContext* raw_ctx)
{
    FO_VERIFY_AND_THROW(raw_ctx != nullptr, "Missing script execution context");
    auto ctx {make_ptr(raw_ctx)};
    auto ctx_ext {GetAngelScriptContextData(ctx)};

    if (ctx_ext) {
        CleanupScriptContextExtendedData(ctx_ext);
    }
}

auto GetAngelScriptContextData(ptr<AngelScript::asIScriptContext> ctx) -> nptr<AngelScriptContextExtendedData>
{
    return cast_from_void<AngelScriptContextExtendedData*>(ctx->GetUserData());
}

auto GetAngelScriptContextData(ptr<const AngelScript::asIScriptContext> ctx) -> nptr<const AngelScriptContextExtendedData>
{
    return cast_from_void<const AngelScriptContextExtendedData*>(ctx->GetUserData());
}

auto GetAngelScriptContextData(nptr<AngelScript::asIScriptContext> ctx) -> nptr<AngelScriptContextExtendedData>
{
    if (!ctx) {
        return nullptr;
    }

    ptr<AngelScript::asIScriptContext> checked_ctx {ctx};
    return GetAngelScriptContextData(checked_ctx);
}

auto GetAngelScriptContextData(nptr<const AngelScript::asIScriptContext> ctx) -> nptr<const AngelScriptContextExtendedData>
{
    if (!ctx) {
        return nullptr;
    }

    ptr<const AngelScript::asIScriptContext> checked_ctx {ctx};
    return GetAngelScriptContextData(checked_ctx);
}

auto ExecuteNestedScriptCall(ptr<AngelScript::asIScriptContext> ctx) -> int32_t
{
    // The library runs contexts of its own too, and those have no extended data
    auto ctx_ext {GetAngelScriptContextData(ctx)};
    std::exception_ptr outer_exception {ctx_ext ? std::exchange(ctx_ext->Exception, {}) : std::exception_ptr {}};

    int32_t exec_result {ctx->Execute()};

    std::exception_ptr exception {ctx_ext ? std::exchange(ctx_ext->Exception, std::move(outer_exception)) : std::exception_ptr {}};

    if (exec_result == AngelScript::asEXECUTION_EXCEPTION) {
        try {
            if (exception) {
                std::rethrow_exception(exception);
            }

            throw ScriptCoreException(ctx->GetExceptionString());
        }
        catch (const std::exception& ex) {
            exceptions::report_and_continue(ex);
        }
        catch (...) {
            FO_UNKNOWN_EXCEPTION();
        }
    }

    return exec_result;
}

AngelScriptContextManager::AngelScriptContextManager(ptr<AngelScript::asIScriptEngine> as_engine, ptr<BaseEngine> engine, timespan overrun_timeout, function<void(string_view, string_view, string_view, optional<uint32_t>, string_view)> debugger_stop_callback) :
    _asEngine {as_engine},
    _engine {engine},
    _overrunTimeout {overrun_timeout},
    _debuggerStopCallback {std::move(debugger_stop_callback)}
{
    _asEngine->SetContextUserDataCleanupCallback(CleanupScriptContext);

    FO_AS_VERIFY(_asEngine->SetTranslateAppExceptionCallback(asFUNCTION(AngelScriptTranslateAppException), nullptr, AngelScript::asCALL_CDECL));
}

AngelScriptContextManager::~AngelScriptContextManager()
{
    auto cleanup_context {[](ptr<AngelScript::asIScriptContext> ctx) {
        safe_call([&] {
            auto state {ctx->GetState()};

            if (state == AngelScript::asEXECUTION_ACTIVE || state == AngelScript::asEXECUTION_SUSPENDED) {
                ctx->Abort();
                state = ctx->GetState();
            }

            if (state != AngelScript::asEXECUTION_UNINITIALIZED) {
                ctx->Unprepare();
            }
        });
    }};

    // Cleaning a context may run script destructors, which ask the pool for contexts, so its lock is free meanwhile
    vector<refcount_ptr<AngelScript::asIScriptContext>> contexts {};

    {
        scoped_lock lock {_poolLocker};

        contexts = _busyContexts;
        contexts.insert(contexts.end(), _freeContexts.begin(), _freeContexts.end());
    }

    for (auto& ctx : contexts) {
        cleanup_context(ctx);
    }
}

void AngelScriptContextManager::CreateContext()
{
    FO_TRACE_ZONE(Script);

    nptr<AngelScript::asIScriptContext> ctx {_asEngine->CreateContext()};
    FO_VERIFY_AND_THROW(ctx, "Missing script execution context");
    _freeContexts.emplace_back(refcount_ptr<AngelScript::asIScriptContext>::from_adopted_ref(ctx.get()));
    auto ctx_ptr {_freeContexts.back().as_ptr()};

    auto ctx_ext {safe_alloc::make_unique<AngelScriptContextExtendedData>()};
#if FO_TRACE_CATEGORY_ENABLED(Script)
    ctx_ext->TracyStackTrace.reserve(128);
    ctx_ext->TracyZones.reserve(128);
#endif
    auto released_ctx_ext {ctx_ext.release()};
    ctx_ptr->SetUserData(released_ctx_ext.void_cast());

#if FO_TRACE_CATEGORY_ENABLED(Script)
    auto ctx_impl {ctx_ptr.dyn_cast<AngelScript::asCContext>()};
    FO_VERIFY_AND_THROW(ctx_impl, "Script context implementation cast failed");
    ctx_impl->BeginScriptCall = AngelScriptBeginCall;
    ctx_impl->EndScriptCall = AngelScriptEndCall;
#endif

    FO_AS_VERIFY(ctx_ptr->SetExceptionCallback(asFUNCTION(AngelScriptException), nullptr, AngelScript::asCALL_CDECL));

    if (_contextSetupCallback) {
        _contextSetupCallback(ctx_ptr, AngelScriptContextSetupReason::Create);
    }
}

static void EnsureAngelScriptThreadStorageReleasedOnExit() noexcept
{
    class ThreadStorageGuard
    {
    public:
        ~ThreadStorageGuard() noexcept { AngelScript::asThreadCleanup(); }
    };

    static thread_local ThreadStorageGuard guard {};
    ignore_unused(guard);
}

auto AngelScriptContextManager::RequestContext() -> ptr<AngelScript::asIScriptContext>
{
    EnsureAngelScriptThreadStorageReleasedOnExit();

    scoped_lock lock {_poolLocker};

    if (_freeContexts.empty()) {
        CreateContext();
    }

    auto ctx {_freeContexts.back()};
    auto ctx_ptr {ctx.as_ptr()};
    auto ctx_ext {GetAngelScriptContextData(ctx_ptr)};
    FO_VERIFY_AND_THROW(ctx_ext, "Missing extended script execution context");

    _freeContexts.pop_back();
    vec_add_unique_value(_busyContexts, ctx);

    auto restore_to_free {scope_fail([&]() FO_TSA_REQUIRES(_poolLocker) noexcept {
        vec_remove_unique_value(_busyContexts, ctx);
        vec_add_unique_value(_freeContexts, ctx);
    })};

    ctx_ext->Generation++;

    auto parent_ctx {make_nptr(AngelScript::asGetActiveContext())};
    auto parent_ctx_ext {parent_ctx ? GetAngelScriptContextData(parent_ctx) : nullptr};
    nptr<AngelScript::asIScriptContext> root_ctx {parent_ctx};

    if (parent_ctx_ext) {
        root_ctx = parent_ctx_ext->Root;
    }

    ctx_ext->Parent = parent_ctx;
    ctx_ext->Root = root_ctx;

    if (!ctx_ext->Root) {
        ctx_ext->Root = ctx.get();
    }

    ctx_ext->ExceptionCount = 0;
    ctx_ext->Exception = {};
    ctx_ext->ExecutionSuspended.store(false);

    stack_trace::capture_native_frames(ctx_ext->BirthNativeFrames, ctx_ext->BirthNativeFrameCount, ctx_ext->BirthNativeTruncated, 1);

    if (_contextSetupCallback) {
        _contextSetupCallback(ctx, AngelScriptContextSetupReason::Request);
    }

    return ctx_ptr;
}

auto AngelScriptContextManager::GetDiagnostics() const -> Diagnostics
{
    scoped_lock lock {_poolLocker};

    Diagnostics diagnostics {};
    diagnostics.FreeContexts = _freeContexts.size();
    diagnostics.BusyContexts = _busyContexts.size();

    for (const auto& ctx : _busyContexts) {
        auto ctx_ext {GetAngelScriptContextData(ctx.as_ptr())};
        FO_VERIFY_AND_THROW(ctx_ext, "Missing extended script execution context");

        bool suspended {ctx_ext->ExecutionSuspended.load()};

        if (suspended) {
            diagnostics.SuspendedContexts++;
        }

        bool active {ctx_ext->ExecutionActive.load()};

        if (active) {
            diagnostics.ActiveContexts++;
        }
        if (!suspended && !active) {
            diagnostics.OtherBusyContexts++;
        }
    }

    return diagnostics;
}

void AngelScriptContextManager::ReturnContext(ptr<AngelScript::asIScriptContext> ctx, uint64_t expected_generation) noexcept
{
    try {
        function<void(bool)> completion {};
        nptr<AngelScriptContextExtendedData> ctx_ext {};
        bool success {false};

        {
            scoped_lock lock {_poolLocker};

            auto it {std::ranges::find_if(_busyContexts, [ctx](const auto& busy) { return IsSameScriptContext(busy, ctx); })};

            if (it == _busyContexts.end()) {
                return;
            }

            ctx_ext = GetAngelScriptContextData(ctx.as_ptr());
            FO_VERIFY_AND_THROW(ctx_ext, "Missing extended script execution context");

            if (ctx_ext->Generation.load() != expected_generation) {
                return;
            }

            if (ctx_ext->ExecutionActive.load()) {
                return;
            }

            AngelScript::asEContextState state {ctx->GetState()};

            if (state == AngelScript::asEXECUTION_SUSPENDED || state == AngelScript::asEXECUTION_ACTIVE) {
                return;
            }

            // The reserved context belongs to this function alone until it is back in the pool
            ctx_ext->ExecutionActive.store(true);
            success = state == AngelScript::asEXECUTION_FINISHED;
        }

        ptr<AngelScriptContextExtendedData> reserved_ext {ctx_ext};
        auto unreserve_on_failure {scope_fail([reserved_ext]() mutable noexcept { reserved_ext->ExecutionActive.store(false); })};

        // This releases the objects of the call, and what their script destructors call asks the pool for contexts
        FO_AS_VERIFY(ctx->Unprepare());

        {
            scoped_lock lock {_poolLocker};

            auto ctx_holder {refcount_ptr<AngelScript::asIScriptContext>::from_addref(ctx.get())};

            if (_contextSetupCallback) {
                _contextSetupCallback(ctx_holder, AngelScriptContextSetupReason::Return);
            }

            // No other context links here: a call made from this one has returned its context or cut its links by now
            reserved_ext->Parent = nullptr;
            reserved_ext->Root = nullptr;
            reserved_ext->OuterScriptFrames.clear();
            reserved_ext->Exception = {};
            reserved_ext->ExecutionSuspended.store(false);
            reserved_ext->BirthNativeFrameCount = 0;
            reserved_ext->BirthNativeTruncated = false;
            reserved_ext->ExecutionActive.store(false);

            // Single atomic busy->free move; reserve first so the add cannot half-complete
            vec_remove_unique_value(_busyContexts, ctx_holder);
            vec_add_unique_value(_freeContexts, ctx_holder);
            completion = std::move(reserved_ext->Completion);
        }

        if (completion) {
            completion(success);
        }
    }
    catch (const std::exception& ex) {
        exceptions::report_and_continue(ex);
    }
}

auto AngelScriptContextManager::PrepareContext(ptr<AngelScript::asIScriptFunction> func) -> ptr<AngelScript::asIScriptContext>
{
    FO_TRACE_ZONE(Script);

    auto ctx {RequestContext()};
    uint64_t ctx_generation {GetContextGeneration(ctx)};
    int32_t as_result {ctx->Prepare(func.get())};

    if (as_result < 0) {
        ReturnContext(ctx, ctx_generation);
        throw ScriptCallException("Can't prepare context", func->GetName(), as_result);
    }

    return ctx;
}

auto AngelScriptContextManager::GetContextGeneration(ptr<AngelScript::asIScriptContext> ctx) const noexcept -> uint64_t
{
    auto ctx_ext {GetAngelScriptContextData(ctx)};

    if (!ctx_ext) {
        return 0;
    }

    return ctx_ext->Generation.load();
}

void AngelScriptContextManager::SetContextSetupCallback(function<void(ptr<AngelScript::asIScriptContext>, AngelScriptContextSetupReason)> context_setup_callback)
{
    _contextSetupCallback = std::move(context_setup_callback);
}

auto AngelScriptContextManager::RunContext(ptr<AngelScript::asIScriptContext> ctx, bool can_suspend, bool execution_reserved) -> bool
{
    FO_TRACE_ZONE(Script);

    auto ctx_ext {GetAngelScriptContextData(ctx)};
    FO_VERIFY_AND_THROW(ctx_ext, "Missing extended script execution context");

    if (execution_reserved) {
        bool active {ctx_ext->ExecutionActive.load()};
        FO_VERIFY_AND_THROW(active, "Script execution context is not reserved");
    }
    else {
        bool already_active {ctx_ext->ExecutionActive.exchange(true)};
        FO_VERIFY_AND_THROW(!already_active, "Already active is already set");
    }

    auto execution_active_guard {scope_exit([ctx_ext]() mutable noexcept { ctx_ext->ExecutionActive.store(false); })};
    ctx_ext->ExecutionSuspended.store(false);

    int32_t exec_result {0};

    {
#if FO_TRACE_CATEGORY_ENABLED(Script)
        FO_VERIFY_AND_THROW(!ctx_ext->TracyExecutionActive, "Tracy script execution scope is already active");
        FO_VERIFY_AND_THROW(!ctx_ext->TracyExecutionCalls, "Tracy script execution call depth is not zero");
        ctx_ext->TracyExecutionActive = true;

        if (ctx->GetState() == AngelScript::asEXECUTION_SUSPENDED) {
            for (nptr<const AngelScriptTracyCallEntry> entry : ctx_ext->TracyStackTrace) {
                FO_VERIFY_AND_THROW(entry, "Missing Tracy call stack entry");

                ctx_ext->TracyExecutionCalls++;
                const auto tracy_srcloc {___tracy_alloc_srcloc(entry->Line, entry->FileBuf.data(), entry->FileBufLen, entry->FuncBuf.data(), entry->FuncBufLen, 0)};
                const auto tracy_zone {___tracy_emit_zone_begin_alloc(tracy_srcloc, 1)};
                ctx_ext->TracyZones.emplace_back(tracy_zone);
            }
        }

        auto tracy_after_execution {scope_exit([&]() noexcept {
            ctx_ext->TracyExecutionActive = false;

            while (ctx_ext->TracyExecutionCalls > 0) {
                ctx_ext->TracyExecutionCalls--;
                ___tracy_emit_zone_end(ctx_ext->TracyZones.back());
                ctx_ext->TracyZones.pop_back();
            }

            if (ctx->GetState() != AngelScript::asEXECUTION_SUSPENDED) {
                ctx_ext->TracyStackTrace.clear();
            }
        })};
#endif

        time_meter execution_time {time_meter()};

        auto execute_context {[&exec_result, &ctx] {
            try {
                exec_result = ctx->Execute();
            }
            catch (const std::exception& ex) {
                exceptions::report_and_continue(ex);
                ctx->SetException(ex.what());
                exec_result = AngelScript::asEXECUTION_EXCEPTION;
            }
        }};

        timespan lock_wait_duration {_engine->RunScriptContext(execute_context)};

        if (_overrunTimeout && !is_run_in_debugger() && !_engine->IsStartingUp()) {
            timespan total_duration {execution_time.get_duration()};
            if constexpr (!FO_DEBUG) {
                timespan execution_duration {total_duration >= lock_wait_duration ? total_duration - lock_wait_duration : timespan::zero};

                // The entry is named only for a real overrun: resolving every call would cost more than it reports
                if (execution_duration >= _overrunTimeout || lock_wait_duration >= _overrunTimeout) {
                    string func_decl {ctx->GetFunction()->GetDeclaration(true, true)};

                    _engine->ReportScriptOverrun(func_decl, execution_duration, lock_wait_duration, total_duration, _overrunTimeout);
                }
            }
        }
    }

    if (exec_result == AngelScript::asEXECUTION_SUSPENDED) {
        if (!can_suspend) {
            ctx->Abort();
            throw ScriptCallException("Can't yield current routine");
        }

        // Another thread may resume the call as soon as it stops being active here, so the links go before that
        DetachFromOuterContexts(ctx, ctx_ext);
        ctx_ext->ExecutionSuspended.store(true);
        return false;
    }

    if (exec_result != AngelScript::asEXECUTION_FINISHED) {
        if (exec_result == AngelScript::asEXECUTION_EXCEPTION) {
            string ex_string {ctx->GetExceptionString()};
            auto exc_ctx_ext {GetAngelScriptContextData(ctx)};
            FO_VERIFY_AND_THROW(exc_ctx_ext, "Missing extended script execution context");
            auto ex {exc_ctx_ext->Exception};

            if (_debuggerStopCallback) {
                string source_path {};
                optional<uint32_t> source_line {};
                string function_name {};

                if (auto ex_func {ctx->GetExceptionFunction()}; ex_func) {
                    function_name = ex_func->GetName();
                }

                if (int32_t ex_line {ctx->GetExceptionLineNumber()}; ex_line != 0) {
                    auto lnt {cast_from_void<const Preprocessor::LineNumberTranslator*>(ctx->GetEngine()->GetUserData(5))};
                    string_view ex_orig_file {static_cast<string_view>(Preprocessor::ResolveOriginalFile(numeric_cast<uint32_t>(ex_line), lnt.get()))};
                    auto ex_orig_line {Preprocessor::ResolveOriginalLine(numeric_cast<uint32_t>(ex_line), lnt.get())};

                    source_path = string {ex_orig_file};

                    if (ex_orig_line != 0) {
                        source_line = numeric_cast<uint32_t>(ex_orig_line - 1);
                    }
                }

                _debuggerStopCallback("exception", ex_string, source_path, source_line, function_name);
            }

            ctx->Abort();

            if (ex) {
                std::rethrow_exception(ex);
            }
            else {
                throw ScriptCallException(ex_string);
            }
        }

        if (exec_result == AngelScript::asEXECUTION_ABORTED) {
            if (_debuggerStopCallback) {
                _debuggerStopCallback("aborted", "Execution of script aborted", "", std::nullopt, "");
            }

            throw ScriptCallException("Execution of script aborted");
        }

        if (_debuggerStopCallback) {
            _debuggerStopCallback("error", strex("Context execution error: {}", exec_result).str(), "", std::nullopt, "");
        }

        ctx->Abort();
        throw ScriptCallException("Context execution error", exec_result);
    }

    return true;
}

void AngelScriptContextManager::SuspendScriptContext(ptr<AngelScript::asIScriptContext> ctx, nanotime time)
{
    // Whoever compares or destroys an object goes on at once, on the same context or on one that is not from the pool
    if (ctx->IsNested() || !GetAngelScriptContextData(ctx)) {
        throw ScriptCallException("Can't yield in a comparison or a destructor");
    }

    FO_VERIFY_AND_THROW(_delayedScheduler, "Missing required delayed scheduler");

    nanotime now {GetGameEngine(_asEngine)->GameTime.GetFrameTime()};
    timespan delay {time > now ? time - now : timespan::zero};
    uint64_t ctx_generation {GetContextGeneration(ctx)};

    // The scheduler may refuse, and then the call goes on. A resume that comes before the suspension waits for it
    _delayedScheduler(delay, [this, ctx, ctx_generation]() { ResumeSpecificContext(ctx, ctx_generation); });

    if (ctx->GetState() != AngelScript::asEXECUTION_SUSPENDED) {
        ctx->Suspend();
    }
}

void AngelScriptContextManager::ResumeSpecificContext(ptr<AngelScript::asIScriptContext> ctx, uint64_t expected_generation)
{
    FO_TRACE_ZONE(Script);

    // This thread may never request a context, so the cleanup of the storage that the library keeps for it is registered here too
    EnsureAngelScriptThreadStorageReleasedOnExit();

    {
        scoped_lock lock {_poolLocker};

        auto it {std::ranges::find_if(_busyContexts, [ctx](const auto& busy) { return IsSameScriptContext(busy, ctx); })};

        if (it == _busyContexts.end()) {
            return;
        }

        auto ctx_ext {GetAngelScriptContextData(ctx.as_ptr())};
        FO_STRONG_ASSERT(ctx_ext, "Missing extended script execution context");

        // A call that asked for the resume and could not yield has ended, and its context may serve another call already
        if (ctx_ext->Generation.load() != expected_generation) {
            return;
        }

        if (ctx_ext->ExecutionActive.exchange(true)) {
            FO_STRONG_ASSERT(_delayedScheduler, "Missing required delayed scheduler");

            _delayedScheduler(ACTIVE_CONTEXT_RESUME_RETRY_DELAY, [this, ctx, expected_generation]() { ResumeSpecificContext(ctx, expected_generation); });
            return;
        }

        if (ctx->GetState() != AngelScript::asEXECUTION_SUSPENDED) {
            ctx_ext->ExecutionActive.store(false);
            return;
        }
    }

    // The call stands on the native stack of this thread from now on, not on that of the thread that made it
    auto resumed_ext {GetAngelScriptContextData(ctx)};
    FO_STRONG_ASSERT(resumed_ext, "Missing extended script execution context");
    stack_trace::capture_native_frames(resumed_ext->BirthNativeFrames, resumed_ext->BirthNativeFrameCount, resumed_ext->BirthNativeTruncated);

    try {
        auto return_ctx {scope_exit([&]() noexcept { ReturnContext(ctx, expected_generation); })};
        RunContext(ctx, true, true);
    }
    catch (const std::exception& ex) {
        exceptions::report_and_continue(ex);
    }
}

static void DetachFromOuterContexts(ptr<AngelScript::asIScriptContext> ctx, ptr<AngelScriptContextExtendedData> ctx_ext) noexcept
{
    // A call that was resumed before has no links anymore and keeps the text of its first suspension
    if (!ctx_ext->Parent) {
        return;
    }

    try {
        VisitScriptStackLayers(ctx_ext->Parent, MAX_OUTER_SCRIPT_FRAMES, [&ctx_ext](stack_trace::script_layer& layer) {
            for (auto& frame : layer.script_frames) {
                ctx_ext->OuterScriptFrames.emplace_back(std::move(frame));
            }
        });
    }
    catch (...) {
        break_into_debugger();
    }

    ctx_ext->Parent = nullptr;
    ctx_ext->Root = ctx;
}

static auto BuildScriptFrameForContext(ptr<AngelScript::asIScriptContext> ctx, uint32_t stack_level) noexcept -> optional<stack_trace::frame>
{
    try {
        auto as_stack_level {numeric_cast<AngelScript::asUINT>(stack_level)};
        nptr<const AngelScript::asIScriptFunction> func {ctx->GetFunction(as_stack_level)};

        if (!func) {
            return std::nullopt;
        }

        int32_t ctx_line {ctx->GetLineNumber(as_stack_level)};
        auto lnt {cast_from_void<const Preprocessor::LineNumberTranslator*>(ctx->GetEngine()->GetUserData(5))};

        stack_trace::frame frame {};
        frame.type = stack_trace::frame::frame_type::script;

        if (auto decl {make_nptr(func->GetDeclaration(true))}; decl) {
            frame.function = decl.get();
        }
        else if (auto name {make_nptr(func->GetName())}; name) {
            frame.function = name.get();
        }

        if (ctx_line != 0 && lnt) {
            frame.file = Preprocessor::ResolveOriginalFile(numeric_cast<uint32_t>(ctx_line), lnt.get());
            frame.line = numeric_cast<uint32_t>(Preprocessor::ResolveOriginalLine(numeric_cast<uint32_t>(ctx_line), lnt.get()));
        }
        else {
            frame.line = ctx_line > 0 ? numeric_cast<uint32_t>(ctx_line) : 0u;
        }

        return frame;
    }
    catch (...) {
        return std::nullopt;
    }
}

static void VisitScriptStackLayers(nptr<AngelScript::asIScriptContext> ctx, size_t max_frames, const function<void(stack_trace::script_layer&)>& visitor)
{
    size_t frames_left {max_frames};

    while (ctx && frames_left != 0) {
        auto ctx_ext {GetAngelScriptContextData(ctx.as_ptr())};

        stack_trace::script_layer layer {};
        size_t frames_count {std::min(numeric_cast<size_t>(ctx->GetCallstackSize()), frames_left)};
        layer.script_frames.reserve(frames_count);
        frames_left -= frames_count;

        for (size_t i {0}; i < frames_count; i++) {
            if (auto frame {BuildScriptFrameForContext(ctx, numeric_cast<uint32_t>(i))}; frame.has_value()) {
                layer.script_frames.emplace_back(std::move(*frame));
            }
        }

        if (ctx_ext) {
            layer.birth_native_frames = ctx_ext->BirthNativeFrames;
            layer.birth_native_frame_count = ctx_ext->BirthNativeFrameCount;
            layer.birth_native_truncated = ctx_ext->BirthNativeTruncated;
        }

        if (!layer.script_frames.empty() || layer.birth_native_frame_count != 0) {
            visitor(layer);
        }

        // The outer stack of a resumed call has no native frames of its own here, so its text comes right after the call
        if (ctx_ext && !ctx_ext->OuterScriptFrames.empty() && frames_left != 0) {
            const_span<stack_trace::frame> outer_frames {ctx_ext->OuterScriptFrames};
            outer_frames = outer_frames.first(std::min(outer_frames.size(), frames_left));
            frames_left -= outer_frames.size();

            stack_trace::script_layer outer_layer {};
            outer_layer.script_frames.assign(outer_frames.begin(), outer_frames.end());
            visitor(outer_layer);
        }

        if (ctx_ext) {
            ctx = ctx_ext->Parent;
        }
        else {
            ctx = nullptr;
        }
    }
}

static void CollectScriptStackLayers(const stack_trace::data& st, std::vector<stack_trace::script_layer>& out_layers) noexcept
{
    ignore_unused(st);

    try {
        // asGetActiveContext lazily allocates AngelScript TLS even on stack-trace-only threads.
        // Register cleanup before the first access
        EnsureAngelScriptThreadStorageReleasedOnExit();

        VisitScriptStackLayers(AngelScript::asGetActiveContext(), std::numeric_limits<size_t>::max(), [&out_layers](stack_trace::script_layer& layer) { out_layers.emplace_back(std::move(layer)); });
    }
    catch (...) {
        break_into_debugger();
    }
}

// AngelScript calls this from inside its own catch block to let the host capture the in-flight application exception
static void AngelScriptTranslateAppException(AngelScript::asIScriptContext* raw_ctx, void* param) noexcept
{
    ignore_unused(param);

    auto ctx {make_nptr(raw_ctx)};
    FO_VERIFY_AND_CONTINUE(ctx, "Missing script execution context");

    // A context without extended data is not ours (AngelScript runs internal contexts of its own, for example
    // while a module exit destroys global properties), so only the text of the exception stays
    auto ctx_ext {GetAngelScriptContextData(ctx)};

    if (ctx_ext) {
        ctx_ext->Exception = std::current_exception();
        return;
    }

    try {
        throw;
    }
    catch (const std::exception& ex) {
        ctx->SetException(ex.what());
    }
    catch (...) {
        // The library sets a text of its own
    }
}

static void AngelScriptException(AngelScript::asIScriptContext* raw_ctx, void* param)
{
    ignore_unused(param);

    FO_VERIFY_AND_THROW(raw_ctx != nullptr, "Missing script execution context");
    auto ctx {make_ptr(raw_ctx)};

    // Count exceptions
    ptr<AngelScript::asIScriptEngine> as_engine {ctx->GetEngine()};
    auto backend {GetScriptBackend(as_engine)};
    backend->IncreaseExceptionCounter();

    auto ctx_ext {GetAngelScriptContextData(ctx)};
    FO_VERIFY_AND_THROW(ctx_ext, "Missing extended script execution context");

    // Every call around counts the exception too, up to a context that AngelScript runs on its own
    for (nptr<AngelScriptContextExtendedData> it {ctx_ext}; it; it = GetAngelScriptContextData(it->Parent)) {
        it->ExceptionCount++;
    }

    std::exception_ptr& ex {ctx_ext->Exception};

    if (ex) {
        return;
    }

    // Capture the script call stack as it stands right now
    ex = std::make_exception_ptr(ScriptCoreException(ctx->GetExceptionString()));
}

#if FO_TRACE_CATEGORY_ENABLED(Script)
static void AngelScriptBeginCall(AngelScript::asIScriptContext* raw_ctx, AngelScript::asIScriptFunction* raw_func)
{
    FO_VERIFY_AND_THROW(raw_ctx != nullptr, "Missing script execution context");
    auto ctx {make_ptr(raw_ctx)};
    FO_VERIFY_AND_THROW(raw_func != nullptr, "Missing called script function");
    auto func {make_ptr(raw_func)};
    auto ctx_ext {GetAngelScriptContextData(ctx)};

    if (!ctx_ext || !ctx_ext->TracyExecutionActive) {
        return;
    }

    nptr<AngelScriptTracyCallEntry> entry {};
    const auto func_key {std::bit_cast<size_t>(func.get())};

    {
        scoped_lock lock {AngelScriptTracy->CacheLocker};

        if (const auto it {AngelScriptTracy->CacheEntries.find(func_key)}; it != AngelScriptTracy->CacheEntries.end()) {
            entry = &it->second;
        }
    }

    if (!entry) {
        const int32_t ctx_line {ctx->GetLineNumber()};
        ptr<AngelScript::asIScriptEngine> as_engine {ctx->GetEngine()};
        auto lnt {cast_from_void<const Preprocessor::LineNumberTranslator*>(as_engine->GetUserData(5))};
        const string_view orig_file {static_cast<string_view>(Preprocessor::ResolveOriginalFile(ctx_line, lnt.get()))};
        const auto orig_line {numeric_cast<uint32_t>(Preprocessor::ResolveOriginalLine(ctx_line, lnt.get()))};
        const nptr<const char> func_decl {func->GetDeclaration(true)};

        scoped_lock lock {AngelScriptTracy->CacheLocker};

        entry = &AngelScriptTracy->CacheEntries.emplace(func_key, AngelScriptTracyCallEntry {}).first->second;

        const auto safe_copy {[](auto& to, size_t& len, string_view from) {
            len = std::min(from.length(), to.size() - 1);
            memory::copy(to.data(), from.data(), len);
            to[len] = 0;
        }};

        safe_copy(entry->FuncBuf, entry->FuncBufLen, func_decl ? string_view {func_decl.get()} : string_view {});
        safe_copy(entry->FileBuf, entry->FileBufLen, orig_file);
        entry->Line = orig_line;
    }

    ctx_ext->TracyExecutionCalls++;
    ctx_ext->TracyStackTrace.emplace_back(entry);

    const auto tracy_srcloc {___tracy_alloc_srcloc(entry->Line, entry->FileBuf.data(), entry->FileBufLen, entry->FuncBuf.data(), entry->FuncBufLen, 0)};
    const auto tracy_zone {___tracy_emit_zone_begin_alloc(tracy_srcloc, 1)};
    ctx_ext->TracyZones.emplace_back(tracy_zone);
}

static void AngelScriptEndCall(AngelScript::asIScriptContext* raw_ctx) noexcept
{
    if (raw_ctx == nullptr) {
        return;
    }

    auto ctx {make_ptr(raw_ctx)};
    auto ctx_ext {GetAngelScriptContextData(ctx)};

    if (!ctx_ext || !ctx_ext->TracyExecutionActive) {
        return;
    }

    FO_STRONG_ASSERT(ctx_ext->TracyExecutionCalls > 0, "AngelScript Tracy call stack underflow", ctx_ext->TracyExecutionCalls);

    if (ctx_ext->TracyExecutionCalls > 0) {
        ctx_ext->TracyExecutionCalls--;
        ctx_ext->TracyStackTrace.pop_back();
        ___tracy_emit_zone_end(ctx_ext->TracyZones.back());
        ctx_ext->TracyZones.pop_back();
    }
}
#endif

FO_END_NAMESPACE

#endif
