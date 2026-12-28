// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#if FO_NATIVE_SCRIPTING

// The library side of the boundary compiles here as a plain header, the way a script library sees it
#include "NativeScriptSdk.h"

#include "catch_amalgamated.hpp"

#include "Test_BakerHelpers.h"
#include "Test_ServerNetworkHelpers.h"

#include "Baker.h"
#include "EngineBase.h"
#include "ImGuiStuff.h"
#include "MetadataBaker.h"
#include "MetadataRegistration.h"
#include "NativeScriptBackend.h"
#include "NativeScriptBaker.h"
#include "NativeScriptManifest.h"
#include "NativeScripting.h"
#include "RemoteCall.h"

namespace NativeScriptingTests
{
    enum class SdkProbeKind : int16_t
    {
        Small = -2,
        Large = 700,
    };

    constexpr auto NativeTypeName(NativeApi::Detail::TypeTag<SdkProbeKind> /*tag*/) noexcept -> std::string_view
    {
        return "NativeTestKind";
    }

    // Library view of the test RefType as the generator writes it, apart from the identifier: the generated constant
    // comes from the manifest, which here also holds the RefTypes of the project, so the test assigns it
    class SdkProbeCounter : public NativeApi::RefObject
    {
    public:
        static inline int32_t RefTypeId {-1};

        SdkProbeCounter() noexcept = default;
        explicit SdkProbeCounter(NativeApi::RefObject object) noexcept :
            NativeApi::RefObject {std::move(object)}
        {
        }
    };

    constexpr auto NativeTypeName(NativeApi::Detail::TypeTag<SdkProbeCounter> /*tag*/) noexcept -> std::string_view
    {
        return "NativeTestCounter";
    }

    // Library views of the test script RefTypes as the generator writes them: fields in registrar order
    struct SdkProbePoint
    {
        int32_t X {};
        int32_t Y {};

        friend auto operator==(const SdkProbePoint& left, const SdkProbePoint& right) -> bool = default;
    };

    inline void EncodeValue(NativeApi::Detail::Writer& writer, const SdkProbePoint& value)
    {
        NativeApi::Detail::Encode(writer, value.X);
        NativeApi::Detail::Encode(writer, value.Y);
    }

    inline void DecodeValue(NativeApi::Detail::Reader& reader, SdkProbePoint& value)
    {
        NativeApi::Detail::Decode(reader, value.X);
        NativeApi::Detail::Decode(reader, value.Y);
    }

    constexpr auto NativeTypeName(NativeApi::Detail::TypeTag<SdkProbePoint> /*tag*/) noexcept -> std::string_view
    {
        return "NativeTestPoint";
    }

    struct SdkProbeRecord
    {
        int32_t Count {};
        std::string Label {};
        std::vector<NativeApi::HString> Tags {};
        SdkProbeKind Kind {};
        SdkProbePoint Origin {};
        std::vector<SdkProbePoint> Path {};

        friend auto operator==(const SdkProbeRecord& left, const SdkProbeRecord& right) -> bool = default;
    };

    inline void EncodeValue(NativeApi::Detail::Writer& writer, const SdkProbeRecord& value)
    {
        NativeApi::Detail::Encode(writer, value.Count);
        NativeApi::Detail::Encode(writer, value.Label);
        NativeApi::Detail::Encode(writer, value.Tags);
        NativeApi::Detail::Encode(writer, value.Kind);
        NativeApi::Detail::Encode(writer, value.Origin);
        NativeApi::Detail::Encode(writer, value.Path);
    }

    inline void DecodeValue(NativeApi::Detail::Reader& reader, SdkProbeRecord& value)
    {
        NativeApi::Detail::Decode(reader, value.Count);
        NativeApi::Detail::Decode(reader, value.Label);
        NativeApi::Detail::Decode(reader, value.Tags);
        NativeApi::Detail::Decode(reader, value.Kind);
        NativeApi::Detail::Decode(reader, value.Origin);
        NativeApi::Detail::Decode(reader, value.Path);
    }

    constexpr auto NativeTypeName(NativeApi::Detail::TypeTag<SdkProbeRecord> /*tag*/) noexcept -> std::string_view
    {
        return "NativeTestRecord";
    }

    // Library views of the engine types in a request for ownership as the generator writes them
    enum class SdkOwnershipResult : int32_t
    {
        None = 0,
        Granted = 1,
        AlreadyLoaded = 2,
        OtherNode = 3,
        NotFound = 4,
    };

    constexpr auto NativeTypeName(NativeApi::Detail::TypeTag<SdkOwnershipResult> /*tag*/) noexcept -> std::string_view
    {
        return "OwnershipResult";
    }

    struct SdkIdent
    {
        int64_t Value {};
    };

    inline void EncodeValue(NativeApi::Detail::Writer& writer, const SdkIdent& value)
    {
        NativeApi::Detail::Encode(writer, value.Value);
    }

    inline void DecodeValue(NativeApi::Detail::Reader& reader, SdkIdent& value)
    {
        NativeApi::Detail::Decode(reader, value.Value);
    }

    constexpr auto NativeTypeName(NativeApi::Detail::TypeTag<SdkIdent> /*tag*/) noexcept -> std::string_view
    {
        return "ident";
    }
}

FO_BEGIN_NAMESPACE

namespace NativeScriptingTests
{
    using ::NativeScriptingTests::SdkIdent;
    using ::NativeScriptingTests::SdkOwnershipResult;
    using ::NativeScriptingTests::SdkProbeKind;
    using ::NativeScriptingTests::SdkProbePoint;
    using ::NativeScriptingTests::SdkProbeRecord;

    // Server metadata covering every native boundary kind, script RefTypes nested in each other and remote calls,
    // one of them in a native module; the property Name meets Entity::GetName
    inline auto MakeMetadataResources() -> FileSystem
    {
        auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("NativeScriptingMetadata")};
        source->AddFile("Metadata.fometa-server",
            BakerTests::MakeMetadataBlob({
                {"NativeScript", {{"Server"}}},
                {"Enum", {{"NativeTestKind", "int16", "Small", "-2", "Large", "700"}}},
                {"Setting", {{"NativeTest.Magic", "int32"}}},
                {"Entity", {{"NativeTestMemento", "HasProtos"}}},
                {"EntityHolder", {{"Server", "Game", "NativeTestMemento", "Memento"}, {"Server", "Game", "NativeTestMemento", "SharedMemento", "Scope", "=", "NativeTestKeeper"}}},
                {"FixedType", {{"NativeTestWeather"}}},
                {"RefType", {{"NativeTestPoint", "X", "int32", "0", "Y", "int32", "0"}, {"NativeTestRecord", "Count", "int32", "0", "Label", "string", "0", "Tags", "hstring[]", "0", "Kind", "NativeTestKind", "0", "Origin", "NativeTestPoint", "0", "Path", "NativeTestPoint[]", "0"}}},
                {"Event", {{"Game", "OnNativeTestRef", "int32", "", "base", "string &", "", "label"}}},
                {"Property",
                    {
                        {"Critter", "Server", "int32", "NativeTestCounter", "Mutable"},
                        {"Critter", "Server", "string[]", "NativeTestLabels", "Mutable"},
                        {"Critter", "Server", "string", "Name", "Mutable"},
                        {"Critter", "Server", "bool", "NativeTestRole", "Component"},
                        {"Critter", "Server", "int32", "NativeTestRole.Level", "Mutable"},
                        {"Game", "Server", "int32", "NativeTestScore", "Mutable"},
                        {"Game", "Server", "hstring", "NativeTestTag", "Mutable"},
                        {"Game", "Server", "bool", "NativeTestFlag", "Mutable"},
                        {"Game", "Server", "string", "NativeTestNote", "Mutable"},
                        {"Game", "Server", "int32", "NativeTestDoubled", "Virtual"},
                        {"NativeTestMemento", "Server", "int32", "NativeTestValue", "Mutable"},
                        {"NativeTestWeather", "Common", "int32", "NativeTestWind"},
                        {"Game", "Server", "NativeTestRecord", "NativeTestRecord", "Mutable"},
                        {"Game", "Server", "NativeTestRecord[]", "NativeTestRecords", "Mutable"},
                        {"Game", "Server", "int32", "NativeTestStage", "Mutable", "Scope", "=", "NativeTestKeeper"},
                        {"Game", "Server", "string", "NativeTestNews", "Mutable", "Scope", "=", "NativeTestKeeper"},
                        {"Game", "Server", "bool", "NativeTestTrade", "Component", "Scope", "=", "NativeTestKeeper"},
                        {"Game", "Server", "int32", "NativeTestOwn", "Mutable", "Scope", "=", "Node"},
                    }},
                {"RemoteCall",
                    {
                        {"NativeTestNotify", "Test", "Out", "int32", "", "target", "0"},
                        {"NativeTestReport", "Test", "In", "NativeTestKind", "", "caller", "0"},
                        {"NativeTestDeclared", "Test_NativeProbe.cppm", "In", "int32", "", "value", "0"},
                        {"NativeTestRecordCall", "Test", "In", "NativeTestRecord", "", "record", "0", "NativeTestPoint[]", "", "path", "0", "int32=>NativeTestPoint", "", "marks", "0"},
                    }},
            }));

