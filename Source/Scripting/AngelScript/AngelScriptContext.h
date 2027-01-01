// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_ANGELSCRIPT_SCRIPTING

#include "EngineBase.h"
#include "Entity.h"

namespace AngelScript
{
    class asIScriptContext;
    class asIScriptEngine;
    class asIScriptFunction;
}

FO_BEGIN_NAMESPACE

struct DebuggerStepState;
class Property;

#if FO_TRACE_CATEGORY_ENABLED(Script)
struct AngelScriptTracyCallEntry;
#endif

enum class AngelScriptContextSetupReason : uint8_t
{
    Create,
    Request,
    Return,
};

struct AngelScriptContextExtendedData
{
    // The calls around this one, all of them on the stack of the thread that runs it. A suspended call goes on under any
    // thread, so the suspension cuts both links and keeps the text of the outer script stack for the traces
    nptr<AngelScript::asIScriptContext> Root {};
    nptr<AngelScript::asIScriptContext> Parent {};
    vector<stack_trace::frame> OuterScriptFrames {};
    int32_t ExceptionCount {};
    shared_ptr<DebuggerStepState> StepState {};
    std::exception_ptr Exception {};
    function<void(bool)> Completion {};
    std::array<stack_trace::native_frame_address, stack_trace::MAX_NATIVE_FRAMES> BirthNativeFrames {};
    uint32_t BirthNativeFrameCount {};
    bool BirthNativeTruncated {};
    std::atomic_bool ExecutionActive {};
    std::atomic_bool ExecutionSuspended {};
    std::atomic<uint64_t> Generation {};

#if FO_TRACE_CATEGORY_ENABLED(Script)
    bool TracyExecutionActive {};
    size_t TracyExecutionCalls {};
    vector<nptr<const AngelScriptTracyCallEntry>> TracyStackTrace {};
    vector<TracyCZoneCtx> TracyZones {};
#endif
};

auto GetAngelScriptContextData(ptr<AngelScript::asIScriptContext> ctx) -> nptr<AngelScriptContextExtendedData>;
auto GetAngelScriptContextData(ptr<const AngelScript::asIScriptContext> ctx) -> nptr<const AngelScriptContextExtendedData>;
auto GetAngelScriptContextData(nptr<AngelScript::asIScriptContext> ctx) -> nptr<AngelScriptContextExtendedData>;
auto GetAngelScriptContextData(nptr<const AngelScript::asIScriptContext> ctx) -> nptr<const AngelScriptContextExtendedData>;

// Executes a prepared call that a container or the library makes in the middle of other work, and reports its failure,
// because nobody hands that on. The call around it keeps an exception of its own that a script has not read yet
FO_LTA_RUNS_SCRIPTS auto ExecuteNestedScriptCall(ptr<AngelScript::asIScriptContext> ctx) -> int32_t;

class AngelScriptContextManager final
{
public:
    using DelayedScheduler = function<void(timespan delay, function<void()> body)>;

    struct Diagnostics
    {
        size_t FreeContexts {};
        size_t BusyContexts {};
        size_t SuspendedContexts {};
        size_t ActiveContexts {};
        size_t OtherBusyContexts {};
    };

    explicit AngelScriptContextManager(ptr<AngelScript::asIScriptEngine> as_engine, ptr<BaseEngine> engine, timespan overrun_timeout, FO_LTA_NO_SCRIPTS function<void(string_view, string_view, string_view, optional<uint32_t>, string_view)> debugger_stop_callback = nullptr);
    AngelScriptContextManager(const AngelScriptContextManager&) noexcept = delete;
    auto operator=(const AngelScriptContextManager&) noexcept -> AngelScriptContextManager& = delete;
    AngelScriptContextManager(AngelScriptContextManager&&) noexcept = delete;
    auto operator=(AngelScriptContextManager&&) noexcept -> AngelScriptContextManager& = delete;
    ~AngelScriptContextManager();

    [[nodiscard]] auto GetDiagnostics() const -> Diagnostics;

    auto RequestContext() -> ptr<AngelScript::asIScriptContext>;
    FO_LTA_RUNS_SCRIPTS void ReturnContext(ptr<AngelScript::asIScriptContext> ctx, uint64_t expected_generation) noexcept;
    auto GetContextGeneration(ptr<AngelScript::asIScriptContext> ctx) const noexcept -> uint64_t;
    FO_LTA_RUNS_SCRIPTS auto PrepareContext(ptr<AngelScript::asIScriptFunction> func) -> ptr<AngelScript::asIScriptContext>;
    void SetContextSetupCallback(FO_LTA_NO_SCRIPTS function<void(ptr<AngelScript::asIScriptContext>, AngelScriptContextSetupReason)> context_setup_callback);
    FO_LTA_RUNS_SCRIPTS auto RunContext(ptr<AngelScript::asIScriptContext> ctx, bool can_suspend, bool execution_reserved = false) -> bool;
    FO_LTA_RUNS_SCRIPTS void SuspendScriptContext(ptr<AngelScript::asIScriptContext> ctx, nanotime time);

    void SetDelayedScheduler(FO_LTA_NO_SCRIPTS DelayedScheduler scheduler) { _delayedScheduler = std::move(scheduler); }

private:
    void CreateContext() FO_TSA_REQUIRES(_poolLocker);
    FO_LTA_RUNS_SCRIPTS void ResumeSpecificContext(ptr<AngelScript::asIScriptContext> ctx, uint64_t expected_generation);

    ptr<AngelScript::asIScriptEngine> _asEngine;
    ptr<BaseEngine> _engine;
    timespan _overrunTimeout;
    mutable mutex _poolLocker {};
    vector<refcount_ptr<AngelScript::asIScriptContext>> _freeContexts FO_TSA_GUARDED_BY(_poolLocker) {};
    vector<refcount_ptr<AngelScript::asIScriptContext>> _busyContexts FO_TSA_GUARDED_BY(_poolLocker) {};
    FO_LTA_NO_SCRIPTS function<void(string_view, string_view, string_view, optional<uint32_t>, string_view)> _debuggerStopCallback {};
    FO_LTA_NO_SCRIPTS function<void(ptr<AngelScript::asIScriptContext>, AngelScriptContextSetupReason)> _contextSetupCallback {};
    FO_LTA_NO_SCRIPTS DelayedScheduler _delayedScheduler {};
};

FO_END_NAMESPACE

#endif
