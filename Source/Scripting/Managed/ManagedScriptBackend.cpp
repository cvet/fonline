// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ManagedScriptBackend.h"

#if FO_MANAGED_SCRIPTING

#include "Application.h"
#include "DiskSpace.h"
#include "EngineBase.h"
#include "EntityProtos.h"
#include "FileSystem.h"
#include "ManagedAssemblyReferences.h"
#include "ManagedInteropAbi.h"
#include "ManagedPInvokeTable.h"
#include "ManagedRuntime.h"
#include "Platform.h"
#include "Properties.h"
#include "PropertiesSerializer.h"
#include "RemoteCall.h"
#include "ResourceDefaults.h"
#include "Settings.h"
#include "WorldChangeBan.h"

#if FO_WINDOWS
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#endif

FO_DISABLE_WARNINGS_PUSH()
#include <mono/jit/jit.h>
#include <mono/metadata/appdomain.h>
#include <mono/metadata/assembly.h>
#include <mono/metadata/class.h>
#include <mono/metadata/debug-helpers.h>
#include <mono/metadata/loader.h>
#include <mono/metadata/mono-config.h>
#include <mono/metadata/mono-debug.h>
#include <mono/metadata/mono-gc.h>
#include <mono/metadata/object.h>
#include <mono/metadata/reflection.h>
#include <mono/metadata/threads.h>
#include <mono/utils/mono-publib.h>
#if FO_TRACE_CATEGORY_ENABLED(Script)
#include <mono/metadata/profiler.h>
#endif
FO_DISABLE_WARNINGS_POP()

// The published embedding headers omit this exported API. The unbalanced pair permits a worker to stay
// registered with Mono while it is parked outside managed code; this is the recurring-worker attachment contract
extern "C" void* mono_threads_enter_gc_safe_region_unbalanced(void** stack_data);
extern "C" void mono_threads_exit_gc_safe_region_unbalanced(void* cookie, void** stack_data);

// eglib copies the vtable; the public setter still returns TRUE when ENABLE_OVERRIDABLE_ALLOCATORS is off
struct MonoEglibMemVTable
{
    void* (*malloc)(size_t) {};
    void* (*realloc)(void*, size_t) {};
    void (*free)(void*) {};
    void* (*calloc)(size_t, size_t) {};
};
extern "C" void monoeg_g_mem_get_vtable(MonoEglibMemVTable* vtable);

#include "WinApiUndef.inc"

// A Mono unmanaged thunk and an UnmanagedCallersOnly entry without CallConvs use the platform default calling
// convention, and only Windows x86 tells it apart from the C one
#if FO_WINDOWS
#define FO_MANAGED_ENTRY_CALLCONV __stdcall
#else
#define FO_MANAGED_ENTRY_CALLCONV
#endif

#if FO_WEB
// No public Mono header declares these: with the interpreter built as its own archive, mini carries only
// stubs and the embedder installs the real callbacks itself, exactly as dotnet's own browser host does
extern "C" void mono_ee_interp_init(const char* opts);
extern "C" void mono_icall_table_init();
extern "C" void* mono_wasm_interp_to_native_callback(char* cookie);
extern "C" void mono_wasm_install_interp_to_native_callback(void* (*cb)(char*));
extern "C" void mono_marshal_ilgen_init();
extern "C" void mono_method_builder_ilgen_init();
extern "C" void mono_sgen_mono_ilgen_init();

// The single-threaded browser queues finalizers here instead of waking a finalizer thread
extern "C" void mono_background_exec();

// Mono unwinds the native frames under a managed exception with this pair. Its own copy comes from the compiler of
// dotnet and references that compiler's unwinder, so the engine builds the pair itself
extern "C" void mono_llvm_cpp_throw_exception()
{
    int32_t* ex {};
    throw ex;
}

extern "C" void mono_llvm_cpp_catch_exception(void (*callback)(void*), void* arg, int32_t* out_thrown)
{
    *out_thrown = 0;

    try {
        callback(arg);
    }
    catch (int32_t*) {
        *out_thrown = 1;
    }
}
#endif

FO_BEGIN_NAMESPACE

#if FO_WINDOWS
constexpr char MANAGED_ASSEMBLY_PATH_SEPARATOR {';'};
#else
constexpr char MANAGED_ASSEMBLY_PATH_SEPARATOR {':'};
#endif
constexpr string MANAGED_HOST_ASSEMBLY_FILE_NAME {"FOnline.ManagedHost.dll"};
constexpr string MANAGED_HOST_NAMESPACE {"FOnline.ManagedHost"};
constexpr string MANAGED_HOST_CLASS_NAME {"ManagedLoadContextHost"};

// Values match InteropProbe.CallbackMode across the managed/native boundary
enum class ManagedProbeCallbackMode : int32_t
{
    RuntimeInvoke = 0,
    Thunk = 1,
    UnmanagedCallersOnly = 2,
    ScriptEntry = 3,
    FullDispatch = 4,
    SyncContextOnly = 5,
    EntryScopeOnly = 6,
    AttachmentOnly = 7,
    OverrunReportOnly = 8,
    DispatchInContext = 9,
};

// Diagnostic counts of the calling thread; the interop probe switches them on for its own thread only, so every
// other thread pays one thread-local flag test at the few sites that count. They describe a thread, not an engine
struct ManagedInteropThreadCounters
{
    bool Enabled {};
    uint64_t GcHandles {};
    uint64_t MetadataLookups {};
    uint64_t ManagedObjects {};
};

static thread_local ManagedInteropThreadCounters InteropThreadCounters {};

// Cached attachments made by the engine remain GC-safe between entries on the same native thread.
// Scoped attachments are detached when the scope that acquired or adopted them exits
enum class ManagedThreadAttachmentMode
{
    PreserveExisting,
    AdoptExisting,
    CacheForThread,
};

class ManagedThreadAttachmentCache final
{
public:
    ManagedThreadAttachmentCache() = default;
    ManagedThreadAttachmentCache(const ManagedThreadAttachmentCache&) = delete;
    ManagedThreadAttachmentCache(ManagedThreadAttachmentCache&&) noexcept = delete;
    auto operator=(const ManagedThreadAttachmentCache&) = delete;
    auto operator=(ManagedThreadAttachmentCache&&) noexcept = delete;

    ~ManagedThreadAttachmentCache()
    {
        if (_thread) {
            FO_STRONG_ASSERT(_scopeDepth == 0, "Managed thread attachment cache destroyed inside an active scope");

            if (_thread == mono_thread_current()) {
                Unpark();
                mono_thread_detach(_thread.get());
            }
        }
    }

    [[nodiscard]] auto IsAttached() const noexcept -> bool { return !!_thread; }

    // Detaches now instead of in the thread-local destructor, which on the main thread runs inside process exit,
    // after Mono's own threads were killed possibly holding the locks the detach takes
    void Release() noexcept
    {
        if (!_thread || _scopeDepth != 0 || _thread != mono_thread_current()) {
            return;
        }

        Unpark();
        mono_thread_detach(_thread.get());
        _thread = nullptr;
        _domain = nullptr;
    }

    void Enter(ptr<MonoDomain> domain)
    {
        if (!_thread) {
            _thread = mono_thread_attach(domain.get());
            FO_VERIFY_AND_THROW(_thread, "Failed to attach native thread to Managed runtime domain");
            _domain = domain;
        }
        else {
            FO_VERIFY_AND_THROW(_domain == domain, "Managed worker attachment changed runtime domain");
            FO_VERIFY_AND_THROW(_thread == mono_thread_current(), "Managed worker attachment belongs to another thread");
        }

        if (_scopeDepth == 0) {
            Unpark();
        }

        _scopeDepth++;
    }

    void Leave() noexcept
    {
        FO_STRONG_ASSERT(_scopeDepth > 0, "Managed thread attachment cache scope is unbalanced");
        _scopeDepth--;

        if (_scopeDepth == 0) {
            void* stack_data {nullptr};
            _gcSafeCookie = mono_threads_enter_gc_safe_region_unbalanced(&stack_data);
            _parked = true;
        }
    }

private:
    void Unpark() noexcept
    {
        if (_parked) {
            void* stack_data {nullptr};
            mono_threads_exit_gc_safe_region_unbalanced(_gcSafeCookie.get(), &stack_data);
            _gcSafeCookie = nullptr;
            _parked = false;
        }
    }

    nptr<MonoDomain> _domain {};
    nptr<MonoThread> _thread {};
    nptr<void> _gcSafeCookie {};
    size_t _scopeDepth {};
    bool _parked {};
};

// All managed backends share the Mono root domain, so this stores native-thread state without engine semantics
static thread_local ManagedThreadAttachmentCache ManagedFrameWorkerThreadAttachment {};

class ManagedThreadAttachment final
{
public:
    explicit ManagedThreadAttachment(ptr<MonoDomain> domain, ManagedThreadAttachmentMode mode = ManagedThreadAttachmentMode::CacheForThread)
    {
        if (ManagedFrameWorkerThreadAttachment.IsAttached()) {
            ManagedFrameWorkerThreadAttachment.Enter(domain);
            _usesWorkerCache = true;
            return;
        }

        nptr<MonoThread> current_thread {mono_thread_current()};

        if (!current_thread) {
            if (mode == ManagedThreadAttachmentMode::CacheForThread) {
                ManagedFrameWorkerThreadAttachment.Enter(domain);
                _usesWorkerCache = true;
            }
            else {
                _attachedThread = mono_thread_attach(domain.get());
                FO_VERIFY_AND_THROW(_attachedThread, "Failed to attach native thread to Managed runtime domain");
            }
        }
        else if (mode == ManagedThreadAttachmentMode::AdoptExisting) {
            _attachedThread = current_thread;
        }
    }

    ManagedThreadAttachment(const ManagedThreadAttachment&) = delete;
    ManagedThreadAttachment(ManagedThreadAttachment&&) noexcept = delete;
    auto operator=(const ManagedThreadAttachment&) = delete;
    auto operator=(ManagedThreadAttachment&&) noexcept = delete;

    ~ManagedThreadAttachment()
    {
        if (_usesWorkerCache) {
            ManagedFrameWorkerThreadAttachment.Leave();
        }
        else if (_attachedThread) {
            mono_thread_detach(_attachedThread.get());
        }
    }

private:
    nptr<MonoThread> _attachedThread {};
    bool _usesWorkerCache {};
};

// A native call into managed script code. Entries chain per thread, innermost first, so the stack-trace provider can
// give every run of managed frames the native stack it was entered from for mixed-stack diagnostics
class ManagedScriptEntryScope final
{
public:
    explicit ManagedScriptEntryScope(nptr<MonoMethod> method) noexcept;
    ManagedScriptEntryScope(const ManagedScriptEntryScope&) = delete;
    ManagedScriptEntryScope(ManagedScriptEntryScope&&) noexcept = delete;
    auto operator=(const ManagedScriptEntryScope&) = delete;
    auto operator=(ManagedScriptEntryScope&&) noexcept = delete;
    ~ManagedScriptEntryScope();

    [[nodiscard]] auto GetMethod() const noexcept -> nptr<MonoMethod> { return _method; }
    [[nodiscard]] auto GetNextRunning() const noexcept -> nptr<ManagedScriptEntryScope>;
    // The frame that opened the entry saves this point itself, since the point records the registers of its caller
    [[nodiscard]] auto GetBirthPoint() noexcept -> stack_trace::resume_point* { return &_birthPoint; }

    static auto GetInnermostRunning() noexcept -> nptr<ManagedScriptEntryScope>;

    void CopyBirthFrames(stack_trace::script_layer& layer) const noexcept;
    void AppendBirthRuntimeFrames(MonoDomain* domain, stack_trace::script_layer& layer) const;
    void Leave() noexcept { _running = false; }
    void SetCrossedNativeException(std::exception_ptr exception, MonoString* message);
    auto FindCrossedNativeException(MonoString* message) const noexcept -> std::exception_ptr;

private:
    nptr<MonoMethod> _method {};
    nptr<ManagedScriptEntryScope> _parent {};
    bool _running {true};
    // Left uninitialized: the opening frame saves it before any read, and zeroing it on every script entry is measurable
    stack_trace::resume_point _birthPoint {};
    // Resolved from the birth point only when a report reads the frames
    mutable std::array<stack_trace::native_frame_address, stack_trace::MAX_NATIVE_FRAMES> _birthFrames {};
    mutable uint32_t _birthFrameCount {};
    mutable bool _birthTruncated {};
    mutable bool _birthResolved {};
    vector<pair<uint32_t, std::exception_ptr>> _crossedNativeExceptions {};

    void ResolveBirthFrames() const noexcept;
};

// Per-thread chain of script entries; threads are partitioned by engine ownership, so the slot never observes a
// foreign engine
static thread_local nptr<ManagedScriptEntryScope> CurrentScriptEntry {};

// A managed exception reduced to what a native stack trace carries
struct ManagedExceptionDescription
{
    string Summary {};
    std::exception_ptr NativeException {};
    vector<pair<ptr<MonoMethod>, int32_t>> Frames {};
};

struct ManagedStackWalk
{
    nptr<ManagedScriptEntryScope> Entry {};
    nptr<MonoMethod> OutermostMethod {};
    stack_trace::script_layer Layer {};
    vector<stack_trace::script_layer> Layers {};
};

static void ReleaseManagedGcHandle(nptr<MonoDomain> domain, uint32_t& handle) noexcept
{
    if (handle == 0) {
        return;
    }

    safe_call([&] {
        FO_VERIFY_AND_THROW(domain, "Managed runtime domain is unavailable during GC handle release");
        ManagedThreadAttachment managed_thread {domain};
        mono_gchandle_free(handle);
        handle = 0;
    });
}

// Forward declarations of the internal marshaling/bridge helper structs (defined below).
struct ManagedScalarValue;
class ManagedObjectRoot;
struct ManagedArrayBridgeData;
struct ManagedDictBridgeData;
struct ManagedCallbackBridgeData;
class ManagedDataAccessor;
struct ManagedNativeValue;
struct ManagedEventArgResult;
struct ManagedEventSubscription;
struct ManagedAbiEventRuntime;
struct ManagedCallTexts;
struct ManagedAssemblyResource;
struct ManagedWrapperClassEntry;
struct ManagedDynamicFieldAccessors;
struct ManagedCallbackPlan;

#if FO_TRACE_CATEGORY_ENABLED(Script)
// Where a script method shows up in a capture, resolved once and read on every call after. An entry never
// leaves the table, so its source locations are persistent and Tracy interns the name and the file once
struct ManagedTracyMethodEntry
{
    static constexpr size_t FUNC_BUF_SIZE {192};
    static constexpr size_t FILE_BUF_SIZE {192};

    array<char, FUNC_BUF_SIZE> FuncBuf {};
    array<char, FILE_BUF_SIZE> FileBuf {};
    ___tracy_source_location_data SrcLoc {};
    ___tracy_source_location_data JitSrcLoc {};
};

// Compiling a method and running it are reported through separate Mono events that share one thread and one
// method pointer, so the kind travels with the zone and a call never closes a compilation
enum class ManagedTracyZoneKind : uint8_t
{
    Call,
    Jit,
};

// One runtime hosts every backend, so both tables are shared. Readers share the lock: an exclusive one on
// every instrumented call would serialize the script threads and measure that instead of the game
struct ManagedTracyData
{
    shared_mutex Locker {};
    unordered_set<size_t> Images FO_TSA_GUARDED_BY(Locker) {};
    unordered_map<size_t, ManagedTracyMethodEntry> MethodEntries FO_TSA_GUARDED_BY(Locker) {};
};
FO_GLOBAL_DATA(ManagedTracyData, ManagedTracy);

// What an open zone was begun for, so a leave closes the frame Mono names rather than whichever one is on top
struct ManagedTracyOpenZone
{
    nptr<MonoMethod> Method {};
    ManagedTracyZoneKind Kind {};
    TracyCZoneCtx Zone {};
};

// Zones belong to the thread whose managed frames they measure and carry no engine-owned state, the same
// reason CurrentScriptEntry above is a thread-local
static thread_local vector<ManagedTracyOpenZone> ManagedTracyZones {};
#endif

// Static free-function forward declarations, ordered high-level -> low-level

// Backend binding and lifecycle
static auto ResolveBoundBackend(void* backend_ptr) -> ptr<ManagedScriptBackend>;
static auto GetEntityManagerOrThrow(ptr<ManagedScriptBackend> backend) -> ptr<EntityManagerApi>;
static auto GetTargetName(EngineSideKind side) -> string_view;
static auto GetBackendSettings(ptr<ManagedScriptBackend> backend) -> nptr<GlobalSettings>;

// Script entries, exceptions and stack traces
FO_LTA_RUNS_SCRIPTS static auto InvokeManagedScript(ptr<const ManagedScriptBackend> backend, MonoMethod* method, MonoObject* obj, void** args, string_view context) -> MonoObject*;
FO_LTA_RUNS_SCRIPTS static void InvokeManagedScriptDelegate(ptr<const ManagedScriptBackend> backend, MonoObject* delegate_obj, string_view context);
static auto InvokeManagedHelper(MonoMethod* method, MonoObject* obj, void** args, MonoObject** exception) -> MonoObject*;
static void RunManagedScriptEntry(ptr<ManagedScriptBackend> backend, ptr<BaseEngine> engine, const function<MonoObject*()>& get_entry, const function<void()>& callback);
static void ReportManagedScriptOverrun(ptr<ManagedScriptBackend> backend, ptr<BaseEngine> engine, timespan total_duration, timespan lock_wait_duration, const function<MonoObject*()>& get_entry);
[[maybe_unused]] static auto DescribeManagedScriptEntry(ptr<ManagedScriptBackend> backend, const function<MonoObject*()>& get_entry) -> string;
static void NativeReportException(MonoString* summary, MonoString* native_error, MonoArray* frames) noexcept;
static auto MakeManagedNativeError(const std::exception& ex) -> MonoString*;
template<typename Body>
static auto CaptureNativeError(Body&& body) noexcept -> MonoString*;
template<typename Body>
static auto CaptureNativeError(MonoString** error, Body&& body) noexcept -> decltype(body());
static void CollectManagedScriptStackLayers(const stack_trace::data& st, std::vector<stack_trace::script_layer>& out_layers) noexcept;
static auto CollectManagedStackFrame(MonoMethod* method, int32_t native_offset, int32_t il_offset, mono_bool managed, void* data) -> mono_bool;
static auto DescribeManagedException(ptr<const ManagedScriptBackend> backend, MonoObject* exception, nptr<ManagedScriptEntryScope> entry) -> ManagedExceptionDescription;
static auto ReadManagedExceptionFrames(MonoArray* frames) -> vector<pair<ptr<MonoMethod>, int32_t>>;
static auto MakeManagedExceptionLayer(const vector<pair<ptr<MonoMethod>, int32_t>>& frames) -> stack_trace::script_layer;
static auto MakeManagedStackFrame(ptr<MonoMethod> method, int32_t il_offset) -> optional<stack_trace::frame>;
static auto MakeStrippedManagedStackFrame(ptr<MonoMethod> method, int32_t il_offset) -> optional<stack_trace::frame>;
static auto ReadManagedMethodFullName(ptr<MonoMethod> method, bool with_signature) -> string;
static void NormalizeManagedMethodFullName(string& name);
static void AppendRuntimeNativeFrames(MonoDomain* domain, span<const stack_trace::native_frame_address> frames, stack_trace::script_layer& layer);
static auto IsManagedRuntimeInvokeWrapper(MonoMethod* method) -> bool;

// Script method profiling, mirroring what AngelScriptContext.cpp emits for script calls
#if FO_TRACE_CATEGORY_ENABLED(Script)
static void InstallManagedTracyProfiler();
static void RegisterManagedTracyImage(nptr<MonoImage> image);
static auto ManagedTracyFilter(MonoProfiler* prof, MonoMethod* method) noexcept -> MonoProfilerCallInstrumentationFlags;
static void ManagedTracyMethodEnter(MonoProfiler* prof, MonoMethod* method, MonoProfilerCallContext* context) noexcept;
static void ManagedTracyMethodLeave(MonoProfiler* prof, MonoMethod* method, MonoProfilerCallContext* context) noexcept;
static void ManagedTracyMethodExceptionLeave(MonoProfiler* prof, MonoMethod* method, MonoObject* exception) noexcept;
static void ManagedTracyJitBegin(MonoProfiler* prof, MonoMethod* method) noexcept;
static void ManagedTracyJitDone(MonoProfiler* prof, MonoMethod* method, MonoJitInfo* jinfo) noexcept;
static void ManagedTracyJitFailed(MonoProfiler* prof, MonoMethod* method) noexcept;
static void BeginManagedTracyZone(nptr<MonoMethod> method, ManagedTracyZoneKind kind);
static void EndManagedTracyZone(nptr<MonoMethod> method, ManagedTracyZoneKind kind) noexcept;
static auto GetManagedTracyMethodEntry(ptr<MonoMethod> method) -> ptr<const ManagedTracyMethodEntry>;
#endif

// Native ABI: logging, hashing, backend and prototype queries
static void NativeLog(MonoString* text) noexcept;
static auto NativeGetHash(void* backend_ptr, MonoString* text, MonoString** error) noexcept -> void*;
static auto NativeGetHashStr(void* value) noexcept -> MonoString*;
static auto NativeGetHashStrFromHash(void* backend_ptr, uint64_t value, MonoString** error) noexcept -> MonoString*;
static auto NativeResolveHash(void* backend_ptr, uint64_t hash, MonoString** error) noexcept -> void*;
FO_LTA_RUNS_SCRIPTS static auto NativeRunScriptContinuation(void* backend_ptr, MonoObject* continuation) noexcept -> MonoString*;
static auto NativeCompleteScriptCall(void* backend_ptr, uint64_t id, mono_bool success) noexcept -> MonoString*;
static void NativeSignalContinuationsReady(void* backend_ptr) noexcept;
static auto NativeLoadDynamicAssembly(void* backend_ptr, MonoArray* image, MonoArray* symbols, MonoString** error) noexcept -> MonoObject*;
static auto NativeReadClientScriptsImage(void* backend_ptr, MonoString** error) noexcept -> MonoArray*;
static auto NativeGetProtoEntity(void* backend_ptr, MonoString* type_name, void* proto_id, MonoString** error) noexcept -> void*;
static auto NativeCheckProtoEntity(void* backend_ptr, MonoString* type_name, void* proto_id, MonoString** error) noexcept -> mono_bool;
static auto NativeGetProtoEntityCount(void* backend_ptr, MonoString* type_name, MonoString** error) noexcept -> int32_t;
static auto NativeGetProtoEntityAt(void* backend_ptr, MonoString* type_name, int32_t index, MonoString** error) noexcept -> void*;

// Native ABI: entity lifetime and property access
static void NativeAcquireEntityReference(void* backend_ptr, void* entity_ptr) noexcept;
static void NativeReleaseEntityReference(void* backend_ptr, void* entity_ptr) noexcept;
static void NativeReleaseEntity(void* entity_ptr) noexcept;
static auto FindCoreScriptMethod(ptr<const ManagedScriptBackend> backend, const char* class_name, const char* method_name, int32_t param_count) -> MonoMethod*;
static auto RequireCoreMethodInImage(nptr<void> image, const char* class_name, const char* method_name, int32_t param_count) -> MonoMethod*;
static auto InvokeEntityWrapperTrackerCollect(ptr<const ManagedScriptBackend> backend, MonoMethod* method, int32_t pass_limit) -> int32_t;
static auto InvokeEntityWrapperTrackerDump(ptr<const ManagedScriptBackend> backend, MonoMethod* method) -> string;
static auto NativeIsEntityDestroyed(void* entity_ptr) noexcept -> mono_bool;
static auto NativeIsEntityDestroying(void* entity_ptr) noexcept -> mono_bool;
static auto NativeGetEntityName(void* entity_ptr) noexcept -> MonoString*;
static auto NativeGetEntityId(void* entity_ptr) noexcept -> int64_t;
static auto NativeGetEntityProtoId(void* entity_ptr) noexcept -> void*;
static auto NativeGetEntityValueAsInt(void* backend_ptr, void* entity_ptr, int32_t prop_index, MonoString** error) noexcept -> int32_t;
static auto NativeSetEntityValueAsInt(void* backend_ptr, void* entity_ptr, int32_t prop_index, int32_t value) noexcept -> MonoString*;
static auto NativeGetEntityValueAsAny(void* backend_ptr, void* entity_ptr, int32_t prop_index, MonoString** error) noexcept -> MonoString*;
static auto NativeSetEntityValueAsAny(void* backend_ptr, void* entity_ptr, int32_t prop_index, MonoString* value) noexcept -> MonoString*;

// Native ABI: hex direction helpers
static auto NativeHdirToMdir(int8_t dir) noexcept -> int16_t;
static auto NativeMdirHex(int16_t angle) noexcept -> int8_t;
static auto NativeMdirRotateHex(int16_t angle, int32_t steps) noexcept -> int16_t;
static auto NativeMdirReverse(int16_t angle) noexcept -> int16_t;

// Native ABI: inner entities
static auto NativeCreateInnerEntity(void* backend_ptr, void* holder_ptr, int32_t entry_id, void* proto_id, MonoString** error) noexcept -> void*;
static auto NativeHasInnerEntities(void* backend_ptr, void* holder_ptr, int32_t entry_id, MonoString** error) noexcept -> mono_bool;
static auto NativeGetInnerEntity(void* backend_ptr, void* holder_ptr, int32_t entry_id, int64_t id, MonoString** error) noexcept -> void*;
static auto NativeFillInnerEntities(void* backend_ptr, void* holder_ptr, int32_t entry_id, void** buffer, int32_t capacity, MonoString** error) noexcept -> int32_t;
static auto NativeGetAndResetInnerEntityVisits(void* backend_ptr, MonoString** error) noexcept -> int64_t;

// Native ABI: settings
static auto NativeGetSettingBoolRaw(void* backend_ptr, MonoString* name, MonoString** error) noexcept -> int32_t;
static auto NativeSetSettingBoolRaw(void* backend_ptr, MonoString* name, int32_t value) noexcept -> MonoString*;
static auto NativeGetSettingInt(void* backend_ptr, MonoString* name, MonoString** error) noexcept -> int32_t;
static auto NativeSetSettingInt(void* backend_ptr, MonoString* name, int32_t value) noexcept -> MonoString*;
static auto NativeGetSettingUInt(void* backend_ptr, MonoString* name, MonoString** error) noexcept -> uint32_t;
static auto NativeSetSettingUInt(void* backend_ptr, MonoString* name, uint32_t value) noexcept -> MonoString*;
static auto NativeGetSettingLong(void* backend_ptr, MonoString* name, MonoString** error) noexcept -> int64_t;
static auto NativeSetSettingLong(void* backend_ptr, MonoString* name, int64_t value) noexcept -> MonoString*;
static auto NativeGetSettingULong(void* backend_ptr, MonoString* name, MonoString** error) noexcept -> uint64_t;
static auto NativeSetSettingULong(void* backend_ptr, MonoString* name, uint64_t value) noexcept -> MonoString*;
static auto NativeGetSettingFloat(void* backend_ptr, MonoString* name, MonoString** error) noexcept -> float32_t;
static auto NativeSetSettingFloat(void* backend_ptr, MonoString* name, float32_t value) noexcept -> MonoString*;
static auto NativeGetSettingDouble(void* backend_ptr, MonoString* name, MonoString** error) noexcept -> float64_t;
static auto NativeSetSettingDouble(void* backend_ptr, MonoString* name, float64_t value) noexcept -> MonoString*;
static auto NativeGetSettingString(void* backend_ptr, MonoString* name, MonoString** error) noexcept -> MonoString*;
static auto NativeSetSettingString(void* backend_ptr, MonoString* name, MonoString* value) noexcept -> MonoString*;
static auto NativeGetSettingValue(void* backend_ptr, int32_t setting_id, void* value, int32_t size) noexcept -> MonoString*;

// Native ABI: events, properties, methods and remote calls
static auto NativeSubscribeEvent(void* backend_ptr, int32_t event_id, void* entity_ptr, MonoObject* handler, mono_bool has_explicit_result, int32_t priority) noexcept -> MonoString*;
static auto NativeUnsubscribeEvent(void* backend_ptr, int32_t event_id, void* entity_ptr, MonoObject* handler) noexcept -> MonoString*;
static auto NativeUnsubscribeAllEvents(void* backend_ptr, int32_t event_id, void* entity_ptr) noexcept -> MonoString*;
static auto NativeFireEventBoxed(void* backend_ptr, int32_t event_id, void* entity_ptr, MonoArray* args, MonoString** error) noexcept -> int32_t;
static auto NativeFireEventIndexed(void* backend_ptr, int32_t event_id, void* entity_ptr, void* frame, int32_t frame_size, MonoString** error) noexcept -> int32_t;
static auto NativeGetProperty(void* backend_ptr, void* entity_ptr, int32_t prop_index, MonoString** error) noexcept -> MonoObject*;
static auto NativeGetPropertyValue(void* backend_ptr, void* entity_ptr, int32_t prop_index, void* value, int32_t size) noexcept -> MonoString*;
static auto NativeSetPropertyValue(void* backend_ptr, void* entity_ptr, int32_t prop_index, void* value, int32_t size) noexcept -> MonoString*;
static auto NativeGetPropertyArray(void* backend_ptr, void* entity_ptr, int32_t prop_index, void* buffer, int32_t capacity, int32_t element_size, int32_t* size) noexcept -> MonoString*;
static auto NativeSetPropertyArray(void* backend_ptr, void* entity_ptr, int32_t prop_index, void* buffer, int32_t size, int32_t element_size) noexcept -> MonoString*;
static auto NativeSetProperty(void* backend_ptr, void* entity_ptr, int32_t prop_index, MonoObject* value) noexcept -> MonoString*;
static auto NativeSetPropertyGetter(void* backend_ptr, MonoString* owner_type, MonoString* property_name, MonoObject* getter) noexcept -> MonoString*;
static auto NativeAddPropertySetter(void* backend_ptr, MonoString* owner_type, MonoString* property_name, MonoObject* setter) noexcept -> MonoString*;
static auto NativeRegisterPropertyMigrator(void* backend_ptr, MonoString* owner_type, MonoString* property_name, MonoObject* migrator) noexcept -> MonoString*;
static auto NativeRegisterProtoMigrator(void* backend_ptr, MonoString* owner_type, MonoString* proto_name, MonoObject* migrator) noexcept -> MonoString*;
static auto NativeReadDatabaseDocument(void* backend_ptr, void* context_ptr, MonoString* property_name, MonoObject** result) noexcept -> MonoString*;
static auto NativeReadDatabaseDocumentEncoded(void* backend_ptr, void* context_ptr, MonoString* field_name, MonoString** result) noexcept -> MonoString*;
static auto NativeAddPropertySetterWithProperty(void* backend_ptr, MonoString* owner_type, MonoString* property_name, MonoObject* setter) noexcept -> MonoString*;
static auto NativeAddPropertyDeferredSetter(void* backend_ptr, MonoString* owner_type, MonoString* property_name, MonoObject* setter) noexcept -> MonoString*;
static auto NativeCallMethodBoxed(void* backend_ptr, int32_t method_id, void* entity_ptr, MonoArray* args, MonoString** error) noexcept -> MonoObject*;
static auto NativeCallMethodIndexed(void* backend_ptr, int32_t method_id, void* entity_ptr, void* frame, int32_t frame_size) noexcept -> MonoString*;
static auto NativeCallMethodTexts(void* backend_ptr, int32_t method_id, void* entity_ptr, void* frame, int32_t frame_size, ManagedCallTexts* texts) noexcept -> MonoString*;
static auto NativeBindAbi(void* backend_ptr, uint64_t hash, int32_t method_count, int32_t event_count, int32_t setting_count, int32_t inner_count) noexcept -> MonoString*;
static auto NativeInvokeScriptFuncStatus(void* backend_ptr, MonoString* func_name, MonoArray* args, MonoString** error) noexcept -> int32_t;
static auto NativeRegisterGlobalScriptFunc(void* backend_ptr, MonoString* full_name, MonoString* attr_name, MonoArray* param_type_names, MonoString* ret_type_name, MonoObject* handler) noexcept -> MonoString*;
static auto NativeRegisterRemoteCallHandler(void* backend_ptr, MonoString* name_str, int32_t param_count, MonoObject* handler) noexcept -> MonoString*;
static auto NativeSendRemoteCall(void* backend_ptr, MonoObject* caller, MonoString* name_str, MonoArray* args_array, mono_bool to_observers) noexcept -> MonoString*;
static auto NativeLoopbackRemoteCall(void* backend_ptr, MonoObject* caller, MonoString* name_str, MonoArray* args_array) noexcept -> MonoString*;

// Internal-call registration
static void RegisterInternalCalls();
template<typename Ret, typename... Args>
static void AddInternalCall(const char* name, Ret (*func)(Args...) noexcept);

// Settings access helpers
static auto GetSettingValueAsString(ptr<ManagedScriptBackend> backend, MonoString* name) -> string;
static void SetSettingValueFromString(nptr<GlobalSettings> settings, string_view setting_name, string value);
static void SetSettingValueFromString(ptr<ManagedScriptBackend> backend, MonoString* name, string value);

// Property getter/setter callback bridge
FO_LTA_RUNS_SCRIPTS static auto InvokeManagedCallbackHandler(ptr<ManagedScriptBackend> backend, MonoObject* handler, MonoArray* args_array) -> MonoObject*;
static auto ResolveVirtualPropertyForCallback(ptr<ManagedScriptBackend> backend, MonoString* owner_type, MonoString* property_name, bool require_virtual, bool require_marshalable_value) -> ptr<const Property>;
static auto MakeManagedCallbackPlan(ptr<ManagedScriptBackend> backend, const ComplexTypeDesc& ret, vector<ComplexTypeDesc> args, MonoObject* handler) -> shared_ptr<ManagedCallbackPlan>;
static auto FindCallbackAdapter(ptr<ManagedScriptBackend> backend, string_view key) -> nptr<MonoMethod>;
FO_LTA_RUNS_SCRIPTS static void DispatchManagedCallback(ptr<ManagedScriptBackend> backend, uint32_t handler_handle, const ManagedCallbackPlan& plan, FuncCallData& call);
FO_LTA_RUNS_SCRIPTS static void DispatchManagedCallbackInContext(ptr<ManagedScriptBackend> backend, uint32_t handler_handle, const ManagedCallbackPlan& plan, FuncCallData& call);
FO_LTA_RUNS_SCRIPTS static auto TryDispatchManagedCallbackTyped(ptr<ManagedScriptBackend> backend, uint32_t handler_handle, const ManagedCallbackPlan& plan, FuncCallData& call) -> bool;
FO_LTA_RUNS_SCRIPTS static void DispatchManagedCallbackBoxed(ptr<ManagedScriptBackend> backend, uint32_t handler_handle, const ManagedCallbackPlan& plan, FuncCallData& call);
static auto NativeGetAndResetTypedCallbackDispatches(void* backend_ptr, MonoString** error) noexcept -> int64_t;
static auto NativeGetAndResetBoxedCallbackDispatches(void* backend_ptr, MonoString** error) noexcept -> int64_t;
static auto NativeGetAndResetContinuationPumps(void* backend_ptr, MonoString** error) noexcept -> int64_t;
static auto NativeGetAndResetListItemCrossings(void* backend_ptr, MonoString** error) noexcept -> int64_t;
FO_LTA_RUNS_SCRIPTS static auto NativeProbeCallbackTransport(void* backend_ptr, MonoObject* handler, int32_t mode, int32_t iterations, void* uco_entry, int32_t registration_id, MonoString** error) noexcept -> int64_t;
static auto NativeReadInteropCounters(mono_bool enable, int64_t* gc_handles, int64_t* metadata_lookups, int64_t* managed_objects, int64_t* native_allocations, int64_t* native_bytes) noexcept -> mono_bool;
FO_LTA_RUNS_SCRIPTS static void NativeProbeTransportScenario(void* backend_ptr, MonoObject* handler, int32_t transport, int32_t adapter_kind, int32_t iterations, mono_bool external_thread, void* uco_entry, int32_t registration_id, int32_t* faults, MonoString** error) noexcept;
static void CopyManagedCallbackReturnValue(ptr<ManagedScriptBackend> backend, const ComplexTypeDesc& type, MonoObject* value, FuncCallData& call);
static void CopyManagedCallbackByRefArg(ptr<ManagedScriptBackend> backend, const ComplexTypeDesc& type, MonoObject* value, ptr<void> arg_data);
static auto CreateManagedCallbackDesc(ptr<const ManagedCallbackBridgeData> callback) -> unique_del_nptr<const ScriptFuncDesc>;
static auto BoxNativeCallValue(ptr<const ManagedScriptBackend> backend, const ComplexTypeDesc& type, void* data, const DataAccessor* accessor) -> MonoObject*;
static auto BoxNativeMethodReturnValue(ptr<const ManagedScriptBackend> backend, const MethodDesc& method, bool is_factory, void* data, const DataAccessor* accessor) -> MonoObject*;

// Event dispatch bridge
static void ReadManagedEventArg(ptr<ManagedScriptBackend> backend, const ComplexTypeDesc& type, MonoObject* value, ManagedEventArgResult& result);
static void WriteManagedEventArg(const ComplexTypeDesc& type, const ManagedEventArgResult& result, ptr<void> dst, ptr<const DataAccessor> accessor);
static auto ResolveEventEntity(ptr<ManagedScriptBackend> backend, const ManagedAbiEventRuntime& entry, void* entity_ptr) -> nptr<Entity>;
static auto FindManagedEventSubscription(ptr<ManagedScriptBackend> backend, ptr<const Entity> entity, string_view event_name, MonoObject* handler) -> optional<uintptr_t>;
static auto GetManagedEventSubscriptionOwner(ptr<const ManagedScriptBackend> backend) noexcept -> uintptr_t;
FO_LTA_RUNS_SCRIPTS static auto DispatchManagedEvent(shared_ptr<ManagedEventSubscription> subscription, FuncCallData& call) -> Entity::EventResult;
FO_LTA_RUNS_SCRIPTS static auto DispatchManagedEventInContext(shared_ptr<ManagedEventSubscription> subscription, FuncCallData& call) -> Entity::EventResult;

// Remote-call argument marshaling
static auto SerializeManagedRemoteCallArgs(ptr<ManagedScriptBackend> backend, const vector<ArgDesc>& call_args, MonoArray* args_array, string_view name) -> vector<uint8_t>;
static void AppendManagedRawBytes(vector<uint8_t>& data, const_span<uint8_t> bytes);
static void AppendAlignedRawBytes(vector<uint8_t>& data, const_span<uint8_t> bytes, size_t alignment);
template<typename T>
static void AppendRawValue(vector<uint8_t>& data, const T& value);
template<typename T>
static void AppendAlignedRawValue(vector<uint8_t>& data, const T& value, size_t alignment);

// Managed object creation and native<->managed values
static auto CreateHashObject(ptr<const ManagedScriptBackend> backend, const hstring& value) -> MonoObject*;
static auto CreateAnyObject(ptr<const ManagedScriptBackend> backend, string_view text) -> MonoObject*;
static auto CreateEntityObject(ptr<const ManagedScriptBackend> backend, string_view type_name, FO_LTA_ACCEPTS_DESTROYED nptr<Entity> entity) -> MonoObject*;
static auto CreatePropertyEnumObject(ptr<const ManagedScriptBackend> backend, string_view owner_type_name, ptr<const Property> prop) -> MonoObject*;
static void InvokeManagedConstructor(ptr<const ManagedScriptBackend> backend, MonoClass* klass, MonoObject* obj, int32_t args_count, void** args, string_view context);
static auto CreateNativeRefTypeObject(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type, void* ref_ptr, bool adopt_reference = false) -> MonoObject*;
static auto CreateDynamicRefTypeObject(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type, span<const uint8_t> raw_data) -> MonoObject*;
static auto CreateRefTypeObject(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type, void* ref_ptr) -> MonoObject*;
static auto CreateDynamicRefTypeFromManaged(ptr<ManagedScriptBackend> backend, const BaseTypeDesc& base_type, MonoObject* value) -> refcount_nptr<DynamicRefTypeInstance>;
static void CopyManagedStructToNative(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type, MonoObject* value, void* data);
static void CopyManagedStructToPropertyData(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type, MonoObject* value, void* data);
static auto CreateStructObject(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type, void* data) -> MonoObject*;
static auto CreatePropertyStructObject(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type, span<const uint8_t> raw_data) -> MonoObject*;
static auto GetManagedStructClass(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type) -> MonoClass*;
static auto GetManagedPropertyValue(ptr<const ManagedScriptBackend> backend, MonoObject* obj, ptr<const Property> field_prop) -> MonoObject*;
static void SetManagedPropertyValue(ptr<const ManagedScriptBackend> backend, MonoObject* obj, ptr<const Property> field_prop, MonoObject* value);
static auto ResolveDynamicRefTypeField(ptr<const ManagedScriptBackend> backend, MonoObject* obj, ptr<const Property> field_prop) -> ManagedDynamicFieldAccessors;

// Managed collections (list/dictionary/delegate)
static auto CreateManagedList(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& element_type) -> MonoObject*;
static auto GetManagedListCount(ptr<const ManagedScriptBackend> backend, MonoObject* list) -> size_t;
static auto GetManagedListItem(ptr<const ManagedScriptBackend> backend, MonoObject* list, size_t index) -> MonoObject*;
static void AddManagedListItem(ptr<const ManagedScriptBackend> backend, MonoObject* list, MonoObject* item);
static auto IsManagedEntityListElement(const BaseTypeDesc& element_type) -> bool;
static auto CreateManagedEntityList(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& element_type, span<void*> entity_ptrs) -> MonoObject*;
static void ReadManagedEntityList(ptr<ManagedArrayBridgeData> array);
static auto ResolveManagedArrayObject(ptr<ManagedArrayBridgeData> array) -> MonoObject*;
static auto TakeManagedArrayResult(ptr<ManagedArrayBridgeData> array) -> MonoObject*;
static auto TakeManagedDictResult(ptr<ManagedDictBridgeData> dict) -> MonoObject*;
static void CountManagedListItemCrossing(ptr<const ManagedScriptBackend> backend);
static auto IsManagedRawArrayElement(const BaseTypeDesc& element_type) -> bool;
static auto TryReadManagedListRaw(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& element_type, MonoObject* list, span<uint8_t> dest) -> bool;
static auto TryWriteManagedListRaw(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& element_type, const ManagedObjectRoot& list_root, const_span<uint8_t> src) -> bool;
static auto CreateManagedTextArray(ptr<const ManagedScriptBackend> backend, const_span<string_view> texts) -> MonoObject*;
static auto CreateManagedTextList(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& element_type, const_span<string_view> texts) -> MonoObject*;
static auto CreateManagedDictionary(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& key_type, const BaseTypeDesc& value_type) -> MonoObject*;
static auto CreateManagedDictionaryOfList(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& key_type, const BaseTypeDesc& element_type) -> MonoObject*;
static void AddManagedDictionaryItem(ptr<const ManagedScriptBackend> backend, MonoObject* dictionary, MonoObject* key, MonoObject* value);
static auto GetManagedDelegateKey(ptr<const ManagedScriptBackend> backend, MonoObject* handler) -> string;

// Managed<->native conversion and boxing
static auto GetManagedClass(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& type) -> MonoClass*;
static auto InvokeNativeHelper(ptr<const ManagedScriptBackend> backend, const char* method_name, uint32_t args_count, void** args) -> MonoObject*;
static auto InvokeNativeBoolHelper(ptr<const ManagedScriptBackend> backend, const char* method_name, MonoObject* value) -> bool;
static auto ConvertManagedSimpleObjectToNative(ptr<ManagedScriptBackend> backend, const BaseTypeDesc& base_type, MonoObject* value, ManagedScalarValue& storage) -> void*;
static auto ConvertManagedObjectToNative(ptr<ManagedScriptBackend> backend, const ComplexTypeDesc& type, MonoObject* value, ManagedNativeValue& storage) -> void*;
static void ReconcileMutableDynamicRefTypeOwner(const ComplexTypeDesc& type, ManagedNativeValue& storage) noexcept;
static auto ManagedObjectClassMatches(MonoObject* value, MonoClass* expected_class) -> bool;
static auto ManagedObjectClassMatchesOrDerives(MonoObject* value, MonoClass* expected_class) -> bool;
static auto CanConvertManagedSimpleObjectToNative(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type, MonoObject* value) -> bool;
static auto CanConvertManagedObjectToNative(ptr<const ManagedScriptBackend> backend, const ComplexTypeDesc& type, MonoObject* value) -> bool;
static auto BoxNativeSimpleValue(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type, void* data) -> MonoObject*;
static void ValidateManagedEntityKind(const BaseTypeDesc& base_type, FO_LTA_ACCEPTS_DESTROYED nptr<Entity> entity);
static void PropertyDataToValue(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& type, uint8_t* data);
static void ValueToPropertyData(const BaseTypeDesc& type, uint8_t* data);
static void ValidateManagedFrameHandle(const ManagedAbiSlot& slot, const ArgDesc& arg, const uint8_t* slot_data, string_view owner, string_view name);

// Property value marshaling
static auto BoxSimplePropertyValue(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type, span<const uint8_t> raw_data) -> MonoObject*;
static auto BoxPropertyValue(ptr<const ManagedScriptBackend> backend, ptr<const Property> prop, span<const uint8_t> raw_data) -> MonoObject*;
static auto IsManagedBlockDictionaryProperty(ptr<const Property> prop) -> bool;
static auto BoxPropertyDictionaryBlocks(ptr<const ManagedScriptBackend> backend, ptr<const Property> prop, const_span<uint8_t> raw_data) -> MonoObject*;
static auto ConvertManagedSimpleObjectToPropertyData(ptr<ManagedScriptBackend> backend, const BaseTypeDesc& base_type, MonoObject* value) -> PropertyRawData;
static auto ConvertManagedObjectToPropertyData(ptr<ManagedScriptBackend> backend, ptr<const Property> prop, MonoObject* value) -> PropertyRawData;
static auto GetPropertyRawData(ptr<Entity> entity, ptr<const Property> prop) -> PropertyRawData;

// Managed bridge type predicates
static auto IsManagedBridgeSimpleType(const BaseTypeDesc& type) -> bool;
static auto IsManagedBridgeType(const ComplexTypeDesc& type) -> bool;
static auto IsManagedBridgeFixedDictionaryValueType(const BaseTypeDesc& type) -> bool;
static auto IsManagedBridgeDictionaryArrayValueType(const BaseTypeDesc& type) -> bool;
static auto IsManagedBridgeDictionaryProperty(ptr<const Property> prop) -> bool;
static auto IsDynamicManagedRefType(const BaseTypeDesc& base_type) -> bool;
static auto MakeManagedDynamicRefTypePropertyName(ptr<const Property> prop) -> string;

// Type/class and metadata resolution
static auto FindFOnlineClass(ptr<const ManagedScriptBackend> backend, string_view class_name) -> MonoClass*;
static auto FindNativeMethod(ptr<const ManagedScriptBackend> backend, const char* method_name, int32_t args_count) -> MonoMethod*;
static auto ResolveWrapperClass(ptr<const ManagedScriptBackend> backend, string_view type_name) -> ManagedWrapperClassEntry;
static auto FindWrapperClass(ptr<const ManagedScriptBackend> backend, string_view type_name) -> ManagedWrapperClassEntry;
static void BuildWrapperClassCache(ptr<ManagedScriptBackend> backend);
static auto GetPrimitiveClass(const BaseTypeDesc& type) -> MonoClass*;
static auto GetValueClass(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& type) -> MonoClass*;
static auto FindFieldInHierarchy(MonoClass* klass, const char* field_name) -> MonoClassField*;
static auto FindEntityTypeDesc(ptr<EngineMetadata> meta, string_view owner_type_name) -> nptr<const EntityTypeDesc>;
static auto FindRefTypeDesc(ptr<EngineMetadata> meta, string_view owner_type_name) -> nptr<const RefTypeDesc>;
static auto MakeManagedGlobalSimpleType(ptr<EngineMetadata> meta, string_view type_name) -> ComplexTypeDesc;

// Entity resolution and inner-entry helpers
static auto ResolveEntity(ptr<ManagedScriptBackend> backend, void* entity_ptr) -> ptr<Entity>;
static auto ResolveCoveredEntity(ptr<ManagedScriptBackend> backend, void* entity_ptr) -> ptr<Entity>;
static auto ResolveProtoEntityFromRawData(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type, span<const uint8_t> raw_data) -> nptr<Entity>;
static auto ExtractProtoHashFromManagedEntity(MonoObject* value) -> hstring::hash_t;
static void ValidateManagedInnerEntity(ptr<const Entity> entity);
static auto CollectManagedInnerEntities(ptr<ManagedScriptBackend> backend, ptr<const Entity> holder, hstring entry) -> vector<ptr<const Entity>>;

// Extraction and hash primitives
static auto ExtractEntityPtr(MonoObject* obj) -> Entity*;
static auto ExtractRefPtr(ptr<const ManagedScriptBackend> backend, MonoObject* obj) -> void*;
static auto ExtractNativeHstring(MonoObject* obj) -> hstring;
static auto ExtractNativeAnyText(MonoObject* obj) -> string;
static auto ResolveManagedHashValue(ptr<const ManagedScriptBackend> backend, hstring::hash_t value) -> hstring;

// Assembly loading, runtime configuration and resource cache
static auto IsManagedEntryAssemblyFileName(string_view file_name, string_view target_name) -> bool;
static auto IsManagedHostAssemblyFileName(string_view file_name) noexcept -> bool;
static auto CollectAssemblyResources(const FileSystem& resources, string_view target_name) -> vector<ManagedAssemblyResource>;
static void AppendExistingAssemblyPath(vector<string>& paths, const std::filesystem::path& dir);
static auto BuildAssemblySearchPath(const std::filesystem::path& lib_dir) -> string;
static void SetEnvironmentVariableDefault(const char* name, const char* value);
static void ConfigureManagedRuntime(const std::filesystem::path& runtime_dir, bool interpreter_only);
static void AddManagedAssemblyCacheByte(uint64_t& hash, uint8_t byte) noexcept;
static auto MakeManagedAssemblyCacheKey(const vector<ManagedAssemblyResource>& assembly_resources) noexcept -> string;
static auto IsSameManagedAssemblyCacheFile(const std::filesystem::path& disk_path, const_span<uint8_t> assembly_data) -> bool;
static auto RestoreAssemblyResources(const vector<ManagedAssemblyResource>& assembly_resources, string_view cache_dir) -> unordered_map<string, std::filesystem::path>;
static auto CollectBakeOutputAssemblyPaths(string_view bake_output_dir, string_view target_name) -> vector<std::filesystem::path>;

// Low-level Mono/string primitives
static auto GetDomainOrThrow(void* domain) -> MonoDomain*;
static auto MakeManagedPathArray(MonoDomain* domain, const vector<std::filesystem::path>& paths) -> MonoArray*;
template<typename T>
static auto GetManagedArrayElement(MonoArray* array, size_t index) -> T;
static void SetManagedArrayReference(MonoArray* array, size_t index, MonoObject* value);
static auto ToStringAndFree(MonoString* text) -> string;
static auto NewManagedGcHandle(MonoObject* obj, mono_bool pinned) -> uint32_t;
static void CountMetadataLookup() noexcept;
static void CountManagedObject() noexcept;
static auto ManagedObjectToString(MonoObject* obj) -> string;
static void ThrowIfManagedException(ptr<const ManagedScriptBackend> backend, MonoObject* exception, string_view context, nptr<ManagedScriptEntryScope> entry = nullptr);

// Helper struct definitions

struct ManagedScalarValue
{
    alignas(std::max_align_t) std::array<uint8_t, PropertyRawData::LOCAL_BUF_SIZE> Local {};
    vector<uint8_t> Dynamic {};
    string Text {};
    any_t Any {};
    hstring Hash {};
    // The managed wrapper of a passed entity may go while the value is still in use
    refcount_nptr<Entity> EntityOwner {};
    // What native code reads and may replace, past the counter of the owner
    nptr<Entity> EntitySlot {};
    refcount_nptr<DynamicRefTypeInstance> DynamicRefType {};
    nptr<void> RefTypePtr {};
};

static auto AllocateManagedScalarValue(ManagedScalarValue& storage, const BaseTypeDesc& type) -> void*
{
    size_t size {type.Size};

    if (size <= storage.Local.size()) {
        return storage.Local.data();
    }

    storage.Dynamic.resize(size);
    return storage.Dynamic.data();
}

// A GC handle preserves managed objects across native allocation and invocation boundaries
class ManagedObjectRoot
{
public:
    ManagedObjectRoot() = default;
    ManagedObjectRoot(const ManagedObjectRoot&) = delete;
    ManagedObjectRoot(ManagedObjectRoot&& other) noexcept :
        _objectHandle {std::exchange(other._objectHandle, 0)}
    {
    }
    auto operator=(const ManagedObjectRoot&) -> ManagedObjectRoot& = delete;
    auto operator=(ManagedObjectRoot&&) -> ManagedObjectRoot& = delete;

    ~ManagedObjectRoot()
    {
        if (_objectHandle != 0) {
            mono_gchandle_free(_objectHandle);
        }
    }

    [[nodiscard]] auto GetObject() const -> MonoObject* { return _objectHandle != 0 ? mono_gchandle_get_target(_objectHandle) : nullptr; }

    void SetObject(MonoObject* object)
    {
        if (_objectHandle != 0) {
            mono_gchandle_free(_objectHandle);
            _objectHandle = 0;
        }
        if (object != nullptr) {
            _objectHandle = NewManagedGcHandle(object, 0);
        }
    }

private:
    uint32_t _objectHandle {};
};

class ManagedGcHandleOwner
{
public:
    ManagedGcHandleOwner() = default;
    ManagedGcHandleOwner(const ManagedGcHandleOwner&) = delete;
    ManagedGcHandleOwner(ManagedGcHandleOwner&&) = delete;
    auto operator=(const ManagedGcHandleOwner&) -> ManagedGcHandleOwner& = delete;
    auto operator=(ManagedGcHandleOwner&&) -> ManagedGcHandleOwner& = delete;
    ~ManagedGcHandleOwner() { ReleaseManagedGcHandle(_domain, _handle); }

    [[nodiscard]] auto GetDomain() const noexcept -> nptr<MonoDomain> { return _domain; }
    [[nodiscard]] auto GetHandle() const noexcept -> uint32_t { return _handle; }

    void Acquire(ptr<MonoDomain> domain, MonoObject* object)
    {
        FO_VERIFY_AND_THROW(_handle == 0, "Managed GC handle is already acquired");
        _domain = domain;

        if (object != nullptr) {
            _handle = NewManagedGcHandle(object, false);
        }
    }

private:
    nptr<MonoDomain> _domain {};
    uint32_t _handle {};
};

struct ManagedArrayBridgeData
{
    // The root outlives all bridge storage during teardown
    ManagedObjectRoot Root {};
    nptr<ManagedScriptBackend> Backend {};
    ComplexTypeDesc Type {};
    vector<ManagedScalarValue> Elements {};
    // What an entity list holds instead of Elements: its items come over together and need no conversion storage
    vector<refcount_nptr<Entity>> Entities {};
    vector<nptr<Entity>> EntitySlots {};
    // Entities native code returned, held until the managed list is built from all of them at once
    vector<refcount_nptr<Entity>> ReturnedEntities {};
    bool HasReturnedEntities {};
};

// Key conversion can enter managed code and move the array before the value is read
class ManagedDictionarySnapshot
{
public:
    [[nodiscard]] auto IsLoaded() const -> bool { return _entries.GetObject() != nullptr; }
    [[nodiscard]] auto GetKey(size_t index) const -> nptr<MonoObject> { return GetSlot(index, 0); }
    [[nodiscard]] auto GetValue(size_t index) const -> nptr<MonoObject> { return GetSlot(index, 1); }

    auto Read(ptr<const ManagedScriptBackend> backend, const ManagedObjectRoot& dictionary) -> size_t;
    void Clear() { _entries.SetObject(nullptr); }

private:
    auto GetSlot(size_t index, size_t offset) const -> nptr<MonoObject>;

    ManagedObjectRoot _entries {};
};

struct ManagedDictBridgeData
{
    // The root outlives all bridge storage during teardown
    ManagedObjectRoot Root {};
    ManagedDictionarySnapshot Entries {};
    nptr<ManagedScriptBackend> Backend {};
    ComplexTypeDesc Type {};
    vector<ManagedScalarValue> Keys {};
    vector<ManagedScalarValue> Values {};
};

struct ManagedCallbackBridgeData
{
    nptr<ManagedScriptBackend> Backend {};
    ComplexTypeDesc Type {};
    hstring Name {};

    // Release the handle before destroying the remaining callback state
    ManagedGcHandleOwner Handler {};
};

class ManagedDataAccessor final : public DataAccessor
{
public:
    [[nodiscard]] auto GetBackendIndex() const noexcept -> int32_t override { return ScriptSystemBackend::MANAGED_BACKEND_INDEX; }

    [[nodiscard]] auto GetArraySize(ptr<void> data) const -> size_t override
    {
        auto array {data.reinterpret_as<ManagedArrayBridgeData>()};

        if (IsManagedEntityListElement(array->Type.BaseType)) {
            (void)ResolveManagedArrayObject(array);
            ReadManagedEntityList(array);
            return array->Entities.size();
        }

        return GetManagedListCount(array->Backend, array->Root.GetObject());
    }

    [[nodiscard]] auto GetArrayElement(ptr<void> data, size_t index) const -> ptr<void> override
    {
        auto array {data.reinterpret_as<ManagedArrayBridgeData>()};

        // Reading the size of an entity list has already brought all its items over
        if (IsManagedEntityListElement(array->Type.BaseType)) {
            return &array->EntitySlots.at(index);
        }

        if (array->Elements.size() <= index) {
            array->Elements.resize(index + 1);
        }

        MonoObject* item {GetManagedListItem(array->Backend, array->Root.GetObject(), index)};
        return ConvertManagedSimpleObjectToNative(array->Backend, array->Type.BaseType, item, array->Elements[index]);
    }

    [[nodiscard]] auto ReadArrayRaw(ptr<void> data, span<uint8_t> dest) const -> bool override
    {
        auto array {data.reinterpret_as<ManagedArrayBridgeData>()};
        return TryReadManagedListRaw(array->Backend, array->Type.BaseType, array->Root.GetObject(), dest);
    }

    [[nodiscard]] auto GetDictSize(ptr<void> data) const -> size_t override
    {
        auto dict {data.reinterpret_as<ManagedDictBridgeData>()};
        size_t count {dict->Entries.Read(dict->Backend, dict->Root)};

        // A mutable event keeps all converted pairs until the last conversion succeeds
        dict->Keys.resize(count);
        dict->Values.resize(count);
        return count;
    }

    [[nodiscard]] auto GetDictElement(ptr<void> data, size_t index) const -> pair<ptr<void>, ptr<void>> override
    {
        auto dict {data.reinterpret_as<ManagedDictBridgeData>()};
        FO_VERIFY_AND_THROW(dict->Type.KeyType, "Dictionary bridge has no key type");

        if (!dict->Entries.IsLoaded()) {
            (void)GetDictSize(data);
        }

        auto key {dict->Entries.GetKey(index)};
        ptr<void> native_key {ConvertManagedSimpleObjectToNative(dict->Backend, *dict->Type.KeyType, key.get(), dict->Keys[index])};

        auto value {dict->Entries.GetValue(index)};
        ptr<void> native_value {ConvertManagedSimpleObjectToNative(dict->Backend, dict->Type.BaseType, value.get(), dict->Values[index])};
        return {native_key, native_value};
    }

    [[nodiscard]] auto GetCallback(ptr<void> data) const -> unique_del_nptr<const ScriptFuncDesc> override { return CreateManagedCallbackDesc(data.reinterpret_as<ManagedCallbackBridgeData>()); }

    void ClearArray(ptr<void> data) const override
    {
        auto array {data.reinterpret_as<ManagedArrayBridgeData>()};

        if (IsManagedEntityListElement(array->Type.BaseType)) {
            array->ReturnedEntities.clear();
            array->HasReturnedEntities = true;
        }
        else {
            array->Root.SetObject(CreateManagedList(array->Backend, array->Type.BaseType));
        }

        array->Elements.clear();
    }

    void AddArrayElement(ptr<void> data, ptr<void> value) const override
    {
        auto array {data.reinterpret_as<ManagedArrayBridgeData>()};

        if (array->HasReturnedEntities) {
            nptr<Entity> entity {*value.reinterpret_as<Entity*>()};
            array->ReturnedEntities.emplace_back(entity.try_hold_ref());
            return;
        }

        MonoObject* item {BoxNativeSimpleValue(array->Backend, array->Type.BaseType, value.get())};
        AddManagedListItem(array->Backend, array->Root.GetObject(), item);
    }

    auto WriteArrayRaw(ptr<void> data, const_span<uint8_t> src) const -> bool override
    {
        auto array {data.reinterpret_as<ManagedArrayBridgeData>()};

        if (!IsManagedRawArrayElement(array->Type.BaseType)) {
            return false;
        }

        // The bridge keeps its old list until the new one is filled, the same way ClearArray replaces it
        ManagedObjectRoot list {};
        list.SetObject(CreateManagedList(array->Backend, array->Type.BaseType));

        if (!TryWriteManagedListRaw(array->Backend, array->Type.BaseType, list, src)) {
            return false;
        }

        array->Root.SetObject(list.GetObject());
        array->Elements.clear();
        return true;
    }

    void ClearDict(ptr<void> data) const override
    {
        auto dict {data.reinterpret_as<ManagedDictBridgeData>()};
        FO_VERIFY_AND_THROW(dict->Type.KeyType, "Dictionary bridge has no key type");
        dict->Root.SetObject(CreateManagedDictionary(dict->Backend, *dict->Type.KeyType, dict->Type.BaseType));
        dict->Entries.Clear();
        dict->Keys.clear();
        dict->Values.clear();
    }

    void AddDictElement(ptr<void> data, ptr<void> key, ptr<void> value) const override
    {
        auto dict {data.reinterpret_as<ManagedDictBridgeData>()};
        FO_VERIFY_AND_THROW(dict->Type.KeyType, "Dictionary bridge has no key type");
        ManagedObjectRoot managed_key {};
        managed_key.SetObject(BoxNativeSimpleValue(dict->Backend, *dict->Type.KeyType, key.get()));
        MonoObject* managed_value {BoxNativeSimpleValue(dict->Backend, dict->Type.BaseType, value.get())};
        AddManagedDictionaryItem(dict->Backend, dict->Root.GetObject(), managed_key.GetObject(), managed_value);
        dict->Entries.Clear();
    }
};

static const ManagedDataAccessor MANAGED_DATA_ACCESSOR {};

struct ManagedNativeValue : ManagedScalarValue
{
    // One collection or none: as an element it ends with this value, so nothing that it names is kept longer
    vector<ManagedArrayBridgeData> Array {};
    vector<ManagedDictBridgeData> Dict {};
    unique_nptr<ManagedCallbackBridgeData> Callback {};
};

// What a handler left in one mutable event argument, converted but not yet written. The storage backs every pointer
struct ManagedEventArgResult
{
    ManagedNativeValue Storage {};
    nptr<void> Value {};
    vector<ptr<void>> Elements {};
    vector<pair<ptr<void>, ptr<void>>> Entries {};
};

struct ManagedEventSubscription
{
    nptr<ManagedScriptBackend> Backend {};
    vector<ComplexTypeDesc> Args {};
    bool HasExplicitResult {};
    int32_t EventId {-1};
    bool UsesScalarFrame {};
    vector<ManagedAbiSlot> Slots {};
    uint16_t FrameSize {};
    nptr<MonoMethod> AdaptInvoke {};

    // Release the handle before destroying the remaining subscription state
    ManagedGcHandleOwner Handler {};
};

// Mirrors FOnline.NativeCallTexts, which holds the strings of a call on the managed stack beside its frame
struct ManagedCallTexts
{
    array<MonoString*, MANAGED_ABI_MAX_TEXT_ARGS> Args {};
    MonoString* Result {};
};

struct ManagedAbiMethodRuntime
{
    nptr<const MethodDesc> Method {};
    string Owner {};
    bool IsRefType {};
    bool UsesScalarFrame {};
    bool UsesTexts {};
    vector<ManagedAbiSlot> Args {};
    ManagedAbiSlot Ret {};
    uint16_t FrameSize {};
    uint16_t ResultOffset {};
};

struct ManagedAbiEventRuntime
{
    nptr<const EntityTypeDesc> Desc {};
    nptr<const EntityEventDesc> Event {};
    string Owner {};
    string Name {};
    bool IsGlobal {};
    bool UsesScalarFrame {};
    vector<ManagedAbiSlot> Args {};
    uint16_t FrameSize {};
};

// Parsed copy of a project custom setting, valid while the custom map generation it was parsed at holds
class ManagedCustomSettingCache final
{
public:
    [[nodiscard]] auto Find(uint64_t generation) const noexcept -> optional<uint64_t>
    {
        if (_generation.load(std::memory_order_acquire) != generation) {
            return std::nullopt;
        }

        return _value.load(std::memory_order_relaxed);
    }

    // Only a newer reading replaces the kept one, or a late worker would leave its old value under a newer generation
    void Keep(uint64_t generation, uint64_t value) FO_TSA_EXCLUDES(_storeLocker)
    {
        scoped_lock locker {_storeLocker};
        uint64_t kept_generation {_generation.load(std::memory_order_relaxed)};

        if (kept_generation == NO_GENERATION || kept_generation < generation) {
            _value.store(value, std::memory_order_relaxed);
            _generation.store(generation, std::memory_order_release);
        }
    }

private:
    static constexpr uint64_t NO_GENERATION {std::numeric_limits<uint64_t>::max()};

    // Readers take no lock, so the value is stored before the generation that vouches for it, by one worker at a time
    mutex _storeLocker {};
    std::atomic<uint64_t> _generation {NO_GENERATION};
    std::atomic<uint64_t> _value {};
};

struct ManagedAbiSettingRuntime
{
    string Name {};
    ManagedAbiValueKind Kind {};
    bool UsesTypedBridge {};
    nptr<const NumericSettingAccess> Builtin {};
    ManagedCustomSettingCache Custom {};
};

struct ManagedAbiInnerRuntime
{
    hstring Entry {};
    string Owner {};
    string TargetType {};
};

struct ManagedAbiRuntimeState
{
    uint64_t Hash {};
    bool Bound {};
    vector<ManagedAbiMethodRuntime> Methods {};
    vector<ManagedAbiEventRuntime> Events {};
    vector<ManagedAbiSettingRuntime> Settings {};
    vector<ManagedAbiInnerRuntime> Inners {};
    // Diagnostic, fed from any worker; off until a test first reads it
    std::atomic<bool> CountInnerEntityVisits {};
    std::atomic<uint64_t> InnerEntityVisits {};
};

struct ManagedAssemblyResource
{
    string ResourcePath {};
    string FileName {};
    vector<uint8_t> Data {};
};

struct ManagedWrapperClassEntry
{
    nptr<MonoClass> Class {};
    nptr<MonoMethod> PointerCtor {};
    nptr<MonoMethod> AdoptNativeReference {};
    nptr<MonoMethod> AcquireNativeReference {};
};

struct ManagedDynamicFieldAccessors
{
    nptr<MonoMethod> Getter {};
    nptr<MonoMethod> Setter {};
};

// Native helpers the bridge invokes by name, resolved once when the ABI binds
static constexpr array<pair<string_view, int32_t>, 20> MANAGED_NATIVE_HELPERS {{
    {"IsDelegate", 1},
    {"IsDictionary", 1},
    {"IsList", 1},
    {"AddDictionaryItem", 3},
    {"AddListItem", 2},
    {"CreateDictionary", 2},
    {"CreateDictionaryFromBlocks", 7},
    {"CreateDictionaryOfList", 2},
    {"CreateList", 1},
    {"CreateTextList", 2},
    {"DescribeScriptEntry", 1},
    {"DescribeException", 1},
    {"EventHandlersEqual", 2},
    {"GetDelegateKey", 1},
    {"GetDictionaryEntries", 1},
    {"GetListCount", 1},
    {"GetListItem", 2},
    {"InvokeCallback", 3},
    {"InvokeTrackedCallback", 5},
    {"InvokeEvent", 4},
}};

// Backend-scoped lookups shared by every worker of the engine. Wrapper classes are filled once when the ABI binds and
// only read afterwards; adapters are resolved at registration, which any worker may do, so they take the lock
struct ManagedBackendCaches
{
    unordered_map<string, ManagedWrapperClassEntry> WrapperClasses {};
    unordered_map<string, nptr<MonoMethod>> NativeMethods {};
    // Every FOnline class the bridge names at run time, and the property accessors of every dynamic ref type field
    unordered_map<string, nptr<MonoClass>> Classes {};
    unordered_map<const Property*, ManagedDynamicFieldAccessors> DynamicFields {};
    // By event id: the generated AdaptInvoke of an event that dispatches through a frame, null for a boxed one
    vector<nptr<MonoMethod>> EventAdapters {};
    mutex CallbackAdaptersLocker {};
    unordered_map<string, nptr<MonoMethod>> CallbackAdapters FO_TSA_GUARDED_BY(CallbackAdaptersLocker) {};
    // Diagnostic counters stay off until a test first reads them: a production dispatch pays one relaxed load
    std::atomic<bool> CountDispatches {};
    std::atomic<uint64_t> TypedCallbackDispatches {};
    std::atomic<uint64_t> BoxedCallbackDispatches {};
    std::atomic<uint64_t> ContinuationPumps {};
    std::atomic<uint64_t> ListItemCrossings {};
};

// Built once per callback registration: the native signature, the frame layout it maps to and the generated adapter
// that reads that frame; a null adapter means the signature stays on the boxed path
struct ManagedCallbackPlan
{
    ComplexTypeDesc Ret {};
    vector<ComplexTypeDesc> Args {};
    ManagedAbiCallbackLayout Layout {};
    nptr<MonoMethod> Adapter {};
    nptr<BaseEngine> Engine {};
    bool IsAsync {};
    bool IsRemoteCall {};
};

// Static free-function definitions (same order as the declarations above)

// === Backend binding and lifecycle ===

void ManagedScriptBackend::UnbindBackend()
{
    for (nptr<void> unbind : _backendUnbinds) {
        MonoObject* exception {nullptr};
        (void)InvokeManagedHelper(unbind.reinterpret_as<MonoMethod>().get(), nullptr, nullptr, &exception);
        ThrowIfManagedException(this, exception, "Managed backend unbinding failed");
    }

    _backendUnbinds.clear();
}

void ManagedScriptBackend::EnableDeepEntityWrapperTracking()
{
    // The core scripts always keep the live wrapper count; this arms the weak table that names what it reports. A backend with no
    // engine behind its metadata (the baker's) has no settings to read and stays counting only, naming being a running-game diagnostic
    nptr<GlobalSettings> settings {GetBackendSettings(this)};

    if (!settings || !settings->Script.ManagedDeepTrackEntityWrappers) {
        return;
    }

    for (auto image : _images) {
        MonoMethod* method {RequireCoreMethodInImage(image, "EntityWrapperTracker", "EnableDeepWrapperTracking", 0)};
        (void)InvokeManagedScript(this, method, nullptr, nullptr, "Enabling managed entity wrapper tracking failed");
    }
}

void ManagedScriptBackend::StopEntityFinalizerReleases()
{
    if (_entityFinalizerReleasesStopped || _images.empty()) {
        return;
    }

    ManagedThreadAttachment managed_thread {GetDomainOrThrow(GetDomain())};

    for (auto image : _images) {
        MonoMethod* method {RequireCoreMethodInImage(image, "EntityWrapperTracker", "StopFinalizerReleases", 0)};
        (void)InvokeManagedScript(this, method, nullptr, nullptr, "Stopping managed entity finalizer releases failed");
    }

    _entityFinalizerReleasesStopped = true;
}

void ManagedScriptBackend::BeginManagedTeardown()
{
    for (auto image : _images) {
        MonoMethod* method {RequireCoreMethodInImage(image, "Native", "BeginBackendTeardown", 0)};
        (void)InvokeManagedScript(this, method, nullptr, nullptr, "Beginning managed backend teardown failed");
    }
}

void ManagedScriptBackend::ClearScriptStatics() noexcept
{
    FO_TRACE_ZONE(Script);

    // Done in managed code: mono_field_static_set_value leaves the static area disagreeing with the root descriptor the collector
    // scans it by, which a bisection pinned to the very first field written
    for (auto image : _images) {
        safe_call([this, image] {
            // Reading a static can run its type initializer, which can still call the bound backend
            MonoMethod* method {RequireCoreMethodInImage(image, "ScriptStaticCleanup", "ClearScriptStatics", 0)};
            MonoObject* result {InvokeManagedScript(this, method, nullptr, nullptr, "Clearing script statics failed")};

            if (result != nullptr) {
                string report {ToStringAndFree(reinterpret_cast<MonoString*>(result))};

                if (!report.empty()) {
                    logging::write("Script statics on shutdown: {}", report);
                }
            }
        });
    }
}

void ManagedScriptBackend::FinalizeManagedObjects() noexcept
{
    FO_TRACE_ZONE(Script);

    // A finalized wrapper can drop the last reference to another. Domain unloading is not a root-domain finalizer wait
    constexpr int32_t PASS_LIMIT {8};

    for (auto image : _images) {
        safe_call([this, image] {
            MonoMethod* collect_method {RequireCoreMethodInImage(image, "EntityWrapperTracker", "CollectAndWaitForFinalizers", 1)};
            time_meter collect_time {};

            // A timed-out or failed collection must still leave a wrapper report for diagnosis
            safe_call([&] {
#if FO_WEB
                for (int32_t pass {0}; pass < PASS_LIMIT; pass++) {
                    (void)InvokeEntityWrapperTrackerCollect(this, collect_method, 1);

                    // Run finalizers outside managed collection
                    mono_background_exec();
                    int32_t outstanding {InvokeEntityWrapperTrackerCollect(this, collect_method, 0)};

                    if (outstanding == 0) {
                        break;
                    }
                }
#else
                (void)InvokeEntityWrapperTrackerCollect(this, collect_method, PASS_LIMIT);
#endif
            });

            timespan collect_duration {collect_time.get_duration()};
            MonoMethod* dump_method {RequireCoreMethodInImage(image, "EntityWrapperTracker", "DumpOutstandingWrappers", 0)};
            string report {InvokeEntityWrapperTrackerDump(this, dump_method)};

            if (!report.empty()) {
                logging::write("Managed wrapper tracking: {}, collected in {}", report, collect_duration);
            }
        });
    }
}

// Every entry assembly is unbound and its finalizers no longer release, so the wrapper references are final
void ManagedScriptBackend::DrainEntityReferences()
{
    int64_t released {_entityRefs.Drain()};

    if (released != 0) {
        logging::write("Managed entity references returned at shutdown: {}", released);
    }
}

// The calling assembly passes the backend bound to its own load context; zero means that backend is already torn down
static auto ResolveBoundBackend(void* backend_ptr) -> ptr<ManagedScriptBackend>
{
    nptr<ManagedScriptBackend> backend {cast_from_void<ManagedScriptBackend*>(backend_ptr)};

    if (!backend || !backend->GetMetadata()) {
        throw ScriptSystemException("Managed backend is not bound");
    }

    return backend;
}

static auto GetEntityManagerOrThrow(ptr<ManagedScriptBackend> backend) -> ptr<EntityManagerApi>
{
    nptr<EngineMetadata> meta {backend->GetMetadata()};
    nptr<EntityManagerApi> entity_mngr {meta.dyn_cast<EntityManagerApi>()};

    if (!entity_mngr) {
        throw ScriptSystemException("Managed entity manager is not available");
    }

    return entity_mngr;
}

static auto GetTargetName(EngineSideKind side) -> string_view
{
    switch (side) {
    case EngineSideKind::ServerSide:
        return "Server";
    case EngineSideKind::ClientSide:
        return "Client";
    case EngineSideKind::MapperSide:
        return "Mapper";
    default:
        return "Server";
    }
}

static auto GetBackendSettings(ptr<ManagedScriptBackend> backend) -> nptr<GlobalSettings>
{
    nptr<BaseEngine> engine {backend->GetEngine()};

    if (engine) {
        return engine->Settings;
    }

    return nullptr;
}

// === Script entries, exceptions and stack traces ===

// Every native call into script code goes through an entry, which is what places its frames in native stack traces
static auto InvokeManagedScript(ptr<const ManagedScriptBackend> backend, MonoMethod* method, MonoObject* obj, void** args, string_view context) -> MonoObject*
{
    ManagedScriptEntryScope entry {method};
    (void)stack_trace::save_resume_point(entry.GetBirthPoint());
    MonoObject* exception {nullptr};
    MonoObject* result {mono_runtime_invoke(method, obj, args, &exception)};
    entry.Leave();
    ThrowIfManagedException(backend, exception, context, &entry);
    return result;
}

static void InvokeManagedScriptDelegate(ptr<const ManagedScriptBackend> backend, MonoObject* delegate_obj, string_view context)
{
    // The delegate target is not known natively, so the entry claims whichever frames run under its invoke
    ManagedScriptEntryScope entry {nullptr};
    (void)stack_trace::save_resume_point(entry.GetBirthPoint());
    MonoObject* exception {nullptr};
    mono_runtime_delegate_invoke(delegate_obj, nullptr, &exception);
    entry.Leave();
    ThrowIfManagedException(backend, exception, context, &entry);
}

// Helpers of the core scripts do not need a script entry, but some of them ask the scripts all the same: a collection for its
// items, an exception for its text. Such code must not change the world under native code that only converts a value
static auto InvokeManagedHelper(MonoMethod* method, MonoObject* obj, void** args, MonoObject** exception) -> MonoObject*
{
    WorldChangeBan change_ban {};
    return mono_runtime_invoke(method, obj, args, exception);
}

// Every native entry into script code runs its synchronization context here, so one place measures it against
// Script.OverrunReportMs; a run that throws is reported by its exception instead
static void RunManagedScriptEntry(ptr<ManagedScriptBackend> backend, ptr<BaseEngine> engine, const function<MonoObject*()>& get_entry, const function<void()>& callback)
{
    FO_TRACE_ZONE(Script);

    // In a browser every clock read leaves the module, so a disabled report spares both of them
    if (engine->Settings->Script.OverrunReportMs == 0) {
        (void)engine->RunScriptContext(callback);
        return;
    }

    time_meter run_time {};
    timespan lock_wait_duration {engine->RunScriptContext(callback)};
    ReportManagedScriptOverrun(backend, engine, run_time.get_duration(), lock_wait_duration, get_entry);
}

// The same two measurements AngelScriptContextManager::RunContext reports, so both backends read alike in a log
static void ReportManagedScriptOverrun(ptr<ManagedScriptBackend> backend, ptr<BaseEngine> engine, timespan total_duration, timespan lock_wait_duration, const function<MonoObject*()>& get_entry)
{
    timespan overrun_time {std::chrono::milliseconds(engine->Settings->Script.OverrunReportMs)};

    if (!overrun_time || is_run_in_debugger() || engine->IsStartingUp()) {
        return;
    }

    timespan execution_duration {total_duration >= lock_wait_duration ? total_duration - lock_wait_duration : timespan::zero};

    // Resolving an entry crosses back into Mono even when the script itself did almost no work
    if (execution_duration < overrun_time && lock_wait_duration < overrun_time) {
        return;
    }

    if constexpr (!FO_DEBUG) {
        string entry_name {DescribeManagedScriptEntry(backend, get_entry)};

        engine->ReportScriptOverrun(entry_name, execution_duration, lock_wait_duration, total_duration, overrun_time);
    }
}

static auto DescribeManagedScriptEntry(ptr<ManagedScriptBackend> backend, const function<MonoObject*()>& get_entry) -> string
{
    ManagedThreadAttachment managed_thread {GetDomainOrThrow(backend->GetDomain())};
    void* args[] {get_entry()};
    return ToStringAndFree(reinterpret_cast<MonoString*>(InvokeNativeHelper(backend, "DescribeScriptEntry", 1, args)));
}

// Script code reports an exception it caught itself; see ScriptExceptions.Record
static void NativeReportException(MonoString* summary, MonoString* native_error, MonoArray* frames) noexcept
{
    try {
        string summary_str {ToStringAndFree(summary)};
        nptr<ManagedScriptEntryScope> entry {ManagedScriptEntryScope::GetInnermostRunning()};

        // A native failure handed to script as an error string is reported as the native exception it was
        if (entry && native_error != nullptr) {
            if (std::exception_ptr crossed {entry->FindCrossedNativeException(native_error)}) {
                try {
                    std::rethrow_exception(crossed);
                }
                catch (const std::exception& ex) {
                    exceptions::report_and_continue(ex);
                }

                return;
            }
        }

        stack_trace::data st {stack_trace::get()};
        stack_trace::splice_caught_script_frames(st, MakeManagedExceptionLayer(ReadManagedExceptionFrames(frames)));
        exceptions::report_and_continue(ScriptException(st, "Managed script exception", summary_str));
    }
    catch (const std::exception& ex) {
        exceptions::report_and_continue(ex);
    }
    catch (...) {
        FO_UNKNOWN_EXCEPTION();
    }
}

// Called from the catch of an internal call. Script receives the message, and the running entry keeps the exception
// in case script lets the error propagate
static auto MakeManagedNativeError(const std::exception& ex) -> MonoString*
{
    MonoString* message {mono_string_new(mono_domain_get(), ex.what())};

    // No managed string comes out of a text that is not valid UTF-8, and null would tell the caller of success
    if (!message) {
        message = mono_string_new(mono_domain_get(), "Native call failed with a message that is not valid UTF-8");
    }

    if (nptr<ManagedScriptEntryScope> entry {ManagedScriptEntryScope::GetInnermostRunning()}) {
        entry->SetCrossedNativeException(std::current_exception(), message);
    }

    return message;
}

// The body of an internal call whose managed wrapper throws the returned error; see AddInternalCall
template<typename Body>
static auto CaptureNativeError(Body&& body) noexcept -> MonoString*
{
    try {
        body();
        return nullptr;
    }
    catch (const std::exception& ex) {
        return MakeManagedNativeError(ex);
    }
    catch (...) {
        FO_UNKNOWN_EXCEPTION();
    }
}

template<typename Body>
static auto CaptureNativeError(MonoString** error, Body&& body) noexcept -> decltype(body())
{
    FO_STRONG_ASSERT(error != nullptr, "Managed internal call error output is null");
    *error = nullptr;

    try {
        return body();
    }
    catch (const std::exception& ex) {
        *error = MakeManagedNativeError(ex);
        return {};
    }
    catch (...) {
        FO_UNKNOWN_EXCEPTION();
    }
}

static void CollectManagedScriptStackLayers(const stack_trace::data& st, std::vector<stack_trace::script_layer>& out_layers) noexcept
{
    try {
        // Script frames exist on a thread only under a running entry, which also proves the thread is attached
        nptr<ManagedScriptEntryScope> entry {ManagedScriptEntryScope::GetInnermostRunning()};

        if (!entry) {
            return;
        }

        ManagedStackWalk walk {};
        walk.Entry = entry;
        mono_stack_walk(&CollectManagedStackFrame, &walk);

        if (!walk.Layer.script_frames.empty()) {
            walk.Layers.emplace_back(std::move(walk.Layer));
        }

        if (walk.Layers.empty()) {
            return;
        }

        MonoDomain* domain {mono_get_root_domain()};
        AppendRuntimeNativeFrames(domain, {st.native_frames.data(), st.native_frame_count}, walk.Layers.front());

        for (nptr<ManagedScriptEntryScope> running {entry}; running; running = running->GetNextRunning()) {
            running->AppendBirthRuntimeFrames(domain, walk.Layers.front());
        }

        for (stack_trace::script_layer& layer : walk.Layers) {
            out_layers.emplace_back(std::move(layer));
        }
    }
    catch (...) {
        break_into_debugger();
    }
}

// Visits frames innermost first. A run of script frames ends at the runtime-invoke wrapper native code entered it through
static auto CollectManagedStackFrame(MonoMethod* method, int32_t native_offset, int32_t il_offset, mono_bool managed, void* data) -> mono_bool
{
    ignore_unused(native_offset);

    try {
        auto walk {cast_from_void<ManagedStackWalk*>(data).as_ptr()};

        if (managed != 0) {
            FO_VERIFY_AND_THROW(method != nullptr, "Managed stack frame has no method");

            if (optional<stack_trace::frame> frame {MakeManagedStackFrame(method, il_offset)}) {
                walk->Layer.script_frames.emplace_back(std::move(*frame));
                walk->OutermostMethod = method;
            }
        }
        else if (walk->Entry && !walk->Layer.script_frames.empty() && IsManagedRuntimeInvokeWrapper(method)) {
            nptr<MonoMethod> entry_method {walk->Entry->GetMethod()};

            // An invoke that no entry recorded, such as a class constructor or an internal helper, stays in the enclosing run
            if (!entry_method || entry_method == walk->OutermostMethod) {
                walk->Entry->CopyBirthFrames(walk->Layer);
                walk->Layers.emplace_back(std::exchange(walk->Layer, stack_trace::script_layer {}));
                walk->Entry = walk->Entry->GetNextRunning();
            }
        }

        return 0;
    }
    catch (...) {
        return 1;
    }
}

static auto DescribeManagedException(ptr<const ManagedScriptBackend> backend, MonoObject* exception, nptr<ManagedScriptEntryScope> entry) -> ManagedExceptionDescription
{
    ManagedExceptionDescription description {};

    // The describing helper is part of the core scripts, which are not loaded while the load context itself is created
    if (backend->GetImages().empty()) {
        description.Summary = ManagedObjectToString(exception);
        return description;
    }

    MonoMethod* describe_method {FindNativeMethod(backend, "DescribeException", 1)};

    void* args[] {exception};
    MonoObject* describe_exception {nullptr};
    ManagedObjectRoot result {};
    result.SetObject(InvokeManagedHelper(describe_method, nullptr, args, &describe_exception));
    FO_VERIFY_AND_THROW(describe_exception == nullptr && result.GetObject() != nullptr, "Managed exception description failed", ManagedObjectToString(describe_exception), ManagedObjectToString(exception));

    auto parts {reinterpret_cast<MonoArray*>(result.GetObject())};
    FO_VERIFY_AND_THROW(mono_array_length(parts) == 3, "Managed exception description must hold summary, native error and frames", mono_array_length(parts));

    description.Summary = ToStringAndFree(reinterpret_cast<MonoString*>(GetManagedArrayElement<MonoObject*>(parts, 0)));

    if (entry) {
        description.NativeException = entry->FindCrossedNativeException(reinterpret_cast<MonoString*>(GetManagedArrayElement<MonoObject*>(parts, 1)));
    }

    description.Frames = ReadManagedExceptionFrames(reinterpret_cast<MonoArray*>(GetManagedArrayElement<MonoObject*>(parts, 2)));
    return description;
}

static auto ReadManagedExceptionFrames(MonoArray* frames) -> vector<pair<ptr<MonoMethod>, int32_t>>
{
    size_t values_count {frames != nullptr ? mono_array_length(frames) : 0};
    FO_VERIFY_AND_THROW(values_count % 2 == 0, "Managed exception frames must pair a method handle with an IL offset", values_count);

    vector<pair<ptr<MonoMethod>, int32_t>> result {};
    result.reserve(values_count / 2);

    for (size_t i {0}; i < values_count; i += 2) {
        int64_t method_handle {GetManagedArrayElement<int64_t>(frames, i)};
        int64_t il_offset {GetManagedArrayElement<int64_t>(frames, i + 1)};
        FO_VERIFY_AND_THROW(method_handle != 0, "Managed exception frame has no method handle", i);
        result.emplace_back(std::bit_cast<MonoMethod*>(numeric_cast<uintptr_t>(method_handle)), numeric_cast<int32_t>(il_offset));
    }

    return result;
}

static auto MakeManagedExceptionLayer(const vector<pair<ptr<MonoMethod>, int32_t>>& frames) -> stack_trace::script_layer
{
    stack_trace::script_layer layer {};
    layer.script_frames.reserve(frames.size());

    for (const auto& [method, il_offset] : frames) {
        if (optional<stack_trace::frame> frame {MakeManagedStackFrame(method, il_offset)}) {
            layer.script_frames.emplace_back(std::move(*frame));
        }
    }

    return layer;
}

// Generated marshalling stubs (reflection invoke stubs and the like) are runtime plumbing, not script frames
static auto MakeManagedStackFrame(ptr<MonoMethod> method, int32_t il_offset) -> optional<stack_trace::frame>
{
    stack_trace::frame frame {};
    frame.type = stack_trace::frame::frame_type::script;

    string name {ReadManagedMethodFullName(method, true)};

    if (name.starts_with("(wrapper ")) {
        return std::nullopt;
    }

    MonoDebugMethodInfo* method_info {mono_debug_enabled() != 0 ? mono_debug_lookup_method(method.get()) : nullptr};

    if (method_info == nullptr) {
        if (optional<stack_trace::frame> stripped_frame {MakeStrippedManagedStackFrame(method, il_offset)}) {
            return stripped_frame;
        }
    }

    if (!name.empty()) {
        NormalizeManagedMethodFullName(name);
        frame.function.assign(name.data(), name.size());
    }

    if (il_offset >= 0 && method_info != nullptr) {
        if (MonoDebugSourceLocation* location {mono_debug_method_lookup_location(method_info, il_offset)}; location != nullptr) {
            string file {location->source_file != nullptr ? string {location->source_file} : string {}};
            uint32_t line {location->row};
            mono_debug_free_source_location(location);

            frame.file.assign(file.data(), file.size());
            frame.line = line;
        }
    }

    return frame;
}

// A script assembly shipped without symbols names its frames by metadata token and IL offset, which the assembly
// identity resolves offline. Framework assemblies carry no symbols anyway and keep their public names
static auto MakeStrippedManagedStackFrame(ptr<MonoMethod> method, int32_t il_offset) -> optional<stack_trace::frame>
{
    uint32_t token {mono_method_get_token(method.get())};
    MonoClass* method_class {mono_method_get_class(method.get())};
    MonoImage* image {method_class != nullptr ? mono_class_get_image(method_class) : nullptr};

    if (token == 0 || image == nullptr) {
        return std::nullopt;
    }

    const char* image_name {mono_image_get_name(image)};
    const char* image_guid {mono_image_get_guid(image)};

    if (image_name == nullptr || image_guid == nullptr) {
        return std::nullopt;
    }

    string assembly {image_name};
    bool framework_assembly {assembly == "System" || assembly == "mscorlib" || assembly == "netstandard" || assembly.starts_with("System.") || assembly.starts_with("Microsoft.")};

    if (framework_assembly) {
        return std::nullopt;
    }

    stack_trace::frame frame {};
    frame.type = stack_trace::frame::frame_type::script;
    frame.function = il_offset >= 0 ? strex("{}!0x{:08X}+IL_0x{:X}", assembly, token, il_offset).str() : strex("{}!0x{:08X}", assembly, token).str();
    frame.module = assembly;
    frame.module_id = image_guid;
    return frame;
}

static auto ReadManagedMethodFullName(ptr<MonoMethod> method, bool with_signature) -> string
{
    char* full_name {mono_method_full_name(method.get(), with_signature ? 1 : 0)};

    if (full_name == nullptr) {
        return {};
    }

    string name {full_name};
    mono_free(full_name);
    return name;
}

// Mono spells a method "Namespace.Outer/Inner:Method (args)", while script code reads "Namespace.Outer.Inner.Method(args)"
static void NormalizeManagedMethodFullName(string& name)
{
    if (size_t separator {name.find(':')}; separator != string::npos) {
        name[separator] = '.';
    }
    if (size_t args_space {name.find(" (")}; args_space != string::npos) {
        name.erase(args_space, 1);
    }

    std::ranges::replace(name, '/', '.');
}

static void AppendRuntimeNativeFrames(MonoDomain* domain, span<const stack_trace::native_frame_address> frames, stack_trace::script_layer& layer)
{
    for (stack_trace::native_frame_address address : frames) {
        // A return address may sit just past the end of its method, so the lookup asks for the call instruction
        if (address > 1 && mono_jit_info_table_find(domain, std::bit_cast<void*>(address - 1)) != nullptr) {
            layer.runtime_native_frames.emplace_back(address);
        }
    }
}

// mono_runtime_invoke enters managed code through generated wrappers named after the signature they marshal
static auto IsManagedRuntimeInvokeWrapper(MonoMethod* method) -> bool
{
    const char* name {method != nullptr ? mono_method_get_name(method) : nullptr};
    return name != nullptr && string_view {name}.starts_with("runtime_invoke");
}

#if FO_TRACE_CATEGORY_ENABLED(Script)
// Script frames become Tracy zones the way AngelScriptBeginCall makes them, so a handler and the engine
// zones under it read as one tree. Mono calls these from JIT-generated code, so none of them may unwind
static void InstallManagedTracyProfiler()
{
    MonoProfilerHandle handle {mono_profiler_create(nullptr)};
    FO_VERIFY_AND_THROW(handle != nullptr, "Managed profiler handle is null");

    mono_profiler_set_call_instrumentation_filter_callback(handle, &ManagedTracyFilter);
    mono_profiler_set_method_enter_callback(handle, &ManagedTracyMethodEnter);
    mono_profiler_set_method_leave_callback(handle, &ManagedTracyMethodLeave);
    mono_profiler_set_method_exception_leave_callback(handle, &ManagedTracyMethodExceptionLeave);

    // Compilation is not filtered by image: a handler's first run pays for everything it reaches, and
    // without this that time is an unnamed gap inside the caller - what a one-shot overrun looks like
    mono_profiler_set_jit_begin_callback(handle, &ManagedTracyJitBegin);
    mono_profiler_set_jit_done_callback(handle, &ManagedTracyJitDone);
    mono_profiler_set_jit_failed_callback(handle, &ManagedTracyJitFailed);
}

// Only the game assemblies are worth instrumenting, and registration precedes the first call into the
// image: a method already compiled keeps whatever hooks it was compiled with
static void RegisterManagedTracyImage(nptr<MonoImage> image)
{
    if (!image) {
        return;
    }

    scoped_lock lock {ManagedTracy->Locker};

    ManagedTracy->Images.emplace(std::bit_cast<size_t>(image.get()));
}

static auto ManagedTracyFilter(MonoProfiler* prof, MonoMethod* method) noexcept -> MonoProfilerCallInstrumentationFlags
{
    ignore_unused(prof);

    if (method == nullptr) {
        return MONO_PROFILER_CALL_INSTRUMENTATION_NONE;
    }

    // A generated wrapper carries no metadata token, and it is runtime plumbing rather than script code, the
    // same distinction MakeManagedStackFrame draws when it drops a "(wrapper ...)" frame
    if (mono_method_get_token(method) == 0) {
        return MONO_PROFILER_CALL_INSTRUMENTATION_NONE;
    }

    MonoClass* method_class {mono_method_get_class(method)};
    MonoImage* image {method_class != nullptr ? mono_class_get_image(method_class) : nullptr};

    if (image == nullptr) {
        return MONO_PROFILER_CALL_INSTRUMENTATION_NONE;
    }

    {
        shared_lock lock {ManagedTracy->Locker};

        if (!ManagedTracy->Images.contains(std::bit_cast<size_t>(image))) {
            return MONO_PROFILER_CALL_INSTRUMENTATION_NONE;
        }
    }

    // Deliberately without TAIL_CALL: Mono raises method_tail_call for a self tail call with no matching
    // method_enter, and closing a zone there would take down the caller's instead
    return static_cast<MonoProfilerCallInstrumentationFlags>(MONO_PROFILER_CALL_INSTRUMENTATION_ENTER | MONO_PROFILER_CALL_INSTRUMENTATION_LEAVE | MONO_PROFILER_CALL_INSTRUMENTATION_EXCEPTION_LEAVE);
}

static void ManagedTracyMethodEnter(MonoProfiler* prof, MonoMethod* method, MonoProfilerCallContext* context) noexcept
{
    ignore_unused(prof, context);

    BeginManagedTracyZone(make_nptr(method), ManagedTracyZoneKind::Call);
}

static void ManagedTracyMethodLeave(MonoProfiler* prof, MonoMethod* method, MonoProfilerCallContext* context) noexcept
{
    ignore_unused(prof, context);

    EndManagedTracyZone(make_nptr(method), ManagedTracyZoneKind::Call);
}

static void ManagedTracyMethodExceptionLeave(MonoProfiler* prof, MonoMethod* method, MonoObject* exception) noexcept
{
    ignore_unused(prof, exception);

    EndManagedTracyZone(make_nptr(method), ManagedTracyZoneKind::Call);
}

static void ManagedTracyJitBegin(MonoProfiler* prof, MonoMethod* method) noexcept
{
    ignore_unused(prof);

    BeginManagedTracyZone(make_nptr(method), ManagedTracyZoneKind::Jit);
}

static void ManagedTracyJitDone(MonoProfiler* prof, MonoMethod* method, MonoJitInfo* jinfo) noexcept
{
    ignore_unused(prof, jinfo);

    EndManagedTracyZone(make_nptr(method), ManagedTracyZoneKind::Jit);
}

static void ManagedTracyJitFailed(MonoProfiler* prof, MonoMethod* method) noexcept
{
    ignore_unused(prof);

    EndManagedTracyZone(make_nptr(method), ManagedTracyZoneKind::Jit);
}

static void BeginManagedTracyZone(nptr<MonoMethod> method, ManagedTracyZoneKind kind)
{
    if (!method) {
        return;
    }

    ptr<const ManagedTracyMethodEntry> entry {GetManagedTracyMethodEntry(method)};
    ptr<const ___tracy_source_location_data> srcloc {kind == ManagedTracyZoneKind::Jit ? &entry->JitSrcLoc : &entry->SrcLoc};
    TracyCZoneCtx tracy_zone {___tracy_emit_zone_begin(srcloc.get(), 1)};
    ManagedTracyZones.emplace_back(ManagedTracyOpenZone {method, kind, tracy_zone});
}

// Closed down to the method Mono names rather than by one, because a frame the JIT inlined opened no zone.
// The kind is matched too, because compiling a method and running it share its pointer
static void EndManagedTracyZone(nptr<MonoMethod> method, ManagedTracyZoneKind kind) noexcept
{
    if (!method) {
        return;
    }

    size_t depth {ManagedTracyZones.size()};

    while (depth > 0 && (ManagedTracyZones[depth - 1].Method != method || ManagedTracyZones[depth - 1].Kind != kind)) {
        depth--;
    }

    if (depth == 0) {
        return;
    }

    while (ManagedTracyZones.size() >= depth) {
        ___tracy_emit_zone_end(ManagedTracyZones.back().Zone);
        ManagedTracyZones.pop_back();
    }
}

static auto GetManagedTracyMethodEntry(ptr<MonoMethod> method) -> ptr<const ManagedTracyMethodEntry>
{
    size_t method_key {std::bit_cast<size_t>(method.get())};

    {
        shared_lock lock {ManagedTracy->Locker};

        if (const auto it {ManagedTracy->MethodEntries.find(method_key)}; it != ManagedTracy->MethodEntries.end()) {
            return &it->second;
        }
    }

    // No parameter list and no comma: tracy-csvexport writes the hotspot table unquoted, so a comma inside
    // a zone name silently shifts every column after it
    string func_name {ReadManagedMethodFullName(method, false)};
    NormalizeManagedMethodFullName(func_name);
    std::ranges::replace(func_name, ',', ';');

    string file_name {};
    uint32_t line {0};

    // The declaration site is what a zone is labelled with, so the lookup asks for the method's first offset
    if (mono_debug_enabled() != 0) {
        if (MonoDebugMethodInfo* method_info {mono_debug_lookup_method(method.get())}; method_info != nullptr) {
            if (MonoDebugSourceLocation* location {mono_debug_method_lookup_location(method_info, 0)}; location != nullptr) {
                if (location->source_file != nullptr) {
                    file_name = location->source_file;
                }

                line = location->row;
                mono_debug_free_source_location(location);
            }
        }
    }

    scoped_lock lock {ManagedTracy->Locker};

    auto [it, inserted] {ManagedTracy->MethodEntries.emplace(method_key, ManagedTracyMethodEntry {})};
    ptr<ManagedTracyMethodEntry> entry {&it->second};

    // A method first called on two threads at once is resolved twice, and the loser must not rewrite the
    // buffers a reader is already in the middle of
    if (inserted) {
        auto safe_copy {[](auto& to, string_view from) {
            size_t len {std::min(from.length(), to.size() - 1)};
            memory::copy(to.data(), from.data(), len);
            to[len] = 0;
        }};

        safe_copy(entry->FuncBuf, func_name);
        safe_copy(entry->FileBuf, file_name);
        entry->SrcLoc.name = nullptr;
        entry->SrcLoc.function = entry->FuncBuf.data();
        entry->SrcLoc.file = entry->FileBuf.data();
        entry->SrcLoc.line = line;
        entry->SrcLoc.color = 0;
        // Tracy shows the name over the function, so compilation is told apart from execution at a glance
        entry->JitSrcLoc = entry->SrcLoc;
        entry->JitSrcLoc.name = "JIT";
    }

    return entry;
}
#endif

ManagedScriptEntryScope::ManagedScriptEntryScope(nptr<MonoMethod> method) noexcept :
    _method {method},
    _parent {CurrentScriptEntry}
{
    CurrentScriptEntry = this;
}

ManagedScriptEntryScope::~ManagedScriptEntryScope()
{
    FO_STRONG_ASSERT(CurrentScriptEntry == this, "Managed script entries must unwind in nesting order");
    CurrentScriptEntry = _parent;

    for (const auto& [handle, exception] : _crossedNativeExceptions) {
        mono_gchandle_free(handle);
    }
}

auto ManagedScriptEntryScope::GetInnermostRunning() noexcept -> nptr<ManagedScriptEntryScope>
{
    nptr<ManagedScriptEntryScope> entry {CurrentScriptEntry};

    while (entry && !entry->_running) {
        entry = entry->_parent;
    }

    return entry;
}

auto ManagedScriptEntryScope::GetNextRunning() const noexcept -> nptr<ManagedScriptEntryScope>
{
    nptr<ManagedScriptEntryScope> entry {_parent};

    while (entry && !entry->_running) {
        entry = entry->_parent;
    }

    return entry;
}

void ManagedScriptEntryScope::CopyBirthFrames(stack_trace::script_layer& layer) const noexcept
{
    ResolveBirthFrames();
    std::copy_n(_birthFrames.begin(), _birthFrameCount, layer.birth_native_frames.begin());
    layer.birth_native_frame_count = _birthFrameCount;
    layer.birth_native_truncated = _birthTruncated;
}

void ManagedScriptEntryScope::AppendBirthRuntimeFrames(MonoDomain* domain, stack_trace::script_layer& layer) const
{
    ResolveBirthFrames();
    AppendRuntimeNativeFrames(domain, {_birthFrames.data(), _birthFrameCount}, layer);
}

// Runs on the entry's own thread while the opening frame is still active, which is what the birth point needs
void ManagedScriptEntryScope::ResolveBirthFrames() const noexcept
{
    if (_birthResolved) {
        return;
    }

    stack_trace::resolve_resume_point(_birthPoint, _birthFrames, _birthFrameCount, _birthTruncated);
    _birthResolved = true;
}

void ManagedScriptEntryScope::SetCrossedNativeException(std::exception_ptr exception, MonoString* message)
{
    // Exception.Message preserves this string's identity; a strong handle keeps the key valid through moving collections
    uint32_t handle {NewManagedGcHandle(reinterpret_cast<MonoObject*>(message), 0)};
    _crossedNativeExceptions.emplace_back(handle, std::move(exception));
}

auto ManagedScriptEntryScope::FindCrossedNativeException(MonoString* message) const noexcept -> std::exception_ptr
{
    if (message == nullptr) {
        return {};
    }

    for (nptr<const ManagedScriptEntryScope> entry {this}; entry; entry = entry->_parent) {
        for (const auto& [handle, exception] : entry->_crossedNativeExceptions) {
            if (mono_gchandle_get_target(handle) == reinterpret_cast<MonoObject*>(message)) {
                return exception;
            }
        }
    }

    return {};
}

// === Native ABI: logging, hashing, backend and prototype queries ===

static void NativeLog(MonoString* text) noexcept
{
    if (text == nullptr) {
        logging::write("{}", string_view {});
        return;
    }

    char* text_utf8 {mono_string_to_utf8(text)};

    if (text_utf8 == nullptr) {
        logging::write("{}", string_view {});
        return;
    }

    string log_text {text_utf8};
    mono_free(text_utf8);
    logging::write("{}", log_text);
}

static auto NativeHstringHandle(const hstring& value) -> void*
{
    if (!value) {
        return nullptr;
    }

    return const_cast<void*>(static_cast<const void*>(value.get_entry().get()));
}

static auto NativeHstringFromHandle(void* value) -> hstring
{
    if (value == nullptr) {
        return {};
    }

    return hstring(ptr<const hstring::entry>(static_cast<const hstring::entry*>(value)));
}

static auto NativeGetHash(void* backend_ptr, MonoString* text, MonoString** error) noexcept -> void*
{
    return CaptureNativeError(error, [&]() -> void* {
        string value {ToStringAndFree(text)};

        if (value.empty()) {
            return nullptr;
        }

        auto backend {ResolveBoundBackend(backend_ptr)};
        return NativeHstringHandle(backend->GetMetadata()->Hashes.to_hashed_string(value));
    });
}

static auto NativeGetHashStr(void* value) noexcept -> MonoString*
{
    if (value == nullptr) {
        return mono_string_new(GetDomainOrThrow(mono_domain_get()), "");
    }

    return mono_string_new(GetDomainOrThrow(mono_domain_get()), NativeHstringFromHandle(value).c_str());
}

static auto NativeGetHashStrFromHash(void* backend_ptr, uint64_t value, MonoString** error) noexcept -> MonoString*
{
    return CaptureNativeError(error, [&] {
        auto backend {ResolveBoundBackend(backend_ptr)};
        string text {strex("{}", value).str()};
        bool failed {false};
        hstring resolved {backend->GetMetadata()->Hashes.resolve_hash(value, &failed)};

        if (!failed) {
            text = resolved.as_str();
        }

        return mono_string_new(GetDomainOrThrow(mono_domain_get()), text.c_str());
    });
}

static auto NativeResolveHash(void* backend_ptr, uint64_t hash, MonoString** error) noexcept -> void*
{
    return CaptureNativeError(error, [&]() -> void* {
        if (hash == 0) {
            return nullptr;
        }

        auto backend {ResolveBoundBackend(backend_ptr)};
        bool failed {false};
        hstring resolved {backend->GetMetadata()->Hashes.resolve_hash(hash, &failed)};

        if (failed) {
            throw ScriptSystemException("Managed hstring is not interned in the active backend", hash);
        }

        return NativeHstringHandle(resolved);
    });
}

static auto NativeRunScriptContinuation(void* backend_ptr, MonoObject* continuation) noexcept -> MonoString*
{
    try {
        auto backend {ResolveBoundBackend(backend_ptr)};
        auto engine {backend->GetEngine()};
        FO_VERIFY_AND_THROW(engine, "Managed continuation requires an engine context");
        FO_VERIFY_AND_THROW(continuation != nullptr, "Managed continuation is null");

        RunManagedScriptEntry(backend, engine, [continuation] { return continuation; }, [&] { InvokeManagedScriptDelegate(backend, continuation, "Managed continuation failed"); });
        return nullptr;
    }
    catch (const std::exception& ex) {
        return MakeManagedNativeError(ex);
    }
    catch (...) {
        FO_UNKNOWN_EXCEPTION();
    }
}

static auto NativeCompleteScriptCall(void* backend_ptr, uint64_t id, mono_bool success) noexcept -> MonoString*
{
    return CaptureNativeError([&] { ResolveBoundBackend(backend_ptr)->CompleteCall(id, success != 0); });
}

static void NativeSignalContinuationsReady(void* backend_ptr) noexcept
{
    // Reached from every post, so it only raises the flag; the managed side passes nothing but its live bound backend
    cast_from_void<ManagedScriptBackend*>(backend_ptr)->SignalContinuationsReady();
}

static auto NativeLoadDynamicAssembly(void* backend_ptr, MonoArray* image, MonoArray* symbols, MonoString** error) noexcept -> MonoObject*
{
    FO_STRONG_ASSERT(error != nullptr, "Managed dynamic assembly load error output is null");
    *error = nullptr;

    try {
        FO_VERIFY_AND_THROW(image != nullptr, "Managed dynamic assembly image is null");

        return ResolveBoundBackend(backend_ptr)->LoadDynamicAssembly(image, symbols).reinterpret_as<MonoObject>().get();
    }
    catch (const std::exception& ex) {
        *error = MakeManagedNativeError(ex);
        return nullptr;
    }
    catch (...) {
        FO_UNKNOWN_EXCEPTION();
    }
}

static auto NativeReadClientScriptsImage(void* backend_ptr, MonoString** error) noexcept -> MonoArray*
{
    FO_STRONG_ASSERT(error != nullptr, "Managed client scripts image error output is null");
    *error = nullptr;

    try {
        ptr<ManagedScriptBackend> backend {ResolveBoundBackend(backend_ptr)};
        vector<uint8_t> image {backend->ReadClientScriptsImage()};
        MonoArray* array {mono_array_new(GetDomainOrThrow(backend->GetDomain()), mono_get_byte_class(), image.size())};
        FO_VERIFY_AND_THROW(array != nullptr, "Can't allocate Managed client scripts image", image.size());
        memory::copy(mono_array_addr(array, uint8_t, 0), image.data(), image.size());
        return array;
    }
    catch (const std::exception& ex) {
        *error = MakeManagedNativeError(ex);
        return nullptr;
    }
    catch (...) {
        FO_UNKNOWN_EXCEPTION();
    }
}

// Custom-entity proto getters: the built-in entities carry metadata-exported Game.GetProto*, custom ones
// resolve through this path instead
static auto NativeGetProtoEntity(void* backend_ptr, MonoString* type_name, void* proto_id, MonoString** error) noexcept -> void*
{
    return CaptureNativeError(error, [&]() -> void* {
        auto backend {ResolveBoundBackend(backend_ptr)};
        string type_name_str {ToStringAndFree(type_name)};
        ptr<const EngineMetadata> meta {backend->GetMetadata()};
        hstring type_hname {meta->Hashes.to_hashed_string(type_name_str)};
        auto proto {meta->GetProtoEntity(type_hname, NativeHstringFromHandle(proto_id))};
        return proto.void_cast();
    });
}

static auto NativeCheckProtoEntity(void* backend_ptr, MonoString* type_name, void* proto_id, MonoString** error) noexcept -> mono_bool
{
    return CaptureNativeError(error, [&] {
        auto backend {ResolveBoundBackend(backend_ptr)};
        string type_name_str {ToStringAndFree(type_name)};
        ptr<const EngineMetadata> meta {backend->GetMetadata()};
        hstring type_hname {meta->Hashes.to_hashed_string(type_name_str)};
        return static_cast<mono_bool>(meta->GetProtoEntity(type_hname, NativeHstringFromHandle(proto_id)) ? 1 : 0);
    });
}

// Plural proto enumeration (managed equivalent of AngelScript Game_GetProtoCustomEntities): count + by-index, backing
// the generated Game.GetProto<X>s()/Get<X>s() loops
static auto NativeGetProtoEntityCount(void* backend_ptr, MonoString* type_name, MonoString** error) noexcept -> int32_t
{
    return CaptureNativeError(error, [&] {
        auto backend {ResolveBoundBackend(backend_ptr)};
        string type_name_str {ToStringAndFree(type_name)};
        ptr<const EngineMetadata> meta {backend->GetMetadata()};
        return numeric_cast<int32_t>(meta->GetProtoEntities(meta->Hashes.to_hashed_string(type_name_str)).size());
    });
}

static auto NativeGetProtoEntityAt(void* backend_ptr, MonoString* type_name, int32_t index, MonoString** error) noexcept -> void*
{
    return CaptureNativeError(error, [&]() -> void* {
        auto backend {ResolveBoundBackend(backend_ptr)};
        string type_name_str {ToStringAndFree(type_name)};
        ptr<const EngineMetadata> meta {backend->GetMetadata()};
        const auto& protos {meta->GetProtoEntities(meta->Hashes.to_hashed_string(type_name_str))};

        int32_t i {0};

        for (const auto& [proto_id, proto] : protos) {
            if (i == index) {
                return static_cast<Entity*>(proto.get_no_const());
            }

            i++;
        }

        return nullptr;
    });
}

// === Native ABI: entity lifetime and property access ===

static auto InvokeEntityWrapperTrackerCollect(ptr<const ManagedScriptBackend> backend, MonoMethod* method, int32_t pass_limit) -> int32_t
{
    void* args[] {&pass_limit};
    MonoObject* exception {nullptr};
    MonoObject* result {InvokeManagedHelper(method, nullptr, args, &exception)};
    ThrowIfManagedException(backend, exception, "Managed entity wrapper collection failed");
    FO_VERIFY_AND_THROW(result != nullptr, "Managed entity wrapper collection returned no count");

    return *static_cast<int32_t*>(mono_object_unbox(result));
}

static auto InvokeEntityWrapperTrackerDump(ptr<const ManagedScriptBackend> backend, MonoMethod* method) -> string
{
    MonoObject* exception {nullptr};
    MonoObject* result {InvokeManagedHelper(method, nullptr, nullptr, &exception)};
    ThrowIfManagedException(backend, exception, "Managed entity wrapper report failed");
    FO_VERIFY_AND_THROW(result != nullptr, "Managed entity wrapper report returned no result");

    return ToStringAndFree(reinterpret_cast<MonoString*>(result));
}

// A wrapper's reference keeps a destroyed entity alive-but-destroyed until the finalizer or backend shutdown returns it;
// the managed side passes only its live bound backend and the non-null pointer of the wrapper it builds or finalizes
static void NativeAcquireEntityReference(void* backend_ptr, void* entity_ptr) noexcept
{
    cast_from_void<ManagedScriptBackend*>(backend_ptr)->AcquireEntityReference(make_ptr(static_cast<const Entity*>(entity_ptr)));
}

static void NativeReleaseEntityReference(void* backend_ptr, void* entity_ptr) noexcept
{
    cast_from_void<ManagedScriptBackend*>(backend_ptr)->ReleaseEntityReference(make_ptr(static_cast<const Entity*>(entity_ptr)));
}

static void NativeReleaseEntity(void* entity_ptr) noexcept
{
    if (entity_ptr != nullptr) {
        (void)TakeOverEntityRef(make_nptr(static_cast<const Entity*>(entity_ptr)));
    }
}

static auto FindCoreScriptMethod(ptr<const ManagedScriptBackend> backend, const char* class_name, const char* method_name, int32_t param_count) -> MonoMethod*
{
    CountMetadataLookup();

    for (nptr<void> image_ptr : backend->GetImages()) {
        nptr<MonoImage> image {image_ptr.reinterpret_as<MonoImage>()};
        MonoClass* core_class {mono_class_from_name(image.get(), "FOnline", class_name)};

        if (core_class != nullptr) {
            MonoMethod* method {mono_class_get_method_from_name(core_class, method_name, param_count)};
            FO_VERIFY_AND_THROW(method != nullptr, "Managed core method not found", class_name, method_name, param_count);
            return method;
        }
    }

    FO_VERIFY_AND_THROW(backend->GetImages().empty(), "Managed core class not found", class_name);
    return nullptr;
}

static auto RequireCoreMethodInImage(nptr<void> image, const char* class_name, const char* method_name, int32_t param_count) -> MonoMethod*
{
    CountMetadataLookup();

    MonoClass* core_class {mono_class_from_name(image.reinterpret_as<MonoImage>().get(), "FOnline", class_name)};
    FO_VERIFY_AND_THROW(core_class != nullptr, "Managed core class not found in entry assembly", class_name);

    MonoMethod* method {mono_class_get_method_from_name(core_class, method_name, param_count)};
    FO_VERIFY_AND_THROW(method != nullptr, "Managed core method not found in entry assembly", class_name, method_name, param_count);
    return method;
}

// Backs the managed `Entity.IsDestroyed` property (parity with AngelScript). A null wrapper pointer counts as
// destroyed. The wrapper holds a strong ref (AddRef/Release), so reading a destroyed-but-alive entity is safe
static auto NativeIsEntityDestroyed(void* entity_ptr) noexcept -> mono_bool
{
    bool destroyed {entity_ptr == nullptr || static_cast<const Entity*>(entity_ptr)->IsDestroyed()};
    return static_cast<mono_bool>(destroyed ? 1 : 0);
}

// Backs the managed `Entity.IsDestroying` property (parity with AngelScript get_IsDestroying). A null wrapper
// pointer is already gone rather than mid-destruction, so it reports false
static auto NativeIsEntityDestroying(void* entity_ptr) noexcept -> mono_bool
{
    bool destroying {entity_ptr != nullptr && static_cast<const Entity*>(entity_ptr)->IsDestroying()};
    return static_cast<mono_bool>(destroying ? 1 : 0);
}

// Managed Entity.Name -> AngelScript base-entity `get_Name()` (Entity::GetName); a manual base binding
static auto NativeGetEntityName(void* entity_ptr) noexcept -> MonoString*
{
    MonoDomain* domain {GetDomainOrThrow(mono_domain_get())};

    if (entity_ptr == nullptr) {
        return mono_string_new(domain, "");
    }

    string name {string(static_cast<const Entity*>(entity_ptr)->GetName())};
    return mono_string_new(domain, name.c_str());
}

static auto NativeGetEntityId(void* entity_ptr) noexcept -> int64_t
{
    nptr<const Entity> entity {static_cast<const Entity*>(entity_ptr)};

    if (!entity) {
        return {};
    }

    return entity->GetId().underlying_value();
}

static auto NativeGetEntityProtoId(void* entity_ptr) noexcept -> void*
{
    nptr<const Entity> entity {static_cast<const Entity*>(entity_ptr)};

    if (!entity) {
        return nullptr;
    }

    if (nptr<const ProtoEntity> self_proto {entity.dyn_cast<ProtoEntity>()}; self_proto) {
        return NativeHstringHandle(self_proto->GetProtoId());
    }
    if (nptr<const EntityWithProto> self_with_proto {entity.dyn_cast<EntityWithProto>()}; self_with_proto) {
        return NativeHstringHandle(self_with_proto->GetProtoId());
    }

    return nullptr;
}

// Generic property accessors by index: the generated Entity.GetAs*/SetAs* wrappers route through here
static auto ResolveManagedGenericProperty(void* backend_ptr, void* entity_ptr, int32_t prop_index, bool require_mutable) -> pair<ptr<Entity>, ptr<const Property>>
{
    auto backend {ResolveBoundBackend(backend_ptr)};
    auto entity {ResolveEntity(backend, entity_ptr)};

    auto nullable_prop {entity->GetProperties()->GetRegistrar()->GetPropertyByIndex(prop_index)};

    if (!nullable_prop) {
        throw ScriptException("Property invalid enum", prop_index);
    }

    auto prop {nullable_prop.as_ptr()};

    if (!prop->IsPlainData()) {
        throw ScriptException("Property in not plain data type");
    }
    if (prop->IsDisabled()) {
        throw ScriptException("Property is disabled");
    }
    if (require_mutable && !prop->IsMutable()) {
        throw ScriptException("Property is not mutable");
    }

    return {entity, prop};
}

static auto ResolveManagedScalarProperty(void* backend_ptr, void* entity_ptr, int32_t prop_index, int32_t size, bool require_mutable) -> pair<ptr<Entity>, ptr<const Property>>
{
    auto [entity, prop] {ResolveManagedGenericProperty(backend_ptr, entity_ptr, prop_index, require_mutable)};
    const BaseTypeDesc& base_type {prop->GetBaseType()};
    FO_VERIFY_AND_THROW(!prop->IsNullable() && IsManagedAbiFixedPropertyValue(base_type), "Managed property requires a non-nullable fixed value", prop->GetName());
    FO_VERIFY_AND_THROW(size > 0 && numeric_cast<size_t>(size) == prop->GetBaseSize(), "Managed scalar property size mismatch", prop->GetName(), size);
    return {entity, prop};
}

static auto NativeGetPropertyValue(void* backend_ptr, void* entity_ptr, int32_t prop_index, void* value, int32_t size) noexcept -> MonoString*
{
    try {
        auto [entity, prop] {ResolveManagedScalarProperty(backend_ptr, entity_ptr, prop_index, size, false)};
        entity->LockForPropertyAccessShared();
        auto auto_unlock {scope_exit([entity]() mutable noexcept { entity->UnlockForPropertyAccessShared(); })};

        entity->ValidateAccess();

        if (prop->IsVirtual()) {
            PropertyRawData prop_data {GetPropertyRawData(entity, prop)};
            FO_VERIFY_AND_THROW(prop_data.GetSize() == prop->GetBaseSize(), "Managed scalar property data size mismatch", prop->GetName());
            memory::copy(ptr<void> {value}, prop_data.GetPtr(), prop_data.GetSize());
        }
        else {
            auto props {entity->GetProperties()};
            props->ValidateForRawData(prop);
            auto raw_data {props->GetRawData(prop)};
            FO_VERIFY_AND_THROW(raw_data.size() == prop->GetBaseSize(), "Managed scalar property data size mismatch", prop->GetName());
            memory::copy(ptr<void> {value}, raw_data.data(), raw_data.size());
        }

        const BaseTypeDesc& base_type {prop->GetBaseType()};

        if (base_type.IsHashedString || base_type.IsStruct) {
            PropertyDataToValue(ResolveBoundBackend(backend_ptr), base_type, static_cast<uint8_t*>(value));
        }

        return nullptr;
    }
    catch (const std::exception& ex) {
        return MakeManagedNativeError(ex);
    }
}

static auto NativeSetPropertyValue(void* backend_ptr, void* entity_ptr, int32_t prop_index, void* value, int32_t size) noexcept -> MonoString*
{
    try {
        auto [entity, prop] {ResolveManagedScalarProperty(backend_ptr, entity_ptr, prop_index, size, true)};
        entity->LockForPropertyAccess();
        auto auto_unlock {scope_exit([entity]() mutable noexcept { entity->UnlockForPropertyAccess(); })};

        entity->ValidateAccess();
        PropertyRawData prop_data {};

        // Setters may re-enter managed code; own the bytes before invoking them
        prop_data.Set(ptr<const void> {value}, prop->GetBaseSize());
        ValueToPropertyData(prop->GetBaseType(), prop_data.GetPtrAs<uint8_t>().get());
        entity->GetPropertiesForEdit()->SetValue(prop, prop_data);
        return nullptr;
    }
    catch (const std::exception& ex) {
        return MakeManagedNativeError(ex);
    }
}

// An array property whose elements the scalar bridge carries: its storage is the elements back to back
static auto ResolveManagedArrayProperty(void* backend_ptr, void* entity_ptr, int32_t prop_index, int32_t element_size, bool require_mutable) -> pair<ptr<Entity>, ptr<const Property>>
{
    auto backend {ResolveBoundBackend(backend_ptr)};
    auto entity {ResolveEntity(backend, entity_ptr)};
    auto nullable_prop {entity->GetProperties()->GetRegistrar()->GetPropertyByIndex(prop_index)};

    if (!nullable_prop) {
        throw ScriptException("Property invalid enum", prop_index);
    }

    auto prop {nullable_prop.as_ptr()};

    if (prop->IsDisabled()) {
        throw ScriptException("Property is disabled");
    }
    if (require_mutable && !prop->IsMutable()) {
        throw ScriptException("Property is not mutable");
    }

    FO_VERIFY_AND_THROW(prop->IsArray() && !prop->IsDict() && !prop->IsNullable() && IsManagedAbiFixedPropertyValue(prop->GetBaseType()), "Managed array property requires fixed-size elements", prop->GetName());
    FO_VERIFY_AND_THROW(element_size > 0 && numeric_cast<size_t>(element_size) == prop->GetBaseSize(), "Managed array property element size mismatch", prop->GetName(), element_size);
    return {entity, prop};
}

// Reports the array size in bytes and copies the elements when the caller's buffer holds them all; a smaller buffer
// is left untouched, so the caller sizes its list and asks again
static auto NativeGetPropertyArray(void* backend_ptr, void* entity_ptr, int32_t prop_index, void* buffer, int32_t capacity, int32_t element_size, int32_t* size) noexcept -> MonoString*
{
    FO_STRONG_ASSERT(size != nullptr, "Managed array property size output is null");
    *size = 0;

    try {
        auto backend {ResolveBoundBackend(backend_ptr)};
        auto [entity, prop] {ResolveManagedArrayProperty(backend_ptr, entity_ptr, prop_index, element_size, false)};
        entity->LockForPropertyAccessShared();
        auto auto_unlock {scope_exit([entity]() mutable noexcept { entity->UnlockForPropertyAccessShared(); })};

        entity->ValidateAccess();
        FO_VERIFY_AND_THROW(capacity >= 0, "Managed array property buffer capacity is negative", prop->GetName(), capacity);

        PropertyRawData prop_data {GetPropertyRawData(entity, prop)};
        size_t data_size {prop_data.GetSize()};
        size_t base_size {prop->GetBaseSize()};
        FO_VERIFY_AND_THROW(data_size % base_size == 0, "Array property raw data size is not a multiple of the element size", prop->GetName());
        *size = numeric_cast<int32_t>(data_size);

        if (data_size == 0 || numeric_cast<size_t>(capacity) < data_size) {
            return nullptr;
        }

        FO_VERIFY_AND_THROW(buffer != nullptr, "Managed array property buffer is null", prop->GetName());
        memory::copy(ptr<void> {buffer}, prop_data.GetPtr(), data_size);

        const BaseTypeDesc& base_type {prop->GetBaseType()};

        if (base_type.IsHashedString || base_type.IsStruct) {
            for (size_t offset {0}; offset < data_size; offset += base_size) {
                PropertyDataToValue(backend, base_type, static_cast<uint8_t*>(buffer) + offset);
            }
        }

        return nullptr;
    }
    catch (const std::exception& ex) {
        return MakeManagedNativeError(ex);
    }
}

static auto NativeSetPropertyArray(void* backend_ptr, void* entity_ptr, int32_t prop_index, void* buffer, int32_t size, int32_t element_size) noexcept -> MonoString*
{
    try {
        auto [entity, prop] {ResolveManagedArrayProperty(backend_ptr, entity_ptr, prop_index, element_size, true)};
        entity->LockForPropertyAccess();
        auto auto_unlock {scope_exit([entity]() mutable noexcept { entity->UnlockForPropertyAccess(); })};

        entity->ValidateAccess();
        size_t base_size {prop->GetBaseSize()};
        FO_VERIFY_AND_THROW(size >= 0 && numeric_cast<size_t>(size) % base_size == 0, "Managed array property data size is not a multiple of the element size", prop->GetName(), size);
        FO_VERIFY_AND_THROW(size == 0 || buffer != nullptr, "Managed array property buffer is null", prop->GetName());

        // Setters may re-enter managed code; own the bytes before invoking them
        PropertyRawData prop_data {};
        size_t data_size {numeric_cast<size_t>(size)};

        if (data_size != 0) {
            ptr<uint8_t> dst {prop_data.Alloc(data_size)};
            memory::copy(dst.get(), buffer, data_size);

            const BaseTypeDesc& base_type {prop->GetBaseType()};

            if (base_type.IsHashedString || base_type.IsStruct) {
                for (size_t offset {0}; offset < data_size; offset += base_size) {
                    ValueToPropertyData(base_type, dst.get() + offset);
                }
            }
        }

        entity->GetPropertiesForEdit()->SetValue(prop, prop_data);
        return nullptr;
    }
    catch (const std::exception& ex) {
        return MakeManagedNativeError(ex);
    }
}

static auto NativeGetEntityValueAsIntImpl(void* backend_ptr, void* entity_ptr, int32_t prop_index) -> int32_t
{
    auto [entity, prop] {ResolveManagedGenericProperty(backend_ptr, entity_ptr, prop_index, false)};
    entity->LockForPropertyAccessShared();
    auto auto_unlock {scope_exit([entity]() mutable noexcept { entity->UnlockForPropertyAccessShared(); })};

    entity->ValidateAccess();
    return entity->GetValueAsInt(prop);
}

static auto NativeGetEntityValueAsInt(void* backend_ptr, void* entity_ptr, int32_t prop_index, MonoString** error) noexcept -> int32_t
{
    FO_STRONG_ASSERT(error != nullptr, "Managed generic property getter error output is null");
    *error = nullptr;

    try {
        return NativeGetEntityValueAsIntImpl(backend_ptr, entity_ptr, prop_index);
    }
    catch (const std::exception& ex) {
        *error = MakeManagedNativeError(ex);
        return 0;
    }
}

static void NativeSetEntityValueAsIntImpl(void* backend_ptr, void* entity_ptr, int32_t prop_index, int32_t value)
{
    auto [entity, prop] {ResolveManagedGenericProperty(backend_ptr, entity_ptr, prop_index, true)};
    entity->LockForPropertyAccess();
    auto auto_unlock {scope_exit([entity]() mutable noexcept { entity->UnlockForPropertyAccess(); })};

    entity->ValidateAccess();
    entity->SetValueAsInt(prop, value);
}

static auto NativeSetEntityValueAsInt(void* backend_ptr, void* entity_ptr, int32_t prop_index, int32_t value) noexcept -> MonoString*
{
    try {
        NativeSetEntityValueAsIntImpl(backend_ptr, entity_ptr, prop_index, value);
        return nullptr;
    }
    catch (const std::exception& ex) {
        return MakeManagedNativeError(ex);
    }
}

static auto NativeGetEntityValueAsAnyImpl(void* backend_ptr, void* entity_ptr, int32_t prop_index) -> MonoString*
{
    MonoDomain* domain {GetDomainOrThrow(mono_domain_get())};
    auto [entity, prop] {ResolveManagedGenericProperty(backend_ptr, entity_ptr, prop_index, false)};
    entity->LockForPropertyAccessShared();
    auto auto_unlock {scope_exit([entity]() mutable noexcept { entity->UnlockForPropertyAccessShared(); })};

    entity->ValidateAccess();
    any_t value {entity->GetValueAsAny(prop)};
    return mono_string_new_len(domain, value.data(), numeric_cast<uint32_t>(value.size()));
}

static auto NativeGetEntityValueAsAny(void* backend_ptr, void* entity_ptr, int32_t prop_index, MonoString** error) noexcept -> MonoString*
{
    FO_STRONG_ASSERT(error != nullptr, "Managed generic property getter error output is null");
    *error = nullptr;

    try {
        return NativeGetEntityValueAsAnyImpl(backend_ptr, entity_ptr, prop_index);
    }
    catch (const std::exception& ex) {
        *error = MakeManagedNativeError(ex);
        return nullptr;
    }
}

static void NativeSetEntityValueAsAnyImpl(void* backend_ptr, void* entity_ptr, int32_t prop_index, MonoString* value)
{
    auto [entity, prop] {ResolveManagedGenericProperty(backend_ptr, entity_ptr, prop_index, true)};
    entity->LockForPropertyAccess();
    auto auto_unlock {scope_exit([entity]() mutable noexcept { entity->UnlockForPropertyAccess(); })};

    entity->ValidateAccess();
    entity->SetValueAsAny(prop, any_t {ToStringAndFree(value)});
}

static auto NativeSetEntityValueAsAny(void* backend_ptr, void* entity_ptr, int32_t prop_index, MonoString* value) noexcept -> MonoString*
{
    try {
        NativeSetEntityValueAsAnyImpl(backend_ptr, entity_ptr, prop_index, value);
        return nullptr;
    }
    catch (const std::exception& ex) {
        return MakeManagedNativeError(ex);
    }
}

// === Native ABI: hex direction helpers ===

// Backs the managed `mdir.hex` property (parity with AngelScript mdir::get_hex). The conversion is
// geometry-dependent (hex vs square map dirs), so it routes through the engine rather than a managed mirror
static auto NativeHdirToMdir(int8_t dir) noexcept -> int16_t
{
    return mdir(hdir(dir)).angle();
}

static auto NativeMdirHex(int16_t angle) noexcept -> int8_t
{
    return mdir(static_cast<int32_t>(angle)).hex().value();
}

static auto NativeMdirRotateHex(int16_t angle, int32_t steps) noexcept -> int16_t
{
    return mdir(static_cast<int32_t>(angle)).rotateHex(steps).angle();
}

static auto NativeMdirReverse(int16_t angle) noexcept -> int16_t
{
    return mdir(static_cast<int32_t>(angle)).reverse().angle();
}

// === Native ABI: inner entities ===

static auto ResolveAbiInner(ptr<ManagedScriptBackend> backend, int32_t entry_id) -> const ManagedAbiInnerRuntime&
{
    auto abi {backend->GetAbi()};
    FO_VERIFY_AND_THROW(abi, "Managed ABI tables are not built");
    FO_VERIFY_AND_THROW(abi->Bound, "Managed ABI manifest is not bound");
    FO_VERIFY_AND_THROW(entry_id >= 0 && numeric_cast<size_t>(entry_id) < abi->Inners.size(), "Managed inner-entry id is out of range", entry_id, abi->Inners.size());
    return abi->Inners[numeric_cast<size_t>(entry_id)];
}

static auto NativeCreateInnerEntity(void* backend_ptr, void* holder_ptr, int32_t entry_id, void* proto_id, MonoString** error) noexcept -> void*
{
    return CaptureNativeError(error, [&]() -> void* {
        auto backend {ResolveBoundBackend(backend_ptr)};
        ptr<EntityManagerApi> entity_mngr {GetEntityManagerOrThrow(backend)};
        auto holder {ResolveEntity(backend, holder_ptr)};
        ValidateEntityAccess(holder);

        hstring entry {ResolveAbiInner(backend, entry_id).Entry};
        return entity_mngr->CreateCustomInnerEntity(holder, entry, NativeHstringFromHandle(proto_id)).get();
    });
}

static auto NativeHasInnerEntities(void* backend_ptr, void* holder_ptr, int32_t entry_id, MonoString** error) noexcept -> mono_bool
{
    return CaptureNativeError(error, [&]() -> mono_bool {
        auto backend {ResolveBoundBackend(backend_ptr)};
        ptr<const Entity> holder {ResolveEntity(backend, holder_ptr)};
        ValidateEntityAccess(holder);

        hstring entry {ResolveAbiInner(backend, entry_id).Entry};
        auto entities {holder->GetInnerEntities(entry)};
        return static_cast<mono_bool>(entities ? 1 : 0);
    });
}

static auto NativeGetInnerEntity(void* backend_ptr, void* holder_ptr, int32_t entry_id, int64_t id, MonoString** error) noexcept -> void*
{
    return CaptureNativeError(error, [&]() -> void* {
        auto backend {ResolveBoundBackend(backend_ptr)};
        ptr<const Entity> holder {ResolveEntity(backend, holder_ptr)};
        ValidateEntityAccess(holder);

        hstring entry {ResolveAbiInner(backend, entry_id).Entry};
        ident_t entity_id {id};
        auto entities {holder->GetInnerEntities(entry)};

        if (!entities || entities->empty()) {
            return nullptr;
        }

        for (const auto& entity : *entities) {
            ValidateManagedInnerEntity(entity.get());

            if (entity->GetId() == entity_id) {
                return entity.get_no_const();
            }
        }

        return nullptr;
    });
}

static auto NativeFillInnerEntities(void* backend_ptr, void* holder_ptr, int32_t entry_id, void** buffer, int32_t capacity, MonoString** error) noexcept -> int32_t
{
    FO_STRONG_ASSERT(error != nullptr, "Managed inner-entity fill error output is null");
    *error = nullptr;

    try {
        auto backend {ResolveBoundBackend(backend_ptr)};
        auto holder {ResolveEntity(backend, holder_ptr)};
        ValidateEntityAccess(holder);

        hstring entry {ResolveAbiInner(backend, entry_id).Entry};
        auto entities {CollectManagedInnerEntities(backend, holder, entry)};
        int32_t required {numeric_cast<int32_t>(entities.size())};

        if (capacity < required) {
            return required;
        }

        FO_VERIFY_AND_THROW(required == 0 || buffer != nullptr, "Managed inner-entity fill buffer is null");

        for (int32_t i {0}; i < required; i++) {
            buffer[i] = const_cast<Entity*>(entities[numeric_cast<size_t>(i)].get());
        }

        return required;
    }
    catch (const std::exception& ex) {
        *error = MakeManagedNativeError(ex);
        return 0;
    }
}

static auto NativeGetAndResetTypedCallbackDispatches(void* backend_ptr, MonoString** error) noexcept -> int64_t
{
    return CaptureNativeError(error, [&]() -> int64_t {
        auto backend {ResolveBoundBackend(backend_ptr)};
        auto caches {backend->GetCaches()};
        FO_VERIFY_AND_THROW(caches, "Managed backend caches are not created");

        caches->CountDispatches.store(true, std::memory_order_relaxed);
        return numeric_cast<int64_t>(caches->TypedCallbackDispatches.exchange(0, std::memory_order_relaxed));
    });
}

static auto NativeGetAndResetBoxedCallbackDispatches(void* backend_ptr, MonoString** error) noexcept -> int64_t
{
    return CaptureNativeError(error, [&]() -> int64_t {
        auto backend {ResolveBoundBackend(backend_ptr)};
        auto caches {backend->GetCaches()};
        FO_VERIFY_AND_THROW(caches, "Managed backend caches are not created");

        caches->CountDispatches.store(true, std::memory_order_relaxed);
        return numeric_cast<int64_t>(caches->BoxedCallbackDispatches.exchange(0, std::memory_order_relaxed));
    });
}

static auto NativeGetAndResetContinuationPumps(void* backend_ptr, MonoString** error) noexcept -> int64_t
{
    return CaptureNativeError(error, [&]() -> int64_t {
        auto backend {ResolveBoundBackend(backend_ptr)};
        auto caches {backend->GetCaches()};
        FO_VERIFY_AND_THROW(caches, "Managed backend caches are not created");

        caches->CountDispatches.store(true, std::memory_order_relaxed);
        return numeric_cast<int64_t>(caches->ContinuationPumps.exchange(0, std::memory_order_relaxed));
    });
}

static auto NativeGetAndResetListItemCrossings(void* backend_ptr, MonoString** error) noexcept -> int64_t
{
    return CaptureNativeError(error, [&]() -> int64_t {
        auto backend {ResolveBoundBackend(backend_ptr)};
        auto caches {backend->GetCaches()};
        FO_VERIFY_AND_THROW(caches, "Managed backend caches are not created");

        caches->CountDispatches.store(true, std::memory_order_relaxed);
        return numeric_cast<int64_t>(caches->ListItemCrossings.exchange(0, std::memory_order_relaxed));
    });
}

// Interop probe: drives InteropProbe.AdaptProbe from a native loop over one transport and returns the loop time in
// nanoseconds. Modes mirror InteropProbe.CallbackMode; the probe never touches a production registration
static auto NativeProbeCallbackTransport(void* backend_ptr, MonoObject* handler, int32_t mode, int32_t iterations, void* uco_entry, int32_t registration_id, MonoString** error) noexcept -> int64_t
{
    FO_STRONG_ASSERT(error != nullptr, "Managed probe error output is null");
    *error = nullptr;

    try {
        // The probe's own setup is not the bridge work it measures, so counting resumes when the timed loop starts
        bool counting {InteropThreadCounters.Enabled};
        InteropThreadCounters.Enabled = false;
        auto resume_counting {scope_exit([counting]() noexcept { InteropThreadCounters.Enabled = counting; })};
        auto start_timing {[counting] {
            InteropThreadCounters.Enabled = counting;
            return nanotime::now();
        }};

        auto backend {ResolveBoundBackend(backend_ptr)};
        ManagedProbeCallbackMode callback_mode {static_cast<ManagedProbeCallbackMode>(mode)};
        FO_VERIFY_AND_THROW(handler != nullptr, "Managed probe handler is null");
        FO_VERIFY_AND_THROW(iterations > 0, "Managed probe iteration count must be positive", iterations);

        using ThunkEntry = void(FO_MANAGED_ENTRY_CALLCONV*)(MonoObject*, uint8_t*, int32_t, MonoObject**);
        using UcoEntry = void(FO_MANAGED_ENTRY_CALLCONV*)(int32_t, uint8_t*, int32_t);

        MonoMethod* adapter {FindCoreScriptMethod(backend, "InteropProbe", "AdaptProbe", 3)};
        array<int32_t, 4> values {1, 2, 3, 4};
        array<uint8_t, sizeof(values)> frame {};
        memory::copy(frame.data(), values.data(), sizeof(values));
        int32_t frame_size {numeric_cast<int32_t>(frame.size())};
        void* adapter_args[] {handler, frame.data(), &frame_size};
        nanotime start_time {};

        if (callback_mode == ManagedProbeCallbackMode::RuntimeInvoke) {
            start_time = start_timing();

            for (int32_t i {0}; i < iterations; i++) {
                MonoObject* exception {nullptr};
                (void)mono_runtime_invoke(adapter, nullptr, adapter_args, &exception);
                ThrowIfManagedException(backend, exception, "Managed probe adapter failed");
            }
        }
        else if (callback_mode == ManagedProbeCallbackMode::Thunk) {
            // The thunk is compiled once outside the timed loop, as a registration would cache it
            ThunkEntry thunk {reinterpret_cast<ThunkEntry>(mono_method_get_unmanaged_thunk(adapter))};
            FO_VERIFY_AND_THROW(thunk != nullptr, "Managed probe thunk was not created");
            start_time = start_timing();

            for (int32_t i {0}; i < iterations; i++) {
                MonoObject* exception {nullptr};
                thunk(handler, frame.data(), frame_size, &exception);
                ThrowIfManagedException(backend, exception, "Managed probe adapter failed");
            }
        }
        else if (callback_mode == ManagedProbeCallbackMode::UnmanagedCallersOnly) {
            UcoEntry entry {reinterpret_cast<UcoEntry>(uco_entry)};
            FO_VERIFY_AND_THROW(entry != nullptr, "Managed probe unmanaged entry is null");
            start_time = start_timing();

            for (int32_t i {0}; i < iterations; i++) {
                entry(registration_id, frame.data(), frame_size);
            }
        }
        else if (callback_mode == ManagedProbeCallbackMode::ScriptEntry) {
            start_time = start_timing();

            for (int32_t i {0}; i < iterations; i++) {
                (void)InvokeManagedScript(backend, adapter, nullptr, adapter_args, "Managed probe adapter failed");
            }
        }
        else if (callback_mode == ManagedProbeCallbackMode::FullDispatch || callback_mode == ManagedProbeCallbackMode::DispatchInContext) {
            nptr<EngineMetadata> meta {backend->GetMetadata()};
            FO_VERIFY_AND_THROW(meta, "Backend metadata is not available");
            ComplexTypeDesc int_type {meta->ResolveComplexType("int32")};

            // The production plan with the probe adapter in place of a generated one
            ManagedCallbackPlan plan {};
            plan.Args.assign(values.size(), int_type);
            plan.Layout = BuildManagedAbiCallbackLayout(plan.Ret, plan.Args);
            FO_VERIFY_AND_THROW(plan.Layout.Supported && plan.Layout.FrameSize == frame.size(), "Managed probe layout does not match its frame");
            plan.Adapter = adapter;
            plan.Engine = backend->GetEngine();

            uint32_t handler_handle {NewManagedGcHandle(handler, false)};
            FO_VERIFY_AND_THROW(handler_handle != 0, "Can't root Managed probe handler");
            auto release_handler_handle {scope_exit([handler_handle]() noexcept { mono_gchandle_free(handler_handle); })};

            array<ptr<void>, 4> args_ptrs {make_ptr(&values[0]).void_cast(), make_ptr(&values[1]).void_cast(), make_ptr(&values[2]).void_cast(), make_ptr(&values[3]).void_cast()};
            start_time = start_timing();

            for (int32_t i {0}; i < iterations; i++) {
                FuncCallData call {.Accessor = &MANAGED_DATA_ACCESSOR};
                call.ArgsData = const_span<ptr<void>> {args_ptrs.data(), args_ptrs.size()};

                if (callback_mode == ManagedProbeCallbackMode::FullDispatch) {
                    DispatchManagedCallback(backend, handler_handle, plan, call);
                }
                else {
                    DispatchManagedCallbackInContext(backend, handler_handle, plan, call);
                }
            }
        }
        else if (callback_mode >= ManagedProbeCallbackMode::SyncContextOnly && callback_mode <= ManagedProbeCallbackMode::OverrunReportOnly) {
            // One piece of the dispatch scaffolding alone, with no managed call inside
            nptr<BaseEngine> engine {backend->GetEngine()};
            FO_VERIFY_AND_THROW(engine, "Managed probe requires an engine context");
            MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};
            function<MonoObject*()> get_entry {[handler] { return handler; }};
            function<void()> empty_callback {[] { }};
            start_time = start_timing();

            for (int32_t i {0}; i < iterations; i++) {
                if (callback_mode == ManagedProbeCallbackMode::SyncContextOnly) {
                    (void)engine->RunScriptContext(empty_callback);
                }
                else if (callback_mode == ManagedProbeCallbackMode::EntryScopeOnly) {
                    ManagedScriptEntryScope entry {adapter};
                    (void)stack_trace::save_resume_point(entry.GetBirthPoint());
                    entry.Leave();
                }
                else if (callback_mode == ManagedProbeCallbackMode::AttachmentOnly) {
                    ManagedThreadAttachment managed_thread {domain};
                }
                else {
                    time_meter run_time {};
                    ReportManagedScriptOverrun(backend, engine, run_time.get_duration(), timespan::zero, get_entry);
                }
            }
        }
        else {
            throw ScriptSystemException("Unknown managed probe mode", mode);
        }

        return (nanotime::now() - start_time).nanoseconds();
    }
    catch (const std::exception& ex) {
        *error = MakeManagedNativeError(ex);
        return 0;
    }
}

// Interop probe: calls one probe adapter over one transport `iterations` times, optionally from a thread of its own,
// and reports how many calls came back with a managed exception; the managed side checks what the handler received
static void NativeProbeTransportScenario(void* backend_ptr, MonoObject* handler, int32_t transport, int32_t adapter_kind, int32_t iterations, mono_bool external_thread, void* uco_entry, int32_t registration_id, int32_t* faults, MonoString** error) noexcept
{
    FO_STRONG_ASSERT(faults != nullptr && error != nullptr, "Managed probe outputs are null");
    *faults = 0;
    *error = nullptr;

    try {
        auto backend {ResolveBoundBackend(backend_ptr)};
        ManagedProbeCallbackMode callback_mode {static_cast<ManagedProbeCallbackMode>(transport)};
        FO_VERIFY_AND_THROW(handler != nullptr, "Managed probe handler is null");
        FO_VERIFY_AND_THROW(iterations > 0, "Managed probe iteration count must be positive", iterations);
        FO_VERIFY_AND_THROW(callback_mode >= ManagedProbeCallbackMode::RuntimeInvoke && callback_mode <= ManagedProbeCallbackMode::UnmanagedCallersOnly, "Unknown managed probe transport", transport);
        FO_VERIFY_AND_THROW(callback_mode != ManagedProbeCallbackMode::UnmanagedCallersOnly || uco_entry != nullptr, "Managed probe unmanaged entry is null");
        nptr<EngineMetadata> meta {backend->GetMetadata()};
        FO_VERIFY_AND_THROW(meta, "Backend metadata is not available");

        using ThunkEntry = void(FO_MANAGED_ENTRY_CALLCONV*)(MonoObject*, uint8_t*, int32_t, MonoObject**);
        using UcoEntry = void(FO_MANAGED_ENTRY_CALLCONV*)(int32_t, uint8_t*, int32_t);

        // The mixed frame mirrors a generated one: enum, bool, 64-bit value, value type and hashed string at their slots
        MonoMethod* adapter {adapter_kind == 0 ? FindCoreScriptMethod(backend, "InteropProbe", "AdaptProbe", 3) : FindCoreScriptMethod(backend, "InteropProbe", "AdaptProbeMixed", 3)};
        array<uint8_t, 32> frame {};
        int32_t frame_size {0};

        if (adapter_kind == 0) {
            array<int32_t, 4> values {1, 2, 3, 4};
            memory::copy(frame.data(), values.data(), sizeof(values));
            frame_size = numeric_cast<int32_t>(sizeof(values));
        }
        else {
            int32_t mode_value {static_cast<int32_t>(ManagedProbeCallbackMode::UnmanagedCallersOnly)};
            uint8_t flag {1};
            int64_t wide {0x1122334455667788};
            mpos hex {7, -9};
            hstring tag {meta->Hashes.to_hashed_string("InteropProbeTag")};
            memory::copy(frame.data(), &mode_value, sizeof(mode_value));
            memory::copy(frame.data() + 4, &flag, sizeof(flag));
            memory::copy(frame.data() + 8, &wide, sizeof(wide));
            memory::copy(frame.data() + 16, &hex, sizeof(hex));
            memory::copy(frame.data() + 24, &tag, sizeof(tag));
            frame_size = 32;
        }

        // A collection inside the handler may move it, so the loop re-reads it from a handle on every call
        uint32_t handler_handle {NewManagedGcHandle(handler, false)};
        FO_VERIFY_AND_THROW(handler_handle != 0, "Can't root Managed probe handler");
        auto release_handler_handle {scope_exit([handler_handle]() noexcept { mono_gchandle_free(handler_handle); })};

        ThunkEntry thunk {callback_mode == ManagedProbeCallbackMode::Thunk ? reinterpret_cast<ThunkEntry>(mono_method_get_unmanaged_thunk(adapter)) : nullptr};
        FO_VERIFY_AND_THROW(callback_mode != ManagedProbeCallbackMode::Thunk || thunk != nullptr, "Managed probe thunk was not created");
        MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};
        int32_t fault_count {0};

        auto run_calls {[&] {
            ManagedThreadAttachment managed_thread {domain};

            for (int32_t i {0}; i < iterations; i++) {
                MonoObject* exception {nullptr};

                if (callback_mode == ManagedProbeCallbackMode::RuntimeInvoke) {
                    void* adapter_args[] {mono_gchandle_get_target(handler_handle), frame.data(), &frame_size};
                    (void)mono_runtime_invoke(adapter, nullptr, adapter_args, &exception);
                }
                else if (callback_mode == ManagedProbeCallbackMode::Thunk) {
                    thunk(mono_gchandle_get_target(handler_handle), frame.data(), frame_size, &exception);
                }
                else {
                    reinterpret_cast<UcoEntry>(uco_entry)(registration_id, frame.data(), frame_size);
                }

                if (exception != nullptr) {
                    fault_count++;
                }
            }
        }};

        if (external_thread != 0) {
            std::exception_ptr failure {};
            auto worker {run_thread("InteropProbe", [&]() {
                try {
                    run_calls();
                }
                catch (const std::exception&) {
                    failure = std::current_exception();
                }
            })};

            // Waiting on another managed thread is a blocking interval, so this thread lets the collector run meanwhile
            void* stack_data {nullptr};
            void* gc_safe_cookie {mono_threads_enter_gc_safe_region_unbalanced(&stack_data)};
            worker.join();
            mono_threads_exit_gc_safe_region_unbalanced(gc_safe_cookie, &stack_data);

            if (failure) {
                std::rethrow_exception(failure);
            }
        }
        else {
            run_calls();
        }

        *faults = fault_count;
    }
    catch (const std::exception& ex) {
        *error = MakeManagedNativeError(ex);
    }
}

// Interop probe: switches the calling thread's counters on or off and reads them; native allocation counts exist
// only in profiling builds, which the return value reports
static auto NativeReadInteropCounters(mono_bool enable, int64_t* gc_handles, int64_t* metadata_lookups, int64_t* managed_objects, int64_t* native_allocations, int64_t* native_bytes) noexcept -> mono_bool
{
    FO_STRONG_ASSERT(gc_handles != nullptr && metadata_lookups != nullptr && managed_objects != nullptr && native_allocations != nullptr && native_bytes != nullptr, "Managed probe counter outputs are null");

    InteropThreadCounters.Enabled = enable != 0;
    *gc_handles = numeric_cast<int64_t>(InteropThreadCounters.GcHandles);
    *metadata_lookups = numeric_cast<int64_t>(InteropThreadCounters.MetadataLookups);
    *managed_objects = numeric_cast<int64_t>(InteropThreadCounters.ManagedObjects);

    uint64_t allocation_count {0};
    uint64_t allocated_bytes {0};
    bool native_available {memory::get_thread_allocations(allocation_count, allocated_bytes)};
    *native_allocations = numeric_cast<int64_t>(allocation_count);
    *native_bytes = numeric_cast<int64_t>(allocated_bytes);
    return native_available ? 1 : 0;
}

static auto NativeGetAndResetInnerEntityVisits(void* backend_ptr, MonoString** error) noexcept -> int64_t
{
    return CaptureNativeError(error, [&]() -> int64_t {
        auto backend {ResolveBoundBackend(backend_ptr)};
        auto abi {backend->GetAbi()};

        if (!abi) {
            return 0;
        }

        abi->CountInnerEntityVisits.store(true, std::memory_order_relaxed);
        return numeric_cast<int64_t>(abi->InnerEntityVisits.exchange(0, std::memory_order_relaxed));
    });
}

// === Native ABI: settings ===

static auto NativeGetSettingBoolRaw(void* backend_ptr, MonoString* name, MonoString** error) noexcept -> int32_t
{
    return CaptureNativeError(error, [&]() -> int32_t { return strvex(GetSettingValueAsString(ResolveBoundBackend(backend_ptr), name)).to_bool() ? 1 : 0; });
}

static auto NativeSetSettingBoolRaw(void* backend_ptr, MonoString* name, int32_t value) noexcept -> MonoString*
{
    return CaptureNativeError([&] { SetSettingValueFromString(ResolveBoundBackend(backend_ptr), name, value != 0 ? "True" : "False"); });
}

static auto NativeGetSettingInt(void* backend_ptr, MonoString* name, MonoString** error) noexcept -> int32_t
{
    return CaptureNativeError(error, [&]() -> int32_t { return strex(GetSettingValueAsString(ResolveBoundBackend(backend_ptr), name)).to_int32(); });
}

static auto NativeSetSettingInt(void* backend_ptr, MonoString* name, int32_t value) noexcept -> MonoString*
{
    return CaptureNativeError([&] { SetSettingValueFromString(ResolveBoundBackend(backend_ptr), name, strex("{}", value).str()); });
}

static auto NativeGetSettingUInt(void* backend_ptr, MonoString* name, MonoString** error) noexcept -> uint32_t
{
    return CaptureNativeError(error, [&]() -> uint32_t { return strex(GetSettingValueAsString(ResolveBoundBackend(backend_ptr), name)).to_uint32(); });
}

static auto NativeSetSettingUInt(void* backend_ptr, MonoString* name, uint32_t value) noexcept -> MonoString*
{
    return CaptureNativeError([&] { SetSettingValueFromString(ResolveBoundBackend(backend_ptr), name, strex("{}", value).str()); });
}

static auto NativeGetSettingLong(void* backend_ptr, MonoString* name, MonoString** error) noexcept -> int64_t
{
    return CaptureNativeError(error, [&]() -> int64_t { return strex(GetSettingValueAsString(ResolveBoundBackend(backend_ptr), name)).to_int64(); });
}

static auto NativeSetSettingLong(void* backend_ptr, MonoString* name, int64_t value) noexcept -> MonoString*
{
    return CaptureNativeError([&] { SetSettingValueFromString(ResolveBoundBackend(backend_ptr), name, strex("{}", value).str()); });
}

static auto NativeGetSettingULong(void* backend_ptr, MonoString* name, MonoString** error) noexcept -> uint64_t
{
    return CaptureNativeError(error, [&]() -> uint64_t {
        string value {GetSettingValueAsString(ResolveBoundBackend(backend_ptr), name)};
        return std::strtoull(value.c_str(), nullptr, 0);
    });
}

static auto NativeSetSettingULong(void* backend_ptr, MonoString* name, uint64_t value) noexcept -> MonoString*
{
    return CaptureNativeError([&] { SetSettingValueFromString(ResolveBoundBackend(backend_ptr), name, strex("{}", value).str()); });
}

static auto NativeGetSettingFloat(void* backend_ptr, MonoString* name, MonoString** error) noexcept -> float32_t
{
    return CaptureNativeError(error, [&]() -> float32_t { return strex(GetSettingValueAsString(ResolveBoundBackend(backend_ptr), name)).to_float32(); });
}

static auto NativeSetSettingFloat(void* backend_ptr, MonoString* name, float32_t value) noexcept -> MonoString*
{
    return CaptureNativeError([&] { SetSettingValueFromString(ResolveBoundBackend(backend_ptr), name, strex("{}", value).str()); });
}

static auto NativeGetSettingDouble(void* backend_ptr, MonoString* name, MonoString** error) noexcept -> float64_t
{
    return CaptureNativeError(error, [&]() -> float64_t { return strex(GetSettingValueAsString(ResolveBoundBackend(backend_ptr), name)).to_float64(); });
}

static auto NativeSetSettingDouble(void* backend_ptr, MonoString* name, float64_t value) noexcept -> MonoString*
{
    return CaptureNativeError([&] { SetSettingValueFromString(ResolveBoundBackend(backend_ptr), name, strex("{}", value).str()); });
}

static auto NativeGetSettingString(void* backend_ptr, MonoString* name, MonoString** error) noexcept -> MonoString*
{
    return CaptureNativeError(error, [&]() -> MonoString* {
        string value {GetSettingValueAsString(ResolveBoundBackend(backend_ptr), name)};
        return mono_string_new(GetDomainOrThrow(mono_domain_get()), value.c_str());
    });
}

static auto NativeSetSettingString(void* backend_ptr, MonoString* name, MonoString* value) noexcept -> MonoString*
{
    return CaptureNativeError([&] { SetSettingValueFromString(ResolveBoundBackend(backend_ptr), name, ToStringAndFree(value)); });
}

static auto SettingKindSize(ManagedAbiValueKind kind) -> int32_t
{
    switch (kind) {
    case ManagedAbiValueKind::Bool:
    case ManagedAbiValueKind::Int8:
    case ManagedAbiValueKind::UInt8:
        return 1;
    case ManagedAbiValueKind::Int16:
    case ManagedAbiValueKind::UInt16:
        return 2;
    case ManagedAbiValueKind::Int32:
    case ManagedAbiValueKind::UInt32:
    case ManagedAbiValueKind::Float32:
    case ManagedAbiValueKind::Enum:
        return 4;
    case ManagedAbiValueKind::Int64:
    case ManagedAbiValueKind::UInt64:
    case ManagedAbiValueKind::Float64:
        return 8;
    default:
        return 0;
    }
}

static auto ResolveAbiSetting(ptr<ManagedScriptBackend> backend, int32_t setting_id) -> ManagedAbiSettingRuntime&
{
    auto abi {backend->GetAbi()};
    FO_VERIFY_AND_THROW(abi, "Managed ABI tables are not built");
    FO_VERIFY_AND_THROW(abi->Bound, "Managed ABI manifest is not bound");
    FO_VERIFY_AND_THROW(setting_id >= 0 && numeric_cast<size_t>(setting_id) < abi->Settings.size(), "Managed setting id is out of range", setting_id, abi->Settings.size());
    return abi->Settings[numeric_cast<size_t>(setting_id)];
}

static void WriteSettingBytes(void* dst, int32_t size, const void* src, size_t src_size)
{
    FO_VERIFY_AND_THROW(dst, "Managed setting value buffer is null");
    FO_VERIFY_AND_THROW(numeric_cast<size_t>(size) == src_size, "Managed setting value size mismatch", size, src_size);
    memory::copy(ptr<void> {dst}, src, src_size);
}

static auto NativeGetSettingValue(void* backend_ptr, int32_t setting_id, void* value, int32_t size) noexcept -> MonoString*
{
    try {
        auto backend {ResolveBoundBackend(backend_ptr)};
        ManagedAbiSettingRuntime& entry {ResolveAbiSetting(backend, setting_id)};
        FO_VERIFY_AND_THROW(entry.UsesTypedBridge, "Managed setting does not use the typed bridge", entry.Name);
        FO_VERIFY_AND_THROW(size == SettingKindSize(entry.Kind), "Managed setting value size mismatch", entry.Name, size, SettingKindSize(entry.Kind));
        FO_VERIFY_AND_THROW(numeric_cast<size_t>(size) <= sizeof(uint64_t), "Managed setting value exceeds the typed cell", entry.Name, size);

        nptr<GlobalSettings> settings {GetBackendSettings(backend)};
        FO_VERIFY_AND_THROW(settings, "Managed settings backend is not available");

        if (entry.Builtin) {
            switch (entry.Kind) {
            case ManagedAbiValueKind::Bool: {
                bool parsed {entry.Builtin->ReadBool(settings)};
                WriteSettingBytes(value, size, &parsed, sizeof(parsed));
                break;
            }
            case ManagedAbiValueKind::Int8: {
                int8_t parsed {numeric_cast<int8_t>(entry.Builtin->ReadSigned(settings))};
                WriteSettingBytes(value, size, &parsed, sizeof(parsed));
                break;
            }
            case ManagedAbiValueKind::Int16: {
                int16_t parsed {numeric_cast<int16_t>(entry.Builtin->ReadSigned(settings))};
                WriteSettingBytes(value, size, &parsed, sizeof(parsed));
                break;
            }
            case ManagedAbiValueKind::Int32:
            case ManagedAbiValueKind::Enum: {
                int32_t parsed {numeric_cast<int32_t>(entry.Builtin->ReadSigned(settings))};
                WriteSettingBytes(value, size, &parsed, sizeof(parsed));
                break;
            }
            case ManagedAbiValueKind::Int64: {
                int64_t parsed {entry.Builtin->ReadSigned(settings)};
                WriteSettingBytes(value, size, &parsed, sizeof(parsed));
                break;
            }
            case ManagedAbiValueKind::UInt8: {
                uint8_t parsed {numeric_cast<uint8_t>(entry.Builtin->ReadUnsigned(settings))};
                WriteSettingBytes(value, size, &parsed, sizeof(parsed));
                break;
            }
            case ManagedAbiValueKind::UInt16: {
                uint16_t parsed {numeric_cast<uint16_t>(entry.Builtin->ReadUnsigned(settings))};
                WriteSettingBytes(value, size, &parsed, sizeof(parsed));
                break;
            }
            case ManagedAbiValueKind::UInt32: {
                uint32_t parsed {numeric_cast<uint32_t>(entry.Builtin->ReadUnsigned(settings))};
                WriteSettingBytes(value, size, &parsed, sizeof(parsed));
                break;
            }
            case ManagedAbiValueKind::UInt64: {
                uint64_t parsed {entry.Builtin->ReadUnsigned(settings)};
                WriteSettingBytes(value, size, &parsed, sizeof(parsed));
                break;
            }
            case ManagedAbiValueKind::Float32: {
                float32_t parsed {numeric_cast<float32_t>(entry.Builtin->ReadFloat(settings))};
                WriteSettingBytes(value, size, &parsed, sizeof(parsed));
                break;
            }
            case ManagedAbiValueKind::Float64: {
                float64_t parsed {entry.Builtin->ReadFloat(settings)};
                WriteSettingBytes(value, size, &parsed, sizeof(parsed));
                break;
            }
            default:
                throw ScriptSystemException("Unsupported Managed typed setting", entry.Name);
            }

            return nullptr;
        }

        // A project custom setting is text in the custom map; the parsed value is kept in the ABI entry and re-read
        // only after the map changed, so a warmed read is a generation compare and a copy
        uint64_t generation {settings->GetCustomSettingsGeneration()};

        if (optional<uint64_t> cached {entry.Custom.Find(generation)}) {
            WriteSettingBytes(value, size, &*cached, numeric_cast<size_t>(size));
            return nullptr;
        }

        string text {settings->GetCustomSetting(entry.Name)};

        switch (entry.Kind) {
        case ManagedAbiValueKind::Bool: {
            bool parsed {strvex(text).to_bool()};
            WriteSettingBytes(value, size, &parsed, sizeof(parsed));
            break;
        }
        case ManagedAbiValueKind::Int8: {
            int8_t parsed {numeric_cast<int8_t>(strex(text).to_int32())};
            WriteSettingBytes(value, size, &parsed, sizeof(parsed));
            break;
        }
        case ManagedAbiValueKind::Int16: {
            int16_t parsed {numeric_cast<int16_t>(strex(text).to_int32())};
            WriteSettingBytes(value, size, &parsed, sizeof(parsed));
            break;
        }
        case ManagedAbiValueKind::Int32:
        case ManagedAbiValueKind::Enum: {
            int32_t parsed {strex(text).to_int32()};
            WriteSettingBytes(value, size, &parsed, sizeof(parsed));
            break;
        }
        case ManagedAbiValueKind::Int64: {
            int64_t parsed {strex(text).to_int64()};
            WriteSettingBytes(value, size, &parsed, sizeof(parsed));
            break;
        }
        case ManagedAbiValueKind::UInt8: {
            uint8_t parsed {numeric_cast<uint8_t>(strex(text).to_uint32())};
            WriteSettingBytes(value, size, &parsed, sizeof(parsed));
            break;
        }
        case ManagedAbiValueKind::UInt16: {
            uint16_t parsed {numeric_cast<uint16_t>(strex(text).to_uint32())};
            WriteSettingBytes(value, size, &parsed, sizeof(parsed));
            break;
        }
        case ManagedAbiValueKind::UInt32: {
            uint32_t parsed {strex(text).to_uint32()};
            WriteSettingBytes(value, size, &parsed, sizeof(parsed));
            break;
        }
        case ManagedAbiValueKind::UInt64: {
            uint64_t parsed {std::strtoull(text.c_str(), nullptr, 0)};
            WriteSettingBytes(value, size, &parsed, sizeof(parsed));
            break;
        }
        case ManagedAbiValueKind::Float32: {
            float32_t parsed {strex(text).to_float32()};
            WriteSettingBytes(value, size, &parsed, sizeof(parsed));
            break;
        }
        case ManagedAbiValueKind::Float64: {
            float64_t parsed {strex(text).to_float64()};
            WriteSettingBytes(value, size, &parsed, sizeof(parsed));
            break;
        }
        default:
            throw ScriptSystemException("Unsupported Managed typed setting", entry.Name);
        }

        uint64_t parsed_bits {0};
        memory::copy(&parsed_bits, value, numeric_cast<size_t>(size));
        entry.Custom.Keep(generation, parsed_bits);

        return nullptr;
    }
    catch (const std::exception& ex) {
        return MakeManagedNativeError(ex);
    }
}

// === Native ABI: events, properties, methods and remote calls ===

static auto ResolveAbiEvent(ptr<ManagedScriptBackend> backend, int32_t event_id) -> const ManagedAbiEventRuntime&
{
    auto abi {backend->GetAbi()};
    FO_VERIFY_AND_THROW(abi, "Managed ABI tables are not built");
    FO_VERIFY_AND_THROW(abi->Bound, "Managed ABI manifest is not bound");
    FO_VERIFY_AND_THROW(event_id >= 0 && numeric_cast<size_t>(event_id) < abi->Events.size(), "Managed event id is out of range", event_id, abi->Events.size());
    return abi->Events[numeric_cast<size_t>(event_id)];
}

static void NativeSubscribeEventImpl(void* backend_ptr, int32_t event_id, void* entity_ptr, MonoObject* handler, mono_bool has_explicit_result, int32_t priority)
{
    FO_TRACE_ZONE(Script);

    auto backend {ResolveBoundBackend(backend_ptr)};
    nptr<EngineMetadata> meta {backend->GetMetadata()};
    FO_VERIFY_AND_THROW(meta, "Backend metadata is not available");

    if (handler == nullptr) {
        throw ScriptSystemException("Null Managed event handler");
    }

    const ManagedAbiEventRuntime& entry {ResolveAbiEvent(backend, event_id)};
    FO_VERIFY_AND_THROW(entry.Desc && entry.Event, "Managed ABI event descriptor is null", entry.Owner, entry.Name);

    nptr<Entity> entity {ResolveEventEntity(backend, entry, entity_ptr)};
    FO_VERIFY_AND_THROW(entity, "Managed event target is destroyed", entry.Owner, entry.Name);

    if (!entity->IsGlobal()) {
        // FO_LTA_KEEP: The handlers have a mutex of their own, but until the new one is there nobody may end the entity
        // or add the same handler
        entity->ValidateAccess();
    }

    // A handler holds one subscription per entity event, whichever wrapper of the entity it arrives through
    if (FindManagedEventSubscription(backend, entity, entry.Name, handler).has_value()) {
        return;
    }

    auto subscription {safe_alloc::make_shared<ManagedEventSubscription>()};
    subscription->Backend = backend;
    subscription->Handler.Acquire(GetDomainOrThrow(backend->GetDomain()), handler);
    subscription->HasExplicitResult = has_explicit_result != 0;
    subscription->EventId = event_id;
    subscription->UsesScalarFrame = entry.UsesScalarFrame;
    subscription->Slots = entry.Args;
    subscription->FrameSize = entry.FrameSize;

    if (entry.UsesScalarFrame) {
        auto caches {backend->GetCaches()};
        FO_VERIFY_AND_THROW(caches && numeric_cast<size_t>(event_id) < caches->EventAdapters.size(), "Managed event adapters are not resolved", entry.Owner, entry.Name);
        subscription->AdaptInvoke = caches->EventAdapters[numeric_cast<size_t>(event_id)];
        FO_VERIFY_AND_THROW(subscription->AdaptInvoke, "Managed event AdaptInvoke adapter is missing", entry.Owner, entry.Name);
    }

    if (!entry.IsGlobal) {
        subscription->Args.emplace_back(meta->ResolveComplexType(entry.Owner));
    }

    for (const ArgDesc& arg : entry.Event->Args) {
        if (!IsManagedBridgeType(arg.Type)) {
            throw ScriptSystemException("Managed event argument type is not supported yet", entry.Owner, entry.Name, arg.Name);
        }

        subscription->Args.emplace_back(arg.Type);
    }

    Entity::EventCallbackData event_data {};
    event_data.Callback = [subscription](FuncCallData& call) -> Entity::EventResult { return DispatchManagedEvent(subscription, call); };
    event_data.SubscriptionPtr = subscription->Handler.GetHandle();
    event_data.SubscriptionOwner = GetManagedEventSubscriptionOwner(backend);
    event_data.Priority = static_cast<Entity::EventPriority>(priority);
    event_data.HasExplicitResult = has_explicit_result != 0;

    entity->SubscribeEvent(entry.Name, std::move(event_data));
}

static auto NativeSubscribeEvent(void* backend_ptr, int32_t event_id, void* entity_ptr, MonoObject* handler, mono_bool has_explicit_result, int32_t priority) noexcept -> MonoString*
{
    return CaptureNativeError([&] { NativeSubscribeEventImpl(backend_ptr, event_id, entity_ptr, handler, has_explicit_result, priority); });
}

static auto NativeUnsubscribeEvent(void* backend_ptr, int32_t event_id, void* entity_ptr, MonoObject* handler) noexcept -> MonoString*
{
    FO_TRACE_ZONE(Script);

    return CaptureNativeError([&] {
        auto backend {ResolveBoundBackend(backend_ptr)};
        const ManagedAbiEventRuntime& entry {ResolveAbiEvent(backend, event_id)};
        nptr<Entity> entity {ResolveEventEntity(backend, entry, entity_ptr)};

        if (!entity || handler == nullptr) {
            return;
        }

        if (optional<uintptr_t> subscription {FindManagedEventSubscription(backend, entity, entry.Name, handler)}; subscription.has_value()) {
            entity->UnsubscribeEvent(entry.Name, subscription.value(), GetManagedEventSubscriptionOwner(backend));
        }
    });
}

static auto NativeUnsubscribeAllEvents(void* backend_ptr, int32_t event_id, void* entity_ptr) noexcept -> MonoString*
{
    FO_TRACE_ZONE(Script);

    return CaptureNativeError([&] {
        auto backend {ResolveBoundBackend(backend_ptr)};
        const ManagedAbiEventRuntime& entry {ResolveAbiEvent(backend, event_id)};
        nptr<Entity> entity {ResolveEventEntity(backend, entry, entity_ptr)};

        if (!entity) {
            return;
        }

        entity->UnsubscribeAllEvent(entry.Name, GetManagedEventSubscriptionOwner(backend));
    });
}

// Null for a destroyed entity, which has already dropped every subscription it held
static auto ResolveEventEntity(ptr<ManagedScriptBackend> backend, const ManagedAbiEventRuntime& entry, void* entity_ptr) -> nptr<Entity>
{
    FO_VERIFY_AND_THROW(entry.IsGlobal == (entity_ptr == nullptr), "Managed event target does not match the event owner", entry.Owner, entry.Name);

    nptr<Entity> entity {entity_ptr ? nptr<Entity>(static_cast<Entity*>(entity_ptr)) : nptr<Entity>(backend->GetEngine())};
    FO_VERIFY_AND_THROW(entity, "Managed event target is null", entry.Owner, entry.Name);

    if (entity->IsDestroyed()) {
        return nullptr;
    }

    return entity;
}

// Handlers match the way C# delegates do, so a method group converted again still names its subscription
static auto FindManagedEventSubscription(ptr<ManagedScriptBackend> backend, ptr<const Entity> entity, string_view event_name, MonoObject* handler) -> optional<uintptr_t>
{
    for (uintptr_t subscription : entity->GetEventSubscriptions(event_name, GetManagedEventSubscriptionOwner(backend))) {
        MonoObject* subscribed {mono_gchandle_get_target(numeric_cast<uint32_t>(subscription))};

        if (subscribed == handler) {
            return subscription;
        }

        if (subscribed != nullptr) {
            void* args[] {subscribed, handler};
            MonoObject* equal {InvokeNativeHelper(backend, "EventHandlersEqual", 2, args)};
            FO_VERIFY_AND_THROW(equal != nullptr, "Managed event handler comparison returned null", event_name);

            if (*static_cast<mono_bool*>(mono_object_unbox(equal)) != 0) {
                return subscription;
            }
        }
    }

    return std::nullopt;
}

static auto GetManagedEventSubscriptionOwner(ptr<const ManagedScriptBackend> backend) noexcept -> uintptr_t
{
    return std::bit_cast<uintptr_t>(backend.get());
}

FO_LTA_TRUSTED(ReceiverIsHeld, "fd582919") static auto NativeFireEventImpl(void* backend_ptr, const ManagedAbiEventRuntime& entry, void* entity_ptr, MonoArray* args) -> int32_t
{
    FO_TRACE_ZONE(Script);

    auto backend {ResolveBoundBackend(backend_ptr)};
    FO_VERIFY_AND_THROW(entry.Desc && entry.Event, "Managed ABI event descriptor is null", entry.Owner, entry.Name);
    FO_VERIFY_AND_THROW(!entry.Event->Exported, "Only the engine can fire an exported event", entry.Owner, entry.Name);

    size_t args_count {args != nullptr ? mono_array_length(args) : 0};

    if (args_count != entry.Event->Args.size()) {
        throw ScriptSystemException("Managed event argument count mismatch", entry.Owner, entry.Name, args_count, entry.Event->Args.size());
    }

    size_t first_event_arg {entry.IsGlobal ? size_t {0} : size_t {1}};
    size_t call_args_count {args_count + first_event_arg};

    if (call_args_count > MAX_CALL_ARGS) {
        throw ScriptSystemException("Managed event argument count exceeds bridge limit", entry.Owner, entry.Name, call_args_count);
    }

    uint32_t args_handle {args != nullptr ? NewManagedGcHandle(reinterpret_cast<MonoObject*>(args), 0) : 0};
    auto free_args_handle {scope_exit([args_handle]() noexcept {
        if (args_handle != 0) {
            mono_gchandle_free(args_handle);
        }
    })};

    auto get_args {[args, args_handle]() -> MonoArray* { return args_handle != 0 ? reinterpret_cast<MonoArray*>(mono_gchandle_get_target(args_handle)) : args; }};

    array<void*, MAX_CALL_ARGS> args_data {};
    array<ManagedNativeValue, MAX_CALL_ARGS> native_args {};
    Entity* self_entity {};

    if (!entry.IsGlobal) {
        args_data[0] = make_ptr(&self_entity).void_cast();
    }

    for (size_t i {0}; i < args_count; i++) {
        const ArgDesc& arg_desc {entry.Event->Args[i]};

        if (!IsManagedBridgeType(arg_desc.Type)) {
            throw ScriptSystemException("Managed event argument type is not supported yet", entry.Owner, entry.Name, arg_desc.Name);
        }

        MonoObject* arg {GetManagedArrayElement<MonoObject*>(get_args(), i)};
        args_data[i + first_event_arg] = ConvertManagedObjectToNative(backend, arg_desc.Type, arg, native_args[i]);
    }

    small_vector<ptr<void>, MAX_CALL_ARGS> args_ptrs {};
    args_ptrs.reserve(call_args_count);

    for (size_t arg_idx {0}; arg_idx < call_args_count; arg_idx++) {
        args_ptrs.emplace_back(args_data[arg_idx]);
    }

    FuncCallData call {.Accessor = &MANAGED_DATA_ACCESSOR};
    call.ArgsData = const_span<ptr<void>> {args_ptrs.data(), args_ptrs.size()};

    bool ref_type_owners_reconciled {false};
    auto reconcile_ref_type_owners {[&]() noexcept {
        for (size_t i {0}; i < args_count; i++) {
            ReconcileMutableDynamicRefTypeOwner(entry.Event->Args[i].Type, native_args[i]);
        }

        ref_type_owners_reconciled = true;
    }};

    auto reconcile_ref_type_owners_on_exit {scope_exit([&]() noexcept {
        if (!ref_type_owners_reconciled) {
            reconcile_ref_type_owners();
        }
    })};

    // Converting the arguments may run managed code, so the lock of the receiver is checked right before the handlers
    auto entity {ResolveCoveredEntity(backend, entity_ptr)};
    self_entity = entity.get_no_const();

    auto result {entity->FireEvent(entry.Name, call)};
    reconcile_ref_type_owners();

    for (size_t i {0}; i < args_count; i++) {
        const ArgDesc& arg_desc {entry.Event->Args[i]};

        if (!arg_desc.Type.IsMutable) {
            continue;
        }

        MonoObject* arg {BoxNativeCallValue(backend, arg_desc.Type, args_data[i + first_event_arg], call.Accessor.get())};
        SetManagedArrayReference(get_args(), i, arg);
    }

    return static_cast<int32_t>(result);
}

static auto NativeFireEventBoxed(void* backend_ptr, int32_t event_id, void* entity_ptr, MonoArray* args, MonoString** error) noexcept -> int32_t
{
    FO_STRONG_ASSERT(error != nullptr, "Managed event fire error output is null");
    *error = nullptr;

    try {
        auto backend {ResolveBoundBackend(backend_ptr)};
        return NativeFireEventImpl(backend_ptr, ResolveAbiEvent(backend, event_id), entity_ptr, args);
    }
    catch (const std::exception& ex) {
        *error = MakeManagedNativeError(ex);
        return 0;
    }
}

FO_LTA_TRUSTED(ReceiverIsHeld, "cec3422a") static auto NativeFireEventIndexed(void* backend_ptr, int32_t event_id, void* entity_ptr, void* frame, int32_t frame_size, MonoString** error) noexcept -> int32_t
{
    FO_TRACE_ZONE(Script);

    FO_STRONG_ASSERT(error != nullptr, "Managed event fire error output is null");
    *error = nullptr;

    try {
        auto backend {ResolveBoundBackend(backend_ptr)};
        const ManagedAbiEventRuntime& entry {ResolveAbiEvent(backend, event_id)};
        FO_VERIFY_AND_THROW(entry.UsesScalarFrame, "Managed event does not use a scalar frame", entry.Owner, entry.Name);
        FO_VERIFY_AND_THROW(entry.Event, "Managed ABI event descriptor is null", entry.Owner, entry.Name);
        FO_VERIFY_AND_THROW(!entry.Event->Exported, "Only the engine can fire an exported event", entry.Owner, entry.Name);
        FO_VERIFY_AND_THROW(frame != nullptr, "Managed scalar event frame is null", entry.Owner, entry.Name);
        FO_VERIFY_AND_THROW(frame_size == numeric_cast<int32_t>(entry.FrameSize), "Managed scalar event frame size mismatch", entry.Owner, entry.Name, frame_size, entry.FrameSize);
        FO_VERIFY_AND_THROW(entry.Args.size() == entry.Event->Args.size(), "Managed event ABI slot count mismatch", entry.Owner, entry.Name);

        auto entity {ResolveCoveredEntity(backend, entity_ptr)};
        Entity* self_entity {entity.get_no_const()};
        size_t first_event_arg {entry.IsGlobal ? size_t {0} : size_t {1}};
        size_t call_args_count {entry.Args.size() + first_event_arg};
        FO_VERIFY_AND_THROW(call_args_count <= MAX_CALL_ARGS, "Managed event argument count exceeds bridge limit", entry.Owner, entry.Name, call_args_count);

        small_vector<ptr<void>, MAX_CALL_ARGS> args_ptrs {};
        args_ptrs.reserve(call_args_count);

        if (!entry.IsGlobal) {
            args_ptrs.emplace_back(make_ptr(&self_entity).void_cast());
        }

        ManagedAbiNativeFrame native_frame {BuildManagedAbiNativeFrame({static_cast<uint8_t*>(frame), entry.FrameSize}, entry.Args)};

        for (size_t i {0}; i < entry.Args.size(); i++) {
            const ManagedAbiSlot& slot {entry.Args[i]};
            ptr<void> arg_data {GetManagedAbiNativeFrameArg(native_frame, i)};

            // A handle slot holds the pointer itself, so the slot is the Entity* / ref pointer storage the call reads
            ValidateManagedFrameHandle(slot, entry.Event->Args[i], arg_data.reinterpret_as<const uint8_t>().get(), entry.Owner, entry.Name);
            args_ptrs.emplace_back(arg_data);
        }

        FuncCallData call {.Accessor = &MANAGED_DATA_ACCESSOR};
        call.ArgsData = const_span<ptr<void>> {args_ptrs.data(), args_ptrs.size()};
        int32_t result {static_cast<int32_t>(entity->FireEvent(entry.Name, call))};
        CopyBackManagedAbiNativeFrame(native_frame);
        return result;
    }
    catch (const std::exception& ex) {
        *error = MakeManagedNativeError(ex);
        return 0;
    }
}

static auto NativeGetPropertyImpl(void* backend_ptr, void* entity_ptr, int32_t prop_index) -> MonoObject*
{
    auto backend {ResolveBoundBackend(backend_ptr)};
    auto entity {ResolveEntity(backend, entity_ptr)};
    entity->LockForPropertyAccessShared();
    auto auto_unlock {scope_exit([entity]() mutable noexcept { entity->UnlockForPropertyAccessShared(); })};

    entity->ValidateAccess();
    auto nullable_prop {entity->GetProperties()->GetRegistrar()->GetPropertyByIndex(prop_index)};

    if (!nullable_prop) {
        throw ScriptSystemException("Managed property not found", entity->GetTypeName(), prop_index);
    }

    auto prop {nullable_prop.as_ptr()};

    if (prop->IsDict()) {
        if (!IsManagedBridgeDictionaryProperty(prop)) {
            throw ScriptSystemException("Managed dictionary property type is not supported", prop->GetName());
        }
    }
    else {
        if (prop->IsBaseTypeRefType() && !IsDynamicManagedRefType(prop->GetBaseType())) {
            throw ScriptSystemException("Managed property ref type is not supported yet", prop->GetName());
        }
        if (!IsManagedBridgeSimpleType(prop->GetBaseType())) {
            throw ScriptSystemException("Managed property type is not supported yet", prop->GetName());
        }
    }

    PropertyRawData prop_data {GetPropertyRawData(entity, prop)};

    // The generated accessor creates an empty collection itself, which spares a call back into managed code
    if ((prop->IsArray() || prop->IsDict()) && prop_data.GetSize() == 0) {
        return nullptr;
    }

    // Managed code that builds the objects may write this very property; own the bytes before invoking it
    PropertyRawData own_data {};
    own_data.Set(prop_data.GetPtr(), prop_data.GetSize());
    return BoxPropertyValue(backend, prop, {own_data.GetPtrAs<uint8_t>().get(), own_data.GetSize()});
}

static auto NativeGetProperty(void* backend_ptr, void* entity_ptr, int32_t prop_index, MonoString** error) noexcept -> MonoObject*
{
    FO_STRONG_ASSERT(error != nullptr, "Managed property getter error output is null");
    *error = nullptr;

    try {
        return NativeGetPropertyImpl(backend_ptr, entity_ptr, prop_index);
    }
    catch (const std::exception& ex) {
        *error = MakeManagedNativeError(ex);
        return nullptr;
    }
}

static void NativeSetPropertyImpl(void* backend_ptr, void* entity_ptr, int32_t prop_index, MonoObject* value)
{
    auto backend {ResolveBoundBackend(backend_ptr)};
    auto entity {ResolveEntity(backend, entity_ptr)};
    auto nullable_prop {entity->GetProperties()->GetRegistrar()->GetPropertyByIndex(prop_index)};

    if (!nullable_prop) {
        throw ScriptSystemException("Managed property not found", entity->GetTypeName(), prop_index);
    }

    auto prop {nullable_prop.as_ptr()};

    if (prop->IsDict()) {
        if (!IsManagedBridgeDictionaryProperty(prop)) {
            throw ScriptSystemException("Managed dictionary property type is not supported", prop->GetName());
        }
    }
    else {
        if (prop->IsBaseTypeRefType() && !IsDynamicManagedRefType(prop->GetBaseType())) {
            throw ScriptSystemException("Managed property ref type is not supported yet", prop->GetName());
        }
        if (!IsManagedBridgeSimpleType(prop->GetBaseType())) {
            throw ScriptSystemException("Managed property type is not supported yet", prop->GetName());
        }
    }

    // Converting the value may run managed code, so the locks are taken and checked after it
    PropertyRawData prop_data {ConvertManagedObjectToPropertyData(backend, prop, value)};

    entity->LockForPropertyAccess();
    auto auto_unlock {scope_exit([entity]() mutable noexcept { entity->UnlockForPropertyAccess(); })};

    entity->ValidateAccess();
    entity->GetPropertiesForEdit()->SetValue(prop, prop_data);
}

static auto NativeSetProperty(void* backend_ptr, void* entity_ptr, int32_t prop_index, MonoObject* value) noexcept -> MonoString*
{
    try {
        NativeSetPropertyImpl(backend_ptr, entity_ptr, prop_index, value);
        return nullptr;
    }
    catch (const std::exception& ex) {
        return MakeManagedNativeError(ex);
    }
}

static auto MakeManagedCsTypeName(const BaseTypeDesc& type) -> string
{
    if (type.IsBool) {
        return "bool";
    }
    if (type.IsInt8) {
        return "sbyte";
    }
    if (type.IsUInt8) {
        return "byte";
    }
    if (type.IsInt16) {
        return "short";
    }
    if (type.IsUInt16) {
        return "ushort";
    }
    if (type.IsInt32) {
        return "int";
    }
    if (type.IsUInt32) {
        return "uint";
    }
    if (type.IsInt64) {
        return "long";
    }
    if (type.IsUInt64) {
        return "ulong";
    }
    if (type.IsSingleFloat) {
        return "float";
    }
    if (type.IsDoubleFloat) {
        return "double";
    }
    if (type.IsEnum) {
        return type.Name;
    }

    return {};
}

static auto FindPropertyCallbackAdapter(ptr<ManagedScriptBackend> backend, string_view method_name) -> nptr<MonoMethod>
{
    string method_name_str {method_name};

    for (nptr<void> image_ptr : backend->GetImages()) {
        nptr<MonoImage> image {image_ptr.reinterpret_as<MonoImage>()};
        MonoClass* klass {mono_class_from_name(image.get(), "FOnline", "PropertyCallbackAdapters")};

        if (klass == nullptr) {
            continue;
        }

        if (MonoMethod * method {mono_class_get_method_from_name(klass, method_name_str.c_str(), 3)}) {
            return method;
        }
    }

    return nullptr;
}

static auto IsManagedScalarProperty(ptr<const Property> prop) -> bool
{
    const BaseTypeDesc& base_type {prop->GetBaseType()};
    return !prop->IsNullable() && !prop->IsArray() && !prop->IsDict() && IsManagedAbiFixedPropertyValue(base_type);
}

static void NativeSetPropertyGetterImpl(void* backend_ptr, MonoString* owner_type, MonoString* property_name, MonoObject* getter)
{
    FO_TRACE_ZONE(Script);

    auto backend {ResolveBoundBackend(backend_ptr)};

    if (getter == nullptr) {
        throw ScriptSystemException("Null Managed property getter");
    }

    string owner_type_name {ToStringAndFree(owner_type)};
    auto prop {ResolveVirtualPropertyForCallback(backend, owner_type, property_name, true, true)};
    uint32_t getter_handle {NewManagedGcHandle(getter, false)};
    FO_VERIFY_AND_THROW(getter_handle != 0, "Can't root Managed property getter");
    auto release_getter_handle_on_error {scope_fail([getter_handle]() noexcept { mono_gchandle_free(getter_handle); })};

    backend->AdoptPersistentGcHandle(getter_handle);
    release_getter_handle_on_error.release();

    nptr<MonoMethod> adapt {};

    if (IsManagedScalarProperty(prop)) {
        adapt = FindPropertyCallbackAdapter(backend, strex("AdaptGetter_{}_{}", owner_type_name, MakeManagedCsTypeName(prop->GetBaseType())));
    }

    prop->SetGetter([backend, getter_handle, prop, owner_type_name, adapt](nptr<Entity> entity, ptr<const Property>) -> PropertyRawData FO_DEFERRED {
        nptr<BaseEngine> engine {backend->GetEngine()};
        FO_VERIFY_AND_THROW(engine, "Managed property getter requires an engine context");

        PropertyRawData prop_data {};
        RunManagedScriptEntry(
            backend, engine, [getter_handle] { return mono_gchandle_get_target(getter_handle); },
            [&] {
                MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};

                ManagedThreadAttachment managed_thread {domain};

                if (mono_gchandle_get_target(getter_handle) == nullptr) {
                    throw ScriptSystemException("Managed property getter delegate was collected", prop->GetName());
                }

                if (adapt) {
                    array<uint8_t, MANAGED_ABI_PROPERTY_ADAPTER_STORAGE> storage {};
                    FO_VERIFY_AND_THROW(prop->GetBaseSize() <= storage.size(), "Managed scalar property getter exceeds adapter storage", prop->GetName());
                    void* entity_ptr {entity.get_no_const()};
                    void* args[] {mono_gchandle_get_target(getter_handle), &entity_ptr, storage.data()};
                    (void)InvokeManagedScript(backend, adapt.get_no_const(), nullptr, args, "Managed property getter failed");
                    ValueToPropertyData(prop->GetBaseType(), storage.data());
                    prop_data.Set(ptr<const void> {storage.data()}, prop->GetBaseSize());
                    return;
                }

                uint32_t args_array_handle {NewManagedGcHandle(reinterpret_cast<MonoObject*>(mono_array_new(domain, mono_get_object_class(), 1)), 0)};
                auto free_args_array_handle {scope_exit([args_array_handle]() noexcept { mono_gchandle_free(args_array_handle); })};
                auto get_args_array {[args_array_handle]() -> MonoArray* { return reinterpret_cast<MonoArray*>(mono_gchandle_get_target(args_array_handle)); }};

                MonoObject* entity_obj {CreateEntityObject(backend, owner_type_name, entity)};
                SetManagedArrayReference(get_args_array(), 0, entity_obj);

                ManagedObjectRoot result {};
                result.SetObject(InvokeManagedCallbackHandler(backend, mono_gchandle_get_target(getter_handle), get_args_array()));
                prop_data = ConvertManagedObjectToPropertyData(backend, prop, result.GetObject());
            });
        return prop_data;
    });
}

static auto NativeSetPropertyGetter(void* backend_ptr, MonoString* owner_type, MonoString* property_name, MonoObject* getter) noexcept -> MonoString*
{
    return CaptureNativeError([&] { NativeSetPropertyGetterImpl(backend_ptr, owner_type, property_name, getter); });
}

static void NativeAddPropertySetterImpl(void* backend_ptr, MonoString* owner_type, MonoString* property_name, MonoObject* setter)
{
    FO_TRACE_ZONE(Script);

    auto backend {ResolveBoundBackend(backend_ptr)};

    if (setter == nullptr) {
        throw ScriptSystemException("Null Managed property setter");
    }

    string owner_type_name {ToStringAndFree(owner_type)};
    auto prop {ResolveVirtualPropertyForCallback(backend, owner_type, property_name, false, true)};
    uint32_t setter_handle {NewManagedGcHandle(setter, false)};
    FO_VERIFY_AND_THROW(setter_handle != 0, "Can't root Managed property setter");
    auto release_setter_handle_on_error {scope_fail([setter_handle]() noexcept { mono_gchandle_free(setter_handle); })};

    backend->AdoptPersistentGcHandle(setter_handle);
    release_setter_handle_on_error.release();

    nptr<MonoMethod> adapt {};

    if (IsManagedScalarProperty(prop)) {
        adapt = FindPropertyCallbackAdapter(backend, strex("AdaptSetter_{}_{}", owner_type_name, MakeManagedCsTypeName(prop->GetBaseType())));
    }

    prop->AddSetter([backend, setter_handle, prop, owner_type_name, adapt](nptr<Entity> entity, ptr<const Property>, PropertyRawData& prop_data) FO_DEFERRED {
        nptr<BaseEngine> engine {backend->GetEngine()};
        FO_VERIFY_AND_THROW(engine, "Managed property setter requires an engine context");

        RunManagedScriptEntry(
            backend, engine, [setter_handle] { return mono_gchandle_get_target(setter_handle); },
            [&] {
                MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};

                ManagedThreadAttachment managed_thread {domain};

                if (mono_gchandle_get_target(setter_handle) == nullptr) {
                    throw ScriptSystemException("Managed property setter delegate was collected", prop->GetName());
                }

                if (adapt) {
                    array<uint8_t, MANAGED_ABI_PROPERTY_ADAPTER_STORAGE> storage {};
                    FO_VERIFY_AND_THROW(prop->GetBaseSize() <= storage.size() && prop_data.GetSize() == prop->GetBaseSize(), "Managed scalar property setter size mismatch", prop->GetName());
                    memory::copy(ptr<void> {storage.data()}, prop_data.GetPtr(), prop->GetBaseSize());
                    PropertyDataToValue(backend, prop->GetBaseType(), storage.data());
                    void* entity_ptr {entity.get_no_const()};
                    void* args[] {mono_gchandle_get_target(setter_handle), &entity_ptr, storage.data()};
                    (void)InvokeManagedScript(backend, adapt.get_no_const(), nullptr, args, "Managed property setter failed");
                    ValueToPropertyData(prop->GetBaseType(), storage.data());
                    prop_data.Set(ptr<const void> {storage.data()}, prop->GetBaseSize());
                    return;
                }

                uint32_t args_array_handle {NewManagedGcHandle(reinterpret_cast<MonoObject*>(mono_array_new(domain, mono_get_object_class(), 2)), 0)};
                auto free_args_array_handle {scope_exit([args_array_handle]() noexcept { mono_gchandle_free(args_array_handle); })};
                auto get_args_array {[args_array_handle]() -> MonoArray* { return reinterpret_cast<MonoArray*>(mono_gchandle_get_target(args_array_handle)); }};

                MonoObject* entity_obj {CreateEntityObject(backend, owner_type_name, entity)};
                SetManagedArrayReference(get_args_array(), 0, entity_obj);
                MonoObject* value_obj {BoxPropertyValue(backend, prop, {prop_data.GetPtrAs<uint8_t>().get(), prop_data.GetSize()})};
                SetManagedArrayReference(get_args_array(), 1, value_obj);

                (void)InvokeManagedCallbackHandler(backend, mono_gchandle_get_target(setter_handle), get_args_array());

                MonoObject* modified_value {GetManagedArrayElement<MonoObject*>(get_args_array(), 1)};
                prop_data = ConvertManagedObjectToPropertyData(backend, prop, modified_value);
            });
    });
}

struct ManagedDatabaseDocumentContext
{
    ptr<const AnyData::Document> Document;
    ptr<const PropertyRegistrar> Registrar;
    ptr<ManagedScriptBackend> Backend;
};

static auto NativeRegisterPropertyMigrator(void* backend_ptr, MonoString* owner_type, MonoString* property_name, MonoObject* migrator) noexcept -> MonoString*
{
    return CaptureNativeError([&] {
        auto backend {ResolveBoundBackend(backend_ptr)};
        auto meta {backend->GetMetadata()};
        FO_VERIFY_AND_THROW(meta && migrator, "Missing property migrator metadata or delegate");

        auto registrar {meta->GetPropertyRegistrar(meta->Hashes.to_hashed_string(ToStringAndFree(owner_type)))};
        FO_VERIFY_AND_THROW(registrar, "Property migrator owner does not exist");

        auto prop {registrar->FindProperty(ToStringAndFree(property_name))};
        FO_VERIFY_AND_THROW(prop && prop->IsPersistent(), "Property migrator target must exist and be Persistent");

        uint32_t handle {NewManagedGcHandle(migrator, false)};
        auto release_on_error {scope_fail([handle]() noexcept { mono_gchandle_free(handle); })};

        backend->AdoptPersistentGcHandle(handle);
        release_on_error.release();

        prop->SetMigrator([backend, prop = prop.as_ptr(), registrar = registrar.as_ptr(), handle](const AnyData::Value& value, const AnyData::Document& document) -> optional<AnyData::Value> FO_DEFERRED {
            auto engine {backend->GetEngine()};
            FO_VERIFY_AND_THROW(engine, "Property migration requires an engine context");

            optional<AnyData::Value> migrated {};

            RunManagedScriptEntry(
                backend, engine.as_ptr(), [handle] { return mono_gchandle_get_target(handle); },
                [&] {
                    MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};
                    ManagedThreadAttachment attachment {domain};

                    PropertyRawData raw {};
                    PropertiesSerializer::LoadPropertyFromValue(prop, value, [&](const_span<uint8_t> bytes) { raw.Set(nptr<const void> {bytes.data()}, bytes.size()); }, engine->Hashes, *engine);

                    ManagedObjectRoot input {};
                    input.SetObject(BoxPropertyValue(backend, prop, {raw.GetPtrAs<uint8_t>().get(), raw.GetSize()}));

                    ManagedDatabaseDocumentContext context {&document, registrar, backend};
                    void* context_ptr {&context};
                    ManagedObjectRoot owner {};
                    owner.SetObject(reinterpret_cast<MonoObject*>(mono_string_new(domain, string {registrar->GetTypeName().as_str()}.c_str())));

                    bool changed {false};
                    void* args[] {mono_gchandle_get_target(handle), input.GetObject(), &context_ptr, owner.GetObject(), &changed};
                    ManagedObjectRoot output {};
                    output.SetObject(InvokeNativeHelper(backend, "InvokePropertyMigrator", 5, args));

                    if (changed) {
                        PropertyRawData result {ConvertManagedObjectToPropertyData(backend, prop, output.GetObject())};
                        migrated = PropertiesSerializer::SavePropertyToValue(prop, {result.GetPtrAs<uint8_t>().get(), result.GetSize()}, engine->Hashes, *engine);
                    }
                });

            return migrated;
        });
    });
}

static auto NativeRegisterProtoMigrator(void* backend_ptr, MonoString* owner_type, MonoString* proto_name, MonoObject* migrator) noexcept -> MonoString*
{
    return CaptureNativeError([&] {
        auto backend {ResolveBoundBackend(backend_ptr)};
        auto meta {backend->GetMetadata()};
        FO_VERIFY_AND_THROW(meta && migrator, "Missing prototype migrator metadata or delegate");

        hstring owner_type_id {meta->Hashes.to_hashed_string(ToStringAndFree(owner_type))};
        hstring source {meta->Hashes.to_hashed_string(ToStringAndFree(proto_name))};
        auto registrar {meta->GetPropertyRegistrar(owner_type_id)};
        FO_VERIFY_AND_THROW(registrar, "Prototype migrator owner does not exist");

        uint32_t handle {NewManagedGcHandle(migrator, false)};
        auto release_on_error {scope_fail([handle]() noexcept { mono_gchandle_free(handle); })};

        backend->AdoptPersistentGcHandle(handle);
        release_on_error.release();

        meta->BindProtoMigrator(owner_type_id, source, [backend, registrar = registrar.as_ptr(), handle](hstring value, const AnyData::Document& document) -> optional<hstring> FO_DEFERRED {
            auto engine {backend->GetEngine()};
            FO_VERIFY_AND_THROW(engine, "Prototype migration requires an engine context");

            optional<hstring> migrated {};

            RunManagedScriptEntry(
                backend, engine.as_ptr(), [handle] { return mono_gchandle_get_target(handle); },
                [&] {
                    MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};
                    ManagedThreadAttachment attachment {domain};

                    ManagedObjectRoot input {};
                    input.SetObject(BoxNativeSimpleValue(backend, engine->GetBaseType("hstring"), &value));

                    ManagedDatabaseDocumentContext context {&document, registrar, backend};
                    void* context_ptr {&context};
                    ManagedObjectRoot owner {};
                    owner.SetObject(reinterpret_cast<MonoObject*>(mono_string_new(domain, string {registrar->GetTypeName().as_str()}.c_str())));

                    bool changed {false};
                    void* args[] {mono_gchandle_get_target(handle), input.GetObject(), &context_ptr, owner.GetObject(), &changed};
                    ManagedObjectRoot output {};
                    output.SetObject(InvokeNativeHelper(backend, "InvokePropertyMigrator", 5, args));

                    if (changed) {
                        migrated = ExtractNativeHstring(output.GetObject());
                    }
                });

            return migrated;
        });
    });
}

static auto NativeReadDatabaseDocument(void* backend_ptr, void* context_ptr, MonoString* property_name, MonoObject** result) noexcept -> MonoString*
{
    return CaptureNativeError([&] {
        auto backend {ResolveBoundBackend(backend_ptr)};
        FO_VERIFY_AND_THROW(context_ptr && result, "Missing database document context or output");

        const auto& context {*static_cast<const ManagedDatabaseDocumentContext*>(context_ptr)};
        FO_VERIFY_AND_THROW(context.Backend == backend, "Database document belongs to a different backend");

        string key {ToStringAndFree(property_name)};
        *result = nullptr;

        if (!key.empty() && (key[0] == '_' || key[0] == '$')) {
            if (context.Document->Contains(key)) {
                const auto& value {(*context.Document)[key]};
                FO_VERIFY_AND_THROW(value.Type() == AnyData::ValueType::String, "Technical document read requires a string", key);
                *result = reinterpret_cast<MonoObject*>(mono_string_new(GetDomainOrThrow(backend->GetDomain()), string {value.AsString()}.c_str()));
            }

            return;
        }

        auto prop {context.Registrar->FindProperty(key)};
        FO_VERIFY_AND_THROW(prop, "Database document property does not exist", context.Registrar->GetTypeName(), key);

        auto meta {backend->GetMetadata()};
        FO_VERIFY_AND_THROW(meta, "Missing database document metadata");

        nptr<const AnyData::Value> selected {};

        if (context.Document->Contains(key)) {
            selected = &(*context.Document)[key];
        }
        else {
            for (const auto& [stored_key, value] : *context.Document) {
                if (context.Registrar->FindPersistedProperty(stored_key) == prop) {
                    FO_VERIFY_AND_THROW(!selected, "Ambiguous database document property", key);
                    selected = &value;
                }
            }
        }

        if (selected) {
            PropertyRawData raw {};
            PropertiesSerializer::LoadPropertyFromValue(prop, *selected, [&](const_span<uint8_t> bytes) { raw.Set(nptr<const void> {bytes.data()}, bytes.size()); }, meta->Hashes, *meta);
            *result = BoxPropertyValue(backend, prop, {raw.GetPtrAs<uint8_t>().get(), raw.GetSize()});
        }
        else if (context.Document->Contains(PropertiesSerializer::PROTO_DOCUMENT_KEY)) {
            const auto& proto_value {(*context.Document)[PropertiesSerializer::PROTO_DOCUMENT_KEY]};
            FO_VERIFY_AND_THROW(proto_value.Type() == AnyData::ValueType::String, "Document prototype must be a string");

            auto proto {meta->GetProtoEntity(context.Registrar->GetTypeName(), meta->Hashes.to_hashed_string(proto_value.AsString()))};

            if (proto) {
                *result = BoxPropertyValue(backend, prop, proto->GetProperties()->GetRawData(prop));
            }
        }
    });
}

static auto NativeReadDatabaseDocumentEncoded(void* backend_ptr, void* context_ptr, MonoString* field_name, MonoString** result) noexcept -> MonoString*
{
    return CaptureNativeError([&] {
        auto backend {ResolveBoundBackend(backend_ptr)};
        FO_VERIFY_AND_THROW(context_ptr && result, "Missing database document context or output");

        const auto& context {*static_cast<const ManagedDatabaseDocumentContext*>(context_ptr)};
        FO_VERIFY_AND_THROW(context.Backend == backend, "Database document belongs to a different backend");

        string key {ToStringAndFree(field_name)};
        FO_VERIFY_AND_THROW(context.Document->Contains(key), "Database document field does not exist", key);

        string encoded {AnyData::ValueToString((*context.Document)[key])};
        *result = mono_string_new(GetDomainOrThrow(backend->GetDomain()), encoded.c_str());
    });
}

static auto NativeAddPropertySetter(void* backend_ptr, MonoString* owner_type, MonoString* property_name, MonoObject* setter) noexcept -> MonoString*
{
    return CaptureNativeError([&] { NativeAddPropertySetterImpl(backend_ptr, owner_type, property_name, setter); });
}

static void NativeAddPropertySetterWithPropertyImpl(void* backend_ptr, MonoString* owner_type, MonoString* property_name, MonoObject* setter)
{
    FO_TRACE_ZONE(Script);

    auto backend {ResolveBoundBackend(backend_ptr)};

    if (setter == nullptr) {
        throw ScriptSystemException("Null Managed property setter");
    }

    string owner_type_name {ToStringAndFree(owner_type)};
    auto prop {ResolveVirtualPropertyForCallback(backend, owner_type, property_name, false, true)};
    uint32_t setter_handle {NewManagedGcHandle(setter, false)};
    FO_VERIFY_AND_THROW(setter_handle != 0, "Can't root Managed property setter");
    auto release_setter_handle_on_error {scope_fail([setter_handle]() noexcept { mono_gchandle_free(setter_handle); })};

    backend->AdoptPersistentGcHandle(setter_handle);
    release_setter_handle_on_error.release();

    prop->AddSetter([backend, setter_handle, prop, owner_type_name](nptr<Entity> entity, ptr<const Property>, PropertyRawData& prop_data) FO_DEFERRED {
        nptr<BaseEngine> engine {backend->GetEngine()};
        FO_VERIFY_AND_THROW(engine, "Managed property setter requires an engine context");

        RunManagedScriptEntry(
            backend, engine, [setter_handle] { return mono_gchandle_get_target(setter_handle); },
            [&] {
                MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};

                ManagedThreadAttachment managed_thread {domain};

                if (mono_gchandle_get_target(setter_handle) == nullptr) {
                    throw ScriptSystemException("Managed property setter delegate was collected", prop->GetName());
                }

                uint32_t args_array_handle {NewManagedGcHandle(reinterpret_cast<MonoObject*>(mono_array_new(domain, mono_get_object_class(), 3)), 0)};
                auto free_args_array_handle {scope_exit([args_array_handle]() noexcept { mono_gchandle_free(args_array_handle); })};
                auto get_args_array {[args_array_handle]() -> MonoArray* { return reinterpret_cast<MonoArray*>(mono_gchandle_get_target(args_array_handle)); }};

                MonoObject* entity_obj {CreateEntityObject(backend, owner_type_name, entity)};
                SetManagedArrayReference(get_args_array(), 0, entity_obj);
                MonoObject* property_obj {CreatePropertyEnumObject(backend, owner_type_name, prop)};
                SetManagedArrayReference(get_args_array(), 1, property_obj);
                MonoObject* value_obj {BoxPropertyValue(backend, prop, {prop_data.GetPtrAs<uint8_t>().get(), prop_data.GetSize()})};
                SetManagedArrayReference(get_args_array(), 2, value_obj);

                (void)InvokeManagedCallbackHandler(backend, mono_gchandle_get_target(setter_handle), get_args_array());

                MonoObject* modified_value {GetManagedArrayElement<MonoObject*>(get_args_array(), 2)};
                prop_data = ConvertManagedObjectToPropertyData(backend, prop, modified_value);
            });
    });
}

static auto NativeAddPropertySetterWithProperty(void* backend_ptr, MonoString* owner_type, MonoString* property_name, MonoObject* setter) noexcept -> MonoString*
{
    return CaptureNativeError([&] { NativeAddPropertySetterWithPropertyImpl(backend_ptr, owner_type, property_name, setter); });
}

static void NativeAddPropertyDeferredSetterImpl(void* backend_ptr, MonoString* owner_type, MonoString* property_name, MonoObject* setter)
{
    FO_TRACE_ZONE(Script);

    auto backend {ResolveBoundBackend(backend_ptr)};

    if (setter == nullptr) {
        throw ScriptSystemException("Null Managed deferred property setter");
    }

    string owner_type_name {ToStringAndFree(owner_type)};
    auto prop {ResolveVirtualPropertyForCallback(backend, owner_type, property_name, false, false)};
    uint32_t setter_handle {NewManagedGcHandle(setter, false)};
    FO_VERIFY_AND_THROW(setter_handle != 0, "Can't root Managed deferred property setter");
    auto release_setter_handle_on_error {scope_fail([setter_handle]() noexcept { mono_gchandle_free(setter_handle); })};

    backend->AdoptPersistentGcHandle(setter_handle);
    release_setter_handle_on_error.release();

    // Reaction-only post-set callback: the managed delegate receives just the entity and runs after the value is
    // written
    prop->AddPostSetter([backend, setter_handle, prop, owner_type_name](nptr<Entity> entity, ptr<const Property>) FO_DEFERRED {
        nptr<BaseEngine> engine {backend->GetEngine()};
        FO_VERIFY_AND_THROW(engine, "Managed deferred property setter requires an engine context");

        RunManagedScriptEntry(
            backend, engine, [setter_handle] { return mono_gchandle_get_target(setter_handle); },
            [&] {
                MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};

                ManagedThreadAttachment managed_thread {domain};

                if (mono_gchandle_get_target(setter_handle) == nullptr) {
                    throw ScriptSystemException("Managed deferred property setter delegate was collected", prop->GetName());
                }

                uint32_t args_array_handle {NewManagedGcHandle(reinterpret_cast<MonoObject*>(mono_array_new(domain, mono_get_object_class(), 1)), 0)};
                auto free_args_array_handle {scope_exit([args_array_handle]() noexcept { mono_gchandle_free(args_array_handle); })};
                auto get_args_array {[args_array_handle]() -> MonoArray* { return reinterpret_cast<MonoArray*>(mono_gchandle_get_target(args_array_handle)); }};

                MonoObject* entity_obj {CreateEntityObject(backend, owner_type_name, entity)};
                SetManagedArrayReference(get_args_array(), 0, entity_obj);

                (void)InvokeManagedCallbackHandler(backend, mono_gchandle_get_target(setter_handle), get_args_array());
            });
    });
}

static auto NativeAddPropertyDeferredSetter(void* backend_ptr, MonoString* owner_type, MonoString* property_name, MonoObject* setter) noexcept -> MonoString*
{
    return CaptureNativeError([&] { NativeAddPropertyDeferredSetterImpl(backend_ptr, owner_type, property_name, setter); });
}

static auto ResolveAbiMethod(ptr<ManagedScriptBackend> backend, int32_t method_id, bool require_bound) -> const ManagedAbiMethodRuntime&
{
    auto abi {backend->GetAbi()};
    FO_VERIFY_AND_THROW(abi, "Managed ABI tables are not built");

    if (require_bound) {
        FO_VERIFY_AND_THROW(abi->Bound, "Managed ABI manifest is not bound");
    }

    FO_VERIFY_AND_THROW(method_id >= 0 && numeric_cast<size_t>(method_id) < abi->Methods.size(), "Managed method id is out of range", method_id, abi->Methods.size());
    return abi->Methods[numeric_cast<size_t>(method_id)];
}

FO_LTA_TRUSTED(ReceiverIsHeld, "f4d1acff") static auto NativeCallMethodImpl(void* backend_ptr, const ManagedAbiMethodRuntime& entry, void* entity_ptr, MonoArray* args) -> MonoObject*
{
    auto backend {ResolveBoundBackend(backend_ptr)};
    string_view owner_type_name {static_cast<string_view>(entry.Owner)};
    string_view method_name_str {entry.Method ? string_view {entry.Method->Name} : string_view {}};
    bool is_ref_type_method {entry.IsRefType};
    auto entity {!is_ref_type_method ? nptr<Entity> {ResolveCoveredEntity(backend, entity_ptr)} : nptr<Entity> {}};
    size_t args_count {args != nullptr ? mono_array_length(args) : 0};
    uint32_t args_handle {args != nullptr ? NewManagedGcHandle(reinterpret_cast<MonoObject*>(args), 0) : 0};
    auto free_args_handle {scope_exit([args_handle]() noexcept {
        if (args_handle != 0) {
            mono_gchandle_free(args_handle);
        }
    })};

    auto get_args {[args, args_handle]() -> MonoArray* { return args_handle != 0 ? reinterpret_cast<MonoArray*>(mono_gchandle_get_target(args_handle)) : args; }};
    nptr<const MethodDesc> method {entry.Method};

    if (!method) {
        throw ScriptSystemException("Managed method not found", owner_type_name, method_name_str, args_count);
    }

    if (method->Args.size() != args_count) {
        throw ScriptSystemException("Managed method argument count mismatch", owner_type_name, method_name_str, args_count, method->Args.size());
    }

    bool is_ref_type_factory {is_ref_type_method && method->Name == "__Factory"};
    size_t first_method_arg {is_ref_type_factory ? size_t {0} : size_t {1}};
    FO_VERIFY_AND_THROW(args_count + first_method_arg <= MAX_CALL_ARGS, "Managed method argument count exceeds bridge limit", owner_type_name, method_name_str, args_count);
    array<void*, MAX_CALL_ARGS> args_data {};
    array<ManagedNativeValue, MAX_CALL_ARGS> native_args {};
    Entity* self_entity {entity.get_no_const()};
    void* self_ref {entity_ptr};

    if (!is_ref_type_factory) {
        args_data[0] = is_ref_type_method ? &self_ref : make_ptr(&self_entity).void_cast();
    }

    if (is_ref_type_method && !is_ref_type_factory && self_ref == nullptr) {
        throw ScriptSystemException("Managed ref type target is null", owner_type_name, method_name_str);
    }

    for (size_t i {0}; i < args_count; i++) {
        MonoObject* arg {GetManagedArrayElement<MonoObject*>(get_args(), i)};
        args_data[i + first_method_arg] = ConvertManagedObjectToNative(backend, method->Args[i].Type, arg, native_args[i]);
    }

    small_vector<ptr<void>, MAX_CALL_ARGS> args_ptrs {};
    args_ptrs.reserve(args_count + first_method_arg);

    for (size_t arg_idx {0}; arg_idx < args_count + first_method_arg; arg_idx++) {
        args_ptrs.emplace_back(args_data[arg_idx]);
    }

    FuncCallData call {.Accessor = &MANAGED_DATA_ACCESSOR};
    call.ArgsData = const_span<ptr<void>> {args_ptrs.data(), args_ptrs.size()};

    ManagedNativeValue ret_storage {};
    void* ret_data {nullptr};

    if (IsTypeDefined(method->Ret)) {
        if (method->Ret.Kind == ComplexTypeKind::Simple) {
            const BaseTypeDesc& ret_base {method->Ret.BaseType};

            if (ret_base.IsString) {
                ret_data = &ret_storage.Text;
            }
            else if (ret_base.IsHashedString) {
                ret_data = &ret_storage.Hash;
            }
            else if (ret_base.IsEntity) {
                ret_data = &ret_storage.EntitySlot;
            }
            else if (ret_base.IsRefType) {
                ret_data = &ret_storage.RefTypePtr;
            }
            else if (ret_base.IsPrimitive || ret_base.IsEnum || ret_base.IsStruct) {
                ret_data = AllocateManagedScalarValue(ret_storage, ret_base);
            }
            else {
                throw ScriptSystemException("Unsupported Managed method return type", ret_base.Name);
            }
        }
        else if (method->Ret.Kind == ComplexTypeKind::Array) {
            auto& ret_array {ret_storage.Array.emplace_back()};
            ret_array.Backend = backend;
            ret_array.Type = method->Ret;
            ret_data = &ret_array;
        }
        else if (method->Ret.Kind == ComplexTypeKind::Dict) {
            auto& ret_dict {ret_storage.Dict.emplace_back()};
            ret_dict.Backend = backend;
            ret_dict.Type = method->Ret;
            ret_data = &ret_dict;
        }
        else {
            throw ScriptSystemException("Unsupported Managed method return type", method->Ret.BaseType.Name);
        }

        call.RetData = ret_data;
    }

    bool ref_type_owners_reconciled {false};
    auto reconcile_ref_type_owners {[&]() noexcept {
        for (size_t i {0}; i < args_count; i++) {
            ReconcileMutableDynamicRefTypeOwner(method->Args[i].Type, native_args[i]);
        }

        ref_type_owners_reconciled = true;
    }};

    auto reconcile_ref_type_owners_on_exit {scope_exit([&]() noexcept {
        if (!ref_type_owners_reconciled) {
            reconcile_ref_type_owners();
        }
    })};

    method->Call(call);
    reconcile_ref_type_owners();

    // The managed wrapper takes a reference of its own, so the returned entity is held here until the result is boxed,
    // by the reference that a PassOwnership export hands over or by a new one
    refcount_nptr<Entity> returned_entity {};

    if (method->Ret.Kind == ComplexTypeKind::Simple && method->Ret.BaseType.IsEntity && !method->Ret.BaseType.IsGlobalEntity) {
        returned_entity = method->PassOwnership ? TakeOverEntityRef(ret_storage.EntitySlot) : ret_storage.EntitySlot.try_hold_ref();
    }

    // The bridge has already built the managed collection native code filled, so it is the result itself, not a source
    // to copy element by element
    auto take_result {[&](const ComplexTypeDesc& type, void* data, bool is_return) -> MonoObject* {
        if (type.Kind == ComplexTypeKind::Array) {
            return TakeManagedArrayResult(ptr<void> {data}.reinterpret_as<ManagedArrayBridgeData>());
        }
        if (type.Kind == ComplexTypeKind::Dict) {
            return TakeManagedDictResult(ptr<void> {data}.reinterpret_as<ManagedDictBridgeData>());
        }

        return is_return ? BoxNativeMethodReturnValue(backend, *method, is_ref_type_factory, data, call.Accessor.get()) : BoxNativeCallValue(backend, type, data, call.Accessor.get());
    }};

    size_t mutable_args_count {static_cast<size_t>(std::ranges::count_if(method->Args, [](const ArgDesc& arg) { return arg.Type.IsMutable; }))};

    if (mutable_args_count != 0) {
        if (!IsTypeDefined(method->Ret) && mutable_args_count == 1) {
            for (size_t i {0}; i < args_count; i++) {
                if (method->Args[i].Type.IsMutable) {
                    return take_result(method->Args[i].Type, args_data[i + first_method_arg], false);
                }
            }

            throw ScriptSystemException("Managed mutable argument not found", owner_type_name, method_name_str);
        }

        MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};
        size_t result_count {mutable_args_count + (IsTypeDefined(method->Ret) ? 1 : 0)};
        MonoArray* result {mono_array_new(domain, mono_get_object_class(), result_count)};
        uint32_t result_handle {NewManagedGcHandle(reinterpret_cast<MonoObject*>(result), 0)};
        auto free_result_handle {scope_exit([result_handle]() noexcept { mono_gchandle_free(result_handle); })};
        size_t result_index {0};
        auto get_result {[result_handle]() -> MonoArray* { return reinterpret_cast<MonoArray*>(mono_gchandle_get_target(result_handle)); }};

        if (IsTypeDefined(method->Ret)) {
            MonoObject* ret {take_result(method->Ret, ret_data, true)};
            SetManagedArrayReference(get_result(), result_index, ret);
            result_index++;
        }

        for (size_t i {0}; i < args_count; i++) {
            if (!method->Args[i].Type.IsMutable) {
                continue;
            }

            MonoObject* arg {take_result(method->Args[i].Type, args_data[i + first_method_arg], false)};
            SetManagedArrayReference(get_result(), result_index, arg);
            result_index++;
        }

        return reinterpret_cast<MonoObject*>(get_result());
    }

    if (!IsTypeDefined(method->Ret)) {
        // The generated C# wrapper discards the result of a void method, so return null instead of
        // allocating a throwaway managed string on every such call
        return nullptr;
    }

    return take_result(method->Ret, ret_data, true);
}

static auto NativeCallMethodBoxed(void* backend_ptr, int32_t method_id, void* entity_ptr, MonoArray* args, MonoString** error) noexcept -> MonoObject*
{
    FO_STRONG_ASSERT(error != nullptr, "Managed method call error output is null");
    *error = nullptr;

    try {
        auto backend {ResolveBoundBackend(backend_ptr)};
        return NativeCallMethodImpl(backend_ptr, ResolveAbiMethod(backend, method_id, true), entity_ptr, args);
    }
    catch (const std::exception& ex) {
        *error = MakeManagedNativeError(ex);
        return nullptr;
    }
}

// Dispatches a call whose fixed values arrive in a packed frame; strings, when the signature has any, come in `texts`
FO_LTA_TRUSTED(ReceiverIsHeld, "81100499") static void CallMethodThroughFrame(ptr<ManagedScriptBackend> backend, int32_t method_id, void* entity_ptr, void* frame, int32_t frame_size, nptr<ManagedCallTexts> texts)
{
    const ManagedAbiMethodRuntime& entry {ResolveAbiMethod(backend, method_id, true)};
    FO_VERIFY_AND_THROW(entry.UsesScalarFrame, "Managed method does not use a scalar frame", entry.Owner, method_id);
    FO_VERIFY_AND_THROW(entry.UsesTexts == !!texts, "Managed method text storage does not match its signature", entry.Owner, method_id);
    FO_VERIFY_AND_THROW(frame != nullptr, "Managed scalar method frame is null", entry.Owner, method_id);
    FO_VERIFY_AND_THROW(frame_size == numeric_cast<int32_t>(entry.FrameSize), "Managed scalar method frame size mismatch", entry.Owner, method_id, frame_size, entry.FrameSize);

    nptr<const MethodDesc> method {entry.Method};
    FO_VERIFY_AND_THROW(method, "Managed ABI method pointer is null", entry.Owner, method_id);

    bool is_ref_type_method {entry.IsRefType};
    bool is_ref_type_factory {is_ref_type_method && method->Name == "__Factory"};
    auto entity {!is_ref_type_method ? nptr<Entity> {ResolveCoveredEntity(backend, entity_ptr)} : nptr<Entity> {}};
    Entity* self_entity {entity.get_no_const()};
    void* self_ref {entity_ptr};
    size_t call_args_count {method->Args.size() + (is_ref_type_factory ? size_t {0} : size_t {1})};
    FO_VERIFY_AND_THROW(call_args_count <= MAX_CALL_ARGS, "Managed method argument count exceeds bridge limit", entry.Owner, method->Name);
    small_vector<ptr<void>, MAX_CALL_ARGS> args_ptrs {};
    args_ptrs.reserve(call_args_count);

    if (is_ref_type_method && !is_ref_type_factory && self_ref == nullptr) {
        throw ScriptSystemException("Managed ref type target is null", entry.Owner, method->Name);
    }

    if (!is_ref_type_factory) {
        args_ptrs.emplace_back(is_ref_type_method ? make_ptr(&self_ref).void_cast() : make_ptr(&self_entity).void_cast());
    }

    ManagedAbiNativeFrame native_frame {BuildManagedAbiNativeFrame({static_cast<uint8_t*>(frame), entry.FrameSize}, entry.Args, entry.Ret)};
    small_vector<string, MANAGED_ABI_MAX_TEXT_ARGS + 1> native_texts {};
    size_t text_index {0};

    if (texts) {
        native_texts.resize(MANAGED_ABI_MAX_TEXT_ARGS + 1);
    }

    for (size_t i {0}; i < method->Args.size(); i++) {
        if (entry.Args[i].Kind == ManagedAbiValueKind::Text) {
            native_texts[text_index] = ToStringAndFree(texts->Args[text_index]);
            args_ptrs.emplace_back(&native_texts[text_index]);
            text_index++;
            continue;
        }

        ptr<void> arg_data {GetManagedAbiNativeFrameArg(native_frame, i)};

        // A handle slot holds the pointer itself, so the slot is the Entity* / ref pointer storage the call reads
        ValidateManagedFrameHandle(entry.Args[i], method->Args[i], arg_data.reinterpret_as<const uint8_t>().get(), entry.Owner, method->Name);
        args_ptrs.emplace_back(arg_data);
    }

    FuncCallData call {.Accessor = &MANAGED_DATA_ACCESSOR};
    call.ArgsData = const_span<ptr<void>> {args_ptrs.data(), args_ptrs.size()};

    if (entry.Ret.Kind == ManagedAbiValueKind::Text) {
        call.RetData = &native_texts.back();
    }
    else if (IsTypeDefined(method->Ret)) {
        call.RetData = GetManagedAbiNativeFrameResult(native_frame);
    }

    method->Call(call);
    CopyBackManagedAbiNativeFrame(native_frame);

    if (entry.Ret.Kind == ManagedAbiValueKind::Text) {
        const string& text {native_texts.back()};
        texts->Result = mono_string_new_len(GetDomainOrThrow(backend->GetDomain()), text.data(), numeric_cast<uint32_t>(text.size()));
    }
}

static auto NativeCallMethodIndexed(void* backend_ptr, int32_t method_id, void* entity_ptr, void* frame, int32_t frame_size) noexcept -> MonoString*
{
    try {
        CallMethodThroughFrame(ResolveBoundBackend(backend_ptr), method_id, entity_ptr, frame, frame_size, nullptr);
        return nullptr;
    }
    catch (const std::exception& ex) {
        return MakeManagedNativeError(ex);
    }
}

static auto NativeCallMethodTexts(void* backend_ptr, int32_t method_id, void* entity_ptr, void* frame, int32_t frame_size, ManagedCallTexts* texts) noexcept -> MonoString*
{
    try {
        FO_VERIFY_AND_THROW(texts != nullptr, "Managed method text storage is null", method_id);
        CallMethodThroughFrame(ResolveBoundBackend(backend_ptr), method_id, entity_ptr, frame, frame_size, texts);
        return nullptr;
    }
    catch (const std::exception& ex) {
        return MakeManagedNativeError(ex);
    }
}

static auto NativeBindAbi(void* backend_ptr, uint64_t hash, int32_t method_count, int32_t event_count, int32_t setting_count, int32_t inner_count) noexcept -> MonoString*
{
    try {
        auto backend {ResolveBoundBackend(backend_ptr)};
        auto abi {backend->GetAbi()};
        FO_VERIFY_AND_THROW(abi, "Managed ABI tables are not built");
        FO_VERIFY_AND_THROW(abi->Hash == hash, "Managed ABI manifest hash mismatch", hash, abi->Hash);
        FO_VERIFY_AND_THROW(numeric_cast<size_t>(method_count) == abi->Methods.size(), "Managed ABI method count mismatch", method_count, abi->Methods.size());
        FO_VERIFY_AND_THROW(numeric_cast<size_t>(event_count) == abi->Events.size(), "Managed ABI event count mismatch", event_count, abi->Events.size());
        FO_VERIFY_AND_THROW(numeric_cast<size_t>(setting_count) == abi->Settings.size(), "Managed ABI setting count mismatch", setting_count, abi->Settings.size());
        FO_VERIFY_AND_THROW(numeric_cast<size_t>(inner_count) == abi->Inners.size(), "Managed ABI inner-entry count mismatch", inner_count, abi->Inners.size());
        // The cache can fail on a broken assembly, so it is built before the manifest counts as bound
        BuildWrapperClassCache(backend);
        abi->Bound = true;
        return nullptr;
    }
    catch (const std::exception& ex) {
        return MakeManagedNativeError(ex);
    }
}

// Invocation status handed back to managed code
static constexpr int32_t INVOKE_STATUS_FAILED {-1};
static constexpr int32_t INVOKE_STATUS_NO_CANDIDATE {0};
static constexpr int32_t INVOKE_STATUS_COMPLETED {1};

static auto NativeInvokeScriptFuncStatusImpl(void* backend_ptr, MonoString* func_name, MonoArray* args) -> int32_t
{
    FO_TRACE_ZONE(Script);

    auto backend {ResolveBoundBackend(backend_ptr)};
    nptr<EngineMetadata> meta {backend->GetMetadata()};
    nptr<ScriptSystem> script_sys {meta.dyn_cast<ScriptSystem>()};

    if (!script_sys) {
        return INVOKE_STATUS_FAILED;
    }

    string func_name_str {ToStringAndFree(func_name)};
    hstring hashed_func_name {backend->GetMetadata()->Hashes.to_hashed_string(func_name_str)};
    size_t args_count {args != nullptr ? mono_array_length(args) : 0};

    if (args_count > MAX_CALL_ARGS) {
        throw ScriptSystemException("Managed Invoke supports too many arguments", func_name_str, args_count, MAX_CALL_ARGS);
    }

    uint32_t args_handle {args != nullptr ? NewManagedGcHandle(reinterpret_cast<MonoObject*>(args), 0) : 0};
    auto free_args_handle {scope_exit([args_handle]() noexcept {
        if (args_handle != 0) {
            mono_gchandle_free(args_handle);
        }
    })};

    auto get_args {[args, args_handle]() -> MonoArray* { return args_handle != 0 ? reinterpret_cast<MonoArray*>(mono_gchandle_get_target(args_handle)) : args; }};

    auto candidates {script_sys->FindFuncCandidates(hashed_func_name)};

    for (ptr<const ScriptFuncDesc> func_desc : candidates) {
        bool is_void_call {!IsTypeDefined(func_desc->Ret) && func_desc->Args.size() == args_count};
        bool is_result_call {IsTypeDefined(func_desc->Ret) && func_desc->Args.size() + 1 == args_count};

        if (!func_desc->Call || (!is_void_call && !is_result_call)) {
            continue;
        }

        size_t call_args_count {func_desc->Args.size()};
        array<void*, MAX_CALL_ARGS> args_data {};
        array<ManagedNativeValue, MAX_CALL_ARGS> native_args {};
        bool converted {true};

        try {
            for (size_t i {0}; i < call_args_count; i++) {
                MonoObject* arg {GetManagedArrayElement<MonoObject*>(get_args(), i)};

                if (!CanConvertManagedObjectToNative(backend, func_desc->Args[i].Type, arg)) {
                    converted = false;
                    break;
                }

                args_data[i] = ConvertManagedObjectToNative(backend, func_desc->Args[i].Type, arg, native_args[i]);
            }
        }
        catch (const std::exception&) {
            converted = false;
        }

        if (!converted) {
            continue;
        }

        vector<ptr<void>> args_ptrs {};
        args_ptrs.reserve(call_args_count);

        for (size_t arg_idx {0}; arg_idx < call_args_count; arg_idx++) {
            args_ptrs.emplace_back(args_data[arg_idx]);
        }

        FuncCallData call {.Accessor = &MANAGED_DATA_ACCESSOR};
        call.ArgsData = const_span<ptr<void>> {args_ptrs.data(), args_ptrs.size()};
        ManagedNativeValue ret_storage {};
        void* ret_data {nullptr};
        bool ref_type_owners_reconciled {false};
        auto reconcile_ref_type_owners {[&]() noexcept {
            for (size_t i {0}; i < call_args_count; i++) {
                ReconcileMutableDynamicRefTypeOwner(func_desc->Args[i].Type, native_args[i]);
            }

            ref_type_owners_reconciled = true;
        }};

        auto reconcile_ref_type_owners_on_exit {scope_exit([&]() noexcept {
            if (!ref_type_owners_reconciled) {
                reconcile_ref_type_owners();
            }
        })};

        if (is_result_call) {
            if (func_desc->Ret.Kind == ComplexTypeKind::Simple) {
                const BaseTypeDesc& ret_base {func_desc->Ret.BaseType};

                if (ret_base.IsString) {
                    ret_data = &ret_storage.Text;
                }
                else if (ret_base.IsHashedString) {
                    ret_data = &ret_storage.Hash;
                }
                else if (ret_base.IsEntity) {
                    ret_data = &ret_storage.EntitySlot;
                }
                else if (ret_base.IsRefType) {
                    ret_data = &ret_storage.RefTypePtr;
                }
                else if (ret_base.IsPrimitive || ret_base.IsEnum || ret_base.IsStruct) {
                    ret_data = AllocateManagedScalarValue(ret_storage, ret_base);
                }
                else {
                    throw ScriptSystemException("Unsupported Managed invoke return type", ret_base.Name);
                }
            }
            else if (func_desc->Ret.Kind == ComplexTypeKind::Array) {
                auto& ret_array {ret_storage.Array.emplace_back()};
                ret_array.Backend = backend;
                ret_array.Type = func_desc->Ret;
                ret_data = &ret_array;
            }
            else if (func_desc->Ret.Kind == ComplexTypeKind::Dict) {
                auto& ret_dict {ret_storage.Dict.emplace_back()};
                ret_dict.Backend = backend;
                ret_dict.Type = func_desc->Ret;
                ret_data = &ret_dict;
            }
            else {
                throw ScriptSystemException("Unsupported Managed invoke return type", func_desc->Ret.BaseType.Name);
            }

            call.RetData = ret_data;
        }

        try {
            func_desc->Call(call);
        }
        catch (const std::exception& ex) {
            reconcile_ref_type_owners();
            exceptions::report_and_continue(ex);
            return INVOKE_STATUS_FAILED;
        }

        reconcile_ref_type_owners();

        if (is_result_call) {
            MonoObject* ret {nullptr};

            if (func_desc->Ret.Kind == ComplexTypeKind::Array) {
                FO_VERIFY_AND_THROW(!ret_storage.Array.empty(), "Managed invoke array return storage is null");

                ret = TakeManagedArrayResult(make_ptr(&ret_storage.Array.front()));
            }
            else if (func_desc->Ret.Kind == ComplexTypeKind::Dict) {
                FO_VERIFY_AND_THROW(!ret_storage.Dict.empty(), "Managed invoke dictionary return storage is null");

                ret = TakeManagedDictResult(make_ptr(&ret_storage.Dict.front()));
            }
            else {
                ret = BoxNativeCallValue(backend, func_desc->Ret, ret_data, call.Accessor.get());
            }

            SetManagedArrayReference(get_args(), args_count - 1, ret);
        }

        for (size_t i {0}; i < call_args_count; i++) {
            if (!func_desc->Args[i].Type.IsMutable) {
                continue;
            }

            MonoObject* arg {BoxNativeCallValue(backend, func_desc->Args[i].Type, args_data[i], call.Accessor.get())};
            SetManagedArrayReference(get_args(), i, arg);
        }

        return INVOKE_STATUS_COMPLETED;
    }

    return INVOKE_STATUS_NO_CANDIDATE;
}

static auto NativeInvokeScriptFuncStatus(void* backend_ptr, MonoString* func_name, MonoArray* args, MonoString** error) noexcept -> int32_t
{
    return CaptureNativeError(error, [&] { return NativeInvokeScriptFuncStatusImpl(backend_ptr, func_name, args); });
}

static void NativeRegisterGlobalScriptFuncImpl(void* backend_ptr, MonoString* full_name, MonoString* attr_name, MonoArray* param_type_names, MonoString* ret_type_name, MonoObject* handler)
{
    FO_TRACE_ZONE(Script);

    // Register a managed global script function into the engine's cross-backend function map under a named marker
    // attribute, so a consumer that resolves funcs by attribute (via `ScriptSystem::FindFunc`) can invoke it
    auto backend {ResolveBoundBackend(backend_ptr)};
    nptr<EngineMetadata> meta {backend->GetMetadata()};
    FO_VERIFY_AND_THROW(meta, "Backend metadata is not available");

    string full_name_str {ToStringAndFree(full_name)};
    string attr_name_str {ToStringAndFree(attr_name)};
    string ret_type_str {ToStringAndFree(ret_type_name)};

    if (handler == nullptr) {
        throw ScriptSystemException("Null Managed global script func handler", full_name_str);
    }

    ComplexTypeDesc ret {};
    vector<ComplexTypeDesc> args {};
    bool supported {true};

    size_t param_count {param_type_names != nullptr ? mono_array_length(param_type_names) : 0};

    for (size_t i {0}; i < param_count; i++) {
        MonoString* param_mono_str {GetManagedArrayElement<MonoString*>(param_type_names, i)};
        auto arg_type {MakeManagedGlobalSimpleType(meta, ToStringAndFree(param_mono_str))};

        if (!IsTypeDefined(arg_type)) {
            supported = false;
            break;
        }

        args.emplace_back(std::move(arg_type));
    }

    if (supported && ret_type_str != "void") {
        ret = MakeManagedGlobalSimpleType(meta, ret_type_str);

        if (!IsTypeDefined(ret)) {
            supported = false;
        }
    }

    if (!supported) {
        logging::write("Managed global script func '{}' has an unsupported signature; skipping registration", full_name_str);
        return;
    }

    nptr<ScriptSystem> script_sys {meta.dyn_cast<ScriptSystem>()};
    FO_VERIFY_AND_THROW(script_sys, "Backend metadata does not expose a script system");

    hstring hashed_func_name {meta->Hashes.to_hashed_string(full_name_str)};

    auto candidates {script_sys->FindFuncCandidates(hashed_func_name)};

    for (ptr<const ScriptFuncDesc> candidate : candidates) {
        if (!candidate->Call || candidate->Ret != ret || candidate->Args.size() != args.size() || !candidate->AttributeChecker || !candidate->AttributeChecker(attr_name_str)) {
            continue;
        }

        bool args_match {true};

        for (size_t i {0}; i < args.size(); i++) {
            if (candidate->Args[i].Type != args[i]) {
                args_match = false;
                break;
            }
        }

        FO_VERIFY_AND_THROW(!args_match, "Script function is already registered", full_name_str, attr_name_str);
    }

    FO_VERIFY_AND_THROW(hashed_func_name, "Managed script function has an empty name");

    uint32_t handler_handle {NewManagedGcHandle(handler, false)};
    FO_VERIFY_AND_THROW(handler_handle != 0, "Can't root Managed global script function");
    auto release_handler_handle_on_error {scope_fail([handler_handle]() noexcept { mono_gchandle_free(handler_handle); })};

    auto func_desc {safe_alloc::make_unique<ScriptFuncDesc>()};
    func_desc->Name = hashed_func_name;
    func_desc->Ret = ret;
    func_desc->Args.reserve(args.size());

    for (const ComplexTypeDesc& arg_type : args) {
        func_desc->Args.emplace_back(ArgDesc {.Name = {}, .Type = arg_type});
    }

    shared_ptr<ManagedCallbackPlan> plan {MakeManagedCallbackPlan(backend, ret, args, handler)};
    func_desc->AttributeChecker = [attr_name_str](string_view attribute) -> bool { return attribute == attr_name_str; };
    func_desc->Call = [backend = backend.as_ptr(), handler_handle, plan](FuncCallData& call) { DispatchManagedCallback(backend, handler_handle, *plan, call); };

    backend->AdoptPersistentGcHandle(handler_handle);
    release_handler_handle_on_error.release();
    backend->AddManagedGlobalFunc(std::move(func_desc));
}

static auto NativeRegisterGlobalScriptFunc(void* backend_ptr, MonoString* full_name, MonoString* attr_name, MonoArray* param_type_names, MonoString* ret_type_name, MonoObject* handler) noexcept -> MonoString*
{
    return CaptureNativeError([&] { NativeRegisterGlobalScriptFuncImpl(backend_ptr, full_name, attr_name, param_type_names, ret_type_name, handler); });
}

static void NativeRegisterRemoteCallHandlerImpl(void* backend_ptr, MonoString* name_str, int32_t param_count, MonoObject* handler)
{
    FO_TRACE_ZONE(Script);

    // Wire a managed inbound remote-call handler ([ServerRemoteCall]/[ClientRemoteCall]/[AdminRemoteCall])
    auto backend {ResolveBoundBackend(backend_ptr)};
    nptr<EngineMetadata> meta {backend->GetMetadata()};
    FO_VERIFY_AND_THROW(meta, "Backend metadata is not available");

    string name {ToStringAndFree(name_str)};

    if (handler == nullptr) {
        throw ScriptSystemException("Null Managed remote call handler", name);
    }

    nptr<BaseEngine> engine {backend->GetEngine()};

    if (!engine) {
        return;
    }

    hstring name_hashed {meta->Hashes.to_hashed_string(name)};
    auto inbound_calls {meta->GetInboundRemoteCalls()};
    auto it {inbound_calls->find(name_hashed)};

    if (it == inbound_calls->end()) {
        return;
    }

    const RemoteCallDesc& inbound_call {it->second};

#if FO_NATIVE_SCRIPTING
    // The module that declares a call handles it, so a managed method of that name would never run
    if (ResourceExtensions::IsNativeScriptModule(inbound_call.SubsystemHint)) {
        throw ScriptSystemException("Remote call declared in a native module takes its handler from the native library, not a managed method", name, inbound_call.SubsystemHint);
    }
#endif

    bool managed_declared_call {strvex(inbound_call.SubsystemHint).ends_with("cs")};
    bool client_facade_call {engine->GetSide() == EngineSideKind::ClientSide && strvex(inbound_call.SubsystemHint).ends_with("fos")};

    if (!managed_declared_call && !client_facade_call) {
        return;
    }

    bool server_side {engine->GetSide() == EngineSideKind::ServerSide};

    // Build the call's argument type list: the server side prepends the calling Player, then the wire args
    vector<ComplexTypeDesc> args {};
    args.reserve(inbound_call.Args.size() + (server_side ? 1 : 0));

    if (server_side) {
        auto player_type {MakeManagedGlobalSimpleType(meta, "Player")};

        if (!IsTypeDefined(player_type)) {
            throw ScriptSystemException("Managed remote call cannot resolve Player type", name);
        }

        args.emplace_back(std::move(player_type));
    }

    for (const auto& arg : inbound_call.Args) {
        if (arg.Type.BaseType.IsRefType && !IsDynamicManagedRefType(arg.Type.BaseType)) {
            throw ScriptSystemException("Managed remote call supports only dynamic ref-type args", name, arg.Type.BaseType.Name);
        }
        if (arg.Type.Kind != ComplexTypeKind::Simple && arg.Type.Kind != ComplexTypeKind::Array) {
            throw ScriptSystemException("Managed remote call supports only scalar and array args for now", name);
        }

        args.emplace_back(arg.Type);
    }

    if (numeric_cast<size_t>(param_count) != args.size()) {
        throw ScriptSystemException("Managed remote call argument count mismatch", name);
    }

    // The handler outlives this registration, so the declaration's structural wire limits are copied out of
    // the RemoteCallDesc rather than captured by reference
    hstring call_name {inbound_call.Name};
    vector<RemoteCallArgLimits> arg_limits {inbound_call.ArgLimits};
    FO_VERIFY_AND_THROW(arg_limits.size() == inbound_call.Args.size(), "Remote call limits do not cover every argument", call_name, arg_limits.size(), inbound_call.Args.size());
    vector<string> wire_arg_names {};
    wire_arg_names.reserve(inbound_call.Args.size());

    for (const auto& arg : inbound_call.Args) {
        wire_arg_names.emplace_back(arg.Name);
    }

    uint32_t handler_handle {NewManagedGcHandle(handler, false)};
    FO_VERIFY_AND_THROW(handler_handle != 0, "Can't root Managed remote call handler");
    auto release_handler_handle_on_error {scope_fail([handler_handle]() noexcept { mono_gchandle_free(handler_handle); })};

    backend->AdoptPersistentGcHandle(handler_handle);
    release_handler_handle_on_error.release();

    shared_ptr<ManagedCallbackPlan> plan {MakeManagedCallbackPlan(backend, ComplexTypeDesc {}, args, handler)};
    plan->IsRemoteCall = true;

    engine->SetRemoteCallHandler(
        name_hashed,
        [backend = backend.as_ptr(), engine, args, plan, handler_handle, server_side, call_name, arg_limits, wire_arg_names](hstring, nptr<Entity> entity, span<uint8_t> data, shared_ptr<ScriptCallCompletion> completion) FO_DEFERRED {
            // Attach to the Managed domain up front: building managed List objects for array args (below) invokes mono,
            // and this handler may run on the engine's network-receive thread
            MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};

            ManagedThreadAttachment managed_thread {domain};

            data_reader reader {data};
            RemoteCallReadStorage storage {};
            list<ManagedArrayBridgeData> array_bridges {};
            list<refcount_ptr<DynamicRefTypeInstance>> ref_instances {};
            RemoteCallWireHooks hooks {
                .RawToRefType = [&ref_instances](const BaseTypeDesc& type, span<const uint8_t> raw_data) -> ptr<void> {
                    // Deserialize the ref type's fields into a DynamicRefTypeInstance (shared engine type); the
                    // MANAGED_DATA_ACCESSOR boxes it into a managed object (CreateRefTypeObject) when invoking
                    auto ref_instance {safe_alloc::make_refcounted<DynamicRefTypeInstance>(type.RefType->FieldsRegistrar.get())};
                    ref_instance->LoadFromRawData(type, raw_data);
                    auto&& stored {ref_instances.emplace_back(std::move(ref_instance))};
                    return make_ptr(stored.get_pp()).reinterpret_as<void>();
                },
            };

            FuncCallData call {.Accessor = &MANAGED_DATA_ACCESSOR};
            array<void*, MAX_CALL_ARGS> data_storage {};
            size_t arg_index {0};
            Entity* raw_entity {entity.get_no_const()};

            if (server_side) {
                data_storage[arg_index++] = make_ptr(&raw_entity).void_cast();
            }

            for (; arg_index < args.size(); arg_index++) {
                const ComplexTypeDesc& arg_type {args[arg_index]};
                size_t wire_arg_index {arg_index - (server_side ? 1 : 0)};
                const string& wire_arg_name {wire_arg_names[wire_arg_index]};
                RemoteCallArgBounds bounds {RemoteCall::ResolveArgLimits(arg_limits[wire_arg_index], *engine->Settings)};
                size_t unread_before {reader.get_unread_size()};

                if (arg_type.Kind == ComplexTypeKind::Simple) {
                    data_storage[arg_index] = RemoteCall::ReadSimple(reader, arg_type.BaseType, engine->Hashes, storage, hooks).get();
                }
                else {
                    // Array. Wire: int32 count, then each element (shared scalar format). Deserialize into a managed
                    // List rooted by a bridge so the MANAGED_DATA_ACCESSOR can read it back when boxing the argument
                    int32_t count {reader.read<int32_t>()};
                    FO_VERIFY_AND_THROW(count >= 0, "Remote call array element count is negative");
                    FO_VERIFY_AND_THROW(bounds.Arg.MaxCount == 0 || numeric_cast<size_t>(count) <= bounds.Arg.MaxCount, "Arr size exceeds structural remote-call limit", call_name, wire_arg_name, count, bounds.Arg.MaxCount);
                    reader.verify_payload_count(numeric_cast<size_t>(count), RemoteCall::GetSimpleValueMinWireSize(arg_type.BaseType));

                    auto& bridge {array_bridges.emplace_back()};
                    bridge.Backend = backend;
                    bridge.Type = arg_type;
                    bridge.Root.SetObject(CreateManagedList(backend, arg_type.BaseType));

                    // Plain numbers are stored on the wire exactly as in memory, so the whole block goes over at once
                    if (count != 0 && IsManagedRawArrayElement(arg_type.BaseType)) {
                        const_span<uint8_t> raw {reader.read_bytes(numeric_cast<size_t>(count) * arg_type.BaseType.Size)};
                        bool written {TryWriteManagedListRaw(backend, arg_type.BaseType, bridge.Root, raw)};
                        FO_VERIFY_AND_THROW(written, "Managed list rejected a raw remote call array", call_name, wire_arg_name, arg_type.BaseType.Name);
                    }
                    else {
                        for (int32_t j {0}; j < count; j++) {
                            size_t item_unread_before {reader.get_unread_size()};
                            auto element {RemoteCall::ReadSimple(reader, arg_type.BaseType, engine->Hashes, storage, hooks)};
                            size_t item_size {item_unread_before - reader.get_unread_size()};
                            FO_VERIFY_AND_THROW(bounds.Item.MaxBytes == 0 || item_size <= bounds.Item.MaxBytes, "Arr item exceeds structural remote-call size limit", call_name, wire_arg_name, item_size, bounds.Item.MaxBytes);
                            AddManagedListItem(backend, bridge.Root.GetObject(), BoxNativeSimpleValue(backend, arg_type.BaseType, element.get()));
                        }
                    }

                    data_storage[arg_index] = make_ptr(&bridge).void_cast();
                }

                size_t arg_size {unread_before - reader.get_unread_size()};
                FO_VERIFY_AND_THROW(bounds.Arg.MaxBytes == 0 || arg_size <= bounds.Arg.MaxBytes, "Arg exceeds structural remote-call size limit", call_name, wire_arg_name, arg_size, bounds.Arg.MaxBytes);
            }

            reader.verify_end();

            vector<ptr<void>> args_ptrs {};
            args_ptrs.reserve(args.size());

            for (size_t data_idx {0}; data_idx < args.size(); data_idx++) {
                args_ptrs.emplace_back(data_storage[data_idx]);
            }

            call.ArgsData = const_span<ptr<void>> {args_ptrs.data(), args_ptrs.size()};

            // The common callback registry retains this detached RPC token through an asynchronous Task.
            // Dropping an abandoned completion during backend teardown releases accounting without engine access
            if (completion) {
                call.Completion = [completion = std::move(completion)](bool) noexcept { };
                call.CompletionOnAnyThread = true;
            }

            try {
                DispatchManagedCallback(backend, handler_handle, *plan, call);
            }
            catch (const std::exception& ex) {
                engine->ReportRemoteCallHandlerFault(call_name, entity, ex);
            }
        },
        // A managed facade for a `.fos`-declared call overrides the fallback handler the AngelScript backend registered; a managed-declared call registers as a fallback
        // itself, so the native backend can take over a hot path through its own BindRemoteCall without the script-side contract changing
        client_facade_call ? BaseEngine::RemoteCallHandlerMode::OverrideFallback : BaseEngine::RemoteCallHandlerMode::Fallback);
}

static auto NativeRegisterRemoteCallHandler(void* backend_ptr, MonoString* name_str, int32_t param_count, MonoObject* handler) noexcept -> MonoString*
{
    return CaptureNativeError([&] { NativeRegisterRemoteCallHandlerImpl(backend_ptr, name_str, param_count, handler); });
}

static void NativeSendRemoteCallImpl(void* backend_ptr, MonoObject* caller, MonoString* name_str, MonoArray* args_array, bool to_observers)
{
    FO_TRACE_ZONE(Script);

    // Managed outbound remote call: serialize the boxed args into the shared remote-call wire format and hand them to
    // engine->SendRemoteCall (which forwards to the remote peer)
    auto backend {ResolveBoundBackend(backend_ptr)};
    nptr<EngineMetadata> meta {backend->GetMetadata()};
    FO_VERIFY_AND_THROW(meta, "Backend metadata is not available");

    string name {ToStringAndFree(name_str)};

    nptr<BaseEngine> engine {backend->GetEngine()};

    if (!engine) {
        throw ScriptSystemException("Managed remote call send without a game engine", name);
    }

    hstring name_hashed {meta->Hashes.to_hashed_string(name)};
    auto outbound_calls {meta->GetOutboundRemoteCalls()};
    auto it {outbound_calls->find(name_hashed)};

    if (it == outbound_calls->end()) {
        throw ScriptSystemException("Unknown managed outbound remote call", name);
    }

    const RemoteCallDesc& outbound_call {it->second};

    // A managed caller may send both managed and AngelScript-defined outbound RPCs: arguments use the shared
    // remote-call wire format that either inbound handler reads
    nptr<Entity> caller_entity {};

    if (caller != nullptr) {
        caller_entity = ExtractEntityPtr(caller);
    }

    FO_VERIFY_AND_THROW(caller_entity, "Managed remote call send requires a caller", name);
    auto data {SerializeManagedRemoteCallArgs(backend, outbound_call.Args, args_array, name)};

    engine->SendRemoteCall(name_hashed, caller_entity, data, to_observers ? RemoteCallAudience::Observers : RemoteCallAudience::Owner);
}

static auto NativeSendRemoteCall(void* backend_ptr, MonoObject* caller, MonoString* name_str, MonoArray* args_array, mono_bool to_observers) noexcept -> MonoString*
{
    return CaptureNativeError([&] { NativeSendRemoteCallImpl(backend_ptr, caller, name_str, args_array, to_observers != 0); });
}

static void NativeLoopbackRemoteCallImpl(void* backend_ptr, MonoObject* caller, MonoString* name_str, MonoArray* args_array)
{
    // Diagnostic/test helper: serialize the boxed args into the shared remote-call wire format and dispatch them
    // through the engine's real inbound path (HandleInboundRemoteCall) in-process, with no network peer
    auto backend {ResolveBoundBackend(backend_ptr)};
    nptr<EngineMetadata> meta {backend->GetMetadata()};
    FO_VERIFY_AND_THROW(meta, "Backend metadata is not available");

    string name {ToStringAndFree(name_str)};

    nptr<BaseEngine> engine {backend->GetEngine()};

    if (!engine) {
        throw ScriptSystemException("Managed remote call loopback without a game engine", name);
    }

    hstring name_hashed {meta->Hashes.to_hashed_string(name)};
    auto inbound_calls {meta->GetInboundRemoteCalls()};
    auto it {inbound_calls->find(name_hashed)};

    if (it == inbound_calls->end()) {
        throw ScriptSystemException("Unknown managed inbound remote call for loopback", name);
    }

    const RemoteCallDesc& inbound_call {it->second};

    if (!strvex(inbound_call.SubsystemHint).ends_with("cs")) {
        throw ScriptSystemException("Managed loopback remote call is not a managed (cs) call", name);
    }

    nptr<Entity> caller_entity {};

    if (caller != nullptr) {
        caller_entity = ExtractEntityPtr(caller);
    }

    auto data {SerializeManagedRemoteCallArgs(backend, inbound_call.Args, args_array, name)};

    ValidateEntityAccess(caller_entity);

    engine->HandleInboundRemoteCall(name_hashed, caller_entity, data);
}

static auto NativeLoopbackRemoteCall(void* backend_ptr, MonoObject* caller, MonoString* name_str, MonoArray* args_array) noexcept -> MonoString*
{
    return CaptureNativeError([&] { NativeLoopbackRemoteCallImpl(backend_ptr, caller, name_str, args_array); });
}

// === Internal-call registration ===

static void RegisterInternalCalls()
{
    AddInternalCall("FOnline.Native::RunScriptContinuationInternal", NativeRunScriptContinuation);
    AddInternalCall("FOnline.Native::CompleteScriptCallInternal", NativeCompleteScriptCall);
    AddInternalCall("FOnline.Native::SignalContinuationsReadyInternal", NativeSignalContinuationsReady);
    AddInternalCall("FOnline.Native::LoadDynamicAssemblyInternal", NativeLoadDynamicAssembly);
    AddInternalCall("FOnline.Native::ReadClientScriptsImageInternal", NativeReadClientScriptsImage);
    AddInternalCall("FOnline.Native::Log", NativeLog);
    AddInternalCall("FOnline.Native::ReportExceptionInternal", NativeReportException);
    AddInternalCall("FOnline.Native::GetHashStr", NativeGetHashStr);
    AddInternalCall("FOnline.Native::GetHashStrFromHashInternal", NativeGetHashStrFromHash);
    AddInternalCall("FOnline.Native::GetHashInternal", NativeGetHash);
    AddInternalCall("FOnline.Native::ResolveHashInternal", NativeResolveHash);
    AddInternalCall("FOnline.Native::GetEntityId", NativeGetEntityId);
    AddInternalCall("FOnline.Native::GetEntityProtoId", NativeGetEntityProtoId);
    AddInternalCall("FOnline.Native::AcquireEntityReferenceInternal", NativeAcquireEntityReference);
    AddInternalCall("FOnline.Native::ReleaseEntityReferenceInternal", NativeReleaseEntityReference);
    AddInternalCall("FOnline.Native::ReleaseEntity", NativeReleaseEntity);
    AddInternalCall("FOnline.Native::IsEntityDestroyed", NativeIsEntityDestroyed);
    AddInternalCall("FOnline.Native::IsEntityDestroying", NativeIsEntityDestroying);
    AddInternalCall("FOnline.Native::HdirToMdir", NativeHdirToMdir);
    AddInternalCall("FOnline.Native::MdirHex", NativeMdirHex);
    AddInternalCall("FOnline.Native::MdirRotateHex", NativeMdirRotateHex);
    AddInternalCall("FOnline.Native::MdirReverse", NativeMdirReverse);
    AddInternalCall("FOnline.Native::GetEntityName", NativeGetEntityName);
    AddInternalCall("FOnline.Native::SubscribeEventInternal", NativeSubscribeEvent);
    AddInternalCall("FOnline.Native::UnsubscribeEventInternal", NativeUnsubscribeEvent);
    AddInternalCall("FOnline.Native::UnsubscribeAllEventsInternal", NativeUnsubscribeAllEvents);
    AddInternalCall("FOnline.Native::FireEventBoxedInternal", NativeFireEventBoxed);
    AddInternalCall("FOnline.Native::FireEventIndexedInternal", NativeFireEventIndexed);
    AddInternalCall("FOnline.Native::GetPropertyInternal", NativeGetProperty);
    AddInternalCall("FOnline.Native::GetPropertyValueInternal", NativeGetPropertyValue);
    AddInternalCall("FOnline.Native::SetPropertyValueInternal", NativeSetPropertyValue);
    AddInternalCall("FOnline.Native::GetPropertyArrayInternal", NativeGetPropertyArray);
    AddInternalCall("FOnline.Native::SetPropertyArrayInternal", NativeSetPropertyArray);
    AddInternalCall("FOnline.Native::SetPropertyInternal", NativeSetProperty);
    AddInternalCall("FOnline.Native::SetPropertyGetterInternal", NativeSetPropertyGetter);
    AddInternalCall("FOnline.Native::AddPropertySetterInternal", NativeAddPropertySetter);
    AddInternalCall("FOnline.Native::RegisterPropertyMigratorInternal", NativeRegisterPropertyMigrator);
    AddInternalCall("FOnline.Native::RegisterProtoMigratorInternal", NativeRegisterProtoMigrator);
    AddInternalCall("FOnline.Native::ReadDatabaseDocumentInternal", NativeReadDatabaseDocument);
    AddInternalCall("FOnline.Native::ReadDatabaseDocumentEncodedInternal", NativeReadDatabaseDocumentEncoded);
    AddInternalCall("FOnline.Native::AddPropertySetterWithPropertyInternal", NativeAddPropertySetterWithProperty);
    AddInternalCall("FOnline.Native::AddPropertyDeferredSetterInternal", NativeAddPropertyDeferredSetter);
    AddInternalCall("FOnline.Native::BindAbiInternal", NativeBindAbi);
    AddInternalCall("FOnline.Native::CallMethodBoxedInternal", NativeCallMethodBoxed);
    AddInternalCall("FOnline.Native::CallMethodIndexedInternal", NativeCallMethodIndexed);
    AddInternalCall("FOnline.Native::CallMethodTextsInternal", NativeCallMethodTexts);
    AddInternalCall("FOnline.Native::InvokeScriptFuncStatusInternal", NativeInvokeScriptFuncStatus);
    AddInternalCall("FOnline.Native::GetProtoEntityInternal", NativeGetProtoEntity);
    AddInternalCall("FOnline.Native::CheckProtoEntityInternal", NativeCheckProtoEntity);
    AddInternalCall("FOnline.Native::GetProtoEntityCountInternal", NativeGetProtoEntityCount);
    AddInternalCall("FOnline.Native::GetProtoEntityAtInternal", NativeGetProtoEntityAt);
    AddInternalCall("FOnline.Native::CreateInnerEntityInternal", NativeCreateInnerEntity);
    AddInternalCall("FOnline.Native::HasInnerEntitiesInternal", NativeHasInnerEntities);
    AddInternalCall("FOnline.Native::GetInnerEntityInternal", NativeGetInnerEntity);
    AddInternalCall("FOnline.Native::FillInnerEntitiesInternal", NativeFillInnerEntities);
    AddInternalCall("FOnline.Native::GetAndResetInnerEntityVisitsInternal", NativeGetAndResetInnerEntityVisits);
    AddInternalCall("FOnline.Native::GetAndResetTypedCallbackDispatchesInternal", NativeGetAndResetTypedCallbackDispatches);
    AddInternalCall("FOnline.Native::GetAndResetBoxedCallbackDispatchesInternal", NativeGetAndResetBoxedCallbackDispatches);
    AddInternalCall("FOnline.Native::GetAndResetContinuationPumpsInternal", NativeGetAndResetContinuationPumps);
    AddInternalCall("FOnline.Native::GetAndResetListItemCrossingsInternal", NativeGetAndResetListItemCrossings);
    AddInternalCall("FOnline.Native::ProbeCallbackTransportInternal", NativeProbeCallbackTransport);
    AddInternalCall("FOnline.Native::ProbeTransportScenarioInternal", NativeProbeTransportScenario);
    AddInternalCall("FOnline.Native::ReadInteropCountersInternal", NativeReadInteropCounters);
    AddInternalCall("FOnline.Native::GetEntityValueAsIntInternal", NativeGetEntityValueAsInt);
    AddInternalCall("FOnline.Native::SetEntityValueAsIntInternal", NativeSetEntityValueAsInt);
    AddInternalCall("FOnline.Native::GetEntityValueAsAnyInternal", NativeGetEntityValueAsAny);
    AddInternalCall("FOnline.Native::SetEntityValueAsAnyInternal", NativeSetEntityValueAsAny);
    AddInternalCall("FOnline.Native::RegisterGlobalScriptFuncInternal", NativeRegisterGlobalScriptFunc);
    AddInternalCall("FOnline.Native::RegisterRemoteCallHandlerInternal", NativeRegisterRemoteCallHandler);
    AddInternalCall("FOnline.Native::SendRemoteCallInternal", NativeSendRemoteCall);
    AddInternalCall("FOnline.Native::LoopbackRemoteCallInternal", NativeLoopbackRemoteCall);
    AddInternalCall("FOnline.Native::GetSettingBoolRaw", NativeGetSettingBoolRaw);
    AddInternalCall("FOnline.Native::SetSettingBoolRaw", NativeSetSettingBoolRaw);
    AddInternalCall("FOnline.Native::GetSettingIntInternal", NativeGetSettingInt);
    AddInternalCall("FOnline.Native::SetSettingIntInternal", NativeSetSettingInt);
    AddInternalCall("FOnline.Native::GetSettingUIntInternal", NativeGetSettingUInt);
    AddInternalCall("FOnline.Native::SetSettingUIntInternal", NativeSetSettingUInt);
    AddInternalCall("FOnline.Native::GetSettingLongInternal", NativeGetSettingLong);
    AddInternalCall("FOnline.Native::SetSettingLongInternal", NativeSetSettingLong);
    AddInternalCall("FOnline.Native::GetSettingULongInternal", NativeGetSettingULong);
    AddInternalCall("FOnline.Native::SetSettingULongInternal", NativeSetSettingULong);
    AddInternalCall("FOnline.Native::GetSettingFloatInternal", NativeGetSettingFloat);
    AddInternalCall("FOnline.Native::SetSettingFloatInternal", NativeSetSettingFloat);
    AddInternalCall("FOnline.Native::GetSettingDoubleInternal", NativeGetSettingDouble);
    AddInternalCall("FOnline.Native::SetSettingDoubleInternal", NativeSetSettingDouble);
    AddInternalCall("FOnline.Native::GetSettingStringInternal", NativeGetSettingString);
    AddInternalCall("FOnline.Native::SetSettingStringInternal", NativeSetSettingString);
    AddInternalCall("FOnline.Native::GetSettingValueInternal", NativeGetSettingValue);
}

// Managed frames carry no C++ handler, so an exception leaving an internal call would skip every managed catch and
// finally and leave the runtime's per-thread state half unwound; a failure is returned instead, see CaptureNativeError
template<typename Ret, typename... Args>
static void AddInternalCall(const char* name, Ret (*func)(Args...) noexcept)
{
    mono_add_internal_call(name, reinterpret_cast<const void*>(func));
}

// === Settings access helpers ===

static auto GetSettingValueAsString(ptr<ManagedScriptBackend> backend, MonoString* name) -> string
{
    nptr<GlobalSettings> settings {GetBackendSettings(backend)};
    string setting_name {ToStringAndFree(name)};

    if (!settings) {
        return {};
    }

    return settings->GetRuntimeSetting(setting_name);
}

static void SetSettingValueFromString(nptr<GlobalSettings> settings, string_view setting_name, string value)
{
    if (!settings) {
        return;
    }

    settings->SetRuntimeSetting(string(setting_name), value);
}

static void SetSettingValueFromString(ptr<ManagedScriptBackend> backend, MonoString* name, string value)
{
    nptr<GlobalSettings> settings {GetBackendSettings(backend)};
    string setting_name {ToStringAndFree(name)};
    SetSettingValueFromString(settings, setting_name, std::move(value));
}

// === Property getter/setter callback bridge ===

static auto InvokeManagedCallbackHandler(ptr<ManagedScriptBackend> backend, MonoObject* handler, MonoArray* args_array) -> MonoObject*
{
    MonoMethod* invoke_callback {FindNativeMethod(backend, "InvokeCallback", 3)};
    mono_bool ignore_cancellation {0};

    void* invoke_args[] {handler, args_array, &ignore_cancellation};
    return InvokeManagedScript(backend, invoke_callback, nullptr, invoke_args, "Managed property callback failed");
}

static auto ResolveVirtualPropertyForCallback(ptr<ManagedScriptBackend> backend, MonoString* owner_type, MonoString* property_name, bool require_virtual, bool require_marshalable_value) -> ptr<const Property>
{
    nptr<EngineMetadata> meta {backend->GetMetadata()};
    FO_VERIFY_AND_THROW(meta, "Backend metadata is not available");

    string owner_type_name {ToStringAndFree(owner_type)};
    string property_name_str {ToStringAndFree(property_name)};
    auto nullable_registrar {meta->GetPropertyRegistrar(owner_type_name)};

    if (!nullable_registrar) {
        throw ScriptSystemException("Managed property owner type not found", owner_type_name);
    }

    auto registrar {nullable_registrar.as_ptr()};
    auto nullable_prop {registrar->FindProperty(property_name_str)};

    if (!nullable_prop) {
        throw ScriptSystemException("Managed property not found", owner_type_name, property_name_str);
    }

    auto prop {nullable_prop.as_ptr()};

    if (require_virtual && !prop->IsVirtual()) {
        throw ScriptSystemException("Managed property getter requires a virtual property", prop->GetName());
    }

    // Deferred (post-set) callbacks receive only the entity, so they place no constraint on the value
    // type; getter/setter callbacks that marshal the value require a bridgeable simple type
    if (require_marshalable_value) {
        if (prop->IsBaseTypeRefType() && !IsDynamicManagedRefType(prop->GetBaseType())) {
            throw ScriptSystemException("Managed property callback ref type is not supported yet", prop->GetName());
        }
        if (!IsManagedBridgeSimpleType(prop->GetBaseType())) {
            throw ScriptSystemException("Managed property callback type is not supported yet", prop->GetName());
        }
    }

    return prop;
}

static auto MakeManagedCallbackPlan(ptr<ManagedScriptBackend> backend, const ComplexTypeDesc& ret, vector<ComplexTypeDesc> args, MonoObject* handler) -> shared_ptr<ManagedCallbackPlan>
{
    shared_ptr<ManagedCallbackPlan> plan {safe_alloc::make_shared<ManagedCallbackPlan>()};
    plan->Ret = ret;
    plan->Args = std::move(args);
    plan->Layout = BuildManagedAbiCallbackLayout(plan->Ret, plan->Args);
    plan->Engine = backend->GetEngine();

    MonoMethod* invoke {mono_get_delegate_invoke(mono_object_get_class(handler))};
    FO_VERIFY_AND_THROW(invoke != nullptr, "Managed callback delegate has no Invoke method");

    MonoClass* task_class {mono_class_from_name(mono_get_corlib(), "System.Threading.Tasks", "Task")};
    FO_VERIFY_AND_THROW(task_class != nullptr, "Managed Task class is unavailable");

    MonoClass* return_class {mono_class_from_mono_type(mono_signature_get_return_type(mono_method_signature(invoke)))};
    plan->IsAsync = mono_class_is_assignable_from(task_class, return_class) != 0;

    if (plan->Layout.Supported) {
        plan->Adapter = FindCallbackAdapter(backend, MakeManagedAbiCallbackKey(plan->Ret, plan->Args));
    }

    return plan;
}

static auto FindCallbackAdapter(ptr<ManagedScriptBackend> backend, string_view key) -> nptr<MonoMethod>
{
    auto caches {backend->GetCaches()};
    FO_VERIFY_AND_THROW(caches, "Managed backend caches are not created");

    scoped_lock adapters_locker {caches->CallbackAdaptersLocker};

    auto it {caches->CallbackAdapters.find(key)};

    if (it != caches->CallbackAdapters.end()) {
        return it->second;
    }

    string method_name {strex("Adapt_{}", key).str()};
    nptr<MonoMethod> adapter {};

    for (nptr<void> image_ptr : backend->GetImages()) {
        nptr<MonoImage> image {image_ptr.reinterpret_as<MonoImage>()};
        MonoClass* klass {mono_class_from_name(image.get(), "FOnline", "CallbackAdapters")};

        if (klass == nullptr) {
            continue;
        }

        if (MonoMethod * method {mono_class_get_method_from_name(klass, method_name.c_str(), 3)}) {
            adapter = method;
            break;
        }
    }

    caches->CallbackAdapters.emplace(string {key}, adapter);
    return adapter;
}

static void DispatchManagedCallback(ptr<ManagedScriptBackend> backend, uint32_t handler_handle, const ManagedCallbackPlan& plan, FuncCallData& call)
{
    // Resolved once with the plan: a cast across the engine hierarchy per dispatch is measurable
    FO_VERIFY_AND_THROW(plan.Engine, "Managed callback dispatch requires an engine context");
    ptr<BaseEngine> engine {plan.Engine.get_no_const()};

    RunManagedScriptEntry(backend, engine, [handler_handle] { return mono_gchandle_get_target(handler_handle); }, [&] { DispatchManagedCallbackInContext(backend, handler_handle, plan, call); });
}

static void DispatchManagedCallbackInContext(ptr<ManagedScriptBackend> backend, uint32_t handler_handle, const ManagedCallbackPlan& plan, FuncCallData& call)
{
    MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};

    ManagedThreadAttachment managed_thread {domain};

    if (mono_gchandle_get_target(handler_handle) == nullptr) {
        throw ScriptSystemException("Managed callback delegate was collected");
    }
    if (call.ArgsData.size() != plan.Args.size()) {
        throw ScriptSystemException("Managed callback argument count mismatch");
    }

    if ((plan.IsAsync && !IsTypeDefined(plan.Ret)) || !plan.Adapter || !TryDispatchManagedCallbackTyped(backend, handler_handle, plan, call)) {
        DispatchManagedCallbackBoxed(backend, handler_handle, plan, call);
    }
}

// The frame path: handles and fixed values are copied into a stack frame the generated adapter reads, and a
// fixed-value result comes back in it. The adapter wraps handles as non-null, so a null one declines to the boxed path
static auto TryDispatchManagedCallbackTyped(ptr<ManagedScriptBackend> backend, uint32_t handler_handle, const ManagedCallbackPlan& plan, FuncCallData& call) -> bool
{
    auto caches {backend->GetCaches()};
    FO_VERIFY_AND_THROW(caches, "Managed backend caches are not created");
    FO_VERIFY_AND_THROW(plan.Layout.Args.size() == plan.Args.size(), "Managed callback layout does not match its signature");

    array<uint8_t, MANAGED_ABI_SCALAR_FRAME_CAPACITY> frame {};

    for (size_t i {0}; i < plan.Args.size(); i++) {
        const ManagedAbiSlot& slot {plan.Layout.Args[i]};
        ptr<void> arg_data {call.ArgsData[i]};

        if (slot.Kind == ManagedAbiValueKind::Handle) {
            // Entities travel as Entity*, native ref types as their object pointer; both are one pointer slot
            const void* handle {*arg_data.reinterpret_as<void*>()};

            if (handle == nullptr) {
                return false;
            }

            uint64_t handle_bits {numeric_cast<uint64_t>(reinterpret_cast<uintptr_t>(handle))};
            memory::copy(frame.data() + slot.Offset, &handle_bits, sizeof(handle_bits));
        }
        else {
            memory::copy(frame.data() + slot.Offset, arg_data.get(), slot.Size);
        }
    }

    int32_t frame_size {plan.Layout.FrameSize};
    void* adapter_args[] {mono_gchandle_get_target(handler_handle), frame.data(), &frame_size};

    if (caches->CountDispatches.load(std::memory_order_relaxed)) {
        caches->TypedCallbackDispatches.fetch_add(1, std::memory_order_relaxed);
    }

    (void)InvokeManagedScript(backend, plan.Adapter.get_no_const(), nullptr, adapter_args, "Managed callback failed");

    if (IsTypeDefined(plan.Ret)) {
        FO_VERIFY_AND_THROW(call.RetData, "Managed callback result storage is missing");
        memory::copy(call.RetData, frame.data() + plan.Layout.ResultOffset, plan.Layout.Ret.Size);
    }

    return true;
}

// The boxed path: every argument becomes a managed object in a rooted array and Native.InvokeCallback drives the
// delegate through DynamicInvoke; signatures with strings, collections or by-ref arguments still take it
static void DispatchManagedCallbackBoxed(ptr<ManagedScriptBackend> backend, uint32_t handler_handle, const ManagedCallbackPlan& plan, FuncCallData& call)
{
    auto caches {backend->GetCaches()};
    FO_VERIFY_AND_THROW(caches, "Managed backend caches are not created");

    if (caches->CountDispatches.load(std::memory_order_relaxed)) {
        caches->BoxedCallbackDispatches.fetch_add(1, std::memory_order_relaxed);
    }

    const ComplexTypeDesc& ret {plan.Ret};
    const vector<ComplexTypeDesc>& args {plan.Args};
    MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};

    uint32_t args_array_handle {NewManagedGcHandle(reinterpret_cast<MonoObject*>(mono_array_new(domain, mono_get_object_class(), args.size())), 0)};
    auto free_args_array_handle {scope_exit([args_array_handle]() noexcept { mono_gchandle_free(args_array_handle); })};
    auto get_args_array {[args_array_handle]() -> MonoArray* { return reinterpret_cast<MonoArray*>(mono_gchandle_get_target(args_array_handle)); }};

    for (size_t i {0}; i < args.size(); i++) {
        MonoObject* arg {BoxNativeCallValue(backend, args[i], ptr<void>(call.ArgsData[i]).get(), call.Accessor.get())};
        SetManagedArrayReference(get_args_array(), i, arg);
    }

    if (call.Completion && plan.IsAsync && !IsTypeDefined(ret)) {
        uint64_t completion_id {backend->RegisterCallCompletion(call.Completion)};
        auto fail_completion {scope_fail([&]() noexcept { safe_call([&] { backend->CompleteCall(completion_id, false); }); })};
        MonoMethod* invoke_tracked {FindNativeMethod(backend, "InvokeTrackedCallback", 5)};
        mono_bool any_thread {call.CompletionOnAnyThread ? 1 : 0};
        mono_bool ignore_cancellation {plan.IsRemoteCall ? 1 : 0};
        void* tracked_args[] {mono_gchandle_get_target(handler_handle), get_args_array(), &completion_id, &any_thread, &ignore_cancellation};
        ManagedObjectRoot pending {};
        pending.SetObject(InvokeManagedScript(backend, invoke_tracked, nullptr, tracked_args, "Managed tracked callback failed"));
        FO_VERIFY_AND_THROW(pending.GetObject() != nullptr, "Managed tracked callback status is missing");
        int32_t status {*static_cast<int32_t*>(mono_object_unbox(pending.GetObject()))};
        FO_VERIFY_AND_THROW(status == 0 || status == 1 || status == 2, "Managed tracked callback status is invalid", status);

        if (status != 1) {
            backend->CompleteCall(completion_id, status == 0);
        }

        return;
    }

    // Delegate types can belong to system assemblies; Native belongs to the backend's loaded scripts
    MonoMethod* invoke_callback {FindNativeMethod(backend, "InvokeCallback", 3)};
    mono_bool ignore_cancellation {plan.IsRemoteCall ? 1 : 0};

    void* invoke_args[] {mono_gchandle_get_target(handler_handle), get_args_array(), &ignore_cancellation};
    ManagedObjectRoot result {};
    result.SetObject(InvokeManagedScript(backend, invoke_callback, nullptr, invoke_args, "Managed callback failed"));

    for (size_t i {0}; i < args.size(); i++) {
        if (args[i].IsMutable) {
            CopyManagedCallbackByRefArg(backend, args[i], GetManagedArrayElement<MonoObject*>(get_args_array(), i), ptr<void>(call.ArgsData[i]));
        }
    }

    if (IsTypeDefined(ret)) {
        CopyManagedCallbackReturnValue(backend, ret, result.GetObject(), call);
    }
}

// The managed registration admits one by-ref shape, (Critter, Critter, ref string), so anything else here is a
// signature that should never have been registered rather than a case to grow support for
static void CopyManagedCallbackByRefArg(ptr<ManagedScriptBackend> backend, const ComplexTypeDesc& type, MonoObject* value, ptr<void> arg_data)
{
    FO_VERIFY_AND_THROW(type.Kind == ComplexTypeKind::Simple && type.BaseType.IsString, "Only a string by-ref argument is supported", type.BaseType.Name);

    ManagedScalarValue storage {};
    void* native_value {ConvertManagedSimpleObjectToNative(backend, type.BaseType, value, storage)};
    *arg_data.reinterpret_as<string>() = *static_cast<string*>(native_value);
}

static void CopyManagedCallbackReturnValue(ptr<ManagedScriptBackend> backend, const ComplexTypeDesc& type, MonoObject* value, FuncCallData& call)
{
    if (!IsTypeDefined(type)) {
        return;
    }

    ptr<void> ret_data {call.RetData};
    ptr<const DataAccessor> accessor {call.Accessor};

    if (type.Kind == ComplexTypeKind::Array) {
        // Rebuild the caller's array from the managed List return (the reverse of BoxNativeCallValue's Array read)
        ManagedObjectRoot list {};
        list.SetObject(value);
        accessor->ClearArray(ret_data);

        size_t array_size {GetManagedListCount(backend, list.GetObject())};

        for (size_t i {0}; i < array_size; i++) {
            MonoObject* element {GetManagedListItem(backend, list.GetObject(), i)};
            ManagedScalarValue element_storage {};
            void* element_value {ConvertManagedSimpleObjectToNative(backend, type.BaseType, element, element_storage)};
            accessor->AddArrayElement(ret_data, element_value);
        }

        return;
    }

    if (type.Kind == ComplexTypeKind::Dict) {
        FO_VERIFY_AND_THROW(type.KeyType, "Dictionary type has no key type");

        ManagedObjectRoot dictionary {};
        dictionary.SetObject(value);
        ManagedDictionarySnapshot entries {};
        size_t dictionary_size {entries.Read(backend, dictionary)};

        accessor->ClearDict(ret_data);

        for (size_t i {0}; i < dictionary_size; i++) {
            ManagedScalarValue key_storage {};
            ManagedScalarValue element_storage {};
            ptr<void> key_value {ConvertManagedSimpleObjectToNative(backend, *type.KeyType, entries.GetKey(i).get(), key_storage)};
            ptr<void> element_value {ConvertManagedSimpleObjectToNative(backend, type.BaseType, entries.GetValue(i).get(), element_storage)};

            accessor->AddDictElement(ret_data, key_value, element_value);
        }

        return;
    }

    if (type.Kind != ComplexTypeKind::Simple) {
        throw ScriptSystemException("Unsupported Managed callback return shape");
    }

    const BaseTypeDesc& base_type {type.BaseType};
    ManagedScalarValue storage {};
    void* native_value {ConvertManagedSimpleObjectToNative(backend, base_type, value, storage)};

    if (base_type.IsString) {
        *ret_data.reinterpret_as<string>() = *static_cast<string*>(native_value);
    }
    else if (base_type.IsHashedString) {
        *ret_data.reinterpret_as<hstring>() = *static_cast<hstring*>(native_value);
    }
    else if (base_type.IsEntity || base_type.IsFixedType || base_type.IsEntityProto) {
        refcount_nptr<Entity> entity {std::move(storage.EntityOwner)};

        // An AngelScript caller takes the reference over, and the other script callers read the result while their call holds it.
        // ScriptFunc::GetResult() reads it after the call and only borrows it
        if (accessor->GetBackendIndex() == ScriptSystemBackend::ANGELSCRIPT_BACKEND_INDEX) {
            *ret_data.reinterpret_as<Entity*>() = HandOverEntityRef(std::move(entity)).get();
        }
        else {
            *ret_data.reinterpret_as<Entity*>() = entity.get();
            call.RetValueOwner.Reset([entity = std::move(entity)]() noexcept { ignore_unused(entity); });
        }
    }
    else if (base_type.IsRefType) {
        if (IsDynamicManagedRefType(base_type)) {
            nptr<DynamicRefTypeInstance> ref_instance {*static_cast<DynamicRefTypeInstance**>(native_value)};
            NativeDataProvider::WriteTypedHandleSlot(ret_data, ref_instance);

            if (ref_instance) {
                if (accessor->GetBackendIndex() == ScriptSystemBackend::MANAGED_BACKEND_INDEX) {
                    refcount_nptr<DynamicRefTypeInstance> return_owner {std::move(storage.DynamicRefType)};
                    call.RetValueOwner.Reset([return_owner = std::move(return_owner)]() mutable noexcept { return_owner = nullptr; });
                }
                else {
                    (void)storage.DynamicRefType.release_ownership();
                }
            }
        }
        else {
            *NativeDataProvider::GetHandleSlot(ret_data) = *static_cast<void**>(native_value);
        }
    }
    else if (base_type.IsPrimitive || base_type.IsEnum || base_type.IsStruct) {
        memory::copy(ret_data, native_value, base_type.Size);
    }
    else {
        throw ScriptSystemException("Unsupported Managed callback return type", base_type.Name);
    }
}

static auto CreateManagedCallbackDesc(ptr<const ManagedCallbackBridgeData> callback) -> unique_del_nptr<const ScriptFuncDesc>
{
    if (callback->Handler.GetHandle() == 0) {
        return nullptr;
    }

    MonoObject* handler {mono_gchandle_get_target(callback->Handler.GetHandle())};

    if (handler == nullptr) {
        return nullptr;
    }
    if (callback->Type.Kind != ComplexTypeKind::Callback || !callback->Type.CallbackArgs || callback->Type.CallbackArgs->empty()) {
        throw ScriptSystemException("Invalid Managed callback type");
    }

    ComplexTypeDesc ret {callback->Type.CallbackArgs->front()};
    vector<ComplexTypeDesc> args {};

    for (const ComplexTypeDesc& arg_type : span(*callback->Type.CallbackArgs).subspan(1)) {
        args.emplace_back(arg_type);
    }

    auto func_desc {safe_alloc::make_unique<ScriptFuncDesc>()};
    func_desc->Name = callback->Name;
    func_desc->Ret = ret;
    func_desc->Args.reserve(args.size());

    for (const ComplexTypeDesc& arg_type : args) {
        func_desc->Args.emplace_back(ArgDesc {.Name = {}, .Type = arg_type});
    }

    ptr<ManagedScriptBackend> backend {callback->Backend.get_no_const()};
    shared_ptr<ManagedCallbackPlan> plan {MakeManagedCallbackPlan(backend, ret, std::move(args), handler)};

    // The delegate stays rooted by the bridge handle while this runs, so its own root is taken last: nothing after
    // it can throw and leave the handle unreleased
    uint32_t handler_handle {NewManagedGcHandle(handler, false)};
    func_desc->Call = [backend, handler_handle, plan](FuncCallData& call) { DispatchManagedCallback(backend, handler_handle, *plan, call); };
    func_desc->AttributeChecker = [](string_view /*attribute*/) -> bool { return true; };

    nptr<MonoDomain> domain {callback->Handler.GetDomain()};
    ptr<const ScriptFuncDesc> released_func_desc {std::move(func_desc).release()};
    return make_unique_del_ptr(released_func_desc, [domain, handler_handle](const ScriptFuncDesc* desc) mutable {
        ReleaseManagedGcHandle(domain, handler_handle);
        delete desc;
    });
}

static auto BoxNativeMethodReturnValue(ptr<const ManagedScriptBackend> backend, const MethodDesc& method, bool is_factory, void* data, const DataAccessor* accessor) -> MonoObject*
{
    if ((method.PassOwnership || is_factory) && method.Ret.Kind == ComplexTypeKind::Simple && method.Ret.BaseType.IsRefType && !IsDynamicManagedRefType(method.Ret.BaseType)) {
        return CreateNativeRefTypeObject(backend, method.Ret.BaseType, *NativeDataProvider::GetHandleSlot(data), true);
    }

    return BoxNativeCallValue(backend, method.Ret, data, accessor);
}

static auto BoxNativeCallValue(ptr<const ManagedScriptBackend> backend, const ComplexTypeDesc& type, void* data, const DataAccessor* accessor) -> MonoObject*
{
    if (!IsTypeDefined(type)) {
        return nullptr;
    }

    if (type.Kind == ComplexTypeKind::Simple) {
        return BoxNativeSimpleValue(backend, type.BaseType, data);
    }
    if (type.Kind == ComplexTypeKind::Array) {
        size_t size {accessor->GetArraySize(data)};

        if (IsManagedEntityListElement(type.BaseType)) {
            vector<void*> entity_ptrs {};
            entity_ptrs.reserve(size);

            for (size_t i {0}; i < size; i++) {
                entity_ptrs.emplace_back(*accessor->GetArrayElement(data, i).reinterpret_as<void*>());
            }

            return CreateManagedEntityList(backend, type.BaseType, entity_ptrs);
        }

        ManagedObjectRoot list {};
        list.SetObject(CreateManagedList(backend, type.BaseType));

        // Plain numbers go over in one block whenever the source array can hand them out that way
        if (size != 0 && IsManagedRawArrayElement(type.BaseType)) {
            vector<uint8_t> raw {vector<uint8_t>(size * type.BaseType.Size)};

            if (accessor->ReadArrayRaw(data, raw)) {
                bool written {TryWriteManagedListRaw(backend, type.BaseType, list, raw)};
                FO_VERIFY_AND_THROW(written, "Managed list rejected a raw array block", type.BaseType.Name);
                return list.GetObject();
            }
        }

        for (size_t i {0}; i < size; i++) {
            MonoObject* item {BoxNativeSimpleValue(backend, type.BaseType, accessor->GetArrayElement(data, i).get())};
            AddManagedListItem(backend, list.GetObject(), item);
        }

        return list.GetObject();
    }
    if (type.Kind == ComplexTypeKind::Dict) {
        FO_VERIFY_AND_THROW(type.KeyType, "Dictionary type has no key type");
        ManagedObjectRoot dictionary {};
        dictionary.SetObject(CreateManagedDictionary(backend, *type.KeyType, type.BaseType));
        size_t size {accessor->GetDictSize(data)};

        for (size_t i {0}; i < size; i++) {
            auto [key, value] {accessor->GetDictElement(data, i)};
            ManagedObjectRoot managed_key {};
            managed_key.SetObject(BoxNativeSimpleValue(backend, *type.KeyType, key.get()));
            MonoObject* managed_value {BoxNativeSimpleValue(backend, type.BaseType, value.get())};
            AddManagedDictionaryItem(backend, dictionary.GetObject(), managed_key.GetObject(), managed_value);
        }

        return dictionary.GetObject();
    }

    throw ScriptSystemException("Unsupported Managed return type", type.BaseType.Name);
}

// === Event dispatch bridge ===

// Converts an event argument that a [Event] handler could change through a `ref` parameter. The native side changes
// only in WriteManagedEventArg, once every argument of the call has converted
static void ReadManagedEventArg(ptr<ManagedScriptBackend> backend, const ComplexTypeDesc& type, MonoObject* value, ManagedEventArgResult& result)
{
    FO_TRACE_ZONE(Script);

    if (type.Kind == ComplexTypeKind::Simple) {
        const BaseTypeDesc& base_type {type.BaseType};

        if (!base_type.IsString && !base_type.IsHashedString && !base_type.IsEntity && !base_type.IsPrimitive && !base_type.IsEnum && !base_type.IsStruct) {
            throw ScriptSystemException("Managed mutable event argument type is not supported", base_type.Name);
        }

        result.Value = ConvertManagedSimpleObjectToNative(backend, base_type, value, result.Storage);
        return;
    }

    if (type.Kind != ComplexTypeKind::Array && type.Kind != ComplexTypeKind::Dict) {
        throw ScriptSystemException("Managed mutable event argument type is not supported", type.BaseType.Name);
    }
    if (value == nullptr) {
        throw ScriptSystemException("Managed event handler left null in place of a mutable collection", type.BaseType.Name);
    }

    ptr<void> source {ConvertManagedObjectToNative(backend, type, value, result.Storage)};

    if (type.Kind == ComplexTypeKind::Array) {
        size_t count {MANAGED_DATA_ACCESSOR.GetArraySize(source)};
        result.Elements.reserve(count);

        // Converted elements are kept by address, so their storage takes its full size first
        if (!IsManagedEntityListElement(type.BaseType)) {
            result.Storage.Array.front().Elements.resize(count);
        }

        for (size_t i {0}; i < count; i++) {
            result.Elements.emplace_back(MANAGED_DATA_ACCESSOR.GetArrayElement(source, i));
        }
    }
    else {
        size_t count {MANAGED_DATA_ACCESSOR.GetDictSize(source)};
        result.Entries.reserve(count);

        for (size_t i {0}; i < count; i++) {
            result.Entries.emplace_back(MANAGED_DATA_ACCESSOR.GetDictElement(source, i));
        }
    }
}

// Writes a converted argument into the native inout slot the engine fired the event with
static void WriteManagedEventArg(const ComplexTypeDesc& type, const ManagedEventArgResult& result, ptr<void> dst, ptr<const DataAccessor> accessor)
{
    if (type.Kind == ComplexTypeKind::Array) {
        accessor->ClearArray(dst);

        for (ptr<void> element : result.Elements) {
            accessor->AddArrayElement(dst, element);
        }

        return;
    }
    if (type.Kind == ComplexTypeKind::Dict) {
        accessor->ClearDict(dst);

        for (const auto& [key, element] : result.Entries) {
            accessor->AddDictElement(dst, key, element);
        }

        return;
    }

    const BaseTypeDesc& base_type {type.BaseType};
    FO_VERIFY_AND_THROW(result.Value, "Managed event argument was not converted", base_type.Name);

    if (base_type.IsString) {
        *dst.reinterpret_as<string>() = *result.Value.reinterpret_as<string>();
    }
    else if (base_type.IsHashedString) {
        *dst.reinterpret_as<hstring>() = *result.Value.reinterpret_as<hstring>();
    }
    else if (base_type.IsEntity) {
        *dst.reinterpret_as<Entity*>() = *result.Value.reinterpret_as<Entity*>();
    }
    else {
        memory::copy(dst, result.Value, base_type.Size);
    }
}

static auto DispatchManagedEvent(shared_ptr<ManagedEventSubscription> subscription, FuncCallData& call) -> Entity::EventResult
{
    nptr<BaseEngine> engine {subscription->Backend->GetEngine()};
    FO_VERIFY_AND_THROW(engine, "Managed event dispatch requires an engine context");

    Entity::EventResult result {Entity::EventResult::ContinueChain};
    RunManagedScriptEntry(subscription->Backend, engine, [handler = subscription->Handler.GetHandle()] { return mono_gchandle_get_target(handler); }, [&] { result = DispatchManagedEventInContext(subscription, call); });
    return result;
}

static auto DispatchManagedEventInContext(shared_ptr<ManagedEventSubscription> subscription, FuncCallData& call) -> Entity::EventResult
{
    MonoDomain* domain {GetDomainOrThrow(subscription->Backend->GetDomain())};

    ManagedThreadAttachment managed_thread {domain};

    if (mono_gchandle_get_target(subscription->Handler.GetHandle()) == nullptr) {
        return Entity::EventResult::ContinueChain;
    }

    if (call.ArgsData.size() != subscription->Args.size()) {
        throw ScriptSystemException("Managed event argument count mismatch");
    }

    bool use_frame {subscription->UsesScalarFrame && subscription->AdaptInvoke};
    size_t first_event_arg {subscription->Args.size() == subscription->Slots.size() ? size_t {0} : size_t {1}};
    array<uint8_t, MANAGED_ABI_SCALAR_FRAME_CAPACITY> frame {};

    if (use_frame) {
        FO_VERIFY_AND_THROW(subscription->FrameSize <= frame.size(), "Managed event frame exceeds adapter capacity", subscription->EventId, subscription->FrameSize);

        for (size_t i {0}; i < subscription->Slots.size(); i++) {
            const ManagedAbiSlot& slot {subscription->Slots[i]};
            FO_VERIFY_AND_THROW(numeric_cast<size_t>(slot.Offset) + slot.Size <= subscription->FrameSize, "Managed event slot is outside the adapter frame", subscription->EventId);

            if (slot.Kind == ManagedAbiValueKind::Handle) {
                // The adapter wraps a non-nullable handle as non-null, so a null one takes the boxed path instead
                const void* handle {*ptr<void>(call.ArgsData[i + first_event_arg]).reinterpret_as<void*>()};

                if (handle == nullptr && !slot.Nullable) {
                    use_frame = false;
                    break;
                }

                uint64_t handle_bits {numeric_cast<uint64_t>(reinterpret_cast<uintptr_t>(handle))};
                memory::copy(frame.data() + slot.Offset, &handle_bits, sizeof(handle_bits));
            }
            else {
                memory::copy(ptr<void> {frame.data() + slot.Offset}, ptr<void>(call.ArgsData[i + first_event_arg]), slot.Size);
            }
        }
    }

    if (use_frame) {
        void* entity_ptr {nullptr};

        if (first_event_arg == 1) {
            entity_ptr = *static_cast<Entity**>(ptr<void>(call.ArgsData[0]).get());
        }

        MonoObject* handler {mono_gchandle_get_target(subscription->Handler.GetHandle())};
        mono_bool has_result {subscription->HasExplicitResult ? 1 : 0};
        int32_t frame_size {numeric_cast<int32_t>(subscription->FrameSize)};
        int32_t event_result {static_cast<int32_t>(Entity::EventResult::ContinueChain)};
        void* args[] {handler, &has_result, &entity_ptr, frame.data(), &frame_size, &event_result};
        (void)InvokeManagedScript(subscription->Backend, subscription->AdaptInvoke.get(), nullptr, args, "Managed event handler failed");

        for (size_t i {0}; i < subscription->Slots.size(); i++) {
            const ManagedAbiSlot& slot {subscription->Slots[i]};

            if (!slot.Mutable) {
                continue;
            }

            memory::copy(ptr<void>(call.ArgsData[i + first_event_arg]), ptr<void> {frame.data() + slot.Offset}, slot.Size);
        }

        return static_cast<Entity::EventResult>(event_result);
    }

    MonoMethod* invoke_event {FindNativeMethod(subscription->Backend, "InvokeEvent", 4)};

    // Root the boxed argument array across the managed invoke and re-fetch it on each use: DynamicInvoke writes
    // mutated ref arguments back into it
    uint32_t args_array_handle {NewManagedGcHandle(reinterpret_cast<MonoObject*>(mono_array_new(domain, mono_get_object_class(), subscription->Args.size())), 0)};
    auto free_args_array_handle {scope_exit([args_array_handle]() noexcept { mono_gchandle_free(args_array_handle); })};
    auto get_args_array {[args_array_handle]() -> MonoArray* { return reinterpret_cast<MonoArray*>(mono_gchandle_get_target(args_array_handle)); }};

    for (size_t i {0}; i < subscription->Args.size(); i++) {
        MonoObject* arg {BoxNativeCallValue(subscription->Backend, subscription->Args[i], ptr<void>(call.ArgsData[i]).get(), call.Accessor.get())};
        SetManagedArrayReference(get_args_array(), i, arg);
    }

    mono_bool has_result {subscription->HasExplicitResult ? 1 : 0};
    MonoBoolean faulted {0};
    void* args[] {mono_gchandle_get_target(subscription->Handler.GetHandle()), &has_result, get_args_array(), &faulted};
    ManagedObjectRoot ret {};
    ret.SetObject(InvokeManagedScript(subscription->Backend, invoke_event, nullptr, args, "Managed event handler failed"));

    // The edits of a handler apply together or not at all: neither a fault nor a rejected value leaves half of them
    if (faulted == 0) {
        vector<ManagedEventArgResult> results {};
        results.resize(subscription->Args.size());

        for (size_t i {0}; i < subscription->Args.size(); i++) {
            if (subscription->Args[i].IsMutable) {
                MonoObject* mutated {GetManagedArrayElement<MonoObject*>(get_args_array(), i)};
                ReadManagedEventArg(subscription->Backend, subscription->Args[i], mutated, results[i]);
            }
        }

        for (size_t i {0}; i < subscription->Args.size(); i++) {
            if (subscription->Args[i].IsMutable) {
                WriteManagedEventArg(subscription->Args[i], results[i], call.ArgsData[i], call.Accessor);
            }
        }
    }

    if (ret.GetObject() == nullptr) {
        return Entity::EventResult::ContinueChain;
    }

    int32_t result {*static_cast<int32_t*>(mono_object_unbox(ret.GetObject()))};
    return static_cast<Entity::EventResult>(result);
}

// === Remote-call argument marshaling ===

static auto SerializeManagedRemoteCallArgs(ptr<ManagedScriptBackend> backend, const vector<ArgDesc>& call_args, MonoArray* args_array, string_view name) -> vector<uint8_t>
{
    // Serialize boxed managed args into the shared remote-call wire format (the same format the AngelScript
    // backend reads/writes). Scalar args only for now (collections/ref types come later).
    size_t arg_count {args_array != nullptr ? mono_array_length(args_array) : 0};

    if (arg_count != call_args.size()) {
        throw ScriptSystemException("Managed remote call argument count mismatch", name);
    }

    vector<uint8_t> data {};
    data_writer writer {data};
    RemoteCallWireHooks hooks {
        .RefTypeToRaw = [](const BaseTypeDesc& type, ptr<void> arg) -> vector<uint8_t> {
            // Two levels of indirection: arg is `&storage.RefTypePtr` — the address of the slot, always valid, hence
            // ptr
            nptr<void> ref {*arg.reinterpret_as<nptr<void>>()};

            if (!ref) {
                return vector<uint8_t> {};
            }

            span<const uint8_t> serialized {ref.reinterpret_as<DynamicRefTypeInstance>()->GetSerializedRawData(type)};
            return vector<uint8_t>(serialized.begin(), serialized.end());
        },
    };

    for (size_t i {0}; i < call_args.size(); i++) {
        const auto& arg {call_args[i]};
        MonoObject* arg_obj {GetManagedArrayElement<MonoObject*>(args_array, i)};

        if (arg.Type.BaseType.IsRefType && !IsDynamicManagedRefType(arg.Type.BaseType)) {
            throw ScriptSystemException("Managed remote call supports only dynamic ref-type args", string(name), arg.Type.BaseType.Name);
        }

        if (arg.Type.Kind == ComplexTypeKind::Simple) {
            ManagedScalarValue storage {};
            void* native {ConvertManagedSimpleObjectToNative(backend, arg.Type.BaseType, arg_obj, storage)};
            RemoteCall::WriteSimple(writer, native, arg.Type.BaseType, hooks);
        }
        else if (arg.Type.Kind == ComplexTypeKind::Array) {
            // Wire: int32 count, then each element (shared scalar format) — matches AngelScript's array framing
            size_t count {arg_obj != nullptr ? GetManagedListCount(backend, arg_obj) : 0};
            writer.write<int32_t>(numeric_cast<int32_t>(count));

            if (count != 0 && IsManagedRawArrayElement(arg.Type.BaseType)) {
                vector<uint8_t> raw {vector<uint8_t>(count * arg.Type.BaseType.Size)};

                if (TryReadManagedListRaw(backend, arg.Type.BaseType, arg_obj, raw)) {
                    writer.write_bytes(raw);
                    continue;
                }
            }

            for (size_t j {0}; j < count; j++) {
                MonoObject* item {GetManagedListItem(backend, arg_obj, j)};
                ManagedScalarValue elem_storage {};
                void* native {ConvertManagedSimpleObjectToNative(backend, arg.Type.BaseType, item, elem_storage)};
                RemoteCall::WriteSimple(writer, native, arg.Type.BaseType, hooks);
            }
        }
        else {
            throw ScriptSystemException("Managed remote call collection kind not supported yet", string(name));
        }
    }

    return data;
}

static void AppendManagedRawBytes(vector<uint8_t>& data, const_span<uint8_t> bytes)
{
    if (bytes.empty()) {
        return;
    }

    size_t old_size {data.size()};
    data.resize(old_size + bytes.size());
    memory::copy(data.data() + old_size, bytes.data(), bytes.size());
}

static void AppendAlignedRawBytes(vector<uint8_t>& data, const_span<uint8_t> bytes, size_t alignment)
{
    if (!bytes.empty()) {
        data.resize(align_up(data.size(), alignment));
    }

    AppendManagedRawBytes(data, bytes);
}

template<typename T>
static void AppendRawValue(vector<uint8_t>& data, const T& value)
{
    AppendManagedRawBytes(data, const_span<uint8_t> {reinterpret_cast<const uint8_t*>(std::addressof(value)), sizeof(value)});
}

template<typename T>
static void AppendAlignedRawValue(vector<uint8_t>& data, const T& value, size_t alignment)
{
    AppendAlignedRawBytes(data, const_span<uint8_t> {reinterpret_cast<const uint8_t*>(std::addressof(value)), sizeof(value)}, alignment);
}

// === Managed object creation and native<->managed values ===

static auto CreateHashObject(ptr<const ManagedScriptBackend> backend, const hstring& value) -> MonoObject*
{
    CountManagedObject();

    // The managed hstring is the native object representation, so boxing copies it as is
    MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};
    MonoClass* hash_class {FindFOnlineClass(backend, "hstring")};
    hstring copy {value};
    return mono_value_box(domain, hash_class, &copy);
}

static auto CreateAnyObject(ptr<const ManagedScriptBackend> backend, string_view text) -> MonoObject*
{
    CountManagedObject();

    // The managed `any` is one text reference, so its boxed form is that reference copied in place
    MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};
    MonoClass* any_class {FindFOnlineClass(backend, "any")};
    FO_VERIFY_AND_THROW(mono_class_value_size(any_class, nullptr) == sizeof(MonoString*), "Managed any size does not match one text reference");
    MonoString* managed_text {mono_string_new_len(domain, text.data(), numeric_cast<uint32_t>(text.size()))};
    return mono_value_box(domain, any_class, &managed_text);
}

static auto CreateEntityObject(ptr<const ManagedScriptBackend> backend, string_view type_name, FO_LTA_ACCEPTS_DESTROYED nptr<Entity> entity) -> MonoObject*
{
    CountManagedObject();

    if (!entity) {
        return nullptr;
    }

    MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};
    const ManagedWrapperClassEntry& wrapper {ResolveWrapperClass(backend, type_name)};
    ManagedObjectRoot obj {};
    obj.SetObject(mono_object_new(domain, wrapper.Class.get_no_const()));

    if (obj.GetObject() == nullptr) {
        throw ScriptSystemException("Can't create Managed entity wrapper", type_name);
    }

    void* entity_ptr {entity.void_cast()};
    void* args[] {&entity_ptr};
    MonoObject* exception {nullptr};
    (void)InvokeManagedHelper(wrapper.PointerCtor.get_no_const(), obj.GetObject(), args, &exception);
    ThrowIfManagedException(backend, exception, "Managed entity wrapper constructor failed");
    return obj.GetObject();
}

static auto CreatePropertyEnumObject(ptr<const ManagedScriptBackend> backend, string_view owner_type_name, ptr<const Property> prop) -> MonoObject*
{
    MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};
    string property_enum_name {strex("{}Property", owner_type_name).str()};
    MonoClass* enum_class {FindFOnlineClass(backend, property_enum_name)};
    int32_t value {prop->GetRegIndex()};
    return mono_value_box(domain, enum_class, &value);
}

static void InvokeManagedConstructor(ptr<const ManagedScriptBackend> backend, MonoClass* klass, MonoObject* obj, int32_t args_count, void** args, string_view context)
{
    MonoMethod* ctor {mono_class_get_method_from_name(klass, ".ctor", args_count)};

    if (ctor == nullptr) {
        throw ScriptSystemException("Managed constructor not found", context, args_count);
    }

    MonoObject* exception {nullptr};
    (void)InvokeManagedHelper(ctor, obj, args, &exception);

    if (exception != nullptr) {
        ThrowIfManagedException(backend, exception, strex("{} constructor failed", context).str());
    }
}

static auto CreateNativeRefTypeObject(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type, void* ref_ptr, bool adopt_reference) -> MonoObject*
{
    CountManagedObject();

    if (ref_ptr == nullptr) {
        return nullptr;
    }

    nptr<const MethodDesc> release_method {};

    if (adopt_reference) {
        FO_VERIFY_AND_THROW(base_type.RefType, "Owned Managed RefType has no native metadata", base_type.Name);
        auto it {std::ranges::find_if(base_type.RefType->Methods, [](const MethodDesc& method) { return method.Name == "__Release" && method.Args.empty() && !IsTypeDefined(method.Ret); })};
        FO_VERIFY_AND_THROW(it != base_type.RefType->Methods.end(), "Owned Managed RefType has no reference release method", base_type.Name);
        release_method = make_ptr(&*it);
    }

    // Until the managed lease adopts it, a failed wrapper construction must return the transferred reference
    auto return_ownership_on_failure {scope_fail([&]() noexcept {
        if (release_method) {
            safe_call([&] {
                array<ptr<void>, 1> args_data {make_ptr(&ref_ptr).void_cast()};
                FuncCallData call {.Accessor = &MANAGED_DATA_ACCESSOR};
                call.ArgsData = args_data;
                release_method->Call(call);
            });
        }
    })};

    MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};
    const ManagedWrapperClassEntry& wrapper {ResolveWrapperClass(backend, base_type.Name)};
    ManagedObjectRoot obj {};
    obj.SetObject(mono_object_new(domain, wrapper.Class.get_no_const()));

    if (obj.GetObject() == nullptr) {
        throw ScriptSystemException("Can't create Managed ref type wrapper", base_type.Name);
    }

    void* args[] {&ref_ptr};
    MonoObject* exception {nullptr};
    (void)InvokeManagedHelper(wrapper.PointerCtor.get_no_const(), obj.GetObject(), args, &exception);
    ThrowIfManagedException(backend, exception, "Managed ref type wrapper constructor failed");

    if (adopt_reference) {
        FO_VERIFY_AND_THROW(wrapper.AdoptNativeReference, "Managed RefType ownership adapter not found", base_type.Name);
        exception = nullptr;
        (void)InvokeManagedHelper(wrapper.AdoptNativeReference.get_no_const(), obj.GetObject(), nullptr, &exception);
        ThrowIfManagedException(backend, exception, "Managed RefType ownership adoption failed");
    }
    else if (wrapper.AcquireNativeReference) {
        exception = nullptr;
        (void)InvokeManagedHelper(wrapper.AcquireNativeReference.get_no_const(), obj.GetObject(), nullptr, &exception);
        ThrowIfManagedException(backend, exception, "Managed RefType ownership acquisition failed");
    }

    return obj.GetObject();
}

static auto CreateDynamicRefTypeObject(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type, span<const uint8_t> raw_data) -> MonoObject*
{
    CountManagedObject();

    FO_VERIFY_AND_THROW(IsDynamicManagedRefType(base_type), "Base type is not a dynamic managed ref type");

    MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};
    MonoClass* klass {FindFOnlineClass(backend, base_type.Name)};
    ManagedObjectRoot obj {};
    obj.SetObject(mono_object_new(domain, klass));

    if (obj.GetObject() == nullptr) {
        throw ScriptSystemException("Can't create Managed dynamic ref type", base_type.Name);
    }

    InvokeManagedConstructor(backend, klass, obj.GetObject(), 0, nullptr, base_type.Name);

    ptr<const PropertyRegistrar> fields_registrar {base_type.RefType->FieldsRegistrar};
    size_t data_pos {0};

    for (size_t i {1}; i < fields_registrar->GetPropertiesCount(); i++) {
        auto field_prop {fields_registrar->GetPropertyByIndexUnsafe(i)};
        span<const uint8_t> field_raw_data {};

        if (data_pos < raw_data.size()) {
            data_pos = align_up(data_pos, sizeof(uint32_t));

            if (data_pos > raw_data.size() || raw_data.size() - data_pos < sizeof(uint32_t)) {
                throw ScriptSystemException("Corrupted Managed dynamic ref type data", base_type.Name, field_prop->GetName());
            }

            uint32_t field_size {};
            memory::copy(&field_size, raw_data.data() + data_pos, sizeof(field_size));
            data_pos += sizeof(field_size);

            if (field_prop->IsPlainData() && field_size != 0 && field_size != field_prop->GetBaseSize()) {
                throw ScriptSystemException("Wrong Managed dynamic ref type field raw size", base_type.Name, field_prop->GetName());
            }
            if (field_size != 0) {
                data_pos = align_up(data_pos, field_prop->GetDataAlignment());
            }
            if (data_pos > raw_data.size() || raw_data.size() - data_pos < field_size) {
                throw ScriptSystemException("Corrupted Managed dynamic ref type field data", base_type.Name, field_prop->GetName());
            }

            field_raw_data = {raw_data.data() + data_pos, field_size};
            data_pos += field_size;
        }

        if (!field_raw_data.empty()) {
            MonoObject* field_value {BoxPropertyValue(backend, field_prop.get(), field_raw_data)};
            SetManagedPropertyValue(backend, obj.GetObject(), field_prop, field_value);
        }
    }

    if (data_pos != raw_data.size()) {
        throw ScriptSystemException("Corrupted Managed dynamic ref type data", base_type.Name);
    }

    return obj.GetObject();
}

static auto CreateRefTypeObject(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type, void* ref_ptr) -> MonoObject*
{
    FO_VERIFY_AND_THROW(base_type.IsRefType, "Base type is not a ref type");

    if (IsDynamicManagedRefType(base_type)) {
        if (ref_ptr == nullptr) {
            return nullptr;
        }

        ptr<DynamicRefTypeInstance> ref_instance {make_ptr(static_cast<DynamicRefTypeInstance*>(ref_ptr))};
        span<const uint8_t> raw_data {ref_instance->GetSerializedRawData(base_type)};
        return CreateDynamicRefTypeObject(backend, base_type, raw_data);
    }

    return CreateNativeRefTypeObject(backend, base_type, ref_ptr);
}

static auto CreateDynamicRefTypeFromManaged(ptr<ManagedScriptBackend> backend, const BaseTypeDesc& base_type, MonoObject* value) -> refcount_nptr<DynamicRefTypeInstance>
{
    FO_VERIFY_AND_THROW(IsDynamicManagedRefType(base_type), "Base type is not a dynamic managed ref type");

    if (value == nullptr) {
        return {};
    }

    ManagedObjectRoot value_root {};
    value_root.SetObject(value);
    auto ref_instance {safe_alloc::make_refcounted<DynamicRefTypeInstance>(base_type.RefType->FieldsRegistrar.get())};
    ptr<const PropertyRegistrar> fields_registrar {base_type.RefType->FieldsRegistrar};

    for (size_t i {1}; i < fields_registrar->GetPropertiesCount(); i++) {
        auto field_prop {fields_registrar->GetPropertyByIndexUnsafe(i)};
        MonoObject* field_value {GetManagedPropertyValue(backend, value_root.GetObject(), field_prop)};
        PropertyRawData field_data {ConvertManagedObjectToPropertyData(backend, field_prop.get(), field_value)};
        ref_instance->SetValue(field_prop, field_data);
    }

    return ref_instance;
}

// A value type has the same layout on both sides (see StructLayoutDesc), so boxing and unboxing are single copies;
// the size check is what holds the managed declaration to that layout
static auto GetManagedStructClass(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type) -> MonoClass*
{
    FO_VERIFY_AND_THROW(base_type.IsStruct && base_type.StructLayout, "Base type is not a value type", base_type.Name);
    MonoClass* klass {FindFOnlineClass(backend, base_type.Name)};
    FO_VERIFY_AND_THROW(klass != nullptr, "Managed value type not found", base_type.Name);
    FO_VERIFY_AND_THROW(numeric_cast<size_t>(mono_class_value_size(klass, nullptr)) == base_type.Size, "Managed value type size does not match its layout", base_type.Name, base_type.Size);
    return klass;
}

static void CopyManagedStructToNative(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type, MonoObject* value, void* data)
{
    (void)GetManagedStructClass(backend, base_type);
    FO_VERIFY_AND_THROW(value != nullptr, "Managed value type object is null", base_type.Name);
    memory::copy(data, mono_object_unbox(value), base_type.Size);
}

static void CopyManagedStructToPropertyData(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type, MonoObject* value, void* data)
{
    CopyManagedStructToNative(backend, base_type, value, data);
    ValueToPropertyData(base_type, static_cast<uint8_t*>(data));
}

static auto CreateStructObject(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type, void* data) -> MonoObject*
{
    CountManagedObject();

    MonoClass* klass {GetManagedStructClass(backend, base_type)};
    MonoObject* obj {mono_value_box(GetDomainOrThrow(backend->GetDomain()), klass, data)};
    FO_VERIFY_AND_THROW(obj != nullptr, "Can't create Managed struct", base_type.Name);
    return obj;
}

static auto CreatePropertyStructObject(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type, span<const uint8_t> raw_data) -> MonoObject*
{
    FO_VERIFY_AND_THROW(raw_data.size() == base_type.Size, "Raw property struct size does not match the value type size", base_type.Name, raw_data.size(), base_type.Size);

    small_vector<uint8_t, 64> value {raw_data.begin(), raw_data.end()};
    PropertyDataToValue(backend, base_type, value.data());
    return CreateStructObject(backend, base_type, value.data());
}

static auto GetManagedPropertyValue(ptr<const ManagedScriptBackend> backend, MonoObject* obj, ptr<const Property> field_prop) -> MonoObject*
{
    if (obj == nullptr) {
        return nullptr;
    }

    ManagedDynamicFieldAccessors accessors {ResolveDynamicRefTypeField(backend, obj, field_prop)};
    FO_VERIFY_AND_THROW(accessors.Getter, "Managed property getter not found", field_prop->GetName());
    MonoObject* exception {nullptr};
    MonoObject* result {InvokeManagedHelper(accessors.Getter.get_no_const(), obj, nullptr, &exception)};

    if (exception != nullptr) {
        ThrowIfManagedException(backend, exception, strex("Managed property getter failed: {}", field_prop->GetName()).str());
    }

    return result;
}

static void SetManagedPropertyValue(ptr<const ManagedScriptBackend> backend, MonoObject* obj, ptr<const Property> field_prop, MonoObject* value)
{
    ManagedDynamicFieldAccessors accessors {ResolveDynamicRefTypeField(backend, obj, field_prop)};
    FO_VERIFY_AND_THROW(accessors.Setter, "Managed property setter not found", field_prop->GetName());

    // mono_runtime_invoke wants the unboxed value pointer for a value-type parameter (int/enum/bool/struct) but the
    // object itself for a reference type (string/object/entity)
    void* arg {value != nullptr && (mono_class_is_valuetype(mono_object_get_class(value)) != 0) ? mono_object_unbox(value) : value};
    void* args[] {arg};
    MonoObject* exception {nullptr};
    (void)InvokeManagedHelper(accessors.Setter.get_no_const(), obj, args, &exception);

    if (exception != nullptr) {
        ThrowIfManagedException(backend, exception, strex("Managed property setter failed: {}", field_prop->GetName()).str());
    }
}

// Read-only after the ABI binds; a field met before that is looked up by its C# name on the spot
static auto ResolveDynamicRefTypeField(ptr<const ManagedScriptBackend> backend, MonoObject* obj, ptr<const Property> field_prop) -> ManagedDynamicFieldAccessors
{
    auto caches {backend->GetCaches()};
    FO_VERIFY_AND_THROW(caches, "Managed backend caches are not created");

    if (auto it {caches->DynamicFields.find(field_prop.get())}; it != caches->DynamicFields.end()) {
        return it->second;
    }

    string field_name {MakeManagedDynamicRefTypePropertyName(field_prop)};
    MonoProperty* prop {mono_class_get_property_from_name(mono_object_get_class(obj), field_name.c_str())};
    FO_VERIFY_AND_THROW(prop != nullptr, "Managed property not found", field_name);

    ManagedDynamicFieldAccessors accessors {};
    accessors.Getter = mono_property_get_get_method(prop);
    accessors.Setter = mono_property_get_set_method(prop);
    return accessors;
}

// === Managed collections (list/dictionary/delegate) ===

static auto CreateManagedList(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& element_type) -> MonoObject*
{
    CountManagedObject();

    MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};
    MonoClass* element_class {GetManagedClass(backend, element_type)};
    MonoReflectionType* reflection_type {mono_type_get_object(domain, mono_class_get_type(element_class))};
    void* args[] {reflection_type};
    MonoObject* list {InvokeNativeHelper(backend, "CreateList", 1, args)};

    if (list == nullptr) {
        throw ScriptSystemException("Managed list creation failed", element_type.Name);
    }

    return list;
}

// A list of entities crosses in one block of pointers in either direction. An abstract element has no wrapper class of
// its own: each item is wrapped by its runtime type, so such a list still goes item by item
static auto IsManagedEntityListElement(const BaseTypeDesc& element_type) -> bool
{
    return (element_type.IsEntity || element_type.IsFixedType || element_type.IsEntityProto) && !element_type.IsAbstractEntity && element_type.Name != "Entity";
}

// The caller keeps the entities alive until every wrapper holds a reference of its own
static auto CreateManagedEntityList(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& element_type, span<void*> entity_ptrs) -> MonoObject*
{
    CountManagedObject();

    MonoReflectionType* reflection_type {mono_type_get_object(GetDomainOrThrow(backend->GetDomain()), mono_class_get_type(GetManagedClass(backend, element_type)))};
    void* entities_data {entity_ptrs.data()};
    int32_t count {numeric_cast<int32_t>(entity_ptrs.size())};
    void* args[] {reflection_type, &entities_data, &count};
    MonoObject* list {InvokeNativeHelper(backend, "CreateEntityList", 3, args)};
    CountManagedListItemCrossing(backend);

    if (list == nullptr) {
        throw ScriptSystemException("Managed entity list creation failed", element_type.Name);
    }

    return list;
}

static void ReadManagedEntityList(ptr<ManagedArrayBridgeData> array)
{
    size_t count {GetManagedListCount(array->Backend, array->Root.GetObject())};
    array->Entities.clear();
    array->EntitySlots.clear();

    if (count == 0) {
        return;
    }

    vector<void*> entity_ptrs {vector<void*>(count)};
    void* entities_data {entity_ptrs.data()};
    int32_t count_value {numeric_cast<int32_t>(count)};
    void* args[] {array->Root.GetObject(), &entities_data, &count_value};
    (void)InvokeNativeHelper(array->Backend, "ReadEntityList", 3, args);
    CountManagedListItemCrossing(array->Backend);

    array->Entities.reserve(count);
    array->EntitySlots.reserve(count);

    for (size_t i {0}; i < count; i++) {
        nptr<Entity> entity {static_cast<Entity*>(entity_ptrs[i])};
        ValidateManagedEntityKind(array->Type.BaseType, entity);
        array->Entities.emplace_back(entity.try_hold_ref());
        array->EntitySlots.emplace_back(entity);
    }
}

static auto ResolveManagedArrayObject(ptr<ManagedArrayBridgeData> array) -> MonoObject*
{
    if (array->HasReturnedEntities) {
        vector<void*> entity_ptrs {};
        entity_ptrs.reserve(array->ReturnedEntities.size());

        for (const auto& entity : array->ReturnedEntities) {
            entity_ptrs.emplace_back(entity.void_cast());
        }

        array->Root.SetObject(CreateManagedEntityList(array->Backend, array->Type.BaseType, entity_ptrs));
        array->ReturnedEntities.clear();
        array->HasReturnedEntities = false;
    }

    return array->Root.GetObject();
}

static auto TakeManagedArrayResult(ptr<ManagedArrayBridgeData> array) -> MonoObject*
{
    MonoObject* list {ResolveManagedArrayObject(array)};

    if (list == nullptr) {
        list = CreateManagedList(array->Backend, array->Type.BaseType);
        array->Root.SetObject(list);
    }

    return list;
}

static auto TakeManagedDictResult(ptr<ManagedDictBridgeData> dict) -> MonoObject*
{
    MonoObject* dictionary {dict->Root.GetObject()};

    if (dictionary == nullptr) {
        FO_VERIFY_AND_THROW(dict->Type.KeyType, "Dictionary bridge has no key type");
        dictionary = CreateManagedDictionary(dict->Backend, *dict->Type.KeyType, dict->Type.BaseType);
        dict->Root.SetObject(dictionary);
    }

    return dictionary;
}

static auto GetManagedListCount(ptr<const ManagedScriptBackend> backend, MonoObject* list) -> size_t
{
    if (list == nullptr) {
        return 0;
    }

    void* args[] {list};
    MonoObject* result {InvokeNativeHelper(backend, "GetListCount", 1, args)};

    if (result == nullptr) {
        throw ScriptSystemException("Managed list count failed");
    }

    int32_t count {*static_cast<int32_t*>(mono_object_unbox(result))};
    FO_VERIFY_AND_THROW(count >= 0, "Managed list count is negative");
    return numeric_cast<size_t>(count);
}

static auto GetManagedListItem(ptr<const ManagedScriptBackend> backend, MonoObject* list, size_t index) -> MonoObject*
{
    int32_t index_value {numeric_cast<int32_t>(index)};
    void* args[] {list, &index_value};
    MonoObject* item {InvokeNativeHelper(backend, "GetListItem", 2, args)};
    CountManagedListItemCrossing(backend);
    return item;
}

static void AddManagedListItem(ptr<const ManagedScriptBackend> backend, MonoObject* list, MonoObject* item)
{
    void* args[] {list, item};
    (void)InvokeNativeHelper(backend, "AddListItem", 2, args);
    CountManagedListItemCrossing(backend);
}

// A test proves a list crossed as one block by reading this counter; it stays off until the first read
static void CountManagedListItemCrossing(ptr<const ManagedScriptBackend> backend)
{
    nptr<ManagedBackendCaches> caches {backend->GetCaches()};

    if (caches && caches->CountDispatches.load(std::memory_order_relaxed)) {
        caches->ListItemCrossings.fetch_add(1, std::memory_order_relaxed);
    }
}

// Element-wise list access boxes every value through a runtime invoke, which turns a megabyte of bytes into seconds
static auto IsManagedRawArrayElement(const BaseTypeDesc& element_type) -> bool
{
    return element_type.IsInt || element_type.IsFloat;
}

static auto TryReadManagedListRaw(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& element_type, MonoObject* list, span<uint8_t> dest) -> bool
{
    if (!IsManagedRawArrayElement(element_type) || list == nullptr) {
        return false;
    }

    void* args[] {list};
    MonoArray* raw {reinterpret_cast<MonoArray*>(InvokeNativeHelper(backend, "GetListRawBytes", 1, args))};

    if (raw == nullptr) {
        return false;
    }

    size_t raw_size {mono_array_length(raw)};
    FO_VERIFY_AND_THROW(raw_size == dest.size(), "Managed list raw size does not match the native array", element_type.Name, raw_size, dest.size());

    if (raw_size != 0) {
        memory::copy(dest.data(), mono_array_addr(raw, uint8_t, 0), raw_size);
    }

    return true;
}

static auto TryWriteManagedListRaw(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& element_type, const ManagedObjectRoot& list_root, const_span<uint8_t> src) -> bool
{
    if (!IsManagedRawArrayElement(element_type) || list_root.GetObject() == nullptr) {
        return false;
    }

    FO_VERIFY_AND_THROW(element_type.Size != 0 && src.size() % element_type.Size == 0, "Raw array block is not a whole number of elements", element_type.Name, src.size());

    ManagedObjectRoot raw_root {};
    raw_root.SetObject(reinterpret_cast<MonoObject*>(mono_array_new(GetDomainOrThrow(backend->GetDomain()), mono_get_byte_class(), src.size())));
    MonoArray* raw {reinterpret_cast<MonoArray*>(raw_root.GetObject())};
    FO_VERIFY_AND_THROW(raw != nullptr, "Can't allocate a managed raw array block", element_type.Name, src.size());

    if (!src.empty()) {
        memory::copy(mono_array_addr(raw, uint8_t, 0), src.data(), src.size());
    }

    void* args[] {list_root.GetObject(), raw_root.GetObject()};
    MonoObject* result {InvokeNativeHelper(backend, "SetListRawBytes", 2, args)};
    return result != nullptr && *static_cast<MonoBoolean*>(mono_object_unbox(result)) != 0;
}

static auto CreateManagedTextArray(ptr<const ManagedScriptBackend> backend, const_span<string_view> texts) -> MonoObject*
{
    CountManagedObject();

    MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};
    ManagedObjectRoot array_root {};
    array_root.SetObject(reinterpret_cast<MonoObject*>(mono_array_new(domain, mono_get_string_class(), texts.size())));
    FO_VERIFY_AND_THROW(array_root.GetObject() != nullptr, "Can't allocate a managed text array", texts.size());

    for (size_t i {0}; i < texts.size(); i++) {
        MonoString* text {mono_string_new_len(domain, texts[i].data(), numeric_cast<uint32_t>(texts[i].size()))};
        SetManagedArrayReference(reinterpret_cast<MonoArray*>(array_root.GetObject()), i, reinterpret_cast<MonoObject*>(text));
    }

    return array_root.GetObject();
}

// Text elements cross as one array of strings, so the length of a list does not multiply the calls into scripts
static auto CreateManagedTextList(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& element_type, const_span<string_view> texts) -> MonoObject*
{
    CountManagedObject();

    ManagedObjectRoot texts_root {};
    texts_root.SetObject(CreateManagedTextArray(backend, texts));
    MonoReflectionType* reflection_type {mono_type_get_object(GetDomainOrThrow(backend->GetDomain()), mono_class_get_type(GetManagedClass(backend, element_type)))};
    void* args[] {reflection_type, texts_root.GetObject()};
    MonoObject* list {InvokeNativeHelper(backend, "CreateTextList", 2, args)};
    CountManagedListItemCrossing(backend);

    if (list == nullptr) {
        throw ScriptSystemException("Managed text list creation failed", element_type.Name);
    }

    return list;
}

static auto CreateManagedDictionary(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& key_type, const BaseTypeDesc& value_type) -> MonoObject*
{
    CountManagedObject();

    MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};
    MonoClass* key_class {GetManagedClass(backend, key_type)};
    MonoClass* value_class {GetManagedClass(backend, value_type)};
    ManagedObjectRoot key_reflection_type {};
    key_reflection_type.SetObject(reinterpret_cast<MonoObject*>(mono_type_get_object(domain, mono_class_get_type(key_class))));
    MonoReflectionType* value_reflection_type {mono_type_get_object(domain, mono_class_get_type(value_class))};
    void* args[] {key_reflection_type.GetObject(), value_reflection_type};
    MonoObject* dictionary {InvokeNativeHelper(backend, "CreateDictionary", 2, args)};

    if (dictionary == nullptr) {
        throw ScriptSystemException("Managed dictionary creation failed", key_type.Name, value_type.Name);
    }

    return dictionary;
}

static auto CreateManagedDictionaryOfList(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& key_type, const BaseTypeDesc& element_type) -> MonoObject*
{
    CountManagedObject();

    MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};
    MonoClass* key_class {GetManagedClass(backend, key_type)};
    MonoClass* element_class {GetManagedClass(backend, element_type)};
    ManagedObjectRoot key_reflection_type {};
    key_reflection_type.SetObject(reinterpret_cast<MonoObject*>(mono_type_get_object(domain, mono_class_get_type(key_class))));
    MonoReflectionType* element_reflection_type {mono_type_get_object(domain, mono_class_get_type(element_class))};
    void* args[] {key_reflection_type.GetObject(), element_reflection_type};
    MonoObject* dictionary {InvokeNativeHelper(backend, "CreateDictionaryOfList", 2, args)};

    if (dictionary == nullptr) {
        throw ScriptSystemException("Managed dictionary-of-list creation failed", key_type.Name, element_type.Name);
    }

    return dictionary;
}

auto ManagedDictionarySnapshot::Read(ptr<const ManagedScriptBackend> backend, const ManagedObjectRoot& dictionary) -> size_t
{
    Clear();

    if (dictionary.GetObject() == nullptr) {
        return 0;
    }

    void* args[] {dictionary.GetObject()};
    nptr<MonoObject> entries {InvokeNativeHelper(backend, "GetDictionaryEntries", 1, args)};
    FO_VERIFY_AND_THROW(entries, "Managed dictionary snapshot is missing");

    size_t slots {mono_array_length(entries.reinterpret_as<MonoArray>().get())};
    FO_VERIFY_AND_THROW(slots % 2 == 0, "Managed dictionary snapshot contains an incomplete pair", slots);

    _entries.SetObject(entries.get());
    return slots / 2;
}

auto ManagedDictionarySnapshot::GetSlot(size_t index, size_t offset) const -> nptr<MonoObject>
{
    nptr<MonoObject> entries {_entries.GetObject()};
    auto array {entries.reinterpret_as<MonoArray>()};
    FO_VERIFY_AND_THROW(array && index < mono_array_length(array.get()) / 2, "Managed dictionary index is out of range", index);

    return GetManagedArrayElement<MonoObject*>(array.get(), checked_add(checked_mul(index, size_t {2}), offset));
}

static void AddManagedDictionaryItem(ptr<const ManagedScriptBackend> backend, MonoObject* dictionary, MonoObject* key, MonoObject* value)
{
    void* args[] {dictionary, key, value};
    (void)InvokeNativeHelper(backend, "AddDictionaryItem", 3, args);
}

static auto GetManagedDelegateKey(ptr<const ManagedScriptBackend> backend, MonoObject* handler) -> string
{
    if (handler == nullptr) {
        return {};
    }

    void* args[] {handler};
    MonoObject* result {InvokeNativeHelper(backend, "GetDelegateKey", 1, args)};
    return result != nullptr ? ToStringAndFree(reinterpret_cast<MonoString*>(result)) : string {};
}

// === Managed<->native conversion and boxing ===

static auto GetManagedClass(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& type) -> MonoClass*
{
    if (type.Name == "any") {
        return FindFOnlineClass(backend, "any");
    }
    if (type.IsString) {
        return mono_get_string_class();
    }
    if (type.IsEntity) {
        return FindFOnlineClass(backend, type.Name);
    }
    if (type.IsRefType) {
        return FindFOnlineClass(backend, type.Name);
    }

    return GetValueClass(backend, type);
}

static auto InvokeNativeHelper(ptr<const ManagedScriptBackend> backend, const char* method_name, uint32_t args_count, void** args) -> MonoObject*
{
    MonoMethod* method {FindNativeMethod(backend, method_name, numeric_cast<int32_t>(args_count))};
    MonoObject* exception {nullptr};
    MonoObject* result {InvokeManagedHelper(method, nullptr, args, &exception)};

    // The context string is built only for a failure, not on every helper call
    if (exception != nullptr) {
        ThrowIfManagedException(backend, exception, strex("Managed Native.{} failed", method_name).str());
    }

    return result;
}

static auto InvokeNativeBoolHelper(ptr<const ManagedScriptBackend> backend, const char* method_name, MonoObject* value) -> bool
{
    if (value == nullptr) {
        return false;
    }

    void* args[] {value};
    MonoObject* result {InvokeNativeHelper(backend, method_name, 1, args)};

    if (result == nullptr) {
        throw ScriptSystemException("Managed Native bool helper returned null", method_name);
    }

    return *static_cast<mono_bool*>(mono_object_unbox(result)) != 0;
}

// The managed entity hierarchy is not the native one: managed ProtoCritter derives from Critter, while
// natively it derives from ProtoEntity and shares no base with it, so validation must use metadata kinds
static void ValidateManagedEntityKind(const BaseTypeDesc& base_type, nptr<Entity> entity)
{
    if (!entity || base_type.IsEntityProto || base_type.IsFixedType || base_type.IsAbstractEntity) {
        return;
    }

    FO_VERIFY_AND_THROW(!entity.dyn_cast<const ProtoEntity>(), "A prototype was passed where a live entity is expected -- the two are unrelated native types", base_type.Name, entity->GetName());
}

// A hashed string is one intern handle in managed and native code alike and moves by memcpy. Property storage is
// the one place that keeps its hash instead, so these two swap hash and handle in place, field by field
static void PropertyDataToValue(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& type, uint8_t* data)
{
    static_assert(sizeof(hstring) == sizeof(hstring::hash_t));

    if (type.IsHashedString) {
        hstring::hash_t hash {0};
        memory::copy(&hash, data, sizeof(hash));
        hstring value {ResolveManagedHashValue(backend, hash)};
        memory::copy(data, &value, sizeof(value));
    }
    else if (type.IsStruct && type.StructLayout) {
        for (const FieldDesc& field : type.StructLayout->Fields) {
            if (field.Type.IsHashedString || field.Type.IsStruct) {
                PropertyDataToValue(backend, field.Type, data + field.Offset);
            }
        }
    }
}

static void ValueToPropertyData(const BaseTypeDesc& type, uint8_t* data)
{
    if (type.IsHashedString) {
        hstring value {};
        memory::copy(&value, data, sizeof(value));
        hstring::hash_t hash {value.as_hash()};
        memory::copy(data, &hash, sizeof(hash));
    }
    else if (type.IsStruct && type.StructLayout) {
        for (const FieldDesc& field : type.StructLayout->Fields) {
            if (field.Type.IsHashedString || field.Type.IsStruct) {
                ValueToPropertyData(field.Type, data + field.Offset);
            }
        }
    }
}

// A handle slot arrives from managed code as a bare pointer, so it is held to what a boxed argument is held to
static void ValidateManagedFrameHandle(const ManagedAbiSlot& slot, const ArgDesc& arg, const uint8_t* slot_data, string_view owner, string_view name)
{
    if (slot.Kind != ManagedAbiValueKind::Handle) {
        return;
    }

    void* handle {nullptr};
    memory::copy(&handle, slot_data, sizeof(handle));
    FO_VERIFY_AND_THROW(handle != nullptr || slot.Nullable, "Managed handle argument is null", owner, name, arg.Name);

    if (!arg.Type.BaseType.IsRefType) {
        ValidateManagedEntityKind(arg.Type.BaseType, static_cast<Entity*>(handle));
    }
}

static auto ConvertManagedSimpleObjectToNative(ptr<ManagedScriptBackend> backend, const BaseTypeDesc& base_type, MonoObject* value, ManagedScalarValue& storage) -> void*
{
    if (base_type.Name == "any") {
        storage.Any = any_t(ExtractNativeAnyText(value));
        return &storage.Any;
    }
    if (base_type.IsString) {
        storage.Text = ToStringAndFree(reinterpret_cast<MonoString*>(value));
        return &storage.Text;
    }
    if (base_type.IsHashedString) {
        storage.Hash = ExtractNativeHstring(value);
        return &storage.Hash;
    }
    if (base_type.IsEntity || base_type.IsFixedType || base_type.IsEntityProto) {
        nptr<Entity> entity {ExtractEntityPtr(value)};
        storage.EntityOwner = entity.try_hold_ref();
        storage.EntitySlot = storage.EntityOwner.as_nptr();
        ValidateManagedEntityKind(base_type, entity);
        return &storage.EntitySlot;
    }
    if (base_type.IsRefType) {
        if (IsDynamicManagedRefType(base_type)) {
            storage.DynamicRefType = CreateDynamicRefTypeFromManaged(backend, base_type, value);
            storage.RefTypePtr = storage.DynamicRefType;
        }
        else {
            storage.RefTypePtr = ExtractRefPtr(backend, value);
        }

        return &storage.RefTypePtr;
    }
    if (base_type.IsPrimitive || base_type.IsEnum || base_type.IsStruct) {
        if (value == nullptr) {
            throw ScriptSystemException("Null passed to Managed value argument", base_type.Name);
        }

        void* data {AllocateManagedScalarValue(storage, base_type)};

        if (base_type.IsStruct) {
            CopyManagedStructToNative(backend, base_type, value, data);
        }
        else {
            memory::copy(data, mono_object_unbox(value), base_type.Size);
        }

        return data;
    }

    throw ScriptSystemException("Unsupported Managed argument type", base_type.Name);
}

static auto ConvertManagedObjectToNative(ptr<ManagedScriptBackend> backend, const ComplexTypeDesc& type, MonoObject* value, ManagedNativeValue& storage) -> void*
{
    if (type.Kind == ComplexTypeKind::Simple) {
        return ConvertManagedSimpleObjectToNative(backend, type.BaseType, value, storage);
    }
    if (type.Kind == ComplexTypeKind::Array) {
        auto& array {storage.Array.emplace_back()};
        array.Backend = backend;
        array.Type = type;
        array.Root.SetObject(value);
        return &array;
    }
    if (type.Kind == ComplexTypeKind::Dict) {
        auto& dict {storage.Dict.emplace_back()};
        dict.Backend = backend;
        dict.Type = type;
        dict.Root.SetObject(value);
        return &dict;
    }
    if (type.Kind == ComplexTypeKind::Callback) {
        if (value == nullptr) {
            storage.Callback = safe_alloc::make_unique<ManagedCallbackBridgeData>();
            storage.Callback->Backend = backend;

            auto domain {make_ptr(GetDomainOrThrow(backend->GetDomain()))};

            storage.Callback->Type = type;
            storage.Callback->Handler.Acquire(domain, nullptr);
            return storage.Callback.get();
        }

        string delegate_key {GetManagedDelegateKey(backend, value)};
        storage.Callback = safe_alloc::make_unique<ManagedCallbackBridgeData>();
        storage.Callback->Backend = backend;

        auto domain {make_ptr(GetDomainOrThrow(backend->GetDomain()))};

        storage.Callback->Type = type;
        storage.Callback->Handler.Acquire(domain, value);
        storage.Callback->Name = backend->GetMetadata()->Hashes.to_hashed_string(strex("ManagedCallback:{}", delegate_key).str());
        return storage.Callback.get();
    }

    throw ScriptSystemException("Unsupported Managed argument type", type.BaseType.Name);
}

static void ReconcileMutableDynamicRefTypeOwner(const ComplexTypeDesc& type, ManagedNativeValue& storage) noexcept
{
    if (!type.IsMutable || type.Kind != ComplexTypeKind::Simple || !IsDynamicManagedRefType(type.BaseType)) {
        return;
    }

    nptr<DynamicRefTypeInstance> current {storage.RefTypePtr.reinterpret_as<DynamicRefTypeInstance>()};

    if (storage.DynamicRefType.as_nptr() == current) {
        return;
    }

    // AngelScript receives a mutable ref type as an owning handle slot
    (void)storage.DynamicRefType.release_ownership();

    if (current) {
        storage.DynamicRefType = refcount_nptr<DynamicRefTypeInstance>::from_adopted_ref(current.get_no_const());
    }
}

static auto ManagedObjectClassMatches(MonoObject* value, MonoClass* expected_class) -> bool
{
    return value != nullptr && expected_class != nullptr && mono_object_get_class(value) == expected_class;
}

static auto ManagedObjectClassMatchesOrDerives(MonoObject* value, MonoClass* expected_class) -> bool
{
    if (value == nullptr || expected_class == nullptr) {
        return false;
    }

    for (MonoClass* klass {mono_object_get_class(value)}; klass != nullptr; klass = mono_class_get_parent(klass)) {
        if (klass == expected_class) {
            return true;
        }
    }

    return false;
}

static auto CanConvertManagedSimpleObjectToNative(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type, MonoObject* value) -> bool
{
    if (base_type.Name == "any") {
        return value != nullptr && ManagedObjectClassMatches(value, FindFOnlineClass(backend, "any"));
    }
    if (base_type.IsString) {
        return value == nullptr || ManagedObjectClassMatches(value, mono_get_string_class());
    }
    if (base_type.IsHashedString) {
        return value == nullptr || ManagedObjectClassMatches(value, FindFOnlineClass(backend, "hstring"));
    }
    if (base_type.IsEntity || base_type.IsFixedType || base_type.IsEntityProto) {
        return value == nullptr || ManagedObjectClassMatchesOrDerives(value, FindFOnlineClass(backend, base_type.Name));
    }
    if (base_type.IsRefType) {
        if (IsDynamicManagedRefType(base_type)) {
            return value == nullptr || ManagedObjectClassMatchesOrDerives(value, FindFOnlineClass(backend, base_type.Name));
        }

        return value == nullptr || ManagedObjectClassMatchesOrDerives(value, FindFOnlineClass(backend, base_type.Name));
    }
    if (base_type.IsPrimitive || base_type.IsEnum || base_type.IsStruct) {
        return value != nullptr && ManagedObjectClassMatches(value, GetValueClass(backend, base_type));
    }

    return false;
}

static auto CanConvertManagedObjectToNative(ptr<const ManagedScriptBackend> backend, const ComplexTypeDesc& type, MonoObject* value) -> bool
{
    if (type.Kind == ComplexTypeKind::Simple) {
        return CanConvertManagedSimpleObjectToNative(backend, type.BaseType, value);
    }
    if (type.Kind == ComplexTypeKind::Array) {
        return InvokeNativeBoolHelper(backend, "IsList", value);
    }
    if (type.Kind == ComplexTypeKind::Dict) {
        return InvokeNativeBoolHelper(backend, "IsDictionary", value);
    }
    if (type.Kind == ComplexTypeKind::Callback) {
        return value == nullptr || InvokeNativeBoolHelper(backend, "IsDelegate", value);
    }

    return false;
}

static auto BoxNativeSimpleValue(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type, void* data) -> MonoObject*
{
    CountManagedObject();

    MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};

    // Storage for an `any` is sometimes the string it derives from, which is all this reads
    if (base_type.Name == "any") {
        return CreateAnyObject(backend, *static_cast<const string*>(data));
    }
    if (base_type.IsString) {
        const string& text {*static_cast<string*>(data)};
        return reinterpret_cast<MonoObject*>(mono_string_new_len(domain, text.data(), numeric_cast<uint32_t>(text.size())));
    }
    if (base_type.IsHashedString) {
        const hstring& value {*static_cast<hstring*>(data)};
        return CreateHashObject(backend, value);
    }
    if (base_type.IsEntity || base_type.IsFixedType || base_type.IsEntityProto) {
        nptr<Entity> entity {*static_cast<Entity**>(data)};
        string managed_type_name {base_type.Name};

        // Preserve the concrete runtime type when boxing an abstract entity argument or the Entity base
        // itself: a script receiving an Entity parameter cannot downcast unless the wrapper carries it
        if (entity && (base_type.IsAbstractEntity || base_type.Name == "Entity")) {
            string entity_type_name {string(entity->GetTypeName())};
            managed_type_name = entity.dyn_cast<const ProtoEntity>() ? strex("Proto{}", entity_type_name).str() : entity_type_name;
        }

        return CreateEntityObject(backend, managed_type_name, entity);
    }
    if (base_type.IsRefType) {
        void* ref_ptr {*static_cast<void**>(data)};
        return CreateRefTypeObject(backend, base_type, ref_ptr);
    }
    if (base_type.IsStruct && base_type.StructLayout) {
        return CreateStructObject(backend, base_type, data);
    }
    if (base_type.IsPrimitive || base_type.IsEnum) {
        return mono_value_box(domain, GetValueClass(backend, base_type), data);
    }

    throw ScriptSystemException("Unsupported Managed return type", base_type.Name);
}

// === Property value marshaling ===

static auto BoxSimplePropertyValue(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type, span<const uint8_t> raw_data) -> MonoObject*
{
    MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};

    if (base_type.Name == "any") {
        return CreateAnyObject(backend, string_view(reinterpret_cast<const char*>(raw_data.data()), raw_data.size()));
    }
    if (base_type.IsString) {
        return reinterpret_cast<MonoObject*>(mono_string_new_len(domain, reinterpret_cast<const char*>(raw_data.data()), numeric_cast<uint32_t>(raw_data.size())));
    }
    if (base_type.IsHashedString) {
        FO_VERIFY_AND_THROW(raw_data.size() == sizeof(hstring::hash_t), "Hashed string raw data size does not match a hash");
        hstring::hash_t value {*reinterpret_cast<const hstring::hash_t*>(raw_data.data())};
        return CreateHashObject(backend, ResolveManagedHashValue(backend, value));
    }
    if (base_type.IsFixedType || base_type.IsEntityProto) {
        return CreateEntityObject(backend, base_type.Name, ResolveProtoEntityFromRawData(backend, base_type, raw_data));
    }
    if (base_type.IsRefType && IsDynamicManagedRefType(base_type)) {
        return CreateDynamicRefTypeObject(backend, base_type, raw_data);
    }
    if (base_type.IsPrimitive || base_type.IsEnum || base_type.IsStruct) {
        FO_VERIFY_AND_THROW(raw_data.size() == base_type.Size, "Raw data size does not match the value type size");

        if (base_type.IsStruct && base_type.StructLayout) {
            return CreatePropertyStructObject(backend, base_type, raw_data);
        }

        return mono_value_box(domain, GetValueClass(backend, base_type), const_cast<uint8_t*>(raw_data.data()));
    }

    throw ScriptSystemException("Unsupported Managed property value type", base_type.Name);
}

static auto BoxPropertyValue(ptr<const ManagedScriptBackend> backend, ptr<const Property> prop, span<const uint8_t> raw_data) -> MonoObject*
{
    const BaseTypeDesc& base_type {prop->GetBaseType()};

    if (prop->IsArrayOfString() && !raw_data.empty()) {
        size_t data_pos {0};
        uint32_t arr_size {span_read_aligned_object<uint32_t>(raw_data, data_pos)};
        vector<string_view> texts {};

        for (uint32_t i {0}; i < arr_size; i++) {
            uint32_t text_size {span_read_aligned_object<uint32_t>(raw_data, data_pos)};
            const_span<uint8_t> text {span_read_bytes(raw_data, data_pos, text_size)};
            texts.emplace_back(reinterpret_cast<const char*>(text.data()), text.size());
        }

        if (data_pos != raw_data.size()) {
            throw ScriptSystemException("Corrupted Managed array property tail", prop->GetName());
        }

        return CreateManagedTextList(backend, base_type, texts);
    }
    if (prop->IsArray()) {
        ManagedObjectRoot list {};
        list.SetObject(CreateManagedList(backend, base_type));
        const uint8_t* data {raw_data.data()};
        const uint8_t* data_end {raw_data.data() + raw_data.size()};

        if (raw_data.empty()) {
            return list.GetObject();
        }

        if (prop->IsBaseTypeRefType()) {
            if (!IsDynamicManagedRefType(base_type)) {
                throw ScriptSystemException("Managed property ref type array is not supported", prop->GetName());
            }

            auto data_span {const_span<uint8_t> {raw_data.data(), raw_data.size()}};
            size_t data_pos {0};
            uint32_t arr_size {span_read_aligned_object<uint32_t>(data_span, data_pos)};

            for (uint32_t i {0}; i < arr_size; i++) {
                uint32_t ref_size {span_read_aligned_object<uint32_t>(data_span, data_pos)};
                auto ref_data {span_read_aligned_bytes(data_span, data_pos, ref_size, MAX_SERIALIZED_ALIGNMENT)};
                MonoObject* item {CreateDynamicRefTypeObject(backend, base_type, ref_data)};
                AddManagedListItem(backend, list.GetObject(), item);
            }

            data = raw_data.data() + data_pos;
        }
        else {
            FO_VERIFY_AND_THROW(raw_data.size() % base_type.Size == 0, "Array property raw data size is not a multiple of the element size");
            size_t arr_size {raw_data.size() / base_type.Size};

            for (size_t i {0}; i < arr_size; i++) {
                MonoObject* item {BoxSimplePropertyValue(backend, base_type, {data, base_type.Size})};
                AddManagedListItem(backend, list.GetObject(), item);
                data += base_type.Size;
            }
        }

        if (data != data_end) {
            throw ScriptSystemException("Corrupted Managed array property tail", prop->GetName());
        }

        return list.GetObject();
    }
    if (prop->IsDict()) {
        if (!IsManagedBridgeDictionaryProperty(prop)) {
            throw ScriptSystemException("Managed dictionary property type is not supported", prop->GetName());
        }

        if (!raw_data.empty() && IsManagedBlockDictionaryProperty(prop)) {
            return BoxPropertyDictionaryBlocks(backend, prop, raw_data);
        }

        const BaseTypeDesc& key_type {prop->GetDictKeyType()};
        ManagedObjectRoot dictionary {};
        dictionary.SetObject(prop->IsDictOfArray() ? CreateManagedDictionaryOfList(backend, key_type, base_type) : CreateManagedDictionary(backend, key_type, base_type));

        if (raw_data.empty()) {
            return dictionary.GetObject();
        }
        if (key_type.Size == 0 || (!prop->IsDictOfArray() && base_type.Size == 0)) {
            throw ScriptSystemException("Corrupted Managed dictionary property", prop->GetName());
        }

        auto data_span {const_span<uint8_t> {raw_data.data(), raw_data.size()}};
        size_t data_pos {0};

        while (data_pos < raw_data.size()) {
            auto key_data {span_read_aligned_bytes(data_span, data_pos, key_type.Size, alignment_for_size(key_type.Size))};
            ManagedObjectRoot key {};
            key.SetObject(BoxSimplePropertyValue(backend, key_type, key_data));

            if (prop->IsDictOfArray()) {
                ManagedObjectRoot list {};
                uint32_t arr_size {span_read_aligned_object<uint32_t>(data_span, data_pos)};

                if (prop->IsDictOfArrayOfString()) {
                    vector<string_view> texts {};

                    for (uint32_t i {0}; i < arr_size; i++) {
                        uint32_t text_size {span_read_aligned_object<uint32_t>(data_span, data_pos)};
                        const_span<uint8_t> text {span_read_bytes(data_span, data_pos, text_size)};
                        texts.emplace_back(reinterpret_cast<const char*>(text.data()), text.size());
                    }

                    list.SetObject(CreateManagedTextList(backend, base_type, texts));
                }
                else {
                    list.SetObject(CreateManagedList(backend, base_type));

                    for (uint32_t i {0}; i < arr_size; i++) {
                        auto item_data {span_read_aligned_bytes(data_span, data_pos, base_type.Size, alignment_for_size(base_type.Size))};
                        MonoObject* item {BoxSimplePropertyValue(backend, base_type, item_data)};
                        AddManagedListItem(backend, list.GetObject(), item);
                    }
                }

                AddManagedDictionaryItem(backend, dictionary.GetObject(), key.GetObject(), list.GetObject());
            }
            else {
                auto value_data {span_read_aligned_bytes(data_span, data_pos, base_type.Size, alignment_for_size(base_type.Size))};
                MonoObject* item {BoxSimplePropertyValue(backend, base_type, value_data)};
                AddManagedDictionaryItem(backend, dictionary.GetObject(), key.GetObject(), item);
            }
        }

        if (data_pos != raw_data.size()) {
            throw ScriptSystemException("Corrupted Managed dictionary property tail", prop->GetName());
        }

        return dictionary.GetObject();
    }

    return BoxSimplePropertyValue(backend, base_type, raw_data);
}

// Keys and values of a fixed size look the same on both sides, and lists of text travel as one array of strings
static auto IsManagedBlockDictionaryProperty(ptr<const Property> prop) -> bool
{
    if (!IsManagedAbiFixedPropertyValue(prop->GetDictKeyType())) {
        return false;
    }

    return IsManagedAbiFixedPropertyValue(prop->GetBaseType()) || prop->IsDictOfArrayOfString();
}

// The whole dictionary crosses in one managed call: a block of keys, a block of list sizes and a block of elements
static auto BoxPropertyDictionaryBlocks(ptr<const ManagedScriptBackend> backend, ptr<const Property> prop, const_span<uint8_t> raw_data) -> MonoObject*
{
    const BaseTypeDesc& key_type {prop->GetDictKeyType()};
    const BaseTypeDesc& element_type {prop->GetBaseType()};
    bool text_elements {prop->IsDictOfArrayOfString()};
    FO_VERIFY_AND_THROW(key_type.Size != 0 && (text_elements || element_type.Size != 0), "Corrupted Managed dictionary property", prop->GetName());

    vector<uint8_t> keys {};
    vector<int32_t> list_sizes {};
    vector<uint8_t> elements {};
    vector<string_view> texts {};
    int32_t count {0};
    size_t data_pos {0};

    auto read_value {[&](const BaseTypeDesc& type, vector<uint8_t>& block) {
        const_span<uint8_t> value {span_read_aligned_bytes(raw_data, data_pos, type.Size, alignment_for_size(type.Size))};
        size_t offset {block.size()};
        block.insert(block.end(), value.begin(), value.end());

        if (type.IsHashedString || type.IsStruct) {
            PropertyDataToValue(backend, type, block.data() + offset);
        }
    }};

    while (data_pos < raw_data.size()) {
        read_value(key_type, keys);
        count++;

        if (!prop->IsDictOfArray()) {
            read_value(element_type, elements);
            continue;
        }

        uint32_t list_size {span_read_aligned_object<uint32_t>(raw_data, data_pos)};
        list_sizes.emplace_back(numeric_cast<int32_t>(list_size));

        for (uint32_t i {0}; i < list_size; i++) {
            if (text_elements) {
                uint32_t text_size {span_read_aligned_object<uint32_t>(raw_data, data_pos)};
                const_span<uint8_t> text {span_read_bytes(raw_data, data_pos, text_size)};
                texts.emplace_back(reinterpret_cast<const char*>(text.data()), text.size());
            }
            else {
                read_value(element_type, elements);
            }
        }
    }

    if (data_pos != raw_data.size()) {
        throw ScriptSystemException("Corrupted Managed dictionary property tail", prop->GetName());
    }

    CountManagedObject();

    MonoDomain* domain {GetDomainOrThrow(backend->GetDomain())};
    MonoClass* key_class {GetManagedClass(backend, key_type)};
    MonoClass* element_class {GetManagedClass(backend, element_type)};
    FO_VERIFY_AND_THROW(numeric_cast<size_t>(mono_class_value_size(key_class, nullptr)) == key_type.Size, "Managed dictionary key size does not match the property", prop->GetName());
    FO_VERIFY_AND_THROW(text_elements || numeric_cast<size_t>(mono_class_value_size(element_class, nullptr)) == element_type.Size, "Managed dictionary element size does not match the property", prop->GetName());

    ManagedObjectRoot texts_root {};

    if (text_elements) {
        texts_root.SetObject(CreateManagedTextArray(backend, texts));
    }

    ManagedObjectRoot key_reflection_type {};
    key_reflection_type.SetObject(reinterpret_cast<MonoObject*>(mono_type_get_object(domain, mono_class_get_type(key_class))));
    MonoReflectionType* element_reflection_type {mono_type_get_object(domain, mono_class_get_type(element_class))};
    void* keys_data {keys.data()};
    void* list_sizes_data {prop->IsDictOfArray() ? list_sizes.data() : nullptr};
    void* elements_data {elements.data()};
    void* args[] {key_reflection_type.GetObject(), element_reflection_type, &keys_data, &list_sizes_data, &elements_data, texts_root.GetObject(), &count};
    MonoObject* dictionary {InvokeNativeHelper(backend, "CreateDictionaryFromBlocks", 7, args)};
    CountManagedListItemCrossing(backend);

    if (dictionary == nullptr) {
        throw ScriptSystemException("Managed dictionary creation failed", key_type.Name, element_type.Name);
    }

    return dictionary;
}

static auto ConvertManagedSimpleObjectToPropertyData(ptr<ManagedScriptBackend> backend, const BaseTypeDesc& base_type, MonoObject* value) -> PropertyRawData
{
    PropertyRawData prop_data {};

    if (base_type.Name == "any") {
        string text {ExtractNativeAnyText(value)};
        prop_data.Set(text.data(), text.size());
    }
    else if (base_type.IsString) {
        string text {ToStringAndFree(reinterpret_cast<MonoString*>(value))};
        prop_data.Set(text.data(), text.size());
    }
    else if (base_type.IsHashedString) {
        prop_data.SetAs(ExtractNativeHstring(value).as_hash());
    }
    else if (base_type.IsFixedType || base_type.IsEntityProto) {
        hstring::hash_t proto_hash {ExtractProtoHashFromManagedEntity(value)};
        prop_data.SetAs(proto_hash);
    }
    else if (base_type.IsRefType && IsDynamicManagedRefType(base_type)) {
        refcount_nptr<DynamicRefTypeInstance> ref_instance {CreateDynamicRefTypeFromManaged(backend, base_type, value)};

        if (ref_instance) {
            span<const uint8_t> raw_data {ref_instance->GetSerializedRawData(base_type)};

            if (!raw_data.empty()) {
                prop_data.Set(raw_data.data(), raw_data.size());
            }
        }
    }
    else if (base_type.IsPrimitive || base_type.IsEnum || base_type.IsStruct) {
        if (value == nullptr) {
            throw ScriptSystemException("Null passed to Managed property value", base_type.Name);
        }

        ptr<void> data {prop_data.Alloc(base_type.Size)};

        if (base_type.IsStruct && base_type.StructLayout) {
            CopyManagedStructToPropertyData(backend, base_type, value, data.get());
        }
        else {
            memory::copy(data, mono_object_unbox(value), base_type.Size);
        }
    }
    else {
        throw ScriptSystemException("Unsupported Managed property type", base_type.Name);
    }

    return prop_data;
}

static auto ConvertManagedObjectToPropertyData(ptr<ManagedScriptBackend> backend, ptr<const Property> prop, MonoObject* value) -> PropertyRawData
{
    const BaseTypeDesc& base_type {prop->GetBaseType()};

    if (!prop->IsArray() && !prop->IsDict()) {
        return ConvertManagedSimpleObjectToPropertyData(backend, base_type, value);
    }

    ManagedObjectRoot collection {};
    collection.SetObject(value);

    if (prop->IsDict()) {
        if (!IsManagedBridgeDictionaryProperty(prop)) {
            throw ScriptSystemException("Managed dictionary property type is not supported", prop->GetName());
        }

        PropertyRawData prop_data {};
        const BaseTypeDesc& key_type {prop->GetDictKeyType()};
        ManagedDictionarySnapshot entries {};
        size_t dict_size {entries.Read(backend, collection)};

        if (dict_size == 0) {
            return prop_data;
        }

        vector<uint8_t> data {};
        data.reserve(checked_mul(dict_size, checked_add(key_type.Size, base_type.Size)));

        for (size_t i {0}; i < dict_size; i++) {
            PropertyRawData key_data {ConvertManagedSimpleObjectToPropertyData(backend, key_type, entries.GetKey(i).get())};

            if (key_data.GetSize() != key_type.Size) {
                throw ScriptSystemException("Managed property dictionary key size mismatch", prop->GetName());
            }

            AppendAlignedRawBytes(data, const_span<uint8_t> {reinterpret_cast<const uint8_t*>(key_data.GetPtr().get()), key_data.GetSize()}, alignment_for_size(key_data.GetSize()));

            auto item {entries.GetValue(i)};

            if (prop->IsDictOfArray()) {
                ManagedObjectRoot list {};
                list.SetObject(item.get());
                size_t arr_size {GetManagedListCount(backend, list.GetObject())};
                uint32_t arr_size_value {numeric_cast<uint32_t>(arr_size)};
                AppendAlignedRawValue(data, arr_size_value, sizeof(uint32_t));

                for (size_t j {0}; j < arr_size; j++) {
                    MonoObject* list_item {GetManagedListItem(backend, list.GetObject(), j)};
                    PropertyRawData item_data {ConvertManagedSimpleObjectToPropertyData(backend, base_type, list_item)};

                    if (prop->IsDictOfArrayOfString()) {
                        uint32_t item_size {numeric_cast<uint32_t>(item_data.GetSize())};
                        AppendAlignedRawValue(data, item_size, sizeof(uint32_t));
                        AppendManagedRawBytes(data, const_span<uint8_t> {reinterpret_cast<const uint8_t*>(item_data.GetPtr().get()), item_data.GetSize()});
                    }
                    else {
                        if (item_data.GetSize() != base_type.Size) {
                            throw ScriptSystemException("Managed property dictionary array item size mismatch", prop->GetName());
                        }

                        AppendAlignedRawBytes(data, const_span<uint8_t> {reinterpret_cast<const uint8_t*>(item_data.GetPtr().get()), item_data.GetSize()}, alignment_for_size(item_data.GetSize()));
                    }
                }
            }
            else {
                PropertyRawData item_data {ConvertManagedSimpleObjectToPropertyData(backend, base_type, item.get())};

                if (item_data.GetSize() != base_type.Size) {
                    throw ScriptSystemException("Managed property dictionary value size mismatch", prop->GetName());
                }

                AppendAlignedRawBytes(data, const_span<uint8_t> {reinterpret_cast<const uint8_t*>(item_data.GetPtr().get()), item_data.GetSize()}, alignment_for_size(item_data.GetSize()));
            }
        }

        prop_data.Set(data.data(), data.size());
        return prop_data;
    }

    PropertyRawData prop_data {};
    size_t arr_size {GetManagedListCount(backend, collection.GetObject())};

    if (arr_size == 0) {
        return prop_data;
    }

    vector<uint8_t> data {};

    if (prop->IsArrayOfString()) {
        uint32_t arr_size_value {numeric_cast<uint32_t>(arr_size)};
        AppendAlignedRawValue(data, arr_size_value, sizeof(uint32_t));

        for (size_t i {0}; i < arr_size; i++) {
            MonoObject* item {GetManagedListItem(backend, collection.GetObject(), i)};
            PropertyRawData item_data {ConvertManagedSimpleObjectToPropertyData(backend, base_type, item)};
            uint32_t text_size {numeric_cast<uint32_t>(item_data.GetSize())};
            AppendAlignedRawValue(data, text_size, sizeof(uint32_t));

            if (text_size != 0) {
                AppendManagedRawBytes(data, const_span<uint8_t> {reinterpret_cast<const uint8_t*>(item_data.GetPtr().get()), item_data.GetSize()});
            }
        }
    }
    else if (prop->IsBaseTypeRefType()) {
        if (!IsDynamicManagedRefType(base_type)) {
            throw ScriptSystemException("Managed property ref type array is not supported", prop->GetName());
        }

        uint32_t arr_size_value {numeric_cast<uint32_t>(arr_size)};
        AppendRawValue(data, arr_size_value);

        for (size_t i {0}; i < arr_size; i++) {
            MonoObject* item {GetManagedListItem(backend, collection.GetObject(), i)};
            refcount_nptr<DynamicRefTypeInstance> ref_instance {CreateDynamicRefTypeFromManaged(backend, base_type, item)};
            span<const uint8_t> raw_data {};

            if (ref_instance) {
                raw_data = ref_instance->GetSerializedRawData(base_type);
            }

            uint32_t ref_size {numeric_cast<uint32_t>(raw_data.size())};
            AppendAlignedRawValue(data, ref_size, sizeof(uint32_t));
            AppendAlignedRawBytes(data, raw_data, MAX_SERIALIZED_ALIGNMENT);
        }
    }
    else {
        data.reserve(arr_size * base_type.Size);

        for (size_t i {0}; i < arr_size; i++) {
            MonoObject* item {GetManagedListItem(backend, collection.GetObject(), i)};
            PropertyRawData item_data {ConvertManagedSimpleObjectToPropertyData(backend, base_type, item)};

            if (item_data.GetSize() != base_type.Size) {
                throw ScriptSystemException("Managed property array item size mismatch", prop->GetName());
            }

            AppendManagedRawBytes(data, const_span<uint8_t> {reinterpret_cast<const uint8_t*>(item_data.GetPtr().get()), item_data.GetSize()});
        }
    }

    if (!data.empty()) {
        prop_data.Set(data.data(), data.size());
    }

    return prop_data;
}

static auto GetPropertyRawData(ptr<Entity> entity, ptr<const Property> prop) -> PropertyRawData
{
    PropertyRawData prop_data {};

    if (prop->IsVirtual()) {
        auto getter {prop->GetGetter()};

        if (!*getter) {
            throw ScriptSystemException("Property getter not set", prop->GetName());
        }

        prop_data = prop->CallGetter(entity);
    }
    else {
        auto props {entity->GetProperties()};
        props->ValidateForRawData(prop);
        prop_data.Pass(props->GetRawData(prop));
    }

    return prop_data;
}

// === Managed bridge type predicates ===

static auto IsManagedBridgeSimpleType(const BaseTypeDesc& type) -> bool
{
    // A fixed type is a proto-reference value (stored as a proto-id hash, resolved to its proto entity on
    // both sides), so it crosses the bridge like an entity proto even though it is not flagged IsEntity
    return type.Name == "any" || type.IsPrimitive || type.IsString || type.IsHashedString || type.IsEnum || type.IsStruct || type.IsEntity || type.IsFixedType || type.IsEntityProto || type.IsRefType;
}

static auto IsManagedBridgeType(const ComplexTypeDesc& type) -> bool
{
    if (!IsTypeDefined(type)) {
        return true;
    }
    if (type.Kind == ComplexTypeKind::Simple || type.Kind == ComplexTypeKind::Array) {
        return IsManagedBridgeSimpleType(type.BaseType);
    }
    if (type.Kind == ComplexTypeKind::Dict) {
        FO_VERIFY_AND_THROW(type.KeyType, "Dictionary type has no key type");
        return IsManagedBridgeSimpleType(*type.KeyType) && IsManagedBridgeSimpleType(type.BaseType);
    }
    if (type.Kind == ComplexTypeKind::Callback) {
        if (!type.CallbackArgs) {
            return false;
        }

        return std::ranges::all_of(*type.CallbackArgs, [](const ComplexTypeDesc& callback_arg) { return IsManagedBridgeType(callback_arg); });
    }

    return false;
}

static auto IsManagedBridgeFixedDictionaryValueType(const BaseTypeDesc& type) -> bool
{
    return type.IsPrimitive || type.IsEnum || type.IsStruct || type.IsHashedString || type.IsFixedType || type.IsEntityProto;
}

static auto IsManagedBridgeDictionaryArrayValueType(const BaseTypeDesc& type) -> bool
{
    return type.Name == "any" || type.IsString || IsManagedBridgeFixedDictionaryValueType(type);
}

static auto IsManagedBridgeDictionaryProperty(ptr<const Property> prop) -> bool
{
    if (!prop->IsDict() || prop->IsDictKeyString() || !IsManagedBridgeFixedDictionaryValueType(prop->GetDictKeyType())) {
        return false;
    }

    if (prop->IsDictOfArray()) {
        return IsManagedBridgeDictionaryArrayValueType(prop->GetBaseType());
    }

    return !prop->IsDictOfString() && IsManagedBridgeFixedDictionaryValueType(prop->GetBaseType());
}

static auto IsDynamicManagedRefType(const BaseTypeDesc& base_type) -> bool
{
    return base_type.IsRefType && base_type.RefType && base_type.RefType->FieldsRegistrar;
}

static auto MakeManagedDynamicRefTypePropertyName(ptr<const Property> prop) -> string
{
    if (prop->IsInComponent()) {
        return strex("{}{}", prop->GetComponentName(), prop->GetNameWithoutComponent()).str();
    }

    return string {prop->GetNameWithoutComponent()};
}

// === Type/class and metadata resolution ===

// The cache is complete once the ABI is bound and nothing writes it afterwards, so workers read it without a lock; a
// name it does not hold is resolved on the spot and never added
static auto ResolveWrapperClass(ptr<const ManagedScriptBackend> backend, string_view type_name) -> ManagedWrapperClassEntry
{
    auto caches {backend->GetCaches()};
    FO_VERIFY_AND_THROW(caches, "Managed backend caches are not created");

    auto it {caches->WrapperClasses.find(type_name)};

    if (it != caches->WrapperClasses.end()) {
        return it->second;
    }

    ManagedWrapperClassEntry entry {FindWrapperClass(backend, type_name)};
    FO_VERIFY_AND_THROW(entry.Class, "Managed wrapper class not found", type_name);
    FO_VERIFY_AND_THROW(entry.PointerCtor, "Managed wrapper pointer constructor not found", type_name);
    return entry;
}

static auto FindWrapperClass(ptr<const ManagedScriptBackend> backend, string_view type_name) -> ManagedWrapperClassEntry
{
    ManagedWrapperClassEntry entry {};
    entry.Class = FindFOnlineClass(backend, type_name);

    if (entry.Class) {
        entry.PointerCtor = mono_class_get_method_from_name(entry.Class.get(), ".ctor", 1);
        entry.AdoptNativeReference = mono_class_get_method_from_name(entry.Class.get(), "__AdoptNativeReference", 0);
        entry.AcquireNativeReference = mono_class_get_method_from_name(entry.Class.get(), "__AcquireNativeReference", 0);
    }

    return entry;
}

// Runs while the assembly binds its ABI, before any worker can wrap a pointer; a class this target does not generate
// is simply left out
static void BuildWrapperClassCache(ptr<ManagedScriptBackend> backend)
{
    FO_TRACE_ZONE(Script);

    auto caches {backend->GetCaches()};
    FO_VERIFY_AND_THROW(caches, "Managed backend caches are not created");
    nptr<EngineMetadata> meta {backend->GetMetadata()};
    FO_VERIFY_AND_THROW(meta, "Backend metadata is not available");

    for (const string& type_name : CollectManagedAbiWrapperClasses(*meta)) {
        if (caches->WrapperClasses.contains(type_name)) {
            continue;
        }

        ManagedWrapperClassEntry entry {FindWrapperClass(backend, type_name)};

        if (entry.Class && entry.PointerCtor) {
            caches->WrapperClasses.emplace(type_name, entry);
        }
    }

    // Every Native helper the bridge calls by name, so no conversion looks one up per element
    MonoClass* native_class {FindFOnlineClass(backend, "Native")};
    FO_VERIFY_AND_THROW(native_class != nullptr, "Managed Native class not found");

    for (const auto& [method_name, args_count] : MANAGED_NATIVE_HELPERS) {
        MonoMethod* method {mono_class_get_method_from_name(native_class, method_name.data(), args_count)};
        FO_VERIFY_AND_THROW(method != nullptr, "Managed Native helper method not found", method_name, args_count);
        caches->NativeMethods.emplace(string {method_name}, method);
    }

    // Every class the bridge names by metadata type, so a conversion does not search the images; a type this target
    // does not generate is simply left out
    unordered_map<string, nptr<MonoClass>> classes {};

    auto add_class {[&](string_view class_name) {
        if (classes.contains(class_name)) {
            return;
        }

        for (nptr<void> image_ptr : backend->GetImages()) {
            nptr<MonoImage> image {image_ptr.reinterpret_as<MonoImage>()};

            if (MonoClass* klass {mono_class_from_name(image.get(), "FOnline", string {class_name}.c_str())}; klass != nullptr) {
                classes.emplace(string {class_name}, klass);
                return;
            }
        }
    }};

    add_class("Native");
    add_class("hstring");
    add_class("any");

    for (const string& type_name : CollectManagedAbiWrapperClasses(*meta)) {
        add_class(type_name);
    }
    for (const auto& [type_name, desc] : meta->GetEntityTypes()) {
        add_class(type_name.as_str());
        add_class(strex("{}Property", type_name).str());
    }
    for (const BaseTypeDesc& type : meta->GetBaseTypes() | std::views::values) {
        if (type.IsEnum || type.IsStruct || type.IsRefType || type.IsEntity || type.IsFixedType || type.IsEntityProto) {
            add_class(type.Name);
        }
    }

    // Dynamic ref type fields are C# properties the bridge reads and writes one by one
    for (const BaseTypeDesc& type : meta->GetBaseTypes() | std::views::values) {
        if (!IsDynamicManagedRefType(type)) {
            continue;
        }

        auto class_it {classes.find(type.Name)};

        if (class_it == classes.end()) {
            continue;
        }

        ptr<const PropertyRegistrar> fields_registrar {type.RefType->FieldsRegistrar};

        for (size_t i {1}; i < fields_registrar->GetPropertiesCount(); i++) {
            auto field_prop {fields_registrar->GetPropertyByIndexUnsafe(i)};
            string field_name {MakeManagedDynamicRefTypePropertyName(field_prop)};
            MonoProperty* prop {mono_class_get_property_from_name(class_it->second.get_no_const(), field_name.c_str())};

            if (prop != nullptr) {
                ManagedDynamicFieldAccessors accessors {};
                accessors.Getter = mono_property_get_get_method(prop);
                accessors.Setter = mono_property_get_set_method(prop);
                caches->DynamicFields.emplace(field_prop.get(), accessors);
            }
        }
    }

    caches->Classes = std::move(classes);

    // Event adapters by id, so a subscription looks nothing up
    auto abi {backend->GetAbi()};
    FO_VERIFY_AND_THROW(abi, "Managed ABI tables are not built");
    caches->EventAdapters.assign(abi->Events.size(), nullptr);

    for (size_t i {0}; i < abi->Events.size(); i++) {
        const ManagedAbiEventRuntime& event {abi->Events[i]};

        if (event.UsesScalarFrame) {
            MonoClass* event_class {FindFOnlineClass(backend, strex("{}{}Event", event.Owner, event.Name).str())};
            FO_VERIFY_AND_THROW(event_class != nullptr, "Managed event class not found", event.Owner, event.Name);
            caches->EventAdapters[i] = mono_class_get_method_from_name(event_class, "AdaptInvoke", 6);
            FO_VERIFY_AND_THROW(caches->EventAdapters[i], "Managed event AdaptInvoke adapter is missing", event.Owner, event.Name);
        }
    }
}

// Read-only after the ABI binds; a helper looked up before that, or one outside the table, is resolved on the spot
static auto FindNativeMethod(ptr<const ManagedScriptBackend> backend, const char* method_name, int32_t args_count) -> MonoMethod*
{
    auto caches {backend->GetCaches()};
    FO_VERIFY_AND_THROW(caches, "Managed backend caches are not created");

    if (auto it {caches->NativeMethods.find(string_view {method_name})}; it != caches->NativeMethods.end()) {
        return it->second.get_no_const();
    }

    MonoClass* native_class {FindFOnlineClass(backend, "Native")};
    FO_VERIFY_AND_THROW(native_class != nullptr, "Managed Native class not found");
    MonoMethod* method {mono_class_get_method_from_name(native_class, method_name, args_count)};
    FO_VERIFY_AND_THROW(method != nullptr, "Managed Native helper method not found", method_name, args_count);
    return method;
}

static auto FindFOnlineClass(ptr<const ManagedScriptBackend> backend, string_view class_name) -> MonoClass*
{
    // Read-only once the ABI binds; a class looked up before that, or one the bridge does not name, is found on the spot
    if (auto caches {backend->GetCaches()}; caches) {
        if (auto it {caches->Classes.find(class_name)}; it != caches->Classes.end()) {
            return it->second.get_no_const();
        }
    }

    CountMetadataLookup();

    string class_name_str {class_name};

    for (nptr<void> image_ptr : backend->GetImages()) {
        nptr<MonoImage> image {image_ptr.reinterpret_as<MonoImage>()};
        MonoClass* klass {mono_class_from_name(image.get(), "FOnline", class_name_str.c_str())};

        if (klass != nullptr) {
            return klass;
        }
    }

    throw ScriptSystemException("Managed class not found", strex("FOnline.{}", class_name).str());
}

static auto GetPrimitiveClass(const BaseTypeDesc& type) -> MonoClass*
{
    if (type.IsBool) {
        return mono_get_boolean_class();
    }
    if (type.IsInt8) {
        return mono_get_sbyte_class();
    }
    if (type.IsUInt8) {
        return mono_get_byte_class();
    }
    if (type.IsInt16) {
        return mono_get_int16_class();
    }
    if (type.IsUInt16) {
        return mono_get_uint16_class();
    }
    if (type.IsInt32) {
        return mono_get_int32_class();
    }
    if (type.IsUInt32) {
        return mono_get_uint32_class();
    }
    if (type.IsInt64) {
        return mono_get_int64_class();
    }
    if (type.IsUInt64) {
        return mono_get_uint64_class();
    }
    if (type.IsSingleFloat) {
        return mono_get_single_class();
    }
    if (type.IsDoubleFloat) {
        return mono_get_double_class();
    }

    return nullptr;
}

static auto GetValueClass(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& type) -> MonoClass*
{
    if (MonoClass* primitive_class {GetPrimitiveClass(type)}; primitive_class != nullptr) {
        return primitive_class;
    }
    if (type.IsHashedString) {
        return FindFOnlineClass(backend, "hstring");
    }
    if (type.IsEnum || type.IsStruct || type.IsEntity || type.IsFixedType || type.IsEntityProto) {
        // The managed representation of an enum/struct/entity/entity-proto/fixed type is a class named after
        // the type (e.g. FOnline.ItemBag), so an array element of such a type resolves to that class
        return FindFOnlineClass(backend, type.Name);
    }

    throw ScriptSystemException("Unsupported Managed value type", type.Name);
}

static auto FindFieldInHierarchy(MonoClass* klass, const char* field_name) -> MonoClassField*
{
    for (MonoClass* cur_class {klass}; cur_class != nullptr; cur_class = mono_class_get_parent(cur_class)) {
        if (MonoClassField* field {mono_class_get_field_from_name(cur_class, field_name)}; field != nullptr) {
            return field;
        }
    }

    return nullptr;
}

static auto FindEntityTypeDesc(ptr<EngineMetadata> meta, string_view owner_type_name) -> nptr<const EntityTypeDesc>
{
    if (meta->IsValidEntityType(owner_type_name)) {
        return &meta->GetEntityType(meta->Hashes.to_hashed_string(owner_type_name));
    }
    if (meta->IsFixedType(owner_type_name)) {
        return &meta->GetFixedType(meta->Hashes.to_hashed_string(owner_type_name));
    }

    return nullptr;
}

static auto FindRefTypeDesc(ptr<EngineMetadata> meta, string_view owner_type_name) -> nptr<const RefTypeDesc>
{
    if (!meta->IsValidBaseType(owner_type_name)) {
        return nullptr;
    }

    const BaseTypeDesc& base_type {meta->GetBaseType(owner_type_name)};

    if (!base_type.IsRefType || !base_type.RefType) {
        return nullptr;
    }

    return base_type.RefType.get();
}

static auto MakeManagedGlobalSimpleType(ptr<EngineMetadata> meta, string_view type_name) -> ComplexTypeDesc
{
    // Build a ComplexTypeDesc from the supported managed registration shapes
    ComplexTypeDesc type {};

    // A by-ref argument arrives as "T&". The descriptor already models it: IsMutable is what the metadata uses for
    // an argument the callee writes and the caller reads back
    if (type_name.ends_with("&")) {
        ComplexTypeDesc ref_type {MakeManagedGlobalSimpleType(meta, type_name.substr(0, type_name.size() - 1))};

        if (IsTypeDefined(ref_type)) {
            ref_type.IsMutable = true;
        }

        return ref_type;
    }

    // Dictionary names must be resolved before arrays: a dictionary-of-array is not a plain array
    if (size_t separator {type_name.find("=>")}; separator != string_view::npos) {
        string_view key_name {type_name.substr(0, separator)};
        string_view value_name {type_name.substr(separator + 2)};

        if (!meta->IsValidBaseType(key_name) || !meta->IsValidBaseType(value_name)) {
            return {};
        }

        type.Kind = ComplexTypeKind::Dict;
        type.KeyType = meta->GetBaseType(key_name);
        type.BaseType = meta->GetBaseType(value_name);
        return type;
    }

    // Array element: "T[]" -> Array desc wrapping the element base type. The managed registration emits this for
    // List<T> / T[] params and returns (see ScriptFuncRegistration.EngineTypeName)
    if (type_name.ends_with("[]")) {
        string_view elem_name {type_name.substr(0, type_name.size() - 2)};

        if (!meta->IsValidBaseType(elem_name)) {
            return {};
        }

        type.Kind = ComplexTypeKind::Array;
        type.BaseType = meta->GetBaseType(elem_name);
        return type;
    }

    if (!meta->IsValidBaseType(type_name)) {
        return {};
    }

    type.Kind = ComplexTypeKind::Simple;
    type.BaseType = meta->GetBaseType(type_name);
    return type;
}

// === Entity resolution and inner-entry helpers ===

static auto ResolveEntity(ptr<ManagedScriptBackend> backend, void* entity_ptr) -> ptr<Entity>
{
    nptr<Entity> entity {entity_ptr ? nptr<Entity>(static_cast<Entity*>(entity_ptr)) : nptr<Entity>(backend->GetEngine())};

    if (!entity) {
        throw ScriptSystemException("Managed entity target is null");
    }
    if (entity->IsDestroyed()) {
        throw ScriptSystemException("Managed entity target is destroyed", entity->GetName());
    }

    return entity;
}

// The cover of a receiver is checked before the native body runs, because the body relies on it and checks nothing. A
// method of the engine takes the Game lock itself where it needs it
FO_LTA_TRUSTED(ReceiverIsHeld, "77878089") static auto ResolveCoveredEntity(ptr<ManagedScriptBackend> backend, void* entity_ptr) -> ptr<Entity>
{
    ptr<Entity> entity {ResolveEntity(backend, entity_ptr)};

    if (!entity->IsGlobal()) {
        entity->ValidateAccess();
    }

    return entity;
}

static auto ResolveProtoEntityFromRawData(ptr<const ManagedScriptBackend> backend, const BaseTypeDesc& base_type, span<const uint8_t> raw_data) -> nptr<Entity>
{
    FO_VERIFY_AND_THROW(base_type.IsFixedType || base_type.IsEntityProto, "Base type is not a fixed type or entity proto");
    FO_VERIFY_AND_THROW(raw_data.size() == sizeof(hstring::hash_t), "Proto reference raw data size does not match a hash");

    hstring::hash_t proto_hash {};
    memory::copy(&proto_hash, raw_data.data(), sizeof(proto_hash));

    hstring proto_id {backend->GetMetadata()->Hashes.resolve_hash(proto_hash)};
    auto proto {backend->GetMetadata()->GetProtoEntity(base_type.HashedName, proto_id)};
    return cast_from_void<ProtoEntity*>(proto.void_cast());
}

static auto ExtractProtoHashFromManagedEntity(MonoObject* value) -> hstring::hash_t
{
    nptr<Entity> entity {ExtractEntityPtr(value)};

    if (!entity) {
        return {};
    }

    nptr<ProtoEntity> proto {entity.dyn_cast<ProtoEntity>()};

    if (!proto) {
        throw ScriptSystemException("Managed proto entity wrapper expected", entity->GetName());
    }

    return proto->GetProtoId().as_hash();
}

// The lock of the holder, which the caller has checked, covers the entity too
static void ValidateManagedInnerEntity(ptr<const Entity> entity)
{
    if (entity->IsDestroyed()) {
        throw ScriptSystemException("Access to destroyed inner entity");
    }
}

static auto CollectManagedInnerEntities(ptr<ManagedScriptBackend> backend, ptr<const Entity> holder, hstring entry) -> vector<ptr<const Entity>>
{
    auto entities {holder->GetInnerEntities(entry)};
    vector<ptr<const Entity>> result {};

    if (!entities || entities->empty()) {
        backend->AddInnerEntityVisits(0);
        return result;
    }

    result.reserve(entities->size());

    for (const auto& entity : *entities) {
        ValidateManagedInnerEntity(entity.get());
        result.emplace_back(entity.get());
    }

    backend->AddInnerEntityVisits(result.size());
    return result;
}

// === Extraction and hash primitives ===

static auto ExtractEntityPtr(MonoObject* obj) -> Entity*
{
    if (obj == nullptr) {
        return nullptr;
    }

    // A wrapper type belongs to one backend's load context, so a wrapper reaching this backend's native calls is its own
    MonoClass* object_class {mono_object_get_class(obj)};
    MonoClassField* field {FindFieldInHierarchy(object_class, "_entityPtrValue")};

    if (field == nullptr) {
        field = FindFieldInHierarchy(object_class, "_entityPtr");
    }

    if (field == nullptr) {
        throw ScriptSystemException("Managed entity wrapper has no native pointer field");
    }

    void* entity_ptr {nullptr};
    mono_field_get_value(obj, field, &entity_ptr);
    return static_cast<Entity*>(entity_ptr);
}

static auto ExtractRefPtr(ptr<const ManagedScriptBackend> backend, MonoObject* obj) -> void*
{
    if (obj == nullptr) {
        return nullptr;
    }

    MonoMethod* getter {nullptr};

    for (MonoClass* klass {mono_object_get_class(obj)}; klass != nullptr; klass = mono_class_get_parent(klass)) {
        getter = mono_class_get_method_from_name(klass, "get_RefPtr", 0);

        if (getter != nullptr) {
            break;
        }
    }

    FO_VERIFY_AND_THROW(getter != nullptr, "Managed RefType wrapper has no native pointer getter");
    MonoObject* exception {nullptr};
    MonoObject* result {InvokeManagedHelper(getter, obj, nullptr, &exception)};
    ThrowIfManagedException(backend, exception, "Managed RefType pointer access failed");
    FO_VERIFY_AND_THROW(result != nullptr, "Managed RefType pointer getter returned no value");
    return *static_cast<void**>(mono_object_unbox(result));
}

static auto ExtractNativeHstring(MonoObject* obj) -> hstring
{
    if (obj == nullptr) {
        return {};
    }

    FO_VERIFY_AND_THROW(mono_class_value_size(mono_object_get_class(obj), nullptr) == sizeof(hstring), "Managed hstring size does not match the native one");
    hstring value {};
    memory::copy(&value, mono_object_unbox(obj), sizeof(value));
    return value;
}

static auto ExtractNativeAnyText(MonoObject* obj) -> string
{
    FO_VERIFY_AND_THROW(obj != nullptr, "Managed any value is null");
    FO_VERIFY_AND_THROW(mono_class_value_size(mono_object_get_class(obj), nullptr) == sizeof(MonoString*), "Managed any size does not match one text reference");
    MonoString* text {nullptr};
    memory::copy(&text, mono_object_unbox(obj), sizeof(text));
    return ToStringAndFree(text);
}

static auto ResolveManagedHashValue(ptr<const ManagedScriptBackend> backend, hstring::hash_t value) -> hstring
{
    if (value == 0) {
        return {};
    }

    bool failed {false};
    hstring backend_value {backend->GetMetadata()->Hashes.resolve_hash(value, &failed)};

    if (!failed) {
        return backend_value;
    }

    throw ScriptSystemException("Managed hstring is not interned in the active backend", value);
}

// === Assembly loading, runtime configuration and resource cache ===

static auto IsManagedEntryAssemblyFileName(string_view file_name, string_view target_name) -> bool
{
    return file_name.ends_with(strex(".{}.dll", target_name).str());
}

static auto IsManagedHostAssemblyFileName(string_view file_name) noexcept -> bool
{
    return file_name == MANAGED_HOST_ASSEMBLY_FILE_NAME;
}

static auto CollectAssemblyResources(const FileSystem& resources, string_view target_name) -> vector<ManagedAssemblyResource>
{
    FO_TRACE_ZONE(Script);

    string assembly_dir {MakeManagedAssemblyResourceDir(target_name)};
    vector<ManagedAssemblyResource> result {};

    for (const FileHeader& file : resources.FilterFiles(ResourceExtensions::Dll, assembly_dir, false)) {
        string resource_path {file.GetPath()};
        string file_name {strex(resource_path).extract_file_name().str()};
        auto assembly_file {resources.ReadFile(resource_path)};

        if (!assembly_file) {
            throw ScriptSystemException("Can't read Managed assembly from resources", resource_path);
        }

        result.emplace_back(ManagedAssemblyResource {
            .ResourcePath = resource_path,
            .FileName = file_name,
            .Data = assembly_file.GetData(),
        });
    }

    std::ranges::sort(result, {}, &ManagedAssemblyResource::ResourcePath);
    return result;
}

static void AppendExistingAssemblyPath(vector<string>& paths, const std::filesystem::path& dir)
{
    std::error_code ec {};

    if (std::filesystem::is_directory(dir, ec)) {
        paths.emplace_back(fs::path_to_string(dir));
    }
}

static auto BuildAssemblySearchPath(const std::filesystem::path& lib_dir) -> string
{
    vector<string> paths {};
    AppendExistingAssemblyPath(paths, lib_dir / "netcoreapp");
    AppendExistingAssemblyPath(paths, lib_dir);

    string result {};

    for (const string& path : paths) {
        if (!result.empty()) {
            result.push_back(MANAGED_ASSEMBLY_PATH_SEPARATOR);
        }

        result += path;
    }

    return result;
}

static void SetEnvironmentVariableDefault(const char* name, const char* value)
{
    if (std::getenv(name) != nullptr) {
        return;
    }

#if FO_WINDOWS
    (void)_putenv_s(name, value);
#else
    (void)setenv(name, value, 1);
#endif
}

static auto ManagedMemMalloc(size_t size) noexcept -> void*
{
    return safe_alloc::malloc_raw(size).get();
}

static auto ManagedMemRealloc(void* mem, size_t size) noexcept -> void*
{
    return safe_alloc::realloc_raw(mem, size).get();
}

static void ManagedMemFree(void* mem) noexcept
{
    safe_alloc::free_raw(mem);
}

static auto ManagedMemCalloc(size_t num, size_t size) noexcept -> void*
{
    return safe_alloc::calloc_raw(num, size).get();
}

static void ConfigureManagedRuntime(const std::filesystem::path& runtime_dir, bool interpreter_only)
{
    FO_TRACE_ZONE(Script);

    // eglib g_malloc (metadata, runtime internals). Must precede every other Mono call, including
    // debug init. SGen and code pages stay on mono_valloc
    MonoAllocatorVTable allocator_vtable {};
    allocator_vtable.version = MONO_ALLOCATOR_VTABLE_VERSION;
    allocator_vtable.malloc = &ManagedMemMalloc;
    allocator_vtable.realloc = &ManagedMemRealloc;
    allocator_vtable.free = &ManagedMemFree;
    allocator_vtable.calloc = &ManagedMemCalloc;
    int32_t installed {mono_set_allocator_vtable(&allocator_vtable)};
    FO_VERIFY_AND_THROW(installed != 0, "Failed to install Managed runtime allocator vtable");

    MonoEglibMemVTable installed_vtable {};
    monoeg_g_mem_get_vtable(&installed_vtable);
    FO_VERIFY_AND_THROW(installed_vtable.malloc == allocator_vtable.malloc, "Managed runtime allocator vtable is not installed", "malloc");
    FO_VERIFY_AND_THROW(installed_vtable.realloc == allocator_vtable.realloc, "Managed runtime allocator vtable is not installed", "realloc");
    FO_VERIFY_AND_THROW(installed_vtable.free == allocator_vtable.free, "Managed runtime allocator vtable is not installed", "free");
    FO_VERIFY_AND_THROW(installed_vtable.calloc == allocator_vtable.calloc, "Managed runtime allocator vtable is not installed", "calloc");

    // The engine host owns process-level crash reporting. Ask embedded Mono to chain the handlers
    // that were already installed by the host (or by a test runner) instead of replacing them
    mono_set_signal_chaining(true);
    mono_set_crash_chaining(true);

    // CoreLib reaches the OS through the interop shims, and the very first managed call already needs
    // one (GlobalizationMode reads its env var through Interop.Sys), so this precedes every other step
    RegisterManagedInteropShims();

    // The shims are linked in, but no ICU package is shipped with the game, so globalization stays
    // invariant by default; callers can still opt into a system ICU through the env var
    SetEnvironmentVariableDefault("DOTNET_SYSTEM_GLOBALIZATION_INVARIANT", "1");

    // Force preemptive GC thread suspension. Under the multithreaded game-logic model the process hosts several
    // in-process engines
#if !FO_WEB
    SetEnvironmentVariableDefault("MONO_THREADS_SUSPEND", "preemptive");
#endif

    // Script frames in stack traces carry file and line only with the portable PDBs embedded in the assemblies loaded,
    // which has to be requested before the domain exists
    mono_debug_init(MONO_DEBUG_FORMAT_MONO);

    auto lib_dir {runtime_dir / "lib"};
    auto etc_dir {runtime_dir / "etc"};
    auto config_file {etc_dir / "mono" / "config"};
    string lib_dir_str {fs::path_to_string(lib_dir)};
    string etc_dir_str {fs::path_to_string(etc_dir)};
    string config_file_str {fs::path_to_string(config_file)};
    string assembly_search_path {BuildAssemblySearchPath(lib_dir)};

    mono_set_dirs(lib_dir_str.c_str(), etc_dir_str.c_str());

    if (!assembly_search_path.empty()) {
        mono_set_assemblies_path(assembly_search_path.c_str());
    }

    if (std::filesystem::exists(config_file)) {
        mono_config_parse(config_file_str.c_str());
    }
    else {
        mono_config_parse(nullptr);
    }

#if FO_WEB
    ignore_unused(interpreter_only);

    // WebAssembly has no JIT, so IL runs through the interpreter, and both halves are needed before the
    // domain exists; both interpreter initialization halves must precede domain creation on WebAssembly
    mono_jit_set_aot_mode(MONO_AOT_MODE_INTERP_ONLY);

    // The runtime is built with DISABLE_ICALL_TABLES, so mono_icall_init skips the table and every icall
    // resolves to a niladic no_icall_table stub - which a four-argument call site cannot invoke on wasm
    mono_icall_table_init();
    mono_wasm_install_interp_to_native_callback(mono_wasm_interp_to_native_callback);
    mono_ee_interp_init("");

    // The interpreter reaches native code through generated marshalling wrappers, so the IL generators
    // have to be installed before the domain exists - mini_init does not do it for this build
    mono_marshal_ilgen_init();
    mono_method_builder_ilgen_init();
    mono_sgen_mono_ilgen_init();
#else
    // Mono initializes the interpreter itself here; the JIT stays available for the wrappers around native calls
    if (interpreter_only) {
        mono_jit_set_aot_mode(MONO_AOT_MODE_INTERP_ONLY);
    }
#endif
}

static void AddManagedAssemblyCacheByte(uint64_t& hash, uint8_t byte) noexcept
{
    hash ^= byte;
    hash *= 1099511628211ull;
}

static auto MakeManagedAssemblyCacheKey(const vector<ManagedAssemblyResource>& assembly_resources) noexcept -> string
{
    FO_TRACE_ZONE(Script);

    uint64_t hash {1469598103934665603ull};

    for (const ManagedAssemblyResource& resource : assembly_resources) {
        for (char c : resource.ResourcePath) {
            AddManagedAssemblyCacheByte(hash, static_cast<uint8_t>(c));
        }

        AddManagedAssemblyCacheByte(hash, 0);

        for (uint8_t byte : resource.Data) {
            AddManagedAssemblyCacheByte(hash, byte);
        }

        AddManagedAssemblyCacheByte(hash, 0);
    }

    return strex("{}", hash).str();
}

static auto IsSameManagedAssemblyCacheFile(const std::filesystem::path& disk_path, const_span<uint8_t> assembly_data) -> bool
{
    auto existing_data {fs::read_file(fs::path_to_string(disk_path))};

    if (!existing_data.has_value()) {
        return false;
    }
    if (existing_data->size() != assembly_data.size()) {
        return false;
    }

    for (size_t i {0}; i != assembly_data.size(); i++) {
        if (static_cast<uint8_t>((*existing_data)[i]) != assembly_data[i]) {
            return false;
        }
    }

    return true;
}

static auto RestoreAssemblyResources(const vector<ManagedAssemblyResource>& assembly_resources, string_view cache_dir) -> unordered_map<string, std::filesystem::path>
{
    FO_TRACE_ZONE(Script);

    unordered_map<string, std::filesystem::path> restored_paths {};

    if (assembly_resources.empty()) {
        return restored_paths;
    }

    // The cache directory is handed in rather than assembled from the working directory: an installed
    // client cannot write into the directory it runs from, which is where the runtime would never load
    auto cache_root {std::filesystem::path {fs::make_path(cache_dir)} / "ManagedAssemblies" / fs::make_path(MakeManagedAssemblyCacheKey(assembly_resources))};
    restored_paths.reserve(assembly_resources.size());

    vector<ptr<const ManagedAssemblyResource>> stale_resources {};
    uint64_t stale_size {0};

    for (const ManagedAssemblyResource& resource : assembly_resources) {
        auto disk_path {cache_root / fs::make_path(resource.ResourcePath)};

        if (!IsSameManagedAssemblyCacheFile(disk_path, resource.Data)) {
            stale_resources.emplace_back(&resource);
            stale_size = checked_add(stale_size, numeric_cast<uint64_t>(resource.Data.size()));
        }

        restored_paths.emplace(resource.ResourcePath, std::move(disk_path));
    }

    VerifyDiskSpace(fs::path_to_string(cache_root), stale_size);

    for (ptr<const ManagedAssemblyResource> resource : stale_resources) {
        const auto& disk_path {restored_paths.at(resource->ResourcePath)};
        string disk_dir {fs::path_to_string(disk_path.parent_path())};

        if (!fs::create_directories(disk_dir)) {
            ThrowIfDiskWriteLackedSpace(disk_dir, resource->Data.size());
            throw ScriptSystemException("Can't create Managed assembly cache directory", disk_dir);
        }
        if (!fs::write_file(fs::path_to_string(disk_path), resource->Data)) {
            ThrowIfDiskWriteLackedSpace(disk_dir, resource->Data.size());
            throw ScriptSystemException("Can't restore Managed assembly from resources", resource->ResourcePath);
        }
    }

    return restored_paths;
}

// Bake-time only: scan the bake output tree for the managed entry assembly a validation engine needs
static auto CollectBakeOutputAssemblyPaths(string_view bake_output_dir, string_view target_name) -> vector<std::filesystem::path>
{
    FO_TRACE_ZONE(Script);

    std::filesystem::path bake_root {fs::make_path(bake_output_dir)};

    if (!std::filesystem::exists(bake_root)) {
        return {};
    }

    string target_subdir {MakeManagedAssemblyResourceDir(target_name)};

    for (auto pack_it {std::filesystem::directory_iterator(bake_root)}; pack_it != std::filesystem::directory_iterator(); ++pack_it) {
        if (!pack_it->is_directory()) {
            continue;
        }

        auto target_dir {pack_it->path() / fs::make_path(target_subdir)};

        if (!std::filesystem::exists(target_dir)) {
            continue;
        }

        vector<std::filesystem::path> result {};
        bool has_entry {false};

        for (auto it {std::filesystem::directory_iterator(target_dir)}; it != std::filesystem::directory_iterator(); ++it) {
            if (!it->is_regular_file() || it->path().extension() != string_view {ResourceSuffixes::Dll}) {
                continue;
            }

            string file_name {fs::path_to_string(it->path().filename())};
            result.emplace_back(it->path().lexically_normal());
            has_entry = has_entry || IsManagedEntryAssemblyFileName(file_name, target_name);
        }

        if (has_entry) {
            std::ranges::sort(result, {}, [](const std::filesystem::path& path) { return path.u8string(); });
            return result;
        }
    }

    return {};
}

// === Low-level Mono/string primitives ===

static auto GetDomainOrThrow(void* domain) -> MonoDomain*
{
    MonoDomain* mdomain {static_cast<MonoDomain*>(domain)};

    if (mdomain == nullptr) {
        throw ScriptSystemException("Managed runtime domain is not initialized");
    }

    return mdomain;
}

static auto MakeManagedPathArray(MonoDomain* domain, const vector<std::filesystem::path>& paths) -> MonoArray*
{
    MonoArray* result {mono_array_new(domain, mono_get_string_class(), paths.size())};

    if (result == nullptr) {
        throw ScriptSystemException("Can't create Managed assembly path array");
    }

    // The load-context host passes these to Mono's own file open, so they take the host assembly's form
    for (size_t i {0}; i < paths.size(); i++) {
        std::error_code ec {};
        auto absolute_path {std::filesystem::absolute(paths[i], ec).lexically_normal()};
        string path {fs::make_io_path(fs::path_to_string(ec ? paths[i].lexically_normal() : absolute_path))};
        MonoString* managed_path {mono_string_new(domain, path.c_str())};

        if (managed_path == nullptr) {
            throw ScriptSystemException("Can't create Managed assembly path string", path);
        }

        SetManagedArrayReference(result, i, reinterpret_cast<MonoObject*>(managed_path));
    }

    return result;
}

// Mono aligns array storage for its element type; the embedding API only exposes it as char*
template<typename T>
static auto GetManagedArrayElement(MonoArray* array, size_t index) -> T
{
    void* slot {mono_array_addr_with_size(array, numeric_cast<int32_t>(sizeof(T)), index)};
    return *static_cast<const T*>(slot);
}

static void SetManagedArrayReference(MonoArray* array, size_t index, MonoObject* value)
{
    void* slot {mono_array_addr_with_size(array, numeric_cast<int32_t>(sizeof(MonoObject*)), index)};
    mono_gc_wbarrier_set_arrayref(array, slot, value);
}

static auto NewManagedGcHandle(MonoObject* obj, mono_bool pinned) -> uint32_t
{
    if (InteropThreadCounters.Enabled) {
        InteropThreadCounters.GcHandles++;
    }

    return mono_gchandle_new(obj, pinned);
}

static void CountMetadataLookup() noexcept
{
    if (InteropThreadCounters.Enabled) {
        InteropThreadCounters.MetadataLookups++;
    }
}

static void CountManagedObject() noexcept
{
    if (InteropThreadCounters.Enabled) {
        InteropThreadCounters.ManagedObjects++;
    }
}

static auto ToStringAndFree(MonoString* text) -> string
{
    if (text == nullptr) {
        return {};
    }

    const_span<mono_unichar2> chars {mono_string_chars(text), static_cast<size_t>(mono_string_length(text))};
    bool needs_runtime {std::ranges::any_of(chars, [](mono_unichar2 ch) { return ch == 0 || (ch >= 0xD800 && ch <= 0xDFFF); })};

    // Surrogates and embedded zeros keep the runtime's rules; any other text is spared its temporary buffer
    if (needs_runtime) {
        char* text_utf8 {mono_string_to_utf8(text)};

        if (text_utf8 == nullptr) {
            return {};
        }

        string result {text_utf8};
        mono_free(text_utf8);
        return result;
    }

    string result {};
    result.reserve(chars.size());

    for (mono_unichar2 ch : chars) {
        if (ch < 0x80) {
            result.push_back(static_cast<char>(ch));
        }
        else {
            char encoded[4] {};
            size_t encoded_size {utf8::encode(ch, encoded)};
            result.append(encoded, encoded_size);
        }
    }

    return result;
}

static auto ManagedObjectToString(MonoObject* obj) -> string
{
    if (obj == nullptr) {
        return {};
    }

    // The object may answer with script code, as in InvokeManagedHelper
    WorldChangeBan change_ban {};
    MonoObject* exception {nullptr};
    MonoString* str {mono_object_to_string(obj, &exception)};

    // Without a place for it Mono would throw the failure of the script code through the native frames
    if (exception != nullptr) {
        return string {mono_class_get_name(mono_object_get_class(obj))};
    }
    if (str == nullptr) {
        return {};
    }

    return ToStringAndFree(str);
}

static void ThrowIfManagedException(ptr<const ManagedScriptBackend> backend, MonoObject* exception, string_view context, nptr<ManagedScriptEntryScope> entry)
{
    if (exception == nullptr) {
        return;
    }

    ManagedExceptionDescription description {DescribeManagedException(backend, exception, entry)};

    // A native failure handed to script as an error string, which script did not handle, continues as the native exception
    if (description.NativeException) {
        std::rethrow_exception(description.NativeException);
    }

    stack_trace::data st {stack_trace::get()};
    stack_trace::add_unwound_script_frames(st, MakeManagedExceptionLayer(description.Frames));
    throw ScriptException(st, "Managed script exception", description.Summary, context);
}

// ManagedScriptBackend member functions

mutex ManagedScriptBackend::_runtimeInitLocker {};
mutex ManagedScriptBackend::_assemblyLoadLocker {};

auto ManagedScriptBackend::CreateLoadScope(const std::filesystem::path& host_assembly_path, const vector<std::filesystem::path>& assembly_paths, const vector<std::filesystem::path>& entry_assembly_paths) -> vector<nptr<void>>
{
    FO_TRACE_ZONE(Script);

    FO_VERIFY_AND_THROW(_loadScopeGcHandle == 0, "Managed load scope is already created");
    scoped_lock load_locker {_assemblyLoadLocker};

    // Mono opens assemblies through the C runtime, which stops at the Win32 path limit without the extended form
    MonoDomain* domain {GetDomainOrThrow(_domain.get())};
    string host_path {fs::make_io_path(fs::path_to_string(host_assembly_path))};
    MonoAssembly* host_assembly {mono_domain_assembly_open(domain, host_path.c_str())};

    if (host_assembly == nullptr) {
        throw ScriptSystemException("Failed to load Managed load-context host assembly", host_path);
    }

    MonoImage* host_image {mono_assembly_get_image(host_assembly)};

    if (host_image == nullptr) {
        throw ScriptSystemException("Managed load-context host image is null", host_path);
    }

    MonoClass* host_class {mono_class_from_name(host_image, MANAGED_HOST_NAMESPACE.data(), MANAGED_HOST_CLASS_NAME.data())};

    if (host_class == nullptr) {
        throw ScriptSystemException("Managed load-context host class not found");
    }

    MonoMethod* create_method {mono_class_get_method_from_name(host_class, "CreateLoadScope", 3)};
    MonoMethod* get_entries_method {mono_class_get_method_from_name(host_class, "GetEntryAssemblies", 1)};

    if (create_method == nullptr || get_entries_method == nullptr) {
        throw ScriptSystemException("Managed load-context host methods not found");
    }

    string context_name {strex("FOnline.{}.{}", GetTargetName(_meta->GetSide()), reinterpret_cast<uintptr_t>(this)).str()};
    MonoString* managed_context_name {mono_string_new(domain, context_name.c_str())};
    MonoArray* managed_assembly_paths {MakeManagedPathArray(domain, assembly_paths)};
    MonoArray* managed_entry_paths {MakeManagedPathArray(domain, entry_assembly_paths)};

    if (managed_context_name == nullptr) {
        throw ScriptSystemException("Can't create Managed load-context name");
    }

    void* create_args[] {managed_context_name, managed_assembly_paths, managed_entry_paths};
    MonoObject* exception {nullptr};
    MonoObject* load_scope {InvokeManagedHelper(create_method, nullptr, create_args, &exception)};
    ThrowIfManagedException(this, exception, "Managed load-context creation failed");

    if (load_scope == nullptr) {
        throw ScriptSystemException("Managed load-context host returned a null scope");
    }

    _managedHostImage = host_image;
    _loadScopeGcHandle = NewManagedGcHandle(load_scope, false);

    if (_loadScopeGcHandle == 0) {
        throw ScriptSystemException("Can't root Managed load-context scope");
    }

    void* get_entries_args[] {load_scope};
    exception = nullptr;
    MonoArray* entry_assembly_objects {reinterpret_cast<MonoArray*>(InvokeManagedHelper(get_entries_method, nullptr, get_entries_args, &exception))};
    ThrowIfManagedException(this, exception, "Managed entry assembly query failed");

    if (entry_assembly_objects == nullptr || mono_array_length(entry_assembly_objects) != entry_assembly_paths.size()) {
        throw ScriptSystemException("Managed load-context returned an invalid entry assembly list");
    }

    vector<nptr<void>> entry_assemblies {};
    entry_assemblies.reserve(entry_assembly_paths.size());

    for (size_t i {0}; i < entry_assembly_paths.size(); i++) {
        MonoReflectionAssembly* reflection_assembly {GetManagedArrayElement<MonoReflectionAssembly*>(entry_assembly_objects, i)};
        MonoAssembly* assembly {reflection_assembly != nullptr ? mono_reflection_assembly_get_assembly(reflection_assembly) : nullptr};

        if (assembly == nullptr) {
            throw ScriptSystemException("Managed load-context returned a null entry assembly", fs::path_to_string(entry_assembly_paths[i]));
        }

        entry_assemblies.emplace_back(assembly);
    }

    return entry_assemblies;
}

void ManagedScriptBackend::ReleaseLoadScope() noexcept
{
    uint32_t load_scope_handle {_loadScopeGcHandle};
    _loadScopeGcHandle = 0;

    if (load_scope_handle == 0) {
        _managedHostImage = nullptr;
        return;
    }

    nptr<MonoDomain> domain {_domain.reinterpret_as<MonoDomain>()};

    try {
        nptr<MonoImage> host_image {_managedHostImage.reinterpret_as<MonoImage>()};

        if (domain && host_image) {
            ManagedThreadAttachment managed_thread {domain};
            MonoObject* load_scope {mono_gchandle_get_target(load_scope_handle)};

            if (load_scope == nullptr) {
                throw ScriptSystemException("Managed load-context scope was collected before release");
            }

            MonoClass* host_class {mono_class_from_name(host_image.get(), MANAGED_HOST_NAMESPACE.data(), MANAGED_HOST_CLASS_NAME.data())};
            MonoMethod* release_method {host_class != nullptr ? mono_class_get_method_from_name(host_class, "ReleaseLoadScope", 1) : nullptr};

            if (release_method == nullptr) {
                logging::write("Managed load-context release method not found");
            }
            else {
                void* release_args[] {load_scope};
                MonoObject* exception {nullptr};
                (void)InvokeManagedHelper(release_method, nullptr, release_args, &exception);

                if (exception != nullptr) {
                    logging::write("Managed load-context release failed: {}", ManagedObjectToString(exception));
                }
            }
        }
    }
    catch (const std::exception& ex) {
        logging::write("Managed load-context release failed: {}", ex.what());
    }
    catch (...) {
        logging::write("Managed load-context release failed with an unknown exception");
    }

    ReleaseManagedGcHandle(domain, load_scope_handle);
    _managedHostImage = nullptr;
}

ManagedScriptBackend::ManagedScriptBackend()
{
    _caches = safe_alloc::make_unique<ManagedBackendCaches>();
}

auto ManagedScriptBackend::GetCaches() const -> nptr<ManagedBackendCaches>
{
    return _caches.get_no_const();
}

auto ManagedScriptBackend::RegisterCallCompletion(function<void(bool)>& completion) -> uint64_t
{
    scoped_lock lock {_callCompletionsLocker};

    FO_VERIFY_AND_THROW(_callCompletionCounter != std::numeric_limits<uint64_t>::max(), "Managed call completion identifiers exhausted");
    uint64_t id {++_callCompletionCounter};
    auto [it, inserted] {_callCompletions.try_emplace(id)};
    FO_STRONG_ASSERT(inserted, "Managed call completion identifier already exists");
    it->second = std::move(completion);
    return id;
}

void ManagedScriptBackend::CompleteCall(uint64_t id, bool success)
{
    function<void(bool)> completion {};

    {
        scoped_lock lock {_callCompletionsLocker};

        auto it {_callCompletions.find(id)};

        if (it == _callCompletions.end()) {
            return;
        }

        completion = std::move(it->second);
        _callCompletions.erase(it);
    }

    completion(success);
}

ManagedScriptBackend::~ManagedScriptBackend()
{
    FO_TRACE_ZONE(Script);

    if (_domain) {
        // Clearing the script statics may run their type initializers, and no code that destroys the backend
        // expects a script to change the world
        WorldChangeBan change_ban {};
        bool managed_teardown_complete {false};

        safe_call([this, &managed_teardown_complete] {
            MonoDomain* domain {GetDomainOrThrow(_domain.get())};
            ManagedThreadAttachment managed_thread {domain};

            StopEntityFinalizerReleases();
            BeginManagedTeardown();

            for (nptr<void> shutdown : _continuationShutdowns) {
                (void)InvokeManagedScript(this, shutdown.reinterpret_as<MonoMethod>().get(), nullptr, nullptr, "Managed continuation shutdown failed");
            }

            unordered_map<uint64_t, function<void(bool)>> abandoned_completions {};

            {
                scoped_lock lock {_callCompletionsLocker};

                abandoned_completions.swap(_callCompletions);
            }

            abandoned_completions.clear();

            // The engine clears script statics because the script load context is not collectible and they root for the process lifetime;
            // the ones this cannot reach (generic types, thread statics, references inside value-type statics) static analysis forbids
            ClearScriptStatics();

            vector<uint32_t> persistent_gc_handles {};

            {
                scoped_lock lock {_persistentGcHandlesLocker};

                persistent_gc_handles.swap(_persistentGcHandles);
            }

            for (uint32_t gc_handle : persistent_gc_handles) {
                if (gc_handle != 0) {
                    mono_gchandle_free(gc_handle);
                }
            }

            _globalFuncs.clear();

            for (nptr<void> shutdown : _refTypeShutdowns) {
                (void)InvokeManagedScript(this, shutdown.reinterpret_as<MonoMethod>().get(), nullptr, nullptr, "Managed RefType ownership shutdown failed");
            }

            // Native RefTypes may retain callback handles too; collect after returning every owned reference
            FinalizeManagedObjects();
            UnbindBackend();
            DrainEntityReferences();

            _images.clear();
            ReleaseLoadScope();
            managed_teardown_complete = true;
        });

        FO_STRONG_ASSERT(managed_teardown_complete, "Managed backend teardown did not complete");

        // Another backend on this thread attaches it again on its next pump
        ManagedFrameWorkerThreadAttachment.Release();
    }

    _continuationPumps.clear();
    _continuationShutdowns.clear();
    _snapshotWorkCounters.clear();
    _refTypePumps.clear();
    _refTypeShutdowns.clear();
    _globalFuncs.clear();
    _images.clear();

    // Mono VM state is process-wide. Server/client/mapper backends may coexist
    // in one process, so shutdown is left to process teardown
    _domain = nullptr;
}

auto ManagedScriptBackend::GetSnapshotWorkCount() const -> uint64_t
{
    FO_TRACE_ZONE(Script);

    if (_snapshotWorkCounters.empty()) {
        return 0;
    }

    MonoDomain* domain {GetDomainOrThrow(GetDomain())};
    ManagedThreadAttachment managed_thread {domain, ManagedThreadAttachmentMode::CacheForThread};
    uint64_t count {0};

    for (nptr<void> counter : _snapshotWorkCounters) {
        MonoObject* result {InvokeManagedScript(this, counter.reinterpret_as<MonoMethod>().get(), nullptr, nullptr, "Managed snapshot work count failed")};
        FO_VERIFY_AND_THROW(result != nullptr, "Managed snapshot work count returned no value");
        int64_t pending {*static_cast<int64_t*>(mono_object_unbox(result))};
        FO_VERIFY_AND_THROW(pending >= 0, "Managed snapshot work count is negative", pending);
        uint64_t pending_count {numeric_cast<uint64_t>(pending)};
        FO_VERIFY_AND_THROW(pending_count <= std::numeric_limits<uint64_t>::max() - count, "Managed snapshot work count overflow");
        count += pending_count;
    }

    return count;
}

void ManagedScriptBackend::Process()
{
    FO_TRACE_ZONE(Script);

    if (_continuationPumps.empty() || !_continuationsReady.exchange(false, std::memory_order_acq_rel)) {
        return;
    }

    // A pump that fails partway leaves ready work queued with no post left to announce it
    auto rearm_on_failure {scope_fail([this]() noexcept { _continuationsReady.store(true, std::memory_order_release); })};

    if (_caches && _caches->CountDispatches.load(std::memory_order_relaxed)) {
        _caches->ContinuationPumps.fetch_add(1, std::memory_order_relaxed);
    }

    MonoDomain* domain {GetDomainOrThrow(_domain.get())};
    ManagedThreadAttachment managed_thread {domain, ManagedThreadAttachmentMode::CacheForThread};

    for (nptr<void> pump : _refTypePumps) {
        (void)InvokeManagedScript(this, pump.reinterpret_as<MonoMethod>().get(), nullptr, nullptr, "Managed RefType release pump failed");
    }

    for (nptr<void> pump : _continuationPumps) {
        (void)InvokeManagedScript(this, pump.reinterpret_as<MonoMethod>().get(), nullptr, nullptr, "Managed continuation pump failed");
    }
}

void ManagedScriptBackend::SignalContinuationsReady()
{
    _continuationsReady.store(true, std::memory_order_release);
}

void ManagedScriptBackend::AdoptPersistentGcHandle(uint32_t gc_handle)
{
    scoped_lock lock {_persistentGcHandlesLocker};

    _persistentGcHandles.emplace_back(gc_handle);
}

void ManagedScriptBackend::AddManagedGlobalFunc(unique_ptr<const ScriptFuncDesc> desc)
{
    FO_VERIFY_AND_THROW(desc->Name, "Script function descriptor has no name");

    _globalFuncs.emplace_back(std::move(desc));

    if (_scriptSys) {
        _scriptSys->AddGlobalScriptFunc(_globalFuncs.back().get());
    }
}

void ManagedScriptBackend::InvokeInitializator(void* assembly, const char* method_name)
{
    FO_TRACE_ZONE(Script);

    MonoDomain* domain {GetDomainOrThrow(_domain.get())};

    ManagedThreadAttachment managed_thread {domain};

    MonoAssembly* massembly {static_cast<MonoAssembly*>(assembly)};
    FO_VERIFY_AND_THROW(massembly, "Managed assembly is null");

    MonoImage* image {mono_assembly_get_image(massembly)};

    if (image == nullptr) {
        throw ScriptSystemException("Managed image is null for loaded assembly");
    }

    MonoClass* init_class {mono_class_from_name(image, "FOnline", "Initializator")};

    if (init_class == nullptr) {
        return;
    }

    MonoMethod* init_method {mono_class_get_method_from_name(init_class, method_name, 0)};

    if (init_method == nullptr) {
        return;
    }

    (void)InvokeManagedScript(this, init_method, nullptr, nullptr, "Managed initializator failed");
}

void ManagedScriptBackend::RegisterMetadata(ptr<EngineMetadata> meta)
{
    _meta = meta;
    // The embedding engine is both metadata and script system, so take the script system here to register managed
    // global funcs into the cross-backend func map
    _scriptSys = meta.dyn_cast<ScriptSystem>();
    // Every global call and script entry asks for it, and a cast across the engine's bases is slow
    _engine = meta.dyn_cast<BaseEngine>();
    BuildAbiTables();
}

void ManagedScriptBackend::BuildAbiTables()
{
    FO_TRACE_ZONE(Script);

    FO_VERIFY_AND_THROW(_meta, "Engine metadata is not registered");

    auto state {safe_alloc::make_unique<ManagedAbiRuntimeState>()};
    ManagedAbiManifest manifest {BuildManagedAbiManifest(*_meta, GetTargetName(_meta->GetSide()))};
    state->Hash = manifest.Hash;
    state->Methods.reserve(manifest.Methods.size());
    state->Events.reserve(manifest.Events.size());
    // The typed cells are atomics, which a growing vector cannot move: size the table once and fill it in place
    state->Settings = vector<ManagedAbiSettingRuntime>(manifest.Settings.size());
    state->Inners.reserve(manifest.InnerEntries.size());

    for (const ManagedAbiMethodEntry& entry : manifest.Methods) {
        ManagedAbiMethodRuntime runtime {};
        runtime.Owner = entry.Owner;
        runtime.IsRefType = entry.IsRefType;
        runtime.UsesScalarFrame = entry.UsesScalarFrame;
        runtime.UsesTexts = entry.UsesTexts;
        runtime.Args = entry.Args;
        runtime.Ret = entry.Ret;
        runtime.FrameSize = entry.FrameSize;
        runtime.ResultOffset = entry.ResultOffset;

        if (entry.IsRefType) {
            auto ref_type {FindRefTypeDesc(_meta, entry.Owner)};
            FO_VERIFY_AND_THROW(ref_type && entry.OwnerIndex < ref_type->Methods.size(), "Managed ABI ref-type method is missing", entry.Owner, entry.Name, entry.OwnerIndex);
            runtime.Method = &ref_type->Methods[entry.OwnerIndex];
        }
        else {
            auto entity_desc {FindEntityTypeDesc(_meta, entry.Owner)};
            FO_VERIFY_AND_THROW(entity_desc && entry.OwnerIndex < entity_desc->Methods.size(), "Managed ABI method is missing", entry.Owner, entry.Name, entry.OwnerIndex);
            runtime.Method = &entity_desc->Methods[entry.OwnerIndex];
        }

        FO_VERIFY_AND_THROW(runtime.Method->Name == entry.Name, "Managed ABI method name mismatch", entry.Owner, entry.Name, runtime.Method->Name);
        state->Methods.emplace_back(std::move(runtime));
    }

    for (const ManagedAbiEventEntry& entry : manifest.Events) {
        ManagedAbiEventRuntime runtime {};
        runtime.Owner = entry.Owner;
        runtime.Name = entry.Name;
        runtime.IsGlobal = entry.IsGlobal;
        runtime.UsesScalarFrame = entry.UsesScalarFrame;
        runtime.Args = entry.Args;
        runtime.FrameSize = entry.FrameSize;
        runtime.Desc = FindEntityTypeDesc(_meta, entry.Owner);
        FO_VERIFY_AND_THROW(runtime.Desc, "Managed ABI event owner is missing", entry.Owner);

        auto event_it {std::ranges::find_if(runtime.Desc->Events, [&](const EntityEventDesc& event) { return event.Name == entry.Name; })};
        FO_VERIFY_AND_THROW(event_it != runtime.Desc->Events.end(), "Managed ABI event is missing", entry.Owner, entry.Name);
        runtime.Event = &*event_it;
        state->Events.emplace_back(std::move(runtime));
    }

    for (size_t i {0}; i < manifest.Settings.size(); i++) {
        const ManagedAbiSettingEntry& entry {manifest.Settings[i]};
        ManagedAbiSettingRuntime& runtime {state->Settings[i]};
        runtime.Name = entry.Name;
        runtime.Kind = entry.Kind;
        runtime.UsesTypedBridge = entry.UsesTypedBridge;
        runtime.Builtin = FindNumericSettingAccess(entry.Name);
    }

    for (const ManagedAbiInnerEntry& entry : manifest.InnerEntries) {
        ManagedAbiInnerRuntime runtime {};
        runtime.Owner = entry.Owner;
        runtime.TargetType = entry.TargetType;
        runtime.Entry = _meta->Hashes.to_hashed_string(entry.EntryName);
        state->Inners.emplace_back(std::move(runtime));
    }

    _abi = std::move(state);
}

auto ManagedScriptBackend::GetAbi() const -> nptr<const ManagedAbiRuntimeState>
{
    return _abi.get();
}

auto ManagedScriptBackend::GetAbi() -> nptr<ManagedAbiRuntimeState>
{
    return _abi.get();
}

void ManagedScriptBackend::AddInnerEntityVisits(uint64_t count)
{
    if (_abi && _abi->CountInnerEntityVisits.load(std::memory_order_relaxed)) {
        _abi->InnerEntityVisits.fetch_add(count, std::memory_order_relaxed);
    }
}

void ManagedScriptBackend::AcquireEntityReference(ptr<const Entity> entity) noexcept
{
    _entityRefs.Acquire(entity);
}

void ManagedScriptBackend::ReleaseEntityReference(ptr<const Entity> entity) noexcept
{
    _entityRefs.Release(entity);
}

void ManagedScriptBackend::LoadAssemblies(const FileSystem& resources, string_view assembly_cache_dir, string_view bake_output_dir)
{
    FO_TRACE_ZONE(Script);

    FO_VERIFY_AND_THROW(_meta, "Engine metadata is not registered");
    FO_VERIFY_AND_THROW(_scriptSys, "Script system is not available");

    ManagedThreadAttachmentMode attachment_mode {ManagedThreadAttachmentMode::PreserveExisting};
    auto resource_runtime_dir {RestoreManagedRuntimeResources(resources, assembly_cache_dir)};

    if (!_domain) {
        MonoDomain* domain {nullptr};

        {
            scoped_lock runtime_init_locker {_runtimeInitLocker};

            domain = mono_get_root_domain();

            if (domain == nullptr) {
                auto runtime_dir {resource_runtime_dir.has_value() ? resource_runtime_dir : FindManagedRuntimeDirectory()};

                // Fail before Mono turns missing CoreLib into an opaque `corlib' assertion; unpackaged
                // applications retain the side-by-side fallback
                FO_VERIFY_AND_THROW(runtime_dir.has_value(), "Managed runtime directory not found", fs::path_to_string(std::filesystem::current_path()), platform::get_exe_path().value_or(""));

                // The baker's backend has no settings and always takes the platform's own execution mode
                nptr<GlobalSettings> settings {GetBackendSettings(this)};
                bool interpreter_only {settings && settings->Script.ManagedInterpreterOnly};

                ConfigureManagedRuntime(*runtime_dir, interpreter_only);

#if FO_WINDOWS
                // Catch2 owns the top-level SEH filter while a unit-test session is active
                bool preserve_test_exception_filter {IsTestingInProgress};
                LPTOP_LEVEL_EXCEPTION_FILTER test_exception_filter {nullptr};

                if (preserve_test_exception_filter) {
                    test_exception_filter = SetUnhandledExceptionFilter(nullptr);
                    SetUnhandledExceptionFilter(test_exception_filter);
                }

                auto restore_test_exception_filter {scope_exit([preserve_test_exception_filter, test_exception_filter]() noexcept {
                    if (preserve_test_exception_filter) {
                        SetUnhandledExceptionFilter(test_exception_filter);
                    }
                })};
#endif

                domain = mono_jit_init_version("FOnlineManaged", "v4.0.30319");

                if (domain == nullptr) {
                    throw ScriptSystemException("Failed to initialize Managed runtime domain");
                }

                stack_trace::set_script_provider("Managed", &CollectManagedScriptStackLayers);

#if FO_TRACE_CATEGORY_ENABLED(Script)
                // Before the game assemblies are loaded, because the filter decides a method's
                // instrumentation while it is compiled and never again
                InstallManagedTracyProfiler();
#endif

#if !FO_WEB
                // mono_jit_init_version attaches its caller; adopt that attachment into this scope so the
                // long-lived engine initialization worker is detached after the first backend is loaded
                attachment_mode = ManagedThreadAttachmentMode::AdoptExisting;
#endif
            }
        }

        _domain = domain;
    }

    MonoDomain* domain {GetDomainOrThrow(_domain.get())};

    ManagedThreadAttachment managed_thread {domain, attachment_mode};

    RegisterInternalCalls();

    string_view target_name {GetTargetName(_meta->GetSide())};

    auto resource_assemblies {CollectAssemblyResources(resources, target_name)};
    auto restored_assembly_paths {RestoreAssemblyResources(resource_assemblies, assembly_cache_dir)};

    vector<std::filesystem::path> assembly_paths {};
    vector<std::filesystem::path> entry_assembly_paths {};
    optional<std::filesystem::path> host_assembly_path {};

    auto append_assembly_path {[&](const std::filesystem::path& assembly_path) {
        string file_name {fs::path_to_string(assembly_path.filename())};

        if (IsManagedHostAssemblyFileName(file_name)) {
            if (host_assembly_path.has_value() && *host_assembly_path != assembly_path) {
                throw ScriptSystemException("Multiple Managed load-context host assemblies found");
            }

            host_assembly_path = assembly_path;
            return;
        }

        assembly_paths.emplace_back(assembly_path);

        if (IsManagedEntryAssemblyFileName(file_name, target_name)) {
            entry_assembly_paths.emplace_back(assembly_path);
        }
    }};

    for (const ManagedAssemblyResource& resource : resource_assemblies) {
        if (auto it {restored_assembly_paths.find(resource.ResourcePath)}; it != restored_assembly_paths.end()) {
            append_assembly_path(it->second);
        }
    }

    // Bake-time fallback: the assemblies the managed baker just compiled live under the bake output and are not
    // mounted into the data sources yet
    if (entry_assembly_paths.empty() && !bake_output_dir.empty()) {
        assembly_paths.clear();
        entry_assembly_paths.clear();
        host_assembly_path.reset();

        for (const std::filesystem::path& assembly_path : CollectBakeOutputAssemblyPaths(bake_output_dir, target_name)) {
            append_assembly_path(assembly_path);
        }
    }

    size_t loaded_count {0};

    if (!entry_assembly_paths.empty()) {
        if (!host_assembly_path.has_value()) {
            throw ScriptSystemException("Managed load-context host assembly not found", MANAGED_HOST_ASSEMBLY_FILE_NAME);
        }

        vector<nptr<void>> entry_assemblies {CreateLoadScope(*host_assembly_path, assembly_paths, entry_assembly_paths)};

        for (const nptr<void>& entry_assembly : entry_assemblies) {
            nptr<MonoAssembly> assembly {entry_assembly.reinterpret_as<MonoAssembly>()};

            MonoImage* image {mono_assembly_get_image(assembly.get())};

            if (image == nullptr) {
                throw ScriptSystemException("Managed image is null for loaded entry assembly");
            }

#if FO_TRACE_CATEGORY_ENABLED(Script)
            RegisterManagedTracyImage(make_nptr(image));
#endif

            MonoClass* native_class {mono_class_from_name(image, "FOnline", "Native")};
            FO_VERIFY_AND_THROW(native_class != nullptr, "Managed Native class not found in entry assembly");
            MonoMethod* pump {mono_class_get_method_from_name(native_class, "PumpContinuations", 0)};
            MonoMethod* shutdown {mono_class_get_method_from_name(native_class, "ShutdownContinuations", 0)};
            FO_VERIFY_AND_THROW(pump != nullptr && shutdown != nullptr, "Managed continuation scheduler methods not found");
            MonoMethod* snapshot_counter {mono_class_get_method_from_name(native_class, "GetSnapshotWorkCount", 0)};
            FO_VERIFY_AND_THROW(snapshot_counter != nullptr, "Managed snapshot work counter not found");
            MonoMethod* bind {mono_class_get_method_from_name(native_class, "BindBackend", 1)};
            MonoMethod* unbind {mono_class_get_method_from_name(native_class, "UnbindBackend", 0)};
            FO_VERIFY_AND_THROW(bind != nullptr && unbind != nullptr, "Managed backend binding methods not found");

            MonoClass* ref_lifetime_class {mono_class_from_name(image, "FOnline", "NativeRefTypeLifetime")};
            FO_VERIFY_AND_THROW(ref_lifetime_class != nullptr, "Managed RefType lifetime class not found");
            MonoMethod* ref_pump {mono_class_get_method_from_name(ref_lifetime_class, "Drain", 0)};
            MonoMethod* ref_shutdown {mono_class_get_method_from_name(ref_lifetime_class, "Shutdown", 0)};
            FO_VERIFY_AND_THROW(ref_pump != nullptr && ref_shutdown != nullptr, "Managed RefType lifetime methods not found");

            (void)RequireCoreMethodInImage(make_nptr(image), "Native", "BeginBackendTeardown", 0);
            (void)RequireCoreMethodInImage(make_nptr(image), "EntityWrapperTracker", "StopFinalizerReleases", 0);

            _continuationPumps.emplace_back(pump);
            _continuationShutdowns.emplace_back(shutdown);
            _snapshotWorkCounters.emplace_back(snapshot_counter);
            _refTypePumps.emplace_back(ref_pump);
            _refTypeShutdowns.emplace_back(ref_shutdown);
            _backendUnbinds.emplace_back(unbind);
            _images.emplace_back(image);

            // Before any other code of the assembly runs, so its type initializers already reach this engine
            void* self_ptr {make_ptr(this).void_cast()};
            void* bind_args[] {&self_ptr};
            MonoObject* bind_exception {nullptr};
            (void)InvokeManagedHelper(bind, nullptr, bind_args, &bind_exception);
            ThrowIfManagedException(this, bind_exception, "Managed backend binding failed");

            InvokeInitializator(assembly.get(), "InitializeEarly");

            auto init_func {safe_alloc::make_unique<ScriptFuncDesc>()};
            init_func->Call = [this, assembly](FuncCallData& call) {
                ignore_unused(call);
                InvokeInitializator(assembly.get_no_const(), "Initialize");
            };

            ptr<const ScriptFuncDesc> released_init_func {std::move(init_func).release()};
            unique_del_nptr<const ScriptFuncDesc> init_func_desc {static_cast<unique_del_nptr<const ScriptFuncDesc>>(make_unique_del_ptr(released_init_func, [](const ScriptFuncDesc* desc) { delete desc; }))};
            _scriptSys->AddInitFunc(ScriptFunc<void>(std::move(init_func_desc)), 0);

            loaded_count++;
        }
    }

    if (loaded_count == 0) {
        logging::write("No Managed assemblies found for target '{}', skip", target_name);
    }

    // Armed here rather than asked for from the tracker's static constructor: those run while the initializator
    // walks every type, long before there is an active backend to ask
    EnableDeepEntityWrapperTracking();
}

auto ManagedScriptBackend::LoadDynamicAssembly(ptr<void> image, nptr<void> symbols) -> ptr<void>
{
    FO_TRACE_ZONE(Script);

    // The host refuses a taken name before loading, so the name is read here, from the image itself
    ptr<MonoArray> image_array {image.reinterpret_as<MonoArray>()};
    const_span<uint8_t> image_data {mono_array_addr(image_array.get(), uint8_t, 0), mono_array_length(image_array.get())};
    string assembly_name {ReadManagedAssemblyIdentity(image_data).Name};

    scoped_lock load_locker {_assemblyLoadLocker};

    FO_VERIFY_AND_THROW(_loadScopeGcHandle != 0, "Managed load scope is not created");
    nptr<MonoImage> host_image {_managedHostImage.reinterpret_as<MonoImage>()};
    FO_VERIFY_AND_THROW(host_image, "Managed load-context host image is not loaded");

    MonoClass* host_class {mono_class_from_name(host_image.get(), MANAGED_HOST_NAMESPACE.data(), MANAGED_HOST_CLASS_NAME.data())};
    MonoMethod* load_method {host_class != nullptr ? mono_class_get_method_from_name(host_class, "LoadDynamicAssembly", 4) : nullptr};
    FO_VERIFY_AND_THROW(load_method != nullptr, "Managed load-context host method not found", "LoadDynamicAssembly");

    MonoString* managed_assembly_name {mono_string_new(GetDomainOrThrow(_domain.get()), assembly_name.c_str())};
    FO_VERIFY_AND_THROW(managed_assembly_name != nullptr, "Can't create Managed dynamic assembly name", assembly_name);

    // Read after the allocation above, which may have moved the scope
    MonoObject* load_scope {mono_gchandle_get_target(_loadScopeGcHandle)};
    FO_VERIFY_AND_THROW(load_scope != nullptr, "Managed load-context scope was collected");

    void* load_args[] {load_scope, managed_assembly_name, image.get(), symbols.get()};
    MonoObject* exception {nullptr};
    MonoObject* assembly {InvokeManagedHelper(load_method, nullptr, load_args, &exception)};
    ThrowIfManagedException(this, exception, "Managed dynamic assembly load failed");
    FO_VERIFY_AND_THROW(assembly != nullptr, "Managed load-context host returned a null assembly", assembly_name);

    return assembly;
}

auto ManagedScriptBackend::ReadClientScriptsImage() -> vector<uint8_t>
{
    FO_TRACE_ZONE(Script);

    nptr<GlobalSettings> settings {GetBackendSettings(this)};
    FO_VERIFY_AND_THROW(settings, "Managed client scripts image requires engine settings");

    // The packs the updater hands out are what clients run; an unpackaged server has only the bake output
    FileSystem distributed {};

    for (const string& pack : settings->GetClientResourcePacks()) {
        distributed.AddPackSource(settings->Common.Packaged, strex(settings->Common.ResourcesPath).combine_path(CLIENT_RESOURCE_PACKS_SUBDIR).str(), pack, true);
    }

    for (ManagedAssemblyResource& resource : CollectAssemblyResources(distributed, "Client")) {
        if (IsManagedEntryAssemblyFileName(resource.FileName, "Client")) {
            return std::move(resource.Data);
        }
    }

    for (const std::filesystem::path& assembly_path : CollectBakeOutputAssemblyPaths(settings->Baking.BakeOutput, "Client")) {
        if (IsManagedEntryAssemblyFileName(fs::path_to_string(assembly_path.filename()), "Client")) {
            auto image {fs::read_file(fs::path_to_string(assembly_path))};
            FO_VERIFY_AND_THROW(image.has_value(), "Can't read Managed client scripts image", fs::path_to_string(assembly_path));
            return vector<uint8_t>(image->begin(), image->end());
        }
    }

    throw ScriptSystemException("Managed client scripts image is not available", strex(settings->Common.ResourcesPath).combine_path(CLIENT_RESOURCE_PACKS_SUBDIR).str(), settings->Baking.BakeOutput);
}

void ManagedScriptBackend::BindRequiredStuff()
{
    FO_VERIFY_AND_THROW(_meta, "Engine metadata is not registered");
}

FO_END_NAMESPACE

#endif