        FileSystem resources {};
        resources.AddCustomSource(std::move(source));
        return resources;
    }

    inline auto FindManifestProperty(const NativeScriptManifest& manifest, string_view owner, string_view name) -> nptr<const NativeScriptManifestProperty>
    {
        auto it {std::ranges::find_if(manifest.Properties, [&](const NativeScriptManifestProperty& prop) { return prop.Owner == owner && prop.Name == name; })};
        return it != manifest.Properties.end() ? nptr<const NativeScriptManifestProperty> {&*it} : nullptr;
    }

    // Library state of the in-process probe module, kept apart from the engine so the boundary is the only link
    struct SdkProbe
    {
        std::vector<std::string> Log {};
        FONativeScriptFunc LateInitFunc {};
        FONativeScriptFunc KeptFunc {};
        FONativeScriptFunc DropKeptFunc {};
        int32_t DeclaredCallId {-1};
        bool ThrowOnInit {};
        bool BindDeclaredCall {};
        bool ShutdownCalled {};
        bool StateReleased {};
    };

    inline auto GetSdkProbe() -> SdkProbe&
    {
        static SdkProbe probe {};
        return probe;
    }

    // Per-engine module state the probe keeps through the context; its release is what the test observes
    class SdkProbeState final
    {
    public:
        SdkProbeState() = default;
        SdkProbeState(const SdkProbeState&) = delete;
        SdkProbeState(SdkProbeState&&) noexcept = delete;
        auto operator=(const SdkProbeState&) = delete;
        auto operator=(SdkProbeState&&) noexcept = delete;
        ~SdkProbeState() { GetSdkProbe().StateReleased = true; }

        [[nodiscard]] auto GetRequests() const noexcept -> int32_t { return _requests; }

        void Request() noexcept { _requests++; }
        void Keep(NativeApi::ScriptFunc<void()> func) noexcept { _kept = std::move(func); }

    private:
        int32_t _requests {};
        NativeApi::ScriptFunc<void()> _kept {};
    };

    // Script RefType values the library side received, and the functions it made for them
    struct ValueRefProbe
    {
        std::vector<SdkProbeRecord> Records {};
        std::vector<SdkProbePoint> Path {};
        std::map<int32_t, SdkProbePoint> Marks {};
        int32_t Calls {};
    };

    inline auto GetValueRefProbe() -> ValueRefProbe&
    {
        static ValueRefProbe probe {};
        return probe;
    }

    struct ValueRefFuncState
    {
        NativeApi::ScriptFunc<int32_t(SdkProbeRecord, std::vector<SdkProbeRecord>, std::map<int32_t, SdkProbeRecord>)> Records {};
    };

    // Functions the release probe keeps in its module state until the engine asks it to drop one
    struct FuncReleaseState
    {
        NativeApi::ScriptFunc<void()> Kept {};
        NativeApi::ScriptFunc<void()> DropKept {};
    };

    // Logs when the library context of a script function goes away with the captures holding it
    class ReleaseMarker final
    {
    public:
        explicit ReleaseMarker(std::string name) :
            _name {std::move(name)}
        {
        }

        ReleaseMarker(const ReleaseMarker&) = delete;
        ReleaseMarker(ReleaseMarker&&) noexcept = delete;
        auto operator=(const ReleaseMarker&) = delete;
        auto operator=(ReleaseMarker&&) noexcept = delete;
        ~ReleaseMarker() { GetSdkProbe().Log.emplace_back("released " + _name); }

    private:
        std::string _name;
    };

    // Generated members name remote calls by manifest identifier; the probe reaches them the same way
    class RemoteCallProbeContext final : public NativeApi::Detail::ContextBase
    {
    public:
        using ContextBase::AcquireGlobalEntity;
        using ContextBase::BindHook;
        using ContextBase::BindRemoteCall;
        using ContextBase::ContextBase;
    };

    // What the hook probe library does inside its item visibility hook
    struct HookProbe
    {
        int32_t ScoreId {-1};
        int32_t DeclaredCallId {-1};
        bool ClaimTwice {};
        bool WriteInHook {};
        bool ThrowInHook {};
    };

    inline auto GetHookProbe() -> HookProbe&
    {
        static HookProbe probe {};
        return probe;
    }

    // The item visibility hook answers the plain score of its observer plus the first value slot
    inline auto RunItemVisibilityProbe(NativeApi::Detail::InstanceState* instance, const FONativeHookArgs& args) -> int64_t
    {
        HookProbe& probe {GetHookProbe()};
        NativeApi::Detail::LentEntity<NativeApi::Entity> observer {instance, args.Entities[1]};

        if (probe.WriteInHook) {
            NativeApi::Detail::SetPlainProperty<int32_t>(observer.Get(), probe.ScoreId, 1);
        }
        if (probe.ThrowInHook) {
            throw NativeApi::ScriptError("Probe hook refused");
        }

        return NativeApi::Detail::GetPlainProperty<int32_t>(observer.Get(), probe.ScoreId) + args.Values[0];
    }

    inline auto InitHookProbe(const FONativeScriptHostApi* host, void** instance, FONativeSink* error) noexcept -> int32_t
    {
        return NativeApi::Detail::InitInstance<RemoteCallProbeContext>(host, instance, error, [](RemoteCallProbeContext& context) {
            // The remote call of the probe module must have its handler for the library to start
            context.BindRemoteCall<int32_t>(GetHookProbe().DeclaredCallId, [](const NativeApi::Entity& caller, int32_t value) { ignore_unused(caller, value); });
            context.BindHook(FO_NATIVE_HOOK_SERVER_ITEM_VISIBILITY, &RunItemVisibilityProbe);

            if (GetHookProbe().ClaimTwice) {
                context.BindHook(FO_NATIVE_HOOK_SERVER_ITEM_VISIBILITY, &RunItemVisibilityProbe);
            }
        });
    }

    inline auto RunEmptyHook(void* context, const FONativeHookArgs* args, int64_t* result, FONativeSink* error) noexcept -> int32_t
    {
        ignore_unused(context, args, error);
        *result = 0;
        return FO_NATIVE_SCRIPT_OK;
    }

    inline auto RunSdkProbe(NativeApi::Detail::ContextBase& context) -> void
    {
        SdkProbe& probe {GetSdkProbe()};

        if (probe.ThrowOnInit) {
            throw NativeApi::ScriptError("Probe init refused");
        }

        context.Log("Native script probe started");

        NativeApi::HString hashed {context.Hash("NativeProbe::Name")};
        probe.Log.emplace_back(context.ResolveHash(hashed));

        // Every collection kind and an enum travel through the engine and back into the library
        auto sum_func {context.MakeGlobalScriptFunc("NativeProbe::Sum", [](std::vector<int32_t> values, std::map<std::string, int32_t> extra, SdkProbeKind kind) -> int32_t {
            int32_t sum {static_cast<int32_t>(kind)};

            for (int32_t value : values) {
                sum += value;
            }
            for (const auto& entry : extra) {
                sum += entry.second;
            }

            return sum;
        })};

        auto found_func {context.FindScriptFunc<int32_t(std::vector<int32_t>, std::map<std::string, int32_t>, SdkProbeKind)>("NativeProbe::Sum")};
        int32_t sum {found_func({1, 2, 3}, {{"a", 10}, {"b", 20}}, SdkProbeKind::Large)};
        probe.Log.emplace_back(std::to_string(sum));
        probe.Log.emplace_back(std::to_string(sum_func({}, {}, SdkProbeKind::Small)));

        auto join_func {context.MakeScriptFunc("NativeProbe::Join", [](std::vector<std::string> parts, NativeApi::HString separator) -> std::string {
            std::string result {};

            for (const std::string& part : parts) {
                result += part;
                result += std::to_string(separator.GetHash() != 0 ? 1 : 0);
            }

            return result;
        })};

        probe.Log.emplace_back(join_func({"x", "y"}, hashed));

        // Hashed containers key a hashed string the way its equality compares it
        std::unordered_set<NativeApi::HString> keys {hashed, hashed, NativeApi::HString {}};
        probe.Log.emplace_back(std::to_string(keys.size()));

        // A failure inside a library callback reaches the caller as a script error with the library message
        auto failing_func {context.MakeScriptFunc("NativeProbe::Fail", [](int32_t value) -> int32_t {
            if (value > 0) {
                throw NativeApi::ScriptError(std::string("Probe callback refused ") + std::to_string(value));
            }

            return value;
        })};

        try {
            (void)failing_func(7);
            probe.Log.emplace_back("no error");
        }
        catch (const NativeApi::ScriptError& ex) {
            probe.Log.emplace_back(std::string("error: ") + ex.what());
        }

        // Every request of one engine reaches the same state object
        context.GetModuleState<SdkProbeState>().Request();
        context.GetModuleState<SdkProbeState>().Request();
        probe.Log.emplace_back(std::to_string(context.GetModuleState<SdkProbeState>().GetRequests()));

        // Module initializers run around the engine ones once the engine initializes its modules; one with
        // arguments or a result is refused
        context.AddInitFunc("NativeProbe::LateInit", 1, [] { GetSdkProbe().Log.emplace_back("init 1"); });
        context.AddInitFunc("NativeProbe::EarlyInit", -1, [] { GetSdkProbe().Log.emplace_back("init -1"); });

        const FONativeScriptHostApi* host {context.GetHost()};
        probe.Log.emplace_back(std::to_string(host->AddInitFunc(host->Host, sum_func.GetHandle(), 0)));

        NativeApi::ScriptFunc<void()> late_init {context.MakeScriptFunc("NativeProbe::Unused", [] { })};
        probe.LateInitFunc = late_init.GetHandle();
        context.GetModuleState<SdkProbeState>().Keep(std::move(late_init));
    }

    template<size_t StructSize = sizeof(FONativeScriptModuleInfo), uint32_t AbiVersion = FO_NATIVE_SCRIPT_ABI_VERSION>
    inline auto GetStaticProbeModuleInfo() -> const FONativeScriptModuleInfo*
    {
        static const FONativeScriptModuleInfo module_info {
            .StructSize = numeric_cast<uint32_t>(StructSize),
            .AbiVersion = AbiVersion,
            .CompatibilityVersion = FO_COMPATIBILITY_VERSION,
            .MetadataVersion = "NativeProbeBake",
            .Role = "Client",
            .ManifestHash = 0,
            .Init = nullptr,
            .Shutdown = nullptr,
        };

        return &module_info;
    }

    inline auto InitSdkProbe(const FONativeScriptHostApi* host, void** instance, FONativeSink* error) noexcept -> int32_t
    {
        return NativeApi::Detail::InitInstance<NativeApi::Detail::ContextBase>(host, instance, error, [](NativeApi::Detail::ContextBase& context) { RunSdkProbe(context); });
    }

    // A server engine over the test metadata: remote-call handlers live on BaseEngine, which the baker engines lack
    class RemoteCallTestEngine final : public BaseEngine
    {
    public:
        RemoteCallTestEngine(ptr<GlobalSettings> settings, const FileSystem& resources) :
            BaseEngine(settings, FileSystem {}, [this, &resources] { RegisterServerStubMetadata(this, &resources); })
        {
        }
    };

    class NativeTestCounter;

    // Engine side of the test RefType: live objects and the one the engine keeps
    struct CounterProbe
    {
        int32_t Alive {};
        refcount_nptr<NativeTestCounter> Kept {};
    };

    inline auto GetCounterProbe() -> CounterProbe&
    {
        static CounterProbe probe {};
        return probe;
    }

    class NativeTestCounter final : public refcounted<NativeTestCounter>
    {
    public:
        NativeTestCounter() noexcept { GetCounterProbe().Alive++; }
        NativeTestCounter(const NativeTestCounter&) = delete;
        NativeTestCounter(NativeTestCounter&&) noexcept = delete;
        auto operator=(const NativeTestCounter&) = delete;
        auto operator=(NativeTestCounter&&) noexcept = delete;
        ~NativeTestCounter() { GetCounterProbe().Alive--; }

        [[nodiscard]] auto GetValue() const noexcept -> int32_t { return _value; }
        void SetValue(int32_t value) noexcept { _value = value; }

    private:
        int32_t _value {};
    };

    inline auto ReadCounter(const FuncCallData& call) -> ptr<NativeTestCounter>
    {
        nptr<NativeTestCounter> counter {NativeDataProvider::ReadTypedHandleSlot<NativeTestCounter>(call.ArgsData[0])};
        FO_VERIFY_AND_THROW(counter, "Test counter is null");
        return counter.as_ptr();
    }

    // The engine RefType NativeTestCounter with a factory, a Value field and an Add method; the game keeps one
    // counter through NativeTestKeepCounter and hands it out borrowed through NativeTestKeptCounter
    inline void RegisterCounterRefType(ptr<EngineMetadata> meta)
    {
        meta->RegisterRefType("NativeTestCounter");

        ComplexTypeDesc counter_type {meta->ResolveComplexType("NativeTestCounter")};
        ComplexTypeDesc int_type {meta->ResolveComplexType("int32")};

        meta->RegisterRefTypeMethods("NativeTestCounter",
            {
                MethodDesc {.Name = "__AddRef", .Call = [](FuncCallData& call) { ReadCounter(call)->addref(); }},
                MethodDesc {.Name = "__Release", .Call = [](FuncCallData& call) { ReadCounter(call)->release(); }},
                MethodDesc {.Name = "__Factory", .Ret = counter_type, .Call = [](FuncCallData& call) { NativeDataProvider::WriteTypedHandleSlot<NativeTestCounter>(call.RetData.as_ptr(), safe_alloc::make_refcounted<NativeTestCounter>().release_ownership()); }},
                MethodDesc {.Name = "Value", .Ret = int_type, .Call = [](FuncCallData& call) { *call.RetData.as_ptr().reinterpret_as<int32_t>() = ReadCounter(call)->GetValue(); }, .Getter = true},
                MethodDesc {.Name = "Value", .Args = {ArgDesc {.Name = "value", .Type = int_type}}, .Call = [](FuncCallData& call) { ReadCounter(call)->SetValue(*call.ArgsData[1].reinterpret_as<int32_t>()); }, .Setter = true},
                MethodDesc {.Name = "Add",
                    .Args = {ArgDesc {.Name = "amount", .Type = int_type}},
                    .Ret = int_type,
                    .Call =
                        [](FuncCallData& call) {
                            ptr<NativeTestCounter> counter {ReadCounter(call)};
                            counter->SetValue(counter->GetValue() + *call.ArgsData[1].reinterpret_as<int32_t>());
                            *call.RetData.as_ptr().reinterpret_as<int32_t>() = counter->GetValue();
                        }},
            });

        meta->RegisterEntityMethod("Game", MethodDesc {.Name = "NativeTestKeepCounter", .Args = {ArgDesc {.Name = "counter", .Type = counter_type}}, .Call = [](FuncCallData& call) { GetCounterProbe().Kept = refcount_nptr<NativeTestCounter>::from_addref(NativeDataProvider::ReadTypedHandleSlot<NativeTestCounter>(call.ArgsData[1]).get()); }});
        meta->RegisterEntityMethod("Game", MethodDesc {.Name = "NativeTestKeptCounter", .Ret = counter_type, .Call = [](FuncCallData& call) { NativeDataProvider::WriteTypedHandleSlot<NativeTestCounter>(call.RetData.as_ptr(), GetCounterProbe().Kept.get()); }});
    }

    class RefTypeTestEngine final : public BaseEngine
    {
    public:
        RefTypeTestEngine(ptr<GlobalSettings> settings, const FileSystem& resources) :
            BaseEngine(settings, FileSystem {}, [this, &resources] {
                RegisterServerStubMetadata(this, &resources);
                RegisterCounterRefType(this);
            })
        {
        }
    };

    // Module state of the library function that keeps every counter it receives
    struct CounterSeenState
    {
        NativeApi::ScriptFunc<void(::NativeScriptingTests::SdkProbeCounter)> Func {};
        ::NativeScriptingTests::SdkProbeCounter Seen {};
    };

    // A server library whose module declares NativeTestDeclared and binds its handler only when the probe asks
    inline auto InitRemoteCallProbe(const FONativeScriptHostApi* host, void** instance, FONativeSink* error) noexcept -> int32_t
    {
        return NativeApi::Detail::InitInstance<RemoteCallProbeContext>(host, instance, error, [](RemoteCallProbeContext& context) {
            if (GetSdkProbe().BindDeclaredCall) {
                context.BindRemoteCall<int32_t>(GetSdkProbe().DeclaredCallId, [](const NativeApi::Entity& caller, int32_t value) {
                    ignore_unused(caller);
                    GetSdkProbe().Log.emplace_back(std::to_string(value));
                });
            }
        });
    }

    // Drops one function at once and keeps another until the engine calls DropKept
    inline auto InitFuncReleaseProbe(const FONativeScriptHostApi* host, void** instance, FONativeSink* error) noexcept -> int32_t
    {
        return NativeApi::Detail::InitInstance<NativeApi::Detail::ContextBase>(host, instance, error, [](NativeApi::Detail::ContextBase& context) {
            SdkProbe& probe {GetSdkProbe()};

            (void)context.MakeScriptFunc("NativeProbe::Dropped", [marker = safe_alloc::make_shared<ReleaseMarker>("dropped")] { ignore_unused(marker); });

            FuncReleaseState& state {context.GetModuleState<FuncReleaseState>()};
            state.Kept = context.MakeScriptFunc("NativeProbe::Kept", [marker = safe_alloc::make_shared<ReleaseMarker>("kept")] {
                ignore_unused(marker);
                GetSdkProbe().Log.emplace_back("kept called");
            });
            state.DropKept = context.MakeScriptFunc("NativeProbe::DropKept", [context] { context.GetModuleState<FuncReleaseState>().Kept = {}; });

            probe.KeptFunc = state.Kept.GetHandle();
            probe.DropKeptFunc = state.DropKept.GetHandle();
        });
    }

    inline void ShutdownSdkProbe(void* instance) noexcept
    {
        GetSdkProbe().ShutdownCalled = true;
        NativeApi::Detail::ShutdownInstance(instance);
    }

    // Library state without modules for tests that call the host table directly; shut down with the scope
    class DirectLibrary final
    {
    public:
        explicit DirectLibrary(ptr<const FONativeScriptHostApi> api, function<void(RemoteCallProbeContext&)> init = {})
        {
            int32_t status {NativeApi::Detail::InitInstance<RemoteCallProbeContext>(api.get(), &_instance, nullptr, [&init](RemoteCallProbeContext& context) {
                if (init) {
                    init(context);
                }
            })};
            FO_VERIFY_AND_THROW(status == FO_NATIVE_SCRIPT_OK, "Direct native library failed to initialize");
        }

        DirectLibrary(const DirectLibrary&) = delete;
        DirectLibrary(DirectLibrary&&) noexcept = delete;
        auto operator=(const DirectLibrary&) = delete;
        auto operator=(DirectLibrary&&) noexcept = delete;
        ~DirectLibrary() { NativeApi::Detail::ShutdownInstance(_instance); }

        [[nodiscard]] auto GetState() const -> ptr<NativeApi::Detail::InstanceState> { return static_cast<NativeApi::Detail::InstanceHandle*>(_instance)->State.get(); }

    private:
        void* _instance {};
    };

    inline auto GetResultName(SdkOwnershipResult result) -> string
    {
        switch (result) {
        case SdkOwnershipResult::None:
            return "None";
        case SdkOwnershipResult::Granted:
            return "Granted";
        case SdkOwnershipResult::AlreadyLoaded:
            return "AlreadyLoaded";
        case SdkOwnershipResult::OtherNode:
            return "OtherNode";
        case SdkOwnershipResult::NotFound:
            return "NotFound";
        }

        return strex("Value {}", static_cast<int32_t>(result)).str();
    }

    // The module of a library that a test writes itself
    inline auto GetLibraryBody() -> function<void(RemoteCallProbeContext&)>&
    {
        static function<void(RemoteCallProbeContext&)> body {};
        return body;
    }

    inline auto InitLibraryBody(const FONativeScriptHostApi* host, void** instance, FONativeSink* error) noexcept -> int32_t
    {
        return NativeApi::Detail::InitInstance<RemoteCallProbeContext>(host, instance, error, [](RemoteCallProbeContext& context) { GetLibraryBody()(context); });
    }

    inline auto MakeProbeModuleInfo(const NativeScriptManifest& manifest) -> FONativeScriptModuleInfo
    {
        return FONativeScriptModuleInfo {
            .StructSize = numeric_cast<uint32_t>(sizeof(FONativeScriptModuleInfo)),
            .AbiVersion = FO_NATIVE_SCRIPT_ABI_VERSION,
            .CompatibilityVersion = FO_COMPATIBILITY_VERSION,
            .MetadataVersion = manifest.MetadataVersion.c_str(),
            .Role = manifest.Role.c_str(),
            .ManifestHash = manifest.Hash,
            .Init = &InitSdkProbe,
            .Shutdown = &ShutdownSdkProbe,
        };
    }
}

TEST_CASE("NativeScriptManifest", "[native][scripting]")
{
    FileSystem resources {NativeScriptingTests::MakeMetadataResources()};
    BakerServerEngine engine {resources};

    SECTION("Equal metadata gives an equal manifest and every role its own hash")
    {
        NativeScriptManifest first {BuildNativeScriptManifest(engine, "Server")};
        NativeScriptManifest second {BuildNativeScriptManifest(engine, "Server")};
        NativeScriptManifest baker {BuildNativeScriptManifest(engine, "Baker")};

        CHECK(first.Hash == second.Hash);
        CHECK(first.Properties.size() == second.Properties.size());
        CHECK(first.Hash != baker.Hash);

        for (size_t i {0}; i < first.Properties.size(); i++) {
            CHECK(first.Properties[i].Id == numeric_cast<int32_t>(i));
        }
    }

    SECTION("Script declarations join the manifest")
    {
        NativeScriptManifest manifest {BuildNativeScriptManifest(engine, "Server")};

        CHECK(std::ranges::find(manifest.Enums, "NativeTestKind") != manifest.Enums.end());
        CHECK(NativeScriptingTests::FindManifestProperty(manifest, "Critter", "NativeTestCounter"));
        CHECK(NativeScriptingTests::FindManifestProperty(manifest, "Critter", "NativeTestLabels"));

        // A component marker joins as a read-only flag, its members as ordinary properties
        nptr<const NativeScriptManifestProperty> component {NativeScriptingTests::FindManifestProperty(manifest, "Critter", "NativeTestRole")};
        REQUIRE(component);
        CHECK(component->IsComponent);
        CHECK_FALSE(component->Writable);

        nptr<const NativeScriptManifestProperty> component_member {NativeScriptingTests::FindManifestProperty(manifest, "Critter", "NativeTestRole.Level")};
        REQUIRE(component_member);
        CHECK_FALSE(component_member->IsComponent);
        CHECK(component_member->Writable);

        // Script and engine settings alike are configuration the library reads but never writes
        auto setting {std::ranges::find_if(manifest.Settings, [](const NativeScriptManifestSetting& entry) { return entry.Name == "NativeTest.Magic"; })};
        REQUIRE(setting != manifest.Settings.end());
        CHECK(setting->TypeName == "int32");

        auto engine_setting {std::ranges::find_if(manifest.Settings, [](const NativeScriptManifestSetting& entry) { return entry.Name == "Common.GameName"; })};
        CHECK(engine_setting != manifest.Settings.end());

        // An event with a mutable argument joins, as its handlers write the value back
        CHECK(std::ranges::any_of(manifest.Events, [](const NativeScriptManifestEvent& entry) { return entry.Event->Name == "OnNativeTestRef"; }));

        // Engine RefTypes join with their methods, apart from reference counting
        auto time_event_context {std::ranges::find(manifest.RefTypes, string {"TimeEventContext"}, &NativeScriptManifestRefType::Name)};
        REQUIRE(time_event_context != manifest.RefTypes.end());
        CHECK_FALSE(time_event_context->Factory);
        CHECK(std::ranges::any_of(manifest.Methods, [](const NativeScriptManifestMethod& entry) { return entry.OnRefType && entry.Owner == "TimeEventContext" && entry.Method->Name == "GetId"; }));
        CHECK_FALSE(std::ranges::any_of(manifest.Methods, [](const NativeScriptManifestMethod& entry) { return entry.Method->Name.starts_with("__"); }));
    }

    SECTION("Fixed types follow the entity types, holder entries keep their target and engine links stay read-only")
    {
        NativeScriptManifest manifest {BuildNativeScriptManifest(engine, "Server")};

        for (size_t i {0}; i < manifest.Entities.size(); i++) {
            CHECK(manifest.Entities[i].Id == numeric_cast<int32_t>(i));
        }

        auto weather {std::ranges::find(manifest.Entities, "NativeTestWeather", &NativeScriptManifestEntity::Name)};
        REQUIRE(weather != manifest.Entities.end());
        CHECK(weather->IsFixedType);
        CHECK(weather->HasProtos);
        CHECK(std::ranges::all_of(manifest.Entities.begin(), weather, [](const NativeScriptManifestEntity& entity) { return !entity.IsFixedType; }));

        nptr<const NativeScriptManifestProperty> wind {NativeScriptingTests::FindManifestProperty(manifest, "NativeTestWeather", "NativeTestWind")};
        REQUIRE(wind);
        CHECK_FALSE(wind->Writable);

        auto memento {std::ranges::find(manifest.HolderEntries, "Memento", &NativeScriptManifestHolderEntry::Name)};
        REQUIRE(memento != manifest.HolderEntries.end());
        CHECK(memento->Owner == "Game");
        CHECK(memento->Target == "NativeTestMemento");

        // The engine keeps the identifiers of a holder entry and the holder link of a custom entity itself
        nptr<const NativeScriptManifestProperty> memento_ids {NativeScriptingTests::FindManifestProperty(manifest, "Game", "MementoIds")};
        REQUIRE(memento_ids);
        CHECK_FALSE(memento_ids->Writable);

        nptr<const NativeScriptManifestProperty> holder_id {NativeScriptingTests::FindManifestProperty(manifest, "NativeTestMemento", "CustomHolderId")};
        REQUIRE(holder_id);
        CHECK_FALSE(holder_id->Writable);
    }

    SECTION("The baker role sees only enums and value types")
    {
        NativeScriptManifest manifest {BuildNativeScriptManifest(engine, "Baker")};

        CHECK(manifest.Entities.empty());
        CHECK(manifest.Properties.empty());
        CHECK(manifest.Methods.empty());
        CHECK(manifest.Settings.empty());
        CHECK(std::ranges::find(manifest.Enums, "NativeTestKind") != manifest.Enums.end());
    }
}

TEST_CASE("NativeScriptGenerator", "[native][scripting]")
{
    FileSystem resources {NativeScriptingTests::MakeMetadataResources()};
    BakerServerEngine engine {resources};
    NativeScriptManifest manifest {BuildNativeScriptManifest(engine, "Server")};

    SECTION("The API module mirrors the metadata of its role")
    {
        string api {GenerateNativeScriptApi(engine, manifest)};

        CHECK(api == GenerateNativeScriptApi(engine, manifest));
        CHECK(api.find("export module NativeApi;") != string::npos);
        CHECK(api.find("enum class NativeTestKind : int16_t") != string::npos);
        CHECK(api.find("class Critter : public Entity") != string::npos);
        CHECK(api.find("GetNativeTestCounter() const -> int32_t") != string::npos);
        CHECK(api.find("SetNativeTestLabels(const std::vector<std::string>& value) const") != string::npos);
        CHECK(api.find("Get_NativeTest_Magic() const -> int32_t") != string::npos);
        CHECK(api.find("Detail::GetSetting<int32_t>(_instance, ") != string::npos);

        // A plain scalar takes the raw path, a collection the encoded one, and remote calls go by manifest identifier
        CHECK(api.find("return Detail::GetPlainProperty<int32_t>(*this, ") != string::npos);
        CHECK(api.find("Detail::SetPlainProperty(*this, ") != string::npos);
        CHECK(api.find("return Detail::GetProperty<std::vector<std::string>>(*this, ") != string::npos);

        auto declared {std::ranges::find_if(manifest.RemoteCalls, [](const NativeScriptManifestRemoteCall& call) { return call.Name == "NativeTestDeclared"; })};
        REQUIRE(declared != manifest.RemoteCalls.end());
        CHECK(api.find(strex("BindRemoteCall<int32_t>({}, std::move(fn));", declared->Id).str()) != string::npos);
        CHECK(api.find("Set_NativeTest_Magic(") == string::npos);
        CHECK(api.find("Set_Common_GameName(") == string::npos);

        // The hooks of the role get typed setters over lent entities, and value types keep the engine layout
        CHECK(api.find("void SetCritterVisibilityHook(Fn fn) const") != string::npos);
        CHECK(api.find("void SetViewMapItemVisibilityHook(Fn fn) const") != string::npos);
        CHECK(api.find("Detail::LentEntity<Critter> observer {instance, args.Entities[1]};") != string::npos);
        CHECK(api.find("mpos hex {.x = static_cast<int16_t>(args.Values[0]), .y = static_cast<int16_t>(args.Values[1])};") != string::npos);
        CHECK(api.find("static_assert(sizeof(mpos) == 4);") != string::npos);

        // Getters form the upper information block and alone carry the attribute; free functions go without it
        size_t critter_pos {api.find("class Critter : public Entity")};
        size_t last_getter {std::max(api.find("[[nodiscard]] auto GetNativeTestCounter() const", critter_pos), api.find("[[nodiscard]] auto GetNativeTestLabels() const", critter_pos))};
        size_t first_setter {std::min(api.find("void SetNativeTestCounter(", critter_pos), api.find("void SetNativeTestLabels(", critter_pos))};
        CHECK(last_getter != string::npos);
        CHECK(last_getter < first_setter);
        CHECK(api.find("[[nodiscard]] constexpr") == string::npos);

        // Custom prototypes and fixed-type entries are found through the game, inner entities through their holder
        CHECK(api.find("[[nodiscard]] auto GetProtoNativeTestMemento(const NativeApi::HString& pid) const -> NativeApi::ProtoNativeTestMemento;") != string::npos);
        CHECK(api.find("[[nodiscard]] auto CheckNativeTestWeather(const NativeApi::HString& pid) const -> bool;") != string::npos);
        CHECK(api.find("[[nodiscard]] auto GetNativeTestWeathers() const -> std::vector<NativeApi::NativeTestWeather>;") != string::npos);
        CHECK(api.find("[[nodiscard]] auto GetNativeTestWind() const -> int32_t;") != string::npos);
        CHECK(api.find("SetNativeTestWind(") == string::npos);
        CHECK(api.find("[[nodiscard]] auto GetMementos() const -> std::vector<NativeApi::NativeTestMemento>;") != string::npos);
        CHECK(api.find("[[nodiscard]] auto GetMemento(const NativeApi::ident& id) const -> NativeApi::NativeTestMemento;") != string::npos);
        CHECK(api.find("auto AddMemento(const NativeApi::HString& pid) const -> NativeApi::NativeTestMemento;") != string::npos);
        CHECK(api.find("SetMementoIds(") == string::npos);

        // Property callbacks name a property by its tag, which tells a virtual and an engine property apart
        nptr<const NativeScriptManifestProperty> doubled {NativeScriptingTests::FindManifestProperty(manifest, "Game", "NativeTestDoubled")};
        nptr<const NativeScriptManifestProperty> hex {NativeScriptingTests::FindManifestProperty(manifest, "Critter", "Hex")};
        REQUIRE(doubled);
        REQUIRE(hex);
        CHECK(api.find(strex("using NativeTestDoubled = Detail::PropertyTag<Game, int32_t, {}, true, false>;", doubled->Id).str()) != string::npos);
        CHECK(api.find(strex("using Hex = Detail::PropertyTag<Critter, NativeApi::mpos, {}, false, true>;", hex->Id).str()) != string::npos);
        CHECK(api.find("using NativeTestRole_Level = Detail::PropertyTag<Critter, int32_t, ") != string::npos);
        CHECK(api.find("using NativeTestRole = ") == string::npos);
        CHECK(api.find("namespace NativeTestWeatherProps") == string::npos);

        // A mutable event argument is a reference that handlers change and the firing code reads back
        CHECK(api.find("[[nodiscard]] auto OnNativeTestRef() const -> GlobalEvent<int32_t, std::string&>;") != string::npos);

        // An engine RefType is a reference-counted object class whose methods call through its own entry
        CHECK(api.find("class TimeEventContext : public RefObject") != string::npos);
        CHECK(api.find("static constexpr int32_t RefTypeId {") != string::npos);
        CHECK(api.find("auto GetId() const -> uint32_t;") != string::npos);
        CHECK(api.find("Detail::CallRefObjectMethod<uint32_t>(*this, ") != string::npos);
        CHECK(api.find("NativeApi::TimeEventContext)>& func") != string::npos);

        // Declared argument names yield to the receiver parameter, and member signatures spell types qualified
        CHECK(api.find("void Send_NativeTestNotify(const Entity& target, const int32_t& target_) const;") != string::npos);
        CHECK(api.find("void SendToObservers_NativeTestNotify(const Critter& critter, const int32_t& target_) const;") != string::npos);
        CHECK(api.find(", FO_NATIVE_REMOTE_CALL_OBSERVERS, critter, target_);") != string::npos);
        CHECK(api.find("void Loopback_NativeTestReport(const Entity& caller, const NativeApi::NativeTestKind& caller_) const;") != string::npos);
        CHECK(api.find("class ModuleContext") != string::npos);
        CHECK(api.find(strex("ManifestHash {{0x{:016x}ULL}}", manifest.Hash).str()) != string::npos);
    }

    SECTION("Every manifest member gets a name in the API")
    {
        string api {GenerateNativeScriptApi(engine, manifest)};

        // A component marker reads as Has<Component>(), its members carry the component name
        CHECK(api.find("[[nodiscard]] auto HasNativeTestRole() const -> bool;") != string::npos);
        CHECK(api.find("SetNativeTestRole(") == string::npos);
        CHECK(api.find("[[nodiscard]] auto GetNativeTestRole_Level() const -> int32_t;") != string::npos);
        CHECK(api.find("void SetNativeTestRole_Level(const int32_t& value) const;") != string::npos);

        // A property accessor yields its name to an Entity member or an engine method and takes the Property suffix
        CHECK(api.find("[[nodiscard]] auto GetNameProperty() const -> std::string;") != string::npos);
        CHECK(api.find("void SetName(const std::string& value) const;") != string::npos);
        CHECK(api.find("auto SetDir(") != string::npos);

        // An engine property without the mutable flag changes through engine methods alone, as in Managed
        CHECK(api.find("SetDirProperty(") == string::npos);
        CHECK(api.find("void SetHex(const NativeApi::mpos& value) const;") == string::npos);
        CHECK(api.find("is not generated") == string::npos);
    }

    SECTION("A shared value names its role above each of its members")
    {
        string api {GenerateNativeScriptApi(engine, manifest)};
        constexpr string_view comment {"        // Shared value of the role NativeTestKeeper, available only on the node that holds it\n"};
        vector<string_view> members {
            "[[nodiscard]] auto GetNativeTestStage() const -> int32_t;",
            "void SetNativeTestStage(const int32_t& value) const;",
            "[[nodiscard]] auto GetNativeTestNews() const -> std::string;",
            "void SetNativeTestNews(const std::string& value) const;",
            "[[nodiscard]] auto HasNativeTestTrade() const -> bool;",
            "[[nodiscard]] auto GetSharedMementoIds() const -> std::vector<NativeApi::ident>;",
            "[[nodiscard]] auto HasSharedMementos() const -> bool;",
            "[[nodiscard]] auto GetSharedMementos() const -> std::vector<NativeApi::NativeTestMemento>;",
            "[[nodiscard]] auto GetSharedMemento(const NativeApi::ident& id) const -> NativeApi::NativeTestMemento;",
            "auto AddSharedMemento(const NativeApi::HString& pid) const -> NativeApi::NativeTestMemento;",
        };

        for (string_view member : members) {
            CAPTURE(member);
            CHECK(api.find(strex("{}        {}\n", comment, member).str()) != string::npos);
        }

        // Values of the node and values without a scope go without a comment
        CHECK(api.find("[[nodiscard]] auto GetNativeTestOwn() const -> int32_t;") != string::npos);

        size_t comments {};

        for (size_t pos {api.find("Shared value of the role")}; pos != string::npos; pos = api.find("Shared value of the role", pos + 1)) {
            comments++;
        }

        CHECK(comments == members.size());
    }

    SECTION("An enumeration of the engine is a result, a reference and an argument of a callback")
    {
        string api {GenerateNativeScriptApi(engine, manifest)};
        vector<string_view> parts {
            "    enum class OwnershipResult : int32_t\n    {\n        None = 0,\n        Granted = 1,\n        AlreadyLoaded = 2,\n        OtherNode = 3,\n        NotFound = 4,\n",
            "        auto ClaimRole(const std::string& role) const -> NativeApi::OwnershipResult;\n",
            "        auto LoadCritter(const NativeApi::ident& crId, const bool& forPlayer, NativeApi::OwnershipResult& result) const -> NativeApi::Critter;\n",
            "        auto LoadCritterAsync(const NativeApi::ident& crId, const bool& forPlayer, const NativeApi::ScriptFunc<void(NativeApi::ident, NativeApi::OwnershipResult)>& callback) const -> void;\n",
            "        auto ClaimRoleAsync(const std::string& role, const NativeApi::ScriptFunc<void(std::string, NativeApi::OwnershipResult)>& callback) const -> void;\n",
            "        [[nodiscard]] auto OnLocationStartupLoad() const -> GlobalEvent<NativeApi::ident, NativeApi::HString, bool&>;\n",
            ", crId, forPlayer, std::ref(result));\n",
        };

        for (string_view part : parts) {
            CAPTURE(part);
            CHECK(api.find(part) != string::npos);
        }
    }

    SECTION("A member the API can't name fails the generation")
    {
        nptr<const NativeScriptManifestProperty> counter {NativeScriptingTests::FindManifestProperty(manifest, "Critter", "NativeTestCounter")};
        REQUIRE(counter);

        NativeScriptManifest broken {manifest};
        broken.Properties.emplace_back(*counter);
        CHECK_THROWS_AS(GenerateNativeScriptApi(engine, broken), NativeScriptBakerException);
    }

    SECTION("Engine value types keep their arithmetic")
    {
        string api {GenerateNativeScriptApi(engine, manifest)};

        CHECK(api.find("friend constexpr auto operator+(const ipos& left, const ipos& right) noexcept -> ipos { return ipos {static_cast<int32_t>(left.x + right.x), static_cast<int32_t>(left.y + right.y)}; }") != string::npos);
        CHECK(api.find("friend constexpr auto operator*=(fsize& left, float right) noexcept -> fsize& { return left = left * right; }") != string::npos);
        CHECK(api.find("friend constexpr auto operator-(const nanotime& left, const nanotime& right) noexcept -> timespan") != string::npos);
        CHECK(api.find("return synctime {((left.value * 1000000) + right.value) / 1000000}; }") != string::npos);
        CHECK(api.find("constexpr auto ToTimespan(const std::chrono::duration<Rep, Period>& duration) noexcept -> timespan") != string::npos);

        // The time points reference a complete timespan; map coordinates stay without arithmetic
        CHECK(api.find("struct timespan\n") < api.find("struct nanotime\n"));
        CHECK(api.find("struct timespan\n") < api.find("struct synctime\n"));
        CHECK(api.find("operator+(const mpos& left") == string::npos);
    }

    SECTION("The entry runs the modules in the given order and names its build")
    {
        vector<NativeScriptModuleSource> modules {
            {.Path = "Project/Scripts/Shared.cppm", .ModuleName = "Shared", .InitName = "SharedInit"},
            {.Path = "Project/Scripts/Quests/Quests.cppm", .ModuleName = "Game.Quests", .InitName = "QuestsInit"},
        };
        string entry {GenerateNativeScriptEntry(manifest, modules)};

        CHECK(entry.find("import Shared;\nimport Game.Quests;") != string::npos);
        CHECK(entry.find("SharedInit(context);\n        QuestsInit(context);") != string::npos);
        CHECK(entry.find(strex("\"{}\"", FO_COMPATIBILITY_VERSION).str()) != string::npos);
        CHECK(entry.find(strex("\"{}\"", BakerTests::TEST_METADATA_VERSION).str()) != string::npos);
        CHECK(entry.find(strex("0x{:016x}ULL", manifest.Hash).str()) != string::npos);
        CHECK(entry.find("FONativeScriptGetModuleInfo_Server") != string::npos);

        // A role without modules still gets a library, and its unused context compiles warning-free
        string empty_entry {GenerateNativeScriptEntry(manifest, {})};

        CHECK(empty_entry.find("[](NativeApi::ModuleContext&) {\n    });") != string::npos);
        CHECK(entry.find("[](NativeApi::ModuleContext& context) {\n") != string::npos);

        map<string, vector<NativeScriptModuleSource>> role_modules {{"Server", modules}, {"Client", {modules.front()}}};
        string project {GenerateNativeScriptProject("NativeScripts", "Project/Build/GeneratedSource/NativeScripts", "Project", "Project/Engine/Sdk", role_modules)};

        CHECK(project.find("add_library(NativeScripts_Server ${FO_NATIVE_SCRIPT_LIBRARY_TYPE})") != string::npos);

        // Every path follows the source root, which defaults to the baked project and moves with an override
        CHECK(project.find("set(FO_NATIVE_SCRIPT_SOURCE_DIR \"${CMAKE_CURRENT_LIST_DIR}/../../..\")") != string::npos);
        CHECK(project.find("set(FO_NATIVE_SCRIPT_SDK_DIR \"${FO_NATIVE_SCRIPT_SOURCE_DIR}/Engine/Sdk\")") != string::npos);
        CHECK(project.find("\"${FO_NATIVE_SCRIPT_SOURCE_DIR}/Scripts\"\n") != string::npos);

        // CMake refuses nested base directories, so the parent folder covers the module below it
        CHECK(project.find("\"${FO_NATIVE_SCRIPT_SOURCE_DIR}/Scripts/Quests\"\n") == string::npos);
        CHECK(project.find("\"${FO_NATIVE_SCRIPT_SOURCE_DIR}/Scripts/Quests/Quests.cppm\"") != string::npos);
        CHECK(project.find("\"Project/") == string::npos);

        // The role macro selects the code of each role, as for AngelScript and Managed scripts
        CHECK(project.find("target_compile_definitions(NativeScripts_Server PRIVATE SERVER=1 ") != string::npos);
        CHECK(project.find("target_compile_definitions(NativeScripts_Client PRIVATE CLIENT=1 ") != string::npos);

        // A shared library carries the target that loads it in its name
        CHECK(project.find("OUTPUT_NAME \"NativeScripts.Server.${FO_NATIVE_SCRIPT_TARGET}\"") != string::npos);
        CHECK(project.find("set(FO_NATIVE_SCRIPT_TARGET \"Windows-${foNativeScriptArch}\")") != string::npos);
        CHECK(project.find("add_library(NativeScripts_Client ${FO_NATIVE_SCRIPT_LIBRARY_TYPE})") != string::npos);
        CHECK(project.find("option(FO_NATIVE_SCRIPT_STATIC") != string::npos);
        CHECK(project.find("COMPILE_WARNING_AS_ERROR ON") != string::npos);
        CHECK(project.find("target_compile_options(NativeScripts_Server PRIVATE /utf-8 /W4)") != string::npos);
        CHECK(project.find("target_compile_options(NativeScripts_Server PRIVATE -Wall -Wextra -Wconversion -Wno-sign-conversion -Wshadow)") != string::npos);
        CHECK(project.find("target_compile_options(NativeScripts_Server PRIVATE \"$<$<CXX_COMPILER_ID:GNU>:-Wno-maybe-uninitialized>\")") != string::npos);

        // Every configuration leaves the symbols that resolve the frames of a library shipped without them
        CHECK(project.find("target_compile_options(NativeScripts_Client PRIVATE \"$<$<CONFIG:Release,MinSizeRel>:/Zi>\")") != string::npos);
        CHECK(project.find("target_link_options(NativeScripts_Client PRIVATE \"$<$<CONFIG:Release,MinSizeRel>:/DEBUG;/OPT:REF;/OPT:ICF>\")") != string::npos);
        CHECK(project.find("target_link_options(NativeScripts_Server PRIVATE -Wl,--build-id -Wl,-Bsymbolic)") != string::npos);
    }

    SECTION("Module names come from the module declaration")
    {
        CHECK(ParseNativeScriptModuleName("module;\n#include <vector>\nexport module Game.Quests;\nimport NativeApi;\n") == optional<string> {"Game.Quests"});
        CHECK(ParseNativeScriptModuleName("  export   module Single ;") == optional<string> {"Single"});
        CHECK_FALSE(ParseNativeScriptModuleName("module Implementation;").has_value());
        CHECK_FALSE(ParseNativeScriptModuleName("export module Bad-Name;").has_value());
    }
}

TEST_CASE("NativeScriptLibrary", "[native][scripting]")
{
    FileSystem resources {NativeScriptingTests::MakeMetadataResources()};
    BakerServerEngine engine {resources};
    engine.MapScriptTypes(&engine);

    NativeScriptManifest manifest {BuildNativeScriptManifest(engine, "Baker")};
    FONativeScriptModuleInfo module_info {NativeScriptingTests::MakeProbeModuleInfo(manifest)};
    NativeScriptingTests::SdkProbe& probe {NativeScriptingTests::GetSdkProbe()};
    probe = {};

    SECTION("A compatible library runs through the host and shuts down with its backend")
    {
        {
            NativeScriptBackend backend {&engine, nullptr, manifest};
            backend.Start(module_info, "probe");

            REQUIRE(probe.Log.size() == 8);
            CHECK(probe.Log[0] == "NativeProbe::Name");
            CHECK(probe.Log[1] == "736");
            CHECK(probe.Log[2] == "-2");
            CHECK(probe.Log[3] == "x1y1");
            CHECK(probe.Log[4] == "2");
            CHECK(probe.Log[5].find("Probe callback refused 7") != std::string::npos);
            CHECK(probe.Log[6] == "2");
            CHECK(probe.Log[7] == std::to_string(FO_NATIVE_SCRIPT_ERROR));
            CHECK_FALSE(probe.ShutdownCalled);
            CHECK_FALSE(probe.StateReleased);

            // The library initializers take their places around an engine one of priority 0
            ScriptFuncDesc engine_init {};
            engine_init.Call = [&probe](FuncCallData& call) {
                ignore_unused(call);
                probe.Log.emplace_back("init 0");
            };

            engine.AddInitFunc(ScriptFunc<void> {&engine_init}, 0);
            engine.InitModules();

            REQUIRE(probe.Log.size() == 11);
            CHECK(probe.Log[8] == "init -1");
            CHECK(probe.Log[9] == "init 0");
            CHECK(probe.Log[10] == "init 1");

            // An initializer added later would never run, so the host refuses it
            ptr<const FONativeScriptHostApi> api {backend.GetHost()->GetApi()};
            CHECK(api->AddInitFunc(api->Host, probe.LateInitFunc, 0) == FO_NATIVE_SCRIPT_ERROR);
        }

        CHECK(probe.ShutdownCalled);
        CHECK(probe.StateReleased);
    }

    SECTION("One loaded library serves every engine with its own state")
    {
        BakerServerEngine other_engine {resources};
        other_engine.MapScriptTypes(&other_engine);

        NativeScriptBackend backend {&engine, nullptr, manifest};
        NativeScriptBackend other_backend {&other_engine, nullptr, BuildNativeScriptManifest(other_engine, "Baker")};
        backend.Start(module_info, "probe");
        other_backend.Start(module_info, "probe");

        // A recreated engine finds the library of the same content already loaded and starts a fresh state in it
        REQUIRE(probe.Log.size() == 16);
        CHECK(probe.Log[6] == "2");
        CHECK(probe.Log[14] == "2");
    }

    SECTION("A short module descriptor is refused before interpreting its fields")
    {
        module_info.StructSize = numeric_cast<uint32_t>(sizeof(uint32_t));

        NativeScriptBackend backend {&engine, nullptr, manifest};
        CHECK_THROWS_WITH(backend.Start(module_info, "probe"), Catch::Matchers::ContainsSubstring("module info is too small"));
        CHECK(probe.Log.empty());
    }

    SECTION("A library from another build or metadata is refused before it runs")
    {
        FONativeScriptModuleInfo other_abi {module_info};
        other_abi.AbiVersion = FO_NATIVE_SCRIPT_ABI_VERSION + 1;
        FONativeScriptModuleInfo other_version {module_info};
        other_version.CompatibilityVersion = "0000000000000000";
        FONativeScriptModuleInfo other_role {module_info};
        other_role.Role = "Server";
        FONativeScriptModuleInfo other_manifest {module_info};
        other_manifest.ManifestHash = manifest.Hash + 1;

        FONativeScriptModuleInfo other_bake {module_info};
        other_bake.MetadataVersion = "0000000000000000";

        for (const FONativeScriptModuleInfo& info : {other_abi, other_version, other_role, other_manifest, other_bake}) {
            NativeScriptBackend backend {&engine, nullptr, manifest};
            CHECK_THROWS_AS(backend.Start(info, "probe"), NativeScriptHostException);
        }

        CHECK(probe.Log.empty());
    }

    SECTION("An init failure reports the library message")
    {
        probe.ThrowOnInit = true;

        NativeScriptBackend backend {&engine, nullptr, manifest};
        CHECK_THROWS_WITH(backend.Start(module_info, "probe"), Catch::Matchers::ContainsSubstring("Probe init refused"));
    }

    SECTION("An incompatible linked library outdates the client even when the bake matches")
    {
        CHECK(IsNativeScriptLibraryOutdated(&NativeScriptingTests::GetStaticProbeModuleInfo<sizeof(uint32_t)>, "NativeProbeBake"));
        CHECK(IsNativeScriptLibraryOutdated(&NativeScriptingTests::GetStaticProbeModuleInfo<sizeof(FONativeScriptModuleInfo), FO_NATIVE_SCRIPT_ABI_VERSION + 1>, "NativeProbeBake"));
    }

    SECTION("A linked library from another bake outdates the client")
    {
        CHECK_FALSE(IsNativeScriptLibraryOutdated(&NativeScriptingTests::GetStaticProbeModuleInfo<>, "NativeProbeBake"));
        CHECK(IsNativeScriptLibraryOutdated(&NativeScriptingTests::GetStaticProbeModuleInfo<>, "OtherBake"));
        CHECK_FALSE(IsNativeScriptLibraryOutdated(nullptr, "OtherBake"));
    }
}

TEST_CASE("NativeScriptRemoteCallOwnership", "[native][scripting]")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    FileSystem resources {NativeScriptingTests::MakeMetadataResources()};
    NativeScriptingTests::RemoteCallTestEngine engine {&settings, resources};

    NativeScriptManifest manifest {BuildNativeScriptManifest(engine, "Server")};
    FONativeScriptModuleInfo module_info {NativeScriptingTests::MakeProbeModuleInfo(manifest)};
    module_info.Init = &NativeScriptingTests::InitRemoteCallProbe;
    NativeScriptingTests::SdkProbe& probe {NativeScriptingTests::GetSdkProbe()};
    probe = {};

    auto find_call {[&manifest](string_view name, bool inbound) -> int32_t {
        auto it {std::ranges::find_if(manifest.RemoteCalls, [&](const NativeScriptManifestRemoteCall& call) { return call.Name == name && call.Inbound == inbound; })};
        REQUIRE(it != manifest.RemoteCalls.end());
        CHECK(it->Id == numeric_cast<int32_t>(std::distance(manifest.RemoteCalls.begin(), it)));
        return it->Id;
    }};

    probe.DeclaredCallId = find_call("NativeTestDeclared", true);

    SECTION("A library that binds the call of its module receives it")
    {
        probe.BindDeclaredCall = true;

        NativeScriptBackend backend {&engine, nullptr, manifest};
        backend.Start(module_info, "probe");

        // A call declared in another script source keeps its own handler, so only the module call is required
        hstring declared {engine.Hashes.to_hashed_string("NativeTestDeclared")};
        CHECK(engine.HasRemoteCallHandler(declared));
        CHECK_FALSE(engine.HasRemoteCallHandler(engine.Hashes.to_hashed_string("NativeTestReport")));

        vector<uint8_t> data {};
        data_writer writer {data};
        writer.write<int32_t>(42);
        engine.HandleInboundRemoteCall(declared, nullptr, data);

        REQUIRE(probe.Log.size() == 1);
        CHECK(probe.Log[0] == "42");
    }

    SECTION("A call goes by its manifest identifier and only in its own direction")
    {
        probe.BindDeclaredCall = true;

        NativeScriptBackend backend {&engine, nullptr, manifest};
        backend.Start(module_info, "probe");

        ptr<const FONativeScriptHostApi> api {backend.GetHost()->GetApi()};
        int32_t value {7};
        FONativeBuffer args {.Data = reinterpret_cast<const uint8_t*>(&value), .Size = sizeof(value)};
        int32_t outbound {find_call("NativeTestNotify", false)};
        int32_t out_of_range {numeric_cast<int32_t>(manifest.RemoteCalls.size())};

        CHECK(api->LoopbackRemoteCall(api->Host, probe.DeclaredCallId, nullptr, args) == FO_NATIVE_SCRIPT_OK);
        REQUIRE(probe.Log.size() == 1);
        CHECK(probe.Log[0] == "7");

        CHECK(api->LoopbackRemoteCall(api->Host, outbound, nullptr, args) == FO_NATIVE_SCRIPT_ERROR);
        CHECK(api->SendRemoteCall(api->Host, probe.DeclaredCallId, nullptr, args, FO_NATIVE_REMOTE_CALL_OWNER) == FO_NATIVE_SCRIPT_ERROR);
        CHECK(api->SendRemoteCall(api->Host, outbound, nullptr, args, FO_NATIVE_REMOTE_CALL_OBSERVERS) == FO_NATIVE_SCRIPT_ERROR);
        CHECK(api->SendRemoteCall(api->Host, outbound, nullptr, args, 7) == FO_NATIVE_SCRIPT_ERROR);
        CHECK(api->LoopbackRemoteCall(api->Host, out_of_range, nullptr, args) == FO_NATIVE_SCRIPT_ERROR);
        CHECK(probe.Log.size() == 1);
    }

    SECTION("A library that leaves the call of its module unbound fails to start")
    {
        NativeScriptBackend backend {&engine, nullptr, manifest};
        CHECK_THROWS_WITH(backend.Start(module_info, "probe"), Catch::Matchers::ContainsSubstring("has no handler in the library"));
    }
}

TEST_CASE("NativeScriptHooks", "[native][scripting]")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    FileSystem resources {NativeScriptingTests::MakeMetadataResources()};
    NativeScriptingTests::RemoteCallTestEngine engine {&settings, resources};

    NativeScriptManifest manifest {BuildNativeScriptManifest(engine, "Server")};
    nptr<const NativeScriptManifestProperty> score {NativeScriptingTests::FindManifestProperty(manifest, "Game", "NativeTestScore")};
    REQUIRE(score);
    engine.GetPropertiesForEdit()->SetValue<int32_t>(score->Prop, 40);

    FONativeScriptModuleInfo module_info {NativeScriptingTests::MakeProbeModuleInfo(manifest)};
    module_info.Init = &NativeScriptingTests::InitHookProbe;
    NativeScriptingTests::HookProbe& probe {NativeScriptingTests::GetHookProbe()};
    probe = {};
    probe.ScoreId = score->Id;
    auto declared {std::ranges::find_if(manifest.RemoteCalls, [](const NativeScriptManifestRemoteCall& call) { return call.Name == "NativeTestDeclared" && call.Inbound; })};
    REQUIRE(declared != manifest.RemoteCalls.end());
    probe.DeclaredCallId = declared->Id;

    // The engine lends its entities to the call without a reference and passes hexes as plain values
    FONativeHookArgs args {};
    args.Entities[0] = MakeNativeScriptEntityHandle(&engine);
    args.Entities[1] = MakeNativeScriptEntityHandle(&engine);
    args.Values[0] = 2;

    SECTION("A library claims a hook of its role from its initializers and answers through it")
    {
        NativeScriptBackend backend {&engine, nullptr, manifest};
        backend.Start(module_info, "probe");

        const vector<shared_ptr<NativeScriptHook>>& hooks {backend.GetHost()->GetHooks()};
        REQUIRE(hooks.size() == FO_NATIVE_HOOK_COUNT);
        REQUIRE(hooks[FO_NATIVE_HOOK_SERVER_ITEM_VISIBILITY]);
        CHECK_FALSE(hooks[FO_NATIVE_HOOK_SERVER_CRITTER_VISIBILITY]);
        CHECK(hooks[FO_NATIVE_HOOK_SERVER_ITEM_VISIBILITY]->Invoke(args) == 42);

        // Hooks are claimed only while the library initializes
        ptr<const FONativeScriptHostApi> api {backend.GetHost()->GetApi()};
        CHECK(api->SetHook(api->Host, FO_NATIVE_HOOK_SERVER_CRITTER_VISIBILITY, &NativeScriptingTests::RunEmptyHook, nullptr, nullptr) == FO_NATIVE_SCRIPT_ERROR);
    }

    SECTION("A hook reads but never changes engine state, and its failure carries the library message")
    {
        NativeScriptBackend backend {&engine, nullptr, manifest};
        backend.Start(module_info, "probe");
        shared_ptr<NativeScriptHook> hook {backend.GetHost()->GetHooks()[FO_NATIVE_HOOK_SERVER_ITEM_VISIBILITY]};

        probe.WriteInHook = true;
        CHECK_THROWS_WITH(hook->Invoke(args), Catch::Matchers::ContainsSubstring("may only read engine state"));
        CHECK(engine.GetProperties()->GetValue<int32_t>(score->Prop) == 40);

        probe.WriteInHook = false;
        probe.ThrowInHook = true;
        CHECK_THROWS_WITH(hook->Invoke(args), Catch::Matchers::ContainsSubstring("Probe hook refused"));

        // Outside a hook the same write goes through
        probe.ThrowInHook = false;
        ptr<const FONativeScriptHostApi> api {backend.GetHost()->GetApi()};
        int32_t value {1};
        CHECK(api->SetPlainProperty(api->Host, args.Entities[1], score->Id, &value, sizeof(value)) == FO_NATIVE_SCRIPT_OK);
        CHECK(hook->Invoke(args) == 3);
    }

    SECTION("A hook has one owner, and a hook of another role or outside the catalog is refused")
    {
        probe.ClaimTwice = true;

        NativeScriptBackend backend {&engine, nullptr, manifest};
        CHECK_THROWS_WITH(backend.Start(module_info, "probe"), Catch::Matchers::ContainsSubstring("already"));

        NativeScriptManifest client_manifest {BuildNativeScriptManifest(engine, "Client")};
        NativeScriptHost client_host {&engine, &settings, client_manifest};
        ptr<const FONativeScriptHostApi> client_api {client_host.GetApi()};
        CHECK(client_api->SetHook(client_api->Host, FO_NATIVE_HOOK_SERVER_ITEM_VISIBILITY, &NativeScriptingTests::RunEmptyHook, nullptr, nullptr) == FO_NATIVE_SCRIPT_ERROR);
        CHECK(client_api->SetHook(client_api->Host, FO_NATIVE_HOOK_COUNT, &NativeScriptingTests::RunEmptyHook, nullptr, nullptr) == FO_NATIVE_SCRIPT_ERROR);
    }
}

TEST_CASE("NativeScriptGeometry", "[native][scripting]")
{
    // The library arithmetic matches the engine on every pair of a small grid, including odd and even columns
    for (int32_t x1 {0}; x1 < 6; x1++) {
        for (int32_t y1 {0}; y1 < 6; y1++) {
            for (int32_t x2 {0}; x2 < 6; x2++) {
                for (int32_t y2 {0}; y2 < 6; y2++) {
                    mpos from {numeric_cast<int16_t>(x1), numeric_cast<int16_t>(y1)};
                    mpos to {numeric_cast<int16_t>(x2), numeric_cast<int16_t>(y2)};

                    CHECK(NativeApi::Geometry::GetDistance(x1, y1, x2, y2) == GeometryHelper::GetDistance(from, to));

                    if (from != to) {
                        CHECK(NativeApi::Geometry::GetDirAngle(x1, y1, x2, y2) == GeometryHelper::GetDirAngle(from, to));
                    }
                }
            }
        }
    }

    CHECK(NativeApi::Geometry::GetDirAngleDiff(350.0f, 10.0f) == GeometryHelper::GetDirAngleDiff(350.0f, 10.0f));
    CHECK(NativeApi::Geometry::GetDirAngleDiff(0.0f, 180.0f) == GeometryHelper::GetDirAngleDiff(0.0f, 180.0f));
}

TEST_CASE("NativeScriptPlainProperty", "[native][scripting]")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    FileSystem resources {NativeScriptingTests::MakeMetadataResources()};
    NativeScriptingTests::RemoteCallTestEngine engine {&settings, resources};

    NativeScriptManifest manifest {BuildNativeScriptManifest(engine, "Server")};
    nptr<const NativeScriptManifestProperty> score {NativeScriptingTests::FindManifestProperty(manifest, "Game", "NativeTestScore")};
    nptr<const NativeScriptManifestProperty> tag {NativeScriptingTests::FindManifestProperty(manifest, "Game", "NativeTestTag")};
    nptr<const NativeScriptManifestProperty> flag {NativeScriptingTests::FindManifestProperty(manifest, "Game", "NativeTestFlag")};
    nptr<const NativeScriptManifestProperty> note {NativeScriptingTests::FindManifestProperty(manifest, "Game", "NativeTestNote")};
    REQUIRE(score);
    REQUIRE(tag);
    REQUIRE(flag);
    REQUIRE(note);

    // Numbers, flags and names cross as their stored bytes, a string keeps the encoded value
    CHECK(score->PlainSize == sizeof(int32_t));
    CHECK(tag->PlainSize == sizeof(hstring::hash_t));
    CHECK(flag->PlainSize == sizeof(bool));
    CHECK(note->PlainSize == 0);

    // The library side reaches the host through its table alone, as a loaded library does
    NativeScriptHost host {&engine, &settings, manifest};
    ptr<const FONativeScriptHostApi> api {host.GetApi()};
    NativeScriptingTests::DirectLibrary library {api};

    FONativeEntity handle {};
    REQUIRE(api->GetGlobalEntity(api->Host, &handle) == FO_NATIVE_SCRIPT_OK);
    NativeApi::Entity game {NativeApi::Detail::EntityAccess::Adopt(library.GetState().get(), handle)};

    SECTION("A plain scalar travels as its bytes and reads the same on the encoded path")
    {
        NativeApi::HString hashed {engine.Hashes.to_hashed_string("NativeProbe::Tag").as_hash()};

        NativeApi::Detail::SetPlainProperty<int32_t>(game, score->Id, 42);
        NativeApi::Detail::SetPlainProperty<NativeApi::HString>(game, tag->Id, hashed);
        NativeApi::Detail::SetPlainProperty<bool>(game, flag->Id, true);

        CHECK(NativeApi::Detail::GetPlainProperty<int32_t>(game, score->Id) == 42);
        CHECK(NativeApi::Detail::GetPlainProperty<NativeApi::HString>(game, tag->Id) == hashed);
        CHECK(NativeApi::Detail::GetPlainProperty<bool>(game, flag->Id));
        CHECK(NativeApi::Detail::GetProperty<int32_t>(game, score->Id) == 42);
        CHECK(engine.GetProperties()->GetValue<int32_t>(score->Prop) == 42);
    }

    SECTION("Several plain properties come in one call, packed in the requested order")
    {
        NativeApi::Detail::SetPlainProperty<int32_t>(game, score->Id, 42);
        NativeApi::Detail::SetPlainProperty<bool>(game, flag->Id, true);

        array<int32_t, 2> ids {flag->Id, score->Id};
        array<uint8_t, 5> data {};
        REQUIRE(api->GetPlainProperties(api->Host, handle, ids.data(), 2, data.data(), data.size()) == FO_NATIVE_SCRIPT_OK);
        CHECK(NativeApi::Detail::UnpackPlainValues<bool, int32_t>(data.data()) == std::tuple<bool, int32_t> {true, 42});

        // The packed size must match the properties, which must all be plain
        array<int32_t, 1> note_ids {note->Id};
        CHECK(api->GetPlainProperties(api->Host, handle, ids.data(), 2, data.data(), 4) == FO_NATIVE_SCRIPT_ERROR);
        CHECK(api->GetPlainProperties(api->Host, handle, note_ids.data(), 1, data.data(), data.size()) == FO_NATIVE_SCRIPT_ERROR);
    }

    SECTION("Another size, an encoded property or an unregistered name is refused")
    {
        int64_t wide {};
        CHECK(api->GetPlainProperty(api->Host, handle, score->Id, &wide, sizeof(wide)) == FO_NATIVE_SCRIPT_ERROR);
        CHECK_THROWS_WITH(NativeApi::Detail::GetPlainProperty<int32_t>(game, note->Id), Catch::Matchers::ContainsSubstring("not plain data"));
        CHECK_THROWS_WITH(NativeApi::Detail::SetPlainProperty<NativeApi::HString>(game, tag->Id, NativeApi::HString {0x5EED}), Catch::Matchers::ContainsSubstring("hash is not registered"));
        CHECK(NativeApi::Detail::GetPlainProperty<NativeApi::HString>(game, tag->Id).IsEmpty());
    }
}

TEST_CASE("NativeScriptProtosAndHolders", "[native][scripting]")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    FileSystem resources {NativeScriptingTests::MakeMetadataResources()};
    NativeScriptingTests::RemoteCallTestEngine engine {&settings, resources};

    NativeScriptManifest manifest {BuildNativeScriptManifest(engine, "Server")};
    auto weather {std::ranges::find(manifest.Entities, "NativeTestWeather", &NativeScriptManifestEntity::Name)};
    auto game_type {std::ranges::find(manifest.Entities, "Game", &NativeScriptManifestEntity::Name)};
    auto memento {std::ranges::find(manifest.HolderEntries, "Memento", &NativeScriptManifestHolderEntry::Name)};
    REQUIRE(weather != manifest.Entities.end());
    REQUIRE(game_type != manifest.Entities.end());
    REQUIRE_FALSE(game_type->HasProtos);
    REQUIRE(memento != manifest.HolderEntries.end());

    NativeScriptHost host {&engine, &settings, manifest};
    ptr<const FONativeScriptHostApi> api {host.GetApi()};
    NativeScriptingTests::DirectLibrary library {api};

    FONativeEntity handle {};
    REQUIRE(api->GetGlobalEntity(api->Host, &handle) == FO_NATIVE_SCRIPT_OK);
    NativeApi::Entity game {NativeApi::Detail::EntityAccess::Adopt(library.GetState().get(), handle)};

    SECTION("A missing prototype reads as null and a type without prototypes is refused")
    {
        NativeApi::HString calm {engine.Hashes.to_hashed_string("NativeProbe::Calm").as_hash()};

        CHECK_FALSE(NativeApi::Detail::FindProto<NativeApi::Entity>(game, weather->Id, calm));
        CHECK_FALSE(NativeApi::Detail::FindProto<NativeApi::Entity>(game, weather->Id, NativeApi::HString {0x5EED}));
        CHECK(NativeApi::Detail::GetProtos<NativeApi::Entity>(game, weather->Id).empty());
        CHECK_THROWS_WITH(NativeApi::Detail::GetProto<NativeApi::Entity>(game, weather->Id, calm), Catch::Matchers::ContainsSubstring("prototype is not found"));
        CHECK_THROWS_WITH(NativeApi::Detail::FindProto<NativeApi::Entity>(game, game_type->Id, calm), Catch::Matchers::ContainsSubstring("has no prototypes"));
        CHECK_THROWS_WITH(NativeApi::Detail::GetProtos<NativeApi::Entity>(game, numeric_cast<int32_t>(manifest.Entities.size())), Catch::Matchers::ContainsSubstring("entity type id is out of range"));
    }

    SECTION("A holder entry lists its inner entities and creates them only where an entity manager exists")
    {
        CHECK(NativeApi::Detail::GetInnerEntities<NativeApi::Entity>(game, memento->Id).empty());
        CHECK_FALSE(NativeApi::Detail::GetInnerEntity<NativeApi::Entity>(game, memento->Id, 1));
        CHECK_THROWS_WITH(NativeApi::Detail::CreateInnerEntity<NativeApi::Entity>(game, memento->Id, NativeApi::HString {}), Catch::Matchers::ContainsSubstring("only where an entity manager exists"));
        CHECK_THROWS_WITH(NativeApi::Detail::GetInnerEntities<NativeApi::Entity>(game, numeric_cast<int32_t>(manifest.HolderEntries.size())), Catch::Matchers::ContainsSubstring("holder entry id is out of range"));
    }
}

TEST_CASE("NativeScriptClosedSharedValues", "[native][scripting]")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    FileSystem resources {NativeScriptingTests::MakeMetadataResources()};
    NativeScriptingTests::RemoteCallTestEngine engine {&settings, resources};

    NativeScriptManifest manifest {BuildNativeScriptManifest(engine, "Server")};
    nptr<const NativeScriptManifestProperty> stage {NativeScriptingTests::FindManifestProperty(manifest, "Game", "NativeTestStage")};
    nptr<const NativeScriptManifestProperty> news {NativeScriptingTests::FindManifestProperty(manifest, "Game", "NativeTestNews")};
    nptr<const NativeScriptManifestProperty> own {NativeScriptingTests::FindManifestProperty(manifest, "Game", "NativeTestOwn")};
    nptr<const NativeScriptManifestProperty> memento_ids {NativeScriptingTests::FindManifestProperty(manifest, "Game", "SharedMementoIds")};
    auto memento {std::ranges::find(manifest.HolderEntries, "SharedMemento", &NativeScriptManifestHolderEntry::Name)};
    REQUIRE(stage);
    REQUIRE(news);
    REQUIRE(own);
    REQUIRE(memento_ids);
    REQUIRE(memento != manifest.HolderEntries.end());

    // One value takes the plain path and the other one the encoded path
    REQUIRE(stage->PlainSize == sizeof(int32_t));
    REQUIRE(news->PlainSize == 0);

    NativeScriptHost host {&engine, &settings, manifest};
    ptr<const FONativeScriptHostApi> api {host.GetApi()};
    NativeScriptingTests::DirectLibrary library {api};

    FONativeEntity handle {};
    REQUIRE(api->GetGlobalEntity(api->Host, &handle) == FO_NATIVE_SCRIPT_OK);
    NativeApi::Entity game {NativeApi::Detail::EntityAccess::Adopt(library.GetState().get(), handle)};

    NativeApi::Detail::SetPlainProperty<int32_t>(game, stage->Id, 3);
    NativeApi::Detail::SetPlainProperty<int32_t>(game, own->Id, 5);
    NativeApi::Detail::SetProperty<std::string>(game, news->Id, "open");

    array<int32_t, 2> batch_ids {own->Id, stage->Id};
    array<uint8_t, 8> batch {};
    REQUIRE(api->GetPlainProperties(api->Host, handle, batch_ids.data(), 2, batch.data(), batch.size()) == FO_NATIVE_SCRIPT_OK);

    for (const auto& prop : {stage, news, memento_ids}) {
        prop->Prop->SetAvailable(false);
    }

    auto check_refused {[](string_view value, function<void()> access) {
        CAPTURE(value);
        CHECK_THROWS_MATCHES(access(), NativeApi::ScriptError, Catch::Matchers::MessageMatches(Catch::Matchers::ContainsSubstring(strex("Shared value is available only on the node that holds its role\n- {}\n- NativeTestKeeper", value).c_str())));
    }};

    check_refused("NativeTestStage", [&] { ignore_unused(NativeApi::Detail::GetPlainProperty<int32_t>(game, stage->Id)); });
    check_refused("NativeTestStage", [&] { NativeApi::Detail::SetPlainProperty<int32_t>(game, stage->Id, 4); });
    check_refused("NativeTestStage", [&] { ignore_unused(NativeApi::Detail::GetProperty<int32_t>(game, stage->Id)); });
    check_refused("NativeTestStage", [&] { NativeApi::Detail::SetProperty<int32_t>(game, stage->Id, 4); });
    check_refused("NativeTestStage", [&] { NativeApi::Detail::CheckHost(api.get(), api->GetPlainProperties(api->Host, handle, batch_ids.data(), 2, batch.data(), batch.size())); });
    check_refused("NativeTestNews", [&] { ignore_unused(NativeApi::Detail::GetProperty<std::string>(game, news->Id)); });
    check_refused("NativeTestNews", [&] { NativeApi::Detail::SetProperty<std::string>(game, news->Id, "closed"); });
    check_refused("SharedMementoIds", [&] { ignore_unused(NativeApi::Detail::GetInnerEntities<NativeApi::Entity>(game, memento->Id)); });
    check_refused("SharedMementoIds", [&] { ignore_unused(NativeApi::Detail::GetInnerEntity<NativeApi::Entity>(game, memento->Id, 1)); });

    // A value of the node stays usable next to the closed ones
    NativeApi::Detail::SetPlainProperty<int32_t>(game, own->Id, 6);
    CHECK(NativeApi::Detail::GetPlainProperty<int32_t>(game, own->Id) == 6);

    for (const auto& prop : {stage, news, memento_ids}) {
        prop->Prop->SetAvailable(true);
    }

    CHECK(NativeApi::Detail::GetPlainProperty<int32_t>(game, stage->Id) == 3);
    CHECK(NativeApi::Detail::GetProperty<std::string>(game, news->Id) == "open");
    CHECK(NativeApi::Detail::GetInnerEntities<NativeApi::Entity>(game, memento->Id).empty());
    CHECK_FALSE(NativeApi::Detail::GetInnerEntity<NativeApi::Entity>(game, memento->Id, 1));
}

// A library on a node of a network asks for ownership with the calls of its generated API
TEST_CASE("NativeScriptOwnership", "[native][scripting][server][network]")
{
    using NativeScriptingTests::GetResultName;
    using NativeScriptingTests::SdkIdent;
    using NativeScriptingTests::SdkOwnershipResult;
    using ServerNetworkTests::RunLocked;
    using ServerNetworkTests::WaitUntil;

    // The library, its engine and the storage use them until the network is gone
    optional<NativeScriptManifest> manifest {};
    FONativeScriptModuleInfo module_info {};
    map<int64_t, string> names {{987654321, "Nobody"}};
    auto answer_marker {safe_alloc::make_shared<int32_t>()};
    std::atomic_bool is_claiming {};
    mutex notes_locker {};
    vector<string> notes {};

    auto note {[&notes_locker, &notes](string_view text) {
        scoped_lock locker {notes_locker};

        notes.emplace_back(text);
    }};
    auto take_notes {[&](size_t count) -> vector<string> {
        (void)WaitUntil([&]() {
            scoped_lock locker {notes_locker};

            return notes.size() >= count;
        });

        scoped_lock locker {notes_locker};

        return std::exchange(notes, {});
    }};

    ServerNetworkTests::TestNetwork network {};
    auto alpha {network.Start("Alpha")};
    auto beta {network.Start("Beta")};
    map<string, ident_t> ids {{"Nobody", ident_t {987654321}}};

    RunLocked(alpha, [&]() {
        auto name_of {[&](string_view name) { return alpha->Hashes.to_hashed_string(name); }};

        for (string_view name : {"Guest", "Twin", "Straggler", "Hermit"}) {
            auto cr {alpha->CreateCritter(name_of("UnitTestRat"), false)};
            alpha->EntityMngr.MakePersistent(cr, true, true);
            ids.emplace(name, cr->GetId());
            names.emplace(cr->GetId().underlying_value(), name);

            if (name != "Hermit") {
                alpha->UnloadCritter(cr);
            }
        }

        for (string_view name : {"Mine", "Quarry", "Harbor"}) {
            auto loc {alpha->MapMngr.CreateLocation(name_of("UnitTestLocation"))};
            alpha->EntityMngr.MakePersistent(loc, true, true);
            ids.emplace(name, loc->GetId());
            names.emplace(loc->GetId().underlying_value(), name);

            if (name != "Harbor") {
                alpha->UnloadLocation(loc);
            }
        }

        REQUIRE(alpha->ClaimRole("Watch") == OwnershipResult::Granted);
    });
    REQUIRE(WaitUntil([&]() { return network.GetOwners().size() == 3; }));

    NativeScriptingTests::GetLibraryBody() = [&](NativeScriptingTests::RemoteCallProbeContext& context) {
        // The last argument tells the forms of a method apart
        auto get_method {[&manifest](string_view name, string_view last_arg) -> int32_t {
            auto it {std::ranges::find_if(manifest->Methods, [&](const NativeScriptManifestMethod& entry) { return entry.Owner == "Game" && entry.Method->Name == name && !entry.Method->Args.empty() && entry.Method->Args.back().Name == last_arg; })};
            FO_VERIFY_AND_THROW(it != manifest->Methods.end(), "Method is not in the manifest", name, last_arg);
            return it->Id;
        }};
        auto get_event {[&manifest](string_view name) -> int32_t {
            auto it {std::ranges::find_if(manifest->Events, [&](const NativeScriptManifestEvent& entry) { return entry.Owner == "Game" && entry.Event->Name == name; })};
            FO_VERIFY_AND_THROW(it != manifest->Events.end(), "Event is not in the manifest", name);
            return it->Id;
        }};

        NativeApi::Entity game {context.AcquireGlobalEntity()};
        auto get_hold {[game, has_role = get_method("HasRole", "role")](const std::string& role) -> string_view { return NativeApi::Detail::CallMethod<bool>(game, has_role, role) ? "held" : "not held"; }};

        for (string event : {"OnRoleClaim", "OnRoleRelease"}) {
            (void)NativeApi::Detail::SubscribeEvent<std::string>(game, get_event(event), NativeApi::EventPriority::Normal, [&note, get_hold, event](const std::string& role) { note(strex("{} {}, {}", event, role, get_hold(role))); });
        }
        for (string event : {"OnLocationLoad", "OnLocationUnload"}) {
            (void)NativeApi::Detail::SubscribeEvent<NativeApi::Entity>(game, get_event(event), NativeApi::EventPriority::Normal, [&note, &names, event](const NativeApi::Entity& location) { note(strex("{} {}", event, names.at(numeric_cast<int64_t>(location.GetId())))); });
        }

        (void)NativeApi::Detail::SubscribeEvent<SdkIdent, NativeApi::HString, bool&>(game, get_event("OnLocationStartupLoad"), NativeApi::EventPriority::High, [&note, &names, context](SdkIdent id, NativeApi::HString pid, bool& load) -> NativeApi::EventResult {
            const string& name {names.at(id.Value)};
            note(strex("OnLocationStartupLoad {} of {}: {}", name, context.ResolveHash(pid), load));
            load = name != "Mine";
            return name == "Harbor" ? NativeApi::EventResult::StopChain : NativeApi::EventResult::ContinueChain;
        });
        (void)NativeApi::Detail::SubscribeEvent<SdkIdent, NativeApi::HString, bool&>(game, get_event("OnLocationStartupLoad"), NativeApi::EventPriority::Normal, [&note, &names](SdkIdent id, NativeApi::HString pid, bool& load) {
            ignore_unused(pid);
            note(strex("OnLocationStartupLoad {}, second handler: {}", names.at(id.Value), load));
            load = load && names.at(id.Value) != "Quarry";
        });

        auto answer {[&note, answer_marker](string_view name, SdkOwnershipResult result) {
            ignore_unused(answer_marker);
            nptr<const SyncContext> cover {SyncContext::GetCurrentOnThisThread()};
            note(strex("Answer for {}: {}{}", name, GetResultName(result), cover && !cover->IsEmpty() ? ", covered" : ""));
        }};
        auto answer_for_part {[&names, answer](SdkIdent id, SdkOwnershipResult result) { answer(names.at(id.Value), result); }};
        auto answer_for_role {[answer](const std::string& role, SdkOwnershipResult result) { answer(role, result); }};
        int32_t load_critter_async {get_method("LoadCritterAsync", "callback")};

        // The library drops every function right after the call, the engine keeps it for the answer
        (void)context.MakeGlobalScriptFunc("Probe::Ask", [=, load_location_async = get_method("LoadLocationAsync", "callback"), claim_role_async = get_method("ClaimRoleAsync", "callback")](std::vector<SdkIdent> critters, std::vector<SdkIdent> locations, std::vector<std::string> roles) {
            for (SdkIdent id : critters) {
                NativeApi::Detail::CallMethod<void>(game, load_critter_async, id, false, context.MakeScriptFunc("Probe::Answer", answer_for_part));
            }
            for (SdkIdent id : locations) {
                NativeApi::Detail::CallMethod<void>(game, load_location_async, id, context.MakeScriptFunc("Probe::Answer", answer_for_part));
            }
            for (const std::string& role : roles) {
                NativeApi::Detail::CallMethod<void>(game, claim_role_async, role, context.MakeScriptFunc("Probe::Answer", answer_for_role));
            }
        });
        (void)context.MakeGlobalScriptFunc("Probe::AskWrongly", [=, &note] {
            try {
                NativeApi::Detail::CallMethod<void>(game, load_critter_async, SdkIdent {}, false, context.MakeScriptFunc("Probe::Answer", answer_for_part));
            }
            catch (const NativeApi::ScriptError& ex) {
                note(ex.what());
            }
        });
        (void)context.MakeGlobalScriptFunc("Probe::LoadAtOnce", [&note, &names, game, load_critter = get_method("LoadCritter", "result"), load_location = get_method("LoadLocation", "result"), unload_location = get_method("UnloadLocation", "loc")](std::vector<SdkIdent> critters, std::vector<SdkIdent> locations) {
            auto describe {[&names](const NativeApi::Entity& entity) -> string { return entity ? names.at(numeric_cast<int64_t>(entity.GetId())) : string {"nothing"}; }};

            for (SdkIdent id : critters) {
                SdkOwnershipResult result {};
                auto critter {NativeApi::Detail::CallMethod<NativeApi::Entity>(game, load_critter, id, false, std::ref(result))};
                note(strex("LoadCritter {}: {}, {}", names.at(id.Value), GetResultName(result), describe(critter)));
            }
            for (SdkIdent id : locations) {
                SdkOwnershipResult result {};
                auto location {NativeApi::Detail::CallMethod<NativeApi::Entity>(game, load_location, id, std::ref(result))};
                note(strex("LoadLocation {}: {}, {}", names.at(id.Value), GetResultName(result), describe(location)));

                if (location) {
                    NativeApi::Detail::CallMethod<void>(game, unload_location, location);
                }
            }
        });
        (void)context.MakeGlobalScriptFunc("Probe::ClaimAndRelease", [&note, game, get_hold, claim_role = get_method("ClaimRole", "role"), release_role = get_method("ReleaseRole", "role")](std::string role) {
            auto result {NativeApi::Detail::CallMethod<SdkOwnershipResult>(game, claim_role, role)};
            note(strex("ClaimRole {}: {}, {}", role, GetResultName(result), get_hold(role)));
            NativeApi::Detail::CallMethod<void>(game, release_role, role);
            note(strex("ReleaseRole {}: {}", role, get_hold(role)));
        });
    };
    auto forget_library {scope_exit([]() noexcept { NativeScriptingTests::GetLibraryBody() = {}; })};

    manifest = BuildNativeScriptManifest(*beta, "Server");
    module_info = NativeScriptingTests::MakeProbeModuleInfo(*manifest);
    module_info.Init = &NativeScriptingTests::InitLibraryBody;
    module_info.Shutdown = &NativeApi::Detail::ShutdownInstance;
    RunLocked(beta, [&]() {
        auto backend {safe_alloc::make_unique<NativeScriptBackend>(beta, beta->Settings, *manifest)};
        ptr<NativeScriptBackend> library {backend.get()};
        beta->RegisterBackend(ScriptSystemBackend::NATIVE_BACKEND_INDEX, std::move(backend));
        library->Start(module_info, "test library");
    });

    auto call_library {[&]<typename... Args>(string_view name, const Args&... args) {
        RunLocked(beta, [&]() {
            auto func {beta->FindFunc<void, Args...>(beta->Hashes.to_hashed_string(name))};
            CAPTURE(name);
            REQUIRE(func);
            REQUIRE(func.Call(args...));
        });
    }};
    auto get_ids {[&](const vector<string>& part_names) -> vector<ident_t> {
        vector<ident_t> result {};

        for (const string& name : part_names) {
            result.emplace_back(ids.at(name));
        }

        return result;
    }};

    // Every answer reaches a function of the library with its enumeration, and nothing is covered then
    call_library("Probe::Ask", get_ids({"Guest", "Guest", "Hermit", "Nobody"}), get_ids({"Mine", "Harbor", "Nobody"}), vector<string> {"Fair", "Watch"});
    vector<string> answers {take_notes(11)};
    std::ranges::sort(answers);
    CHECK(answers ==
        vector<string> {
            "Answer for Fair: Granted",
            "Answer for Guest: AlreadyLoaded",
            "Answer for Guest: Granted",
            "Answer for Harbor: OtherNode",
            "Answer for Hermit: OtherNode",
            "Answer for Mine: Granted",
            "Answer for Nobody: NotFound",
            "Answer for Nobody: NotFound",
            "Answer for Watch: OtherNode",
            "OnLocationLoad Mine",
            "OnRoleClaim Fair, held",
        });
    CHECK(network.GetPartOwner(ids.at("Guest")) == "Beta");
    CHECK(network.GetPartOwner(ids.at("Mine")) == "Beta");

    call_library("Probe::LoadAtOnce", get_ids({"Twin", "Twin", "Hermit", "Nobody"}), get_ids({"Quarry", "Harbor", "Nobody"}));
    CHECK(take_notes(9) ==
        vector<string> {
            "LoadCritter Twin: Granted, Twin",
            "LoadCritter Twin: AlreadyLoaded, nothing",
            "LoadCritter Hermit: OtherNode, nothing",
            "LoadCritter Nobody: NotFound, nothing",
            "OnLocationLoad Quarry",
            "LoadLocation Quarry: Granted, Quarry",
            "OnLocationUnload Quarry",
            "LoadLocation Harbor: OtherNode, nothing",
            "LoadLocation Nobody: NotFound, nothing",
        });

    call_library("Probe::ClaimAndRelease", string {"Errand"});
    CHECK(take_notes(4) == vector<string> {"OnRoleClaim Errand, held", "ClaimRole Errand: Granted, held", "OnRoleRelease Errand, held", "ReleaseRole Errand: not held"});
    CHECK(network.FindOwnershipFaults() == "");

    call_library("Probe::AskWrongly");
    vector<string> refusals {take_notes(1)};
    REQUIRE(refusals.size() == 1);
    CHECK_THAT(std::string(refusals.front()), Catch::Matchers::ContainsSubstring("Critter id arg is zero"));

    // The server reads the answer of the last handler back, with a result of the handler and without
    auto ask_at_start {[&](const string& name) -> string {
        bool load {true};
        auto result {RunLocked(beta, [&]() { return beta->OnLocationStartupLoad.Fire(ids.at(name), beta->Hashes.to_hashed_string("UnitTestLocation"), load); })};
        return strex("{}, load {}", result == Entity::EventResult::StopChain ? "Stop" : "Continue", load).str();
    }};
    CHECK(ask_at_start("Mine") == "Continue, load false");
    CHECK(ask_at_start("Quarry") == "Continue, load false");
    CHECK(ask_at_start("Harbor") == "Stop, load true");
    CHECK(take_notes(5) ==
        vector<string> {
            "OnLocationStartupLoad Mine of UnitTestLocation: true",
            "OnLocationStartupLoad Mine, second handler: false",
            "OnLocationStartupLoad Quarry of UnitTestLocation: true",
            "OnLocationStartupLoad Quarry, second handler: true",
            "OnLocationStartupLoad Harbor of UnitTestLocation: true",
        });

    // The database holds a claim back until the server stops: nobody answers, and the function for the answer goes with the library
    network.SetWriteHook("Beta", [&](const_span<DataBaseWrite> writes) {
        if (std::ranges::any_of(writes, [](const DataBaseWrite& write) { return write.CollectionName.as_str() == "NetworkParts" && write.Type == DataBaseChangeType::Insert; })) {
            is_claiming = true;
            (void)WaitUntil([&]() { return beta->IsShutdownInProgress(); });
        }

        return DataBaseMemory::WriteFate::Apply;
    });
    call_library("Probe::Ask", get_ids({"Straggler"}), vector<ident_t> {}, vector<string> {});
    CHECK(WaitUntil([&]() { return is_claiming.load(); }));
    CHECK(answer_marker.use_count() > 1);
    network.Stop("Beta");
    network.SetWriteHook("Beta", {});
    CHECK(notes.empty());
    CHECK(answer_marker.use_count() == 1);
    CHECK(network.GetOwners().size() == 3);
}

TEST_CASE("NativeScriptPropertyCallbacks", "[native][scripting]")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    FileSystem resources {NativeScriptingTests::MakeMetadataResources()};
    NativeScriptingTests::RemoteCallTestEngine engine {&settings, resources};

    NativeScriptManifest manifest {BuildNativeScriptManifest(engine, "Server")};
    nptr<const NativeScriptManifestProperty> score {NativeScriptingTests::FindManifestProperty(manifest, "Game", "NativeTestScore")};
    nptr<const NativeScriptManifestProperty> doubled {NativeScriptingTests::FindManifestProperty(manifest, "Game", "NativeTestDoubled")};
    auto engine_prop {std::ranges::find_if(manifest.Properties, [](const NativeScriptManifestProperty& prop) { return prop.Owner == "Game" && prop.Prop->IsCoreProperty(); })};
    REQUIRE(score);
    REQUIRE(doubled);
    REQUIRE(engine_prop != manifest.Properties.end());
    nptr<const NativeScriptManifestProperty> id_list {NativeScriptingTests::FindManifestProperty(manifest, "Game", "MementoIds")};
    REQUIRE(id_list);

    NativeScriptHost host {&engine, &settings, manifest};
    ptr<const FONativeScriptHostApi> api {host.GetApi()};
    int32_t post_sets {};
    vector<string> refusals {};

    // The getter doubles the stored score, the setter keeps the score within 0..100 and the post-setter counts stores
    host.SetLibraryInitializing(true);
    NativeScriptingTests::DirectLibrary library {api, [&](NativeApi::Detail::ContextBase& context) {
                                                     NativeApi::Detail::InstanceState* instance {context.GetInstance()};
                                                     int32_t score_id {score->Id};

                                                     NativeApi::Detail::BindPropertyGetter<NativeApi::Entity, int32_t>(instance, doubled->Id, [score_id](const NativeApi::Entity& game) { return NativeApi::Detail::GetPlainProperty<int32_t>(game, score_id) * 2; });
                                                     NativeApi::Detail::BindPropertySetter<NativeApi::Entity, int32_t>(instance, score_id, [](const NativeApi::Entity& game, int32_t& value) {
                                                         ignore_unused(game);
                                                         value = std::clamp(value, 0, 100);
                                                     });
                                                     NativeApi::Detail::BindPropertyPostSetter<NativeApi::Entity>(instance, score_id, [&post_sets](const NativeApi::Entity& game) {
                                                         ignore_unused(game);
                                                         post_sets++;
                                                     });

                                                     auto refuse {[&refusals](const function<void()>& bind) {
                                                         try {
                                                             bind();
                                                             refusals.emplace_back("accepted");
                                                         }
                                                         catch (const NativeApi::ScriptError& ex) {
                                                             refusals.emplace_back(ex.what());
                                                         }
                                                     }};

                                                     refuse([&] { NativeApi::Detail::BindPropertyGetter<NativeApi::Entity, int32_t>(instance, score_id, [](const NativeApi::Entity& game) { return game ? 1 : 0; }); });
                                                     refuse([&] { NativeApi::Detail::BindPropertyGetter<NativeApi::Entity, int32_t>(instance, doubled->Id, [](const NativeApi::Entity& game) { return game ? 1 : 0; }); });
                                                     refuse([&] { NativeApi::Detail::BindPropertySetter<NativeApi::Entity, int32_t>(instance, engine_prop->Id, [](const NativeApi::Entity& game, int32_t& value) { ignore_unused(game, value); }); });
                                                     refuse([&] { NativeApi::Detail::BindPropertyPostSetter<NativeApi::Entity>(instance, id_list->Id, [](const NativeApi::Entity& game) { ignore_unused(game); }); });
                                                 }};
    host.SetLibraryInitializing(false);

    FONativeEntity handle {};
    REQUIRE(api->GetGlobalEntity(api->Host, &handle) == FO_NATIVE_SCRIPT_OK);
    NativeApi::Entity game {NativeApi::Detail::EntityAccess::Adopt(library.GetState().get(), handle)};

    SECTION("A getter computes a virtual property and a setter reshapes the stored value on every write path")
    {
        NativeApi::Detail::SetPlainProperty<int32_t>(game, score->Id, 500);

        CHECK(NativeApi::Detail::GetPlainProperty<int32_t>(game, score->Id) == 100);
        CHECK(post_sets == 1);
        CHECK(NativeApi::Detail::GetPlainProperty<int32_t>(game, doubled->Id) == 200);
        CHECK(NativeApi::Detail::GetProperty<int32_t>(game, doubled->Id) == 200);
        CHECK(engine.GetProperties()->GetValue<int32_t>(doubled->Prop) == 200);

        engine.GetPropertiesForEdit()->SetValue<int32_t>(score->Prop, -5);
        CHECK(engine.GetProperties()->GetValue<int32_t>(score->Prop) == 0);
        CHECK(post_sets == 2);

        // An equal value is no store, so neither callback runs
        NativeApi::Detail::SetProperty<int32_t>(game, score->Id, 0);
        CHECK(post_sets == 2);
    }

    SECTION("A getter needs a free virtual property, an engine property takes no setter and callbacks join only at init")
    {
        REQUIRE(refusals.size() == 4);
        CHECK(refusals[0].find("requires a virtual property") != string::npos);
        CHECK(refusals[1].find("already has a getter") != string::npos);
        CHECK(refusals[2].find("accepts post-setters only") != string::npos);
        CHECK(refusals[3].find("does not accept post-setters") != string::npos);
        CHECK_THROWS_WITH(NativeApi::Detail::BindPropertyPostSetter<NativeApi::Entity>(library.GetState().get(), score->Id, [](const NativeApi::Entity& owner) { ignore_unused(owner); }), Catch::Matchers::ContainsSubstring("only while the library initializes"));
    }
}

TEST_CASE("NativeScriptMutableEventArgs", "[native][scripting]")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    FileSystem resources {NativeScriptingTests::MakeMetadataResources()};
    NativeScriptingTests::RemoteCallTestEngine engine {&settings, resources};

    NativeScriptManifest manifest {BuildNativeScriptManifest(engine, "Server")};
    auto event {std::ranges::find_if(manifest.Events, [](const NativeScriptManifestEvent& entry) { return entry.Event->Name == "OnNativeTestRef"; })};
    REQUIRE(event != manifest.Events.end());

    NativeScriptHost host {&engine, &settings, manifest};
    ptr<const FONativeScriptHostApi> api {host.GetApi()};
    NativeScriptingTests::DirectLibrary library {api};

    FONativeEntity handle {};
    REQUIRE(api->GetGlobalEntity(api->Host, &handle) == FO_NATIVE_SCRIPT_OK);
    NativeApi::Entity game {NativeApi::Detail::EntityAccess::Adopt(library.GetState().get(), handle)};

    // A handler with a chain result writes the result first and its mutable argument after it
    (void)NativeApi::Detail::SubscribeEvent<int32_t, std::string&>(game, event->Id, NativeApi::EventPriority::High, [](int32_t base, std::string& label) -> NativeApi::EventResult {
        label += std::to_string(base);
        return base < 0 ? NativeApi::EventResult::StopChain : NativeApi::EventResult::ContinueChain;
    });
    (void)NativeApi::Detail::SubscribeEvent<int32_t, std::string&>(game, event->Id, NativeApi::EventPriority::Low, [](int32_t base, std::string& label) {
        ignore_unused(base);
        label += "v";
    });

    SECTION("Every handler changes the argument in turn and the firing code reads the result back")
    {
        std::string label {"x"};
        CHECK_FALSE(NativeApi::Detail::FireEvent<int32_t, std::string&>(game, event->Id, 7, label));
        CHECK(label == "x7v");
    }

    SECTION("A stopped chain keeps the changes made before the stop")
    {
        std::string label {"x"};
        CHECK(NativeApi::Detail::FireEvent<int32_t, std::string&>(game, event->Id, -1, label));
        CHECK(label == "x-1");
    }
}

TEST_CASE("NativeScriptRefTypes", "[native][scripting]")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    FileSystem resources {NativeScriptingTests::MakeMetadataResources()};
    NativeScriptingTests::RefTypeTestEngine engine {&settings, resources};
    NativeScriptingTests::CounterProbe& probe {NativeScriptingTests::GetCounterProbe()};
    probe = {};

    NativeScriptManifest manifest {BuildNativeScriptManifest(engine, "Server")};
    auto counter_type {std::ranges::find(manifest.RefTypes, string {"NativeTestCounter"}, &NativeScriptManifestRefType::Name)};
    REQUIRE(counter_type != manifest.RefTypes.end());
    ::NativeScriptingTests::SdkProbeCounter::RefTypeId = counter_type->Id;
    CHECK(counter_type->Factory);

    auto find_method {[&](string_view owner, string_view name, bool getter, bool setter) -> int32_t {
        auto it {std::ranges::find_if(manifest.Methods, [&](const NativeScriptManifestMethod& entry) { return entry.Owner == owner && entry.Method->Name == name && entry.Method->Getter == getter && entry.Method->Setter == setter; })};
        FO_VERIFY_AND_THROW(it != manifest.Methods.end(), "Test method is missing from the manifest", owner, name);
        return it->Id;
    }};

    int32_t get_value {find_method("NativeTestCounter", "Value", true, false)};
    int32_t set_value {find_method("NativeTestCounter", "Value", false, true)};
    int32_t add {find_method("NativeTestCounter", "Add", false, false)};
    int32_t keep {find_method("Game", "NativeTestKeepCounter", false, false)};
    int32_t kept {find_method("Game", "NativeTestKeptCounter", false, false)};

    NativeScriptHost host {&engine, &settings, manifest};
    ptr<const FONativeScriptHostApi> api {host.GetApi()};

    // The function keeps a copy of every counter it receives in the module state
    FONativeScriptFunc seen_func {};
    NativeScriptingTests::DirectLibrary library {api, [&seen_func](NativeApi::Detail::ContextBase& context) {
                                                     NativeScriptingTests::CounterSeenState& state {context.GetModuleState<NativeScriptingTests::CounterSeenState>()};
                                                     state.Func = context.MakeScriptFunc<void(::NativeScriptingTests::SdkProbeCounter)>("NativeProbe::CounterSeen", [context](const ::NativeScriptingTests::SdkProbeCounter& counter) { context.GetModuleState<NativeScriptingTests::CounterSeenState>().Seen = counter; });
                                                     seen_func = state.Func.GetHandle();
                                                 }};

    ptr<NativeApi::Detail::InstanceState> instance {library.GetState()};
    FONativeEntity game_handle {};
    REQUIRE(api->GetGlobalEntity(api->Host, &game_handle) == FO_NATIVE_SCRIPT_OK);
    NativeApi::Entity game {NativeApi::Detail::EntityAccess::Adopt(instance.get(), game_handle)};

    FONativeRefObject created {};
    REQUIRE(api->CreateRefObject(api->Host, counter_type->Id, &created) == FO_NATIVE_SCRIPT_OK);
    ::NativeScriptingTests::SdkProbeCounter counter {NativeApi::Detail::RefObjectAccess::Adopt(instance.get(), counter_type->Id, created)};
    REQUIRE(probe.Alive == 1);

    SECTION("Methods and field accessors reach the object, and copies share it")
    {
        NativeApi::Detail::CallRefObjectMethod<void>(counter, set_value, 5);
        CHECK(NativeApi::Detail::CallRefObjectMethod<int32_t>(counter, add, 3) == 8);

        ::NativeScriptingTests::SdkProbeCounter copy {counter};
        CHECK(copy == counter);
        CHECK(NativeApi::Detail::CallRefObjectMethod<int32_t>(copy, get_value) == 8);

        counter = {};
        CHECK(probe.Alive == 1);
        copy = {};
        CHECK(probe.Alive == 0);
    }

    SECTION("An argument is lent to the engine, which keeps its own reference, and a result carries one to the library")
    {
        NativeApi::Detail::CallRefObjectMethod<void>(counter, set_value, 11);
        NativeApi::Detail::CallMethod<void>(game, keep, counter);
        counter = {};
        CHECK(probe.Alive == 1);

        auto back {NativeApi::Detail::CallMethod<::NativeScriptingTests::SdkProbeCounter>(game, kept)};
        CHECK(NativeApi::Detail::CallRefObjectMethod<int32_t>(back, get_value) == 11);

        probe.Kept = nullptr;
        CHECK(probe.Alive == 1);
        back = {};
        CHECK(probe.Alive == 0);
    }

    SECTION("A library function receives a lent object and keeps it through its own reference")
    {
        ptr<ScriptFuncDesc> seen {reinterpret_cast<ScriptFuncDesc*>(seen_func)};
        ScriptFunc<void, ptr<NativeScriptingTests::NativeTestCounter>> engine_func {unique_del_nptr<ScriptFuncDesc> {host.GetScriptFuncs().Share(seen)}};
        nptr<NativeScriptingTests::NativeTestCounter> engine_counter {reinterpret_cast<NativeScriptingTests::NativeTestCounter*>(NativeApi::Detail::RefObjectAccess::GetHandle(counter))};

        NativeApi::Detail::CallRefObjectMethod<void>(counter, set_value, 21);
        CHECK(engine_func.Call(engine_counter.as_ptr()));
        counter = {};
        CHECK(probe.Alive == 1);

        ::NativeScriptingTests::SdkProbeCounter& kept_counter {instance->GetModuleState<NativeScriptingTests::CounterSeenState>().Seen};
        CHECK(NativeApi::Detail::CallRefObjectMethod<int32_t>(kept_counter, get_value) == 21);
        kept_counter = {};
        CHECK(probe.Alive == 0);
    }

    SECTION("The generated class names field accessors after the field and the context creates objects of a factory")
    {
        string generated {GenerateNativeScriptApi(engine, manifest)};

        CHECK(generated.find("class NativeTestCounter : public RefObject") != string::npos);
        CHECK(generated.find("[[nodiscard]] auto GetValue() const -> int32_t;") != string::npos);
        CHECK(generated.find("auto SetValue(const int32_t& value) const -> void;") != string::npos);
        CHECK(generated.find("auto Add(const int32_t& amount) const -> int32_t;") != string::npos);
        CHECK(generated.find("[[nodiscard]] auto CreateNativeTestCounter() const -> NativeTestCounter;") != string::npos);
        CHECK(generated.find("auto NativeTestKeptCounter() const -> NativeApi::NativeTestCounter;") != string::npos);
    }

    SECTION("A container, a mutable slot or a library function result can't hold an object")
    {
        CHECK_FALSE(IsNativeScriptAbiType(engine.ResolveComplexType("NativeTestCounter[]"), false));
        CHECK_FALSE(IsNativeScriptAbiType(engine.ResolveComplexType("callback(NativeTestCounter)"), true));
        CHECK(IsNativeScriptAbiType(engine.ResolveComplexType("callback(void,NativeTestCounter)"), true));
    }
}

TEST_CASE("NativeScriptValueRefTypes", "[native][scripting]")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    FileSystem resources {NativeScriptingTests::MakeMetadataResources()};
    NativeScriptingTests::RemoteCallTestEngine engine {&settings, resources};
    NativeScriptingTests::ValueRefProbe& probe {NativeScriptingTests::GetValueRefProbe()};
    probe = {};

    NativeScriptManifest manifest {BuildNativeScriptManifest(engine, "Server")};
    nptr<const NativeScriptManifestProperty> record_prop {NativeScriptingTests::FindManifestProperty(manifest, "Game", "NativeTestRecord")};
    nptr<const NativeScriptManifestProperty> records_prop {NativeScriptingTests::FindManifestProperty(manifest, "Game", "NativeTestRecords")};
    REQUIRE(record_prop);
    REQUIRE(records_prop);

    auto record_call {std::ranges::find(manifest.RemoteCalls, string {"NativeTestRecordCall"}, &NativeScriptManifestRemoteCall::Name)};
    REQUIRE(record_call != manifest.RemoteCalls.end());
    int32_t record_call_id {record_call->Id};

    NativeScriptHost host {&engine, &settings, manifest};
    ptr<const FONativeScriptHostApi> api {host.GetApi()};

    // The library binds the remote call and makes a function that takes values in every container
    NativeScriptingTests::DirectLibrary library {api, [record_call_id](NativeScriptingTests::RemoteCallProbeContext& context) {
                                                     using Record = NativeScriptingTests::SdkProbeRecord;
                                                     using Point = NativeScriptingTests::SdkProbePoint;

                                                     context.BindRemoteCall<Record, std::vector<Point>, std::map<int32_t, Point>>(record_call_id, [](const NativeApi::Entity& caller, Record record, std::vector<Point> path, std::map<int32_t, Point> marks) {
                                                         ignore_unused(caller);
                                                         NativeScriptingTests::ValueRefProbe& seen {NativeScriptingTests::GetValueRefProbe()};
                                                         seen.Records = {std::move(record)};
                                                         seen.Path = std::move(path);
                                                         seen.Marks = std::move(marks);
                                                         seen.Calls++;
                                                     });

                                                     context.GetModuleState<NativeScriptingTests::ValueRefFuncState>().Records = context.MakeGlobalScriptFunc("NativeProbe::Records", [](Record one, std::vector<Record> many, std::map<int32_t, Record> keyed) -> int32_t {
                                                         NativeScriptingTests::ValueRefProbe& seen {NativeScriptingTests::GetValueRefProbe()};
                                                         seen.Records = {std::move(one)};
                                                         seen.Records.insert(seen.Records.end(), many.begin(), many.end());

                                                         for (const auto& entry : keyed) {
                                                             seen.Records.emplace_back(entry.second);
                                                         }

                                                         seen.Calls++;
                                                         return static_cast<int32_t>(seen.Records.size());
                                                     });
                                                 }};

    ptr<NativeApi::Detail::InstanceState> instance {library.GetState()};
    FONativeEntity game_handle {};
    REQUIRE(api->GetGlobalEntity(api->Host, &game_handle) == FO_NATIVE_SCRIPT_OK);
    NativeApi::Entity game {NativeApi::Detail::EntityAccess::Adopt(instance.get(), game_handle)};

    auto hash {[&engine](string_view name) { return NativeApi::HString {engine.Hashes.to_hashed_string(name).as_hash()}; }};

    // Every field kind: a string, hashed names, an enumeration, a nested value and a list of them
    NativeScriptingTests::SdkProbeRecord sample {.Count = 42, .Label = "north", .Tags = {hash("NativeProbe::Red"), hash("NativeProbe::Blue")}, .Kind = NativeScriptingTests::SdkProbeKind::Large, .Origin = {.X = 3, .Y = -4}, .Path = {{.X = 1, .Y = 2}, {.X = 5, .Y = 6}}};
    NativeScriptingTests::SdkProbeRecord other {.Count = -7, .Label = "", .Tags = {}, .Kind = NativeScriptingTests::SdkProbeKind::Small, .Origin = {}, .Path = {{.X = 9, .Y = 9}}};
    const BaseTypeDesc& record_type {engine.GetBaseType("NativeTestRecord")};

    SECTION("The manifest lists script RefTypes and takes them in calls, properties and remote calls")
    {
        auto point_it {std::ranges::find(manifest.ValueRefTypes, string {"NativeTestPoint"})};
        auto record_it {std::ranges::find(manifest.ValueRefTypes, string {"NativeTestRecord"})};
        REQUIRE(point_it != manifest.ValueRefTypes.end());
        REQUIRE(record_it != manifest.ValueRefTypes.end());
        CHECK(std::ranges::is_sorted(manifest.ValueRefTypes));
        CHECK(IsNativeScriptAbiValueRefType(record_type));
        CHECK_FALSE(IsNativeScriptAbiRefType(record_type));

        CHECK(IsNativeScriptAbiType(engine.ResolveComplexType("NativeTestRecord[]"), false));
        CHECK(IsNativeScriptAbiType(engine.ResolveComplexType("int32=>NativeTestRecord"), false));
        CHECK(IsNativeScriptAbiType(engine.ResolveComplexType("callback(void,NativeTestRecord[])"), true));

        // A mutable argument and a library function result would hand a copy back into the slot of another backend
        ComplexTypeDesc mutable_record {engine.ResolveComplexType("NativeTestRecord")};
        mutable_record.IsMutable = true;
        CHECK_FALSE(IsNativeScriptAbiType(mutable_record, false));
        CHECK_FALSE(IsNativeScriptAbiType(engine.ResolveComplexType("callback(NativeTestRecord)"), true));
        CHECK_FALSE(IsNativeScriptAbiType(engine.ResolveComplexType("callback(NativeTestRecord[])"), true));

        // Fields follow the registrar order, a nested type comes before the type that holds it
        string generated {GenerateNativeScriptApi(engine, manifest)};
        size_t point_pos {generated.find("struct NativeTestPoint\n")};
        size_t record_pos {generated.find("struct NativeTestRecord\n")};
        REQUIRE(point_pos != string::npos);
        REQUIRE(record_pos != string::npos);
        CHECK(point_pos < record_pos);
        CHECK(generated.find("        int32_t Count {};\n        std::string Label {};\n        std::vector<NativeApi::HString> Tags {};\n        NativeApi::NativeTestKind Kind {};\n        NativeApi::NativeTestPoint Origin {};\n        std::vector<NativeApi::NativeTestPoint> Path {};\n") != string::npos);
        CHECK(generated.find("inline void EncodeValue(Detail::Writer& writer, const NativeTestRecord& value)") != string::npos);
        CHECK(generated.find("auto GetNativeTestRecord() const -> NativeApi::NativeTestRecord;") != string::npos);
    }

    SECTION("A property keeps the value the library writes, alone or in a list, in the engine layout")
    {
        CHECK(NativeApi::Detail::GetProperty<NativeScriptingTests::SdkProbeRecord>(game, record_prop->Id) == NativeScriptingTests::SdkProbeRecord {});

        NativeApi::Detail::SetProperty(game, record_prop->Id, sample);
        NativeApi::Detail::SetProperty(game, records_prop->Id, std::vector<NativeScriptingTests::SdkProbeRecord> {sample, other});

        CHECK(NativeApi::Detail::GetProperty<NativeScriptingTests::SdkProbeRecord>(game, record_prop->Id) == sample);
        CHECK(NativeApi::Detail::GetProperty<std::vector<NativeScriptingTests::SdkProbeRecord>>(game, records_prop->Id) == std::vector<NativeScriptingTests::SdkProbeRecord> {sample, other});

        auto stored {safe_alloc::make_refcounted<DynamicRefTypeInstance>(ptr<const PropertyRegistrar> {record_type.RefType->FieldsRegistrar})};
        stored->LoadFromRawData(record_type, engine.GetProperties()->GetRawData(record_prop->Prop));
        nptr<const Property> count_field {record_type.RefType->FieldsRegistrar->FindProperty("Count")};
        REQUIRE(count_field);
        span<const uint8_t> count_raw {stored->GetRawData(count_field.as_ptr())};
        REQUIRE(count_raw.size() == sizeof(int32_t));
        CHECK(*reinterpret_cast<const int32_t*>(count_raw.data()) == 42);
    }

    SECTION("A script function receives values in every container and the library reads them back unchanged")
    {
        auto& func {instance->GetModuleState<NativeScriptingTests::ValueRefFuncState>().Records};
        CHECK(func(sample, {other, sample}, {{5, other}}) == 4);
        REQUIRE(probe.Calls == 1);
        CHECK(probe.Records == std::vector<NativeScriptingTests::SdkProbeRecord> {sample, other, sample, other});
    }

    SECTION("A remote call carries values in the engine wire format both ways")
    {
        NativeApi::Detail::Writer writer {};
        NativeApi::Detail::Encode(writer, sample);
        NativeApi::Detail::Encode(writer, std::vector<NativeScriptingTests::SdkProbePoint> {{.X = 7, .Y = 8}});
        NativeApi::Detail::Encode(writer, std::map<int32_t, NativeScriptingTests::SdkProbePoint> {{2, {.X = -1, .Y = -2}}});
        CHECK(api->LoopbackRemoteCall(api->Host, record_call_id, nullptr, writer.GetBuffer()) == FO_NATIVE_SCRIPT_OK);
        REQUIRE(probe.Calls == 1);
        CHECK(probe.Records == std::vector<NativeScriptingTests::SdkProbeRecord> {sample});
        CHECK(probe.Path == std::vector<NativeScriptingTests::SdkProbePoint> {{.X = 7, .Y = 8}});
        CHECK(probe.Marks == std::map<int32_t, NativeScriptingTests::SdkProbePoint> {{2, {.X = -1, .Y = -2}}});

        // The engine writes the value as its serialized raw data, as another backend sends it
        NativeApi::Detail::SetProperty(game, record_prop->Id, other);
        nptr<void> stored {nullptr};
        auto stored_instance {safe_alloc::make_refcounted<DynamicRefTypeInstance>(ptr<const PropertyRegistrar> {record_type.RefType->FieldsRegistrar})};
        stored_instance->LoadFromRawData(record_type, engine.GetProperties()->GetRawData(record_prop->Prop));
        stored = stored_instance.get();

        RemoteCallWireHooks hooks {
            .RefTypeToRaw = [](const BaseTypeDesc& type, ptr<void> value) -> vector<uint8_t> {
                ptr<DynamicRefTypeInstance> ref {NativeDataProvider::ReadTypedHandleSlot<DynamicRefTypeInstance>(value).as_ptr()};
                const_span<uint8_t> raw_data {ref->GetSerializedRawData(type)};
                return vector<uint8_t> {raw_data.begin(), raw_data.end()};
            },
        };

        vector<uint8_t> data {};
        data_writer wire {data};
        RemoteCall::WriteSimple(wire, make_ptr(stored.get_pp()).void_cast(), record_type, hooks);
        wire.write<int32_t>(0);
        wire.write<int32_t>(0);
        engine.HandleInboundRemoteCall(engine.Hashes.to_hashed_string("NativeTestRecordCall"), nullptr, data);

        REQUIRE(probe.Calls == 2);
        CHECK(probe.Records == std::vector<NativeScriptingTests::SdkProbeRecord> {other});
        CHECK(probe.Path.empty());
        CHECK(probe.Marks.empty());
    }
}

TEST_CASE("NativeScriptFuncRelease", "[native][scripting]")
{
    FileSystem resources {NativeScriptingTests::MakeMetadataResources()};
    BakerServerEngine engine {resources};
    engine.MapScriptTypes(&engine);

    NativeScriptManifest manifest {BuildNativeScriptManifest(engine, "Baker")};
    FONativeScriptModuleInfo module_info {NativeScriptingTests::MakeProbeModuleInfo(manifest)};
    module_info.Init = &NativeScriptingTests::InitFuncReleaseProbe;
    NativeScriptingTests::SdkProbe& probe {NativeScriptingTests::GetSdkProbe()};
    probe = {};

    NativeScriptBackend backend {&engine, nullptr, manifest};
    backend.Start(module_info, "probe");

    // The library dropped its only copy, so the host gave the context back at once
    REQUIRE(probe.Log.size() == 1);
    CHECK(probe.Log[0] == "released dropped");

    // A descriptor the engine holds keeps the function running after the library drops it
    ptr<NativeScriptHost> host {backend.GetHost()};
    ptr<ScriptFuncDesc> kept {reinterpret_cast<ScriptFuncDesc*>(probe.KeptFunc)};
    ScriptFunc<void> engine_func {unique_del_nptr<ScriptFuncDesc> {host->GetScriptFuncs().Share(kept)}};

    ptr<const FONativeScriptHostApi> api {host->GetApi()};
    vector<uint8_t> result {};
    FONativeSink sink {MakeNativeScriptSink(result)};
    REQUIRE(api->CallScriptFunc(api->Host, probe.DropKeptFunc, FONativeBuffer {}, &sink) == FO_NATIVE_SCRIPT_OK);
    CHECK(probe.Log.size() == 1);

    CHECK(engine_func.Call());
    REQUIRE(probe.Log.size() == 2);
    CHECK(probe.Log[1] == "kept called");

    engine_func = ScriptFunc<void> {};
    REQUIRE(probe.Log.size() == 3);
    CHECK(probe.Log[2] == "released kept");
}

TEST_CASE("NativeScriptFuncSelfRelease", "[native][scripting]")
{
    FileSystem resources {NativeScriptingTests::MakeMetadataResources()};
    BakerServerEngine engine {resources};
    engine.MapScriptTypes(&engine);

    using OneShot = NativeApi::ScriptFunc<int32_t()>;
    NativeScriptingTests::SdkProbe& probe {NativeScriptingTests::GetSdkProbe()};
    probe = {};

    NativeScriptHost host {&engine, nullptr, BuildNativeScriptManifest(engine, "Baker")};
    NativeScriptingTests::DirectLibrary library {host.GetApi(), [](NativeApi::Detail::ContextBase& context) {
                                                     OneShot& func {context.GetModuleState<OneShot>()};
                                                     func = context.MakeScriptFunc("NativeProbe::OneShot", [&func, marker = safe_alloc::make_shared<NativeScriptingTests::ReleaseMarker>("one-shot")]() -> int32_t {
                                                         ignore_unused(marker);
                                                         func = {};
                                                         NativeScriptingTests::GetSdkProbe().Log.emplace_back("cleared");
                                                         return 42;
                                                     });
                                                 }};

    OneShot& one_shot {library.GetState()->GetModuleState<OneShot>()};
    int32_t result {one_shot()};

    CHECK_FALSE(one_shot);
    CHECK(result == 42);
    REQUIRE(probe.Log.size() == 2);
    CHECK(probe.Log[0] == "cleared");
    CHECK(probe.Log[1] == "released one-shot");
}

TEST_CASE("NativeScriptFindScriptFunc", "[native][scripting]")
{
    FileSystem resources {NativeScriptingTests::MakeMetadataResources()};
    BakerServerEngine engine {resources};
    engine.MapScriptTypes(&engine);

    using Note = NativeApi::ScriptFunc<void(int32_t)>;
    NativeScriptingTests::SdkProbe& probe {NativeScriptingTests::GetSdkProbe()};
    probe = {};

    // A function without a result is found by its name and parameters, while another result or parameter list misses it
    NativeScriptHost host {&engine, nullptr, BuildNativeScriptManifest(engine, "Baker")};
    NativeScriptingTests::DirectLibrary library {host.GetApi(), [](NativeApi::Detail::ContextBase& context) {
                                                     NativeScriptingTests::SdkProbe& library_probe {NativeScriptingTests::GetSdkProbe()};
                                                     context.GetModuleState<Note>() = context.MakeGlobalScriptFunc("NativeProbe::Note", [](int32_t value) { NativeScriptingTests::GetSdkProbe().Log.emplace_back(std::to_string(value)); });

                                                     Note found {context.FindScriptFunc<void(int32_t)>("NativeProbe::Note")};
                                                     library_probe.Log.emplace_back(found ? "found" : "missing");

                                                     if (found) {
                                                         found(7);
                                                     }

                                                     library_probe.Log.emplace_back(context.FindScriptFunc<int32_t(int32_t)>("NativeProbe::Note") ? "found" : "missing");
                                                     library_probe.Log.emplace_back(context.FindScriptFunc<void(std::string)>("NativeProbe::Note") ? "found" : "missing");
                                                 }};

    REQUIRE(probe.Log.size() == 4);
    CHECK(probe.Log[0] == "found");
    CHECK(probe.Log[1] == "7");
    CHECK(probe.Log[2] == "missing");
    CHECK(probe.Log[3] == "missing");
}

TEST_CASE("NativeScriptLoading", "[native][scripting]")
{
    FileSystem resources {NativeScriptingTests::MakeMetadataResources()};
    BakerServerEngine engine {resources};
    engine.MapScriptTypes(&engine);

    // The metadata names the roles its bake built a library for; the baker library is never required
    CHECK(engine.HasNativeScriptLibrary("Server"));
    CHECK_FALSE(engine.HasNativeScriptLibrary("Baker"));

    SECTION("A role the bake built a library for fails to start without it")
    {
        CHECK_THROWS_AS(InitNativeScripting(&engine, nullptr, resources, "", "Server", nullptr), ScriptSystemException);
    }

    SECTION("A runtime role absent from metadata ignores both linked and packaged libraries")
    {
        auto stale {safe_alloc::make_unique<BakerTests::MemoryDataSource>("StaleScripts")};
        stale->AddFile("NativeScripts/NativeScripts-client/Scripts.Client.OtherTarget.so", "stale");
        resources.AddCustomSource(std::move(stale));

        CHECK_FALSE(engine.HasNativeScriptLibrary("Client"));
        CHECK_NOTHROW(InitNativeScripting(&engine, nullptr, resources, "", "Client", &NativeScriptingTests::GetStaticProbeModuleInfo<>));
        CHECK_NOTHROW(InitNativeScripting(&engine, nullptr, resources, "", "Client", nullptr));
        CHECK_FALSE(engine.GetBackend<NativeScriptBackend>(ScriptSystemBackend::NATIVE_BACKEND_INDEX));
    }

    SECTION("The optional baker library is still discovered without a runtime role marker")
    {
        CHECK_NOTHROW(InitNativeScripting(&engine, nullptr, resources, "", "Baker", nullptr));
        CHECK_THROWS_WITH(InitNativeScripting(&engine, nullptr, resources, "", "Baker", &NativeScriptingTests::GetStaticProbeModuleInfo<>), Catch::Matchers::ContainsSubstring("another role"));
    }

    SECTION("Libraries are named for the target that loads them")
    {
        CHECK(GetNativeScriptLibraryExtension("Windows-win32") == "dll");
        CHECK(GetNativeScriptLibraryExtension("Linux-arm64") == "so");
        CHECK(GetNativeScriptLibraryExtension("macOS-x64") == "dylib");
        CHECK_THROWS_AS(GetNativeScriptLibraryExtension("Web-wasm"), NativeScriptManifestException);
        CHECK(MakeNativeScriptLibraryFileName("Scripts", "Client", "Linux-x64") == "Scripts.Client.Linux-x64.so");

#if FO_WINDOWS && defined(_WIN64) && !defined(_M_ARM64)
        CHECK(GetNativeScriptHostTarget() == "Windows-win64");
#elif FO_LINUX && defined(__x86_64__)
        CHECK(GetNativeScriptHostTarget() == "Linux-x64");
#endif
    }
}

TEST_CASE("NativeScriptRoleInputs", "[native][scripting]")
{
    vector<pair<string, string>> modules {{"Quests", "export module Quests;\n"}};
    vector<pair<string, string>> sdk {{"NativeScriptAbi.h", "// abi\n"}};
    string key {MakeNativeScriptRoleInputs("Scripts", "Server", "api", "entry", modules, sdk)};

    SECTION("Equal sources give an equal key")
    {
        CHECK(key.size() == 128);
        CHECK(MakeNativeScriptRoleInputs("Scripts", "Server", "api", "entry", modules, sdk) == key);
    }

    SECTION("Any compiled text, the role and the pack change the key")
    {
        CHECK(MakeNativeScriptRoleInputs("Scripts", "Server", "api", "entry", {{"Quests", "export module Quests;\nexport void Extra() { }\n"}}, sdk) != key);
        CHECK(MakeNativeScriptRoleInputs("Scripts", "Server", "api", "entry", modules, {{"NativeScriptAbi.h", "// abi 2\n"}}) != key);
        CHECK(MakeNativeScriptRoleInputs("Scripts", "Server", "api2", "entry", modules, sdk) != key);
        CHECK(MakeNativeScriptRoleInputs("Scripts", "Server", "api", "entry2", modules, sdk) != key);
        CHECK(MakeNativeScriptRoleInputs("Scripts", "Client", "api", "entry", modules, sdk) != key);
        CHECK(MakeNativeScriptRoleInputs("Game", "Server", "api", "entry", modules, sdk) != key);
    }

    SECTION("Text moved between parts changes the key")
    {
        CHECK(MakeNativeScriptRoleInputs("Scripts", "Server", "apient", "ry", modules, sdk) != MakeNativeScriptRoleInputs("Scripts", "Server", "api", "entry", modules, sdk));
    }
}

TEST_CASE("NativeScriptMetadata", "[native][scripting]")
{
    // Bakes the metadata of the given module sources and returns the target output
    auto bake {[](const vector<pair<string, string>>& sources, string_view target) -> vector<uint8_t> {
        BakerTests::TestRig rig {};

        for (const auto& [path, text] : sources) {
            rig.AddSourceFile(path, text);
        }

        MetadataBaker baker {rig.MakeContext()};
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        string output_name {strex("TestPack.fometa-{}", target).str()};
        REQUIRE(rig.Outputs.contains(output_name));
        return rig.Outputs.at(output_name);
    }};

    auto has_library {[](const vector<uint8_t>& metadata, string_view role) -> bool {
        EngineMetadata meta {[] { }};
        RegisterDynamicMetadata(&meta, metadata);
        return meta.HasNativeScriptLibrary(role);
    }};

    string server_module {"export module Quests;\n#if SERVER\nexport void QuestsInit(NativeApi::ModuleContext& ctx) { }\n#endif\n"};
    string client_module {"export module Hud;\n#if CLIENT\nexport void HudInit(NativeApi::ModuleContext& ctx) { }\n#endif\n"};
    string shared_module {"export module Shared;\nexport void SharedInit(NativeApi::ModuleContext& ctx) { }\n"};

    SECTION("A target records a library only for the modules its role macro selects")
    {
        vector<pair<string, string>> sources {{"Scripts/Quests.cppm", server_module}};

        CHECK(has_library(bake(sources, "server"), "Server"));
        CHECK_FALSE(has_library(bake(sources, "client"), "Client"));
        CHECK_FALSE(has_library(bake(sources, "mapper"), "Mapper"));
        CHECK_FALSE(has_library(bake(sources, "client"), "Server"));
        CHECK_FALSE(has_library(bake({{"Scripts/Tool.cppm", "export module Tool;\n#if BAKER\nexport void ToolInit(NativeApi::ModuleContext& ctx) { }\n#endif\n"}}, "server"), "Server"));

        vector<pair<string, string>> shared_sources {{"Scripts/Shared.cppm", shared_module}};

        CHECK(has_library(bake(shared_sources, "server"), "Server"));
        CHECK(has_library(bake(shared_sources, "client"), "Client"));
        CHECK(has_library(bake(shared_sources, "mapper"), "Mapper"));
        CHECK(has_library(bake({{"Scripts/Hud.cppm", client_module}}, "client"), "Client"));
        CHECK_FALSE(has_library(bake({{"Scripts/Hud.cppm", client_module}}, "server"), "Server"));
    }

    SECTION("Client native code versions the metadata, server native code does not")
    {
        string mixed_module {"export module Hud;\n#if SERVER\nexport void Extra() { }\n#endif\nexport void HudInit(NativeApi::ModuleContext& ctx) { }\n"};
        auto version_of {[&](string_view server_text, string_view client_text) -> string { return ReadMetadataVersion(bake({{"Scripts/Quests.cppm", string {server_text}}, {"Scripts/Hud.cppm", string {client_text}}}, "client")); }};

        string version {version_of(server_module, client_module)};

        CHECK(version_of("export module Quests;\n#if SERVER\nexport void QuestsInit(NativeApi::ModuleContext& ctx) { Extra(); }\n#endif\n", client_module) == version);
        CHECK(version_of(server_module, "export module Hud;\n#if CLIENT\nexport void HudInit(NativeApi::ModuleContext& ctx) { Extra(); }\n#endif\n") != version);
        CHECK(version_of(server_module, "export module Hud;\r\n#if CLIENT\r\nexport void HudInit(NativeApi::ModuleContext& ctx) { }\r\n#endif\r\n") == version);

        // The server branch of a module the client compiles stays out of the client version
        string mixed_version {version_of(server_module, mixed_module)};

        CHECK(version_of(server_module, strex(mixed_module).replace("export void Extra() { }", "export void Extra() { Other(); }").str()) == mixed_version);
    }
}

TEST_CASE("NativeScriptModuleRoles", "[native][scripting]")
{
    auto roles_of {[](string_view source) -> vector<string> { return GetNativeScriptModuleRoles("Scripts/Quests.cppm", source); }};

    SECTION("An unconditional initializer joins every game role, never the baker")
    {
        CHECK(roles_of("export module Quests;\nexport void QuestsInit(NativeApi::ModuleContext& ctx) { }\n") == vector<string> {"Server", "Client", "Mapper"});
    }

    SECTION("Role conditions select the roles")
    {
        CHECK(roles_of("#if SERVER\nexport void QuestsInit(NativeApi::ModuleContext& ctx) { }\n#endif\n") == vector<string> {"Server"});
        CHECK(roles_of("#if CLIENT || MAPPER\nexport void QuestsInit(NativeApi::ModuleContext& ctx) { }\n#endif\n") == vector<string> {"Client", "Mapper"});
        CHECK(roles_of("#if !SERVER\nexport void QuestsInit(NativeApi::ModuleContext& ctx) { }\n#endif\n") == vector<string> {"Client", "Mapper"});
        CHECK(roles_of("#if!SERVER && true\nexport void QuestsInit(NativeApi::ModuleContext& ctx) { }\n#endif\n") == vector<string> {"Client", "Mapper"});
        CHECK(roles_of("#if 0x0 || 0b0U || false\n#elif SERVER\nexport void QuestsInit(NativeApi::ModuleContext& ctx) { }\n#endif\n") == vector<string> {"Server"});
        CHECK(roles_of("#ifdef CLIENT\nexport void QuestsInit(NativeApi::ModuleContext& ctx) { }\n#elif defined(SERVER)\nexport void QuestsInit(NativeApi::ModuleContext& ctx) { }\n#endif\n") == vector<string> {"Server", "Client"});
        CHECK(roles_of("#if SERVER\n#else\nexport void QuestsInit(NativeApi::ModuleContext& ctx) { }\n#endif\n") == vector<string> {"Client", "Mapper"});
        CHECK(roles_of("#if BAKER\nexport void QuestsInit(NativeApi::ModuleContext& ctx) { }\n#endif\n") == vector<string> {"Baker"});
        CHECK(roles_of("#if SERVER || BAKER\nexport void QuestsInit(NativeApi::ModuleContext& ctx) { }\n#endif\n") == vector<string> {"Server", "Baker"});
    }

    SECTION("Other macros may guard code, not the initializer")
    {
        CHECK(roles_of("#if DEVTOOLS\nvoid Tool() { }\n#endif\nexport void QuestsInit(NativeApi::ModuleContext& ctx) { }\n") == vector<string> {"Server", "Client", "Mapper"});
        CHECK(roles_of("#if SERVER && DEVTOOLS\n#endif\n#if 0\n#elif SERVER\nexport void QuestsInit(NativeApi::ModuleContext& ctx) { }\n#endif\n") == vector<string> {"Server"});
        CHECK_THROWS_AS(roles_of("#if DEVTOOLS\nexport void QuestsInit(NativeApi::ModuleContext& ctx) { }\n#endif\n"), NativeScriptBakerException);
        CHECK_THROWS_AS(roles_of("#if SERVER && DEVTOOLS\nexport void QuestsInit(NativeApi::ModuleContext& ctx) { }\n#endif\n"), NativeScriptBakerException);
    }

    SECTION("A module without a reachable initializer or with broken conditions fails")
    {
        CHECK_THROWS_AS(roles_of("export module Quests;\n"), NativeScriptBakerException);
        CHECK_THROWS_AS(roles_of("#if 0\nexport void QuestsInit(NativeApi::ModuleContext& ctx) { }\n#endif\n"), NativeScriptBakerException);
        CHECK_THROWS_AS(roles_of("#if SERVER\nexport void QuestsInit(NativeApi::ModuleContext& ctx) { }\n"), NativeScriptBakerException);
        CHECK_THROWS_AS(roles_of("export void QuestsInit(NativeApi::ModuleContext& ctx) { }\n#endif\n"), NativeScriptBakerException);
        CHECK_THROWS_AS(roles_of("#define SERVER 1\nexport void QuestsInit(NativeApi::ModuleContext& ctx) { }\n"), NativeScriptBakerException);
    }

    SECTION("The text of a role drops the branches the role macros exclude")
    {
        string source {"export module Quests;\n#if SERVER\nint server_only;\n#else\nint other;\n#endif\n#if DEVTOOLS\nint tool;\n#endif\n"};

        CHECK(GetNativeScriptModuleRoleText("Scripts/Quests.cppm", source, "Client") == "export module Quests;\n#if SERVER\n#else\nint other;\n#endif\n#if DEVTOOLS\nint tool;\n#endif\n");
        CHECK(GetNativeScriptModuleRoleText("Scripts/Quests.cppm", source, "Server") == "export module Quests;\n#if SERVER\nint server_only;\n#else\n#endif\n#if DEVTOOLS\nint tool;\n#endif\n");
    }

    SECTION("The client version includes every line of a continued elif after an excluded branch")
    {
        string source {"#if SERVER\nint server_only;\n#elif CLIENT && \\\n    DEVTOOLS\nint tool;\n#endif\n"};
        string client_text {GetNativeScriptModuleRoleText("Scripts/Quests.cppm", source, "Client")};

        CHECK(client_text == "#if SERVER\n#elif CLIENT && \\\n    DEVTOOLS\nint tool;\n#endif\n");
        CHECK(GetNativeScriptModuleRoleText("Scripts/Quests.cppm", strex(source).replace("&&", "||").str(), "Client") != client_text);
    }
}

FO_END_NAMESPACE

#endif
