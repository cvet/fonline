// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#ifndef FO_PRECOMPILED_HEADER_GUARD
#define FO_PRECOMPILED_HEADER_GUARD

#include "Essentials.h"

FO_BEGIN_NAMESPACE

// The native-codegen surface is offered for evaluation only, and stays revision-pinned until supported release lines exist.
// SymbolCount and InventorySha256 force owner review of every addition, removal or stable-ID change
///@ ApiContract scope:native-codegen experimental Since=2022.1.0.wip SymbolCount=2610 InventorySha256=11e0d6dfc42245b828c45ec2de84b58562b021b88abc0e765205ef05a1f60b6d

// Force change of compatability version
///@ MigrationRule Version 0 0 108

extern std::atomic_bool IsTestingInProgress;

#define FO_DEFERRED // Lambda annotation

// Marks of the entity lifetime analysis (LTA), empty in every ordinary build. The audit treats all entities as unchecked
// after a call that runs scripts, see the native source audit guide
#ifndef FO_LTA_ENABLED
#define FO_LTA_ENABLED 0
#endif

#if FO_LTA_ENABLED
#define FO_LTA_RUNS_SCRIPTS [[clang::annotate("fo::runs_scripts")]] // Function: reaches scripts; `--mode apply` writes it
#define FO_LTA_NO_SCRIPTS [[clang::annotate("fo::no_scripts")]] // Function object: runs no script able to destroy entities
#define FO_LTA_ACCEPTS_DESTROYED [[clang::annotate("fo::accepts_destroyed")]] // Parameter, or method for its entity: the function checks it itself
#define FO_LTA_BEFORE_DESTRUCTION [[clang::annotate("fo::before_destruction")]] // Method: gives its entity something new, so its destruction must not have begun
#define FO_LTA_OWNS_DESTRUCTION [[clang::annotate("fo::owns_destruction")]] // Parameter: the function finishes its destruction
#define FO_LTA_NEVER_DESTROYED [[clang::annotate("fo::never_destroyed")]] // Entity class: its destruction never begins, only its memory has to be held
#define FO_LTA_LOCKS_ITSELF [[clang::annotate("fo::locks_itself")]] // Entity class: its own lock is taken around each use of its data
#define FO_LTA_ENTITY_STORAGE [[clang::annotate("fo::entity_storage")]] // Class or field of an entity: only its lock protects it; with a mutex, a change takes both
#define FO_LTA_ANY_THREAD [[clang::annotate("fo::any_thread")]] // Field: never changes once others see the entity; a callback takes the locks it needs
#define FO_LTA_FIXED_HOLDER [[clang::annotate("fo::fixed_holder")]] // Entity class: never moves to another holder
#define FO_LTA_WORLD_LOCKED [[clang::annotate("fo::world_locked")]] // Function or callback parameter: runs with every entity locked
#define FO_LTA_REQUIRES_COVER [[clang::annotate("fo::requires_cover")]] // Parameter: the caller holds the entity's lock
#define FO_LTA_PROVIDES_COVER __attribute__((annotate("fo::provides_cover"))) // Function, also after `extern`: its results are covered
#define FO_LTA_HOLDER_COVER __attribute__((annotate("fo::holder_cover"))) // Function or field: covered by the holder of its entity
#define FO_LTA_TRUSTED(assumption, text_print) [[clang::annotate("fo::trusted:" #assumption ":" text_print)]] // Function or class: the proofs take its text at its word
#else
#define FO_LTA_RUNS_SCRIPTS
#define FO_LTA_NO_SCRIPTS
#define FO_LTA_ACCEPTS_DESTROYED
#define FO_LTA_BEFORE_DESTRUCTION
#define FO_LTA_OWNS_DESTRUCTION
#define FO_LTA_NEVER_DESTROYED
#define FO_LTA_LOCKS_ITSELF
#define FO_LTA_ENTITY_STORAGE
#define FO_LTA_ANY_THREAD
#define FO_LTA_FIXED_HOLDER
#define FO_LTA_WORLD_LOCKED
#define FO_LTA_REQUIRES_COVER
#define FO_LTA_PROVIDES_COVER
#define FO_LTA_HOLDER_COVER
#define FO_LTA_TRUSTED(assumption, text_print)
#endif

// Strong signed 64-bit identity token whose zero value is false and whose ordering compares the stored value
// value: Signed 64-bit identity payload; zero represents an empty identity
///@ ExportValueType Name = ident Layout = int64-value
using ident_t = strong_type<int64_t, struct ident_t_, strong_type_bool_test_tag, strong_type_sortings_tag>;
static_assert(some_strong_type<ident_t>);

namespace SettingNames
{
#define SETTING_GROUP(group, ...)
#define SETTING_GROUP_END(group)
#define SETTING(type, group, name, ...) inline constexpr string_view group##_##name = #group "." #name
#include "Settings.inc"
}

// Command line arguments
using CommandLineArg = nptr<char>;

namespace CommandLineSettings
{
    inline constexpr string_view ApplyConfig {"ApplyConfig"};
    inline constexpr string_view ApplySubConfig {"ApplySubConfig"};
    inline constexpr string_view ClientLibPath {"ClientLibPath"};
    inline constexpr string_view ClientLibCompatibilityVersion {"ClientLibCompatibilityVersion"};
    inline constexpr string_view Fork {"fork"};
    inline constexpr string_view ServerServiceStart {"server-service-start"};
    inline constexpr string_view ServerServiceDelete {"server-service-delete"};
}

// One named command-line entry with the dashes removed from Name; a missing Value means an implicit
// flag rather than an explicit empty string, and both views borrow the original argv storage
struct CommandLineSetting
{
    string_view Name {};
    optional<string_view> Value {};
};

class CommandLineArgs
{
public:
    CommandLineArgs() = default;
    explicit CommandLineArgs(int32_t argc, nptr<char*> argv)
    {
        size_t arg_count {numeric_cast<size_t>(argc)};
        FO_VERIFY_AND_THROW(arg_count == 0 || argv, "Command line argument vector is null while argument count is non-zero");

        _args.resize(arg_count);

        for (size_t i {0}; i < arg_count; ++i) {
            FO_VERIFY_AND_THROW(argv[i] != nullptr, "Command line argument string is null");
            _args[i] = argv[i];
        }
    }
    explicit CommandLineArgs(const_span<CommandLineArg> args) :
        _args(args.begin(), args.end())
    {
        for (CommandLineArg arg : _args) {
            FO_VERIFY_AND_THROW(arg, "Command line argument string is null");
        }
    }

    [[nodiscard]] auto GetSettingValue(string_view name, optional<string_view> implicit_value = string_view("1")) const -> optional<string_view>;
    [[nodiscard]] auto GetSettings(string_view name = {}) const -> vector<CommandLineSetting>;
    [[nodiscard]] auto Get(size_t index) const noexcept -> string_view { return index < _args.size() ? string_view(_args[index].get()) : string_view(); }
    [[nodiscard]] auto size() const noexcept -> size_t { return _args.size(); }
    [[nodiscard]] auto empty() const noexcept -> bool { return _args.empty(); }
    [[nodiscard]] auto operator[](size_t index) const -> CommandLineArg { return _args[index]; }
    [[nodiscard]] auto begin() const noexcept { return _args.begin(); }
    [[nodiscard]] auto end() const noexcept { return _args.end(); }

    // An option names a setting, so its name starts with a letter; a dash before anything else opens a value such as -1
    static auto IsOption(string_view arg) noexcept -> bool
    {
        if (!arg.starts_with('-')) {
            return false;
        }

        string_view name {arg.substr(arg.starts_with("--") ? 2 : 1)};

        if (name.empty()) {
            return false;
        }

        char first {name.front()};
        return (first >= 'A' && first <= 'Z') || (first >= 'a' && first <= 'z');
    }

private:
    auto GetSetting(size_t index) const noexcept -> optional<CommandLineSetting>;

    vector<CommandLineArg> _args {};
};

// Owns a process's arguments in UTF-8 for an entry point SDL does not run: on Windows its argv arrives in the ANSI
// code page, which cannot carry every path, so the arguments are read from the wide command line instead
class ProgramArgs final
{
public:
    ProgramArgs(int32_t argc, nptr<char*> argv);
    ProgramArgs(const ProgramArgs&) = delete;
    ProgramArgs(ProgramArgs&&) noexcept = delete;
    auto operator=(const ProgramArgs&) = delete;
    auto operator=(ProgramArgs&&) noexcept = delete;
    ~ProgramArgs() = default;

    [[nodiscard]] auto GetArgs() const -> CommandLineArgs { return CommandLineArgs {_pointers}; }

private:
    vector<string> _values {};
    vector<CommandLineArg> _pointers {};
};

// Custom any as string
class any_t : public string
{
public:
    any_t() = default;
    explicit any_t(string other) :
        string(std::move(other))
    {
    }
};

FO_END_NAMESPACE
template<>
class std::formatter<FO_NAMESPACE any_t> : public formatter<FO_NAMESPACE string_view>
{
public:
    template<typename FormatContext>
    auto format(const FO_NAMESPACE any_t& value, FormatContext& ctx) const
    {
        return formatter<FO_NAMESPACE string_view>::format(static_cast<const FO_NAMESPACE string&>(value), ctx);
    }
};
FO_BEGIN_NAMESPACE

// 3d math types
FO_END_NAMESPACE
#define GLM_FORCE_CTOR_INIT
#define GLM_ENABLE_EXPERIMENTAL
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtx/matrix_decompose.hpp>
FO_BEGIN_NAMESPACE
using vec3 = glm::vec<3, float32_t, glm::defaultp>;
using dvec3 = glm::vec<3, float64_t, glm::defaultp>;
using mat44 = glm::mat<4, 4, float32_t, glm::defaultp>;
using dmat44 = glm::mat<4, 4, float64_t, glm::defaultp>;
using quaternion = glm::qua<float32_t, glm::defaultp>;
using dquaternion = glm::qua<float64_t, glm::defaultp>;
using color4 = glm::vec<4, float32_t, glm::defaultp>;
using dcolor4 = glm::vec<4, float64_t, glm::defaultp>;

FO_DECLARE_EXCEPTION(NotEnabled3DException);

// Atomic formatter
template<typename T>
concept some_atomic = specialization_of<T, std::atomic>;

FO_END_NAMESPACE
template<typename T>
    requires(FO_NAMESPACE some_atomic<T>)
class std::formatter<T> : public formatter<decltype(std::declval<T>().load())> // NOLINT(cert-dcl58-cpp)
{
public:
    template<typename FormatContext>
    auto format(const T& value, FormatContext& ctx) const
    {
        return formatter<decltype(std::declval<T>().load())>::format(value.load(), ctx);
    }
};
FO_BEGIN_NAMESPACE

// Event system
class EventUnsubscriberCallback final
{
    template<typename...>
    friend class EventObserver;
    friend class EventUnsubscriber;

public:
    EventUnsubscriberCallback() = delete;
    EventUnsubscriberCallback(const EventUnsubscriberCallback&) = delete;
    EventUnsubscriberCallback(EventUnsubscriberCallback&&) noexcept = default;
    auto operator=(const EventUnsubscriberCallback&) = delete;
    auto operator=(EventUnsubscriberCallback&&) noexcept -> EventUnsubscriberCallback& = default;
    ~EventUnsubscriberCallback() = default;

private:
    using Callback = function<void()>;
    explicit EventUnsubscriberCallback(FO_LTA_NO_SCRIPTS Callback cb) noexcept :
        _unsubscribeCallback {std::move(cb)}
    {
    }
    FO_LTA_NO_SCRIPTS Callback _unsubscribeCallback {};
};

class EventUnsubscriber final
{
    template<typename...>
    friend class EventObserver;

public:
    EventUnsubscriber() noexcept = default;
    EventUnsubscriber(const EventUnsubscriber&) = delete;
    EventUnsubscriber(EventUnsubscriber&&) noexcept = default;
    auto operator=(const EventUnsubscriber&) = delete;
    auto operator=(EventUnsubscriber&&) noexcept -> EventUnsubscriber& = default;
    ~EventUnsubscriber() { Unsubscribe(); }

    auto operator+=(EventUnsubscriberCallback&& cb) noexcept -> EventUnsubscriber&
    {
        _unsubscribeCallbacks.emplace_back(std::move(cb));
        return *this;
    }

    void Unsubscribe() noexcept
    {
        auto callbacks {std::move(_unsubscribeCallbacks)};
        _unsubscribeCallbacks.clear();

        for (const auto& cb : callbacks) {
            try {
                cb._unsubscribeCallback();
            }
            catch (const std::exception& ex) {
                exceptions::report_and_continue(ex);
            }
        }
    }

private:
    using Callback = function<void()>;
    explicit EventUnsubscriber(EventUnsubscriberCallback cb) noexcept { _unsubscribeCallbacks.emplace_back(std::move(cb)); }
    vector<EventUnsubscriberCallback> _unsubscribeCallbacks {};
};

template<typename... Args>
class EventObserver final
{
    template<typename...>
    friend class EventDispatcher;

public:
    using Callback = function<void(Args...)>;

    EventObserver() = default;
    EventObserver(const EventObserver&) = delete;
    EventObserver(EventObserver&&) noexcept = default;
    auto operator=(const EventObserver&) = delete;
    auto operator=(EventObserver&&) noexcept = delete;

    ~EventObserver()
    {
        if (!_subscriberCallbacks.empty()) {
            try {
                throw GenericException("Some of subscriber still subscribed", _subscriberCallbacks.size());
            }
            catch (const std::exception& ex) {
                exceptions::report_and_continue(ex);
            }
        }
    }

    auto operator+=(Callback cb) noexcept -> EventUnsubscriberCallback
    {
        auto it {_subscriberCallbacks.insert(_subscriberCallbacks.end(), std::move(cb))};
        return EventUnsubscriberCallback([this, it]() FO_DEFERRED { _subscriberCallbacks.erase(it); });
    }

private:
    list<Callback> _subscriberCallbacks {};
};

template<typename... Args>
class EventDispatcher final
{
public:
    using ObserverType = EventObserver<Args...>;

    EventDispatcher() = delete;
    explicit EventDispatcher(ptr<ObserverType> obs) :
        _observer {obs}
    {
    }
    EventDispatcher(const EventDispatcher&) = delete;
    EventDispatcher(EventDispatcher&&) noexcept = default;
    auto operator=(const EventDispatcher&) = delete;
    auto operator=(EventDispatcher&&) noexcept -> EventDispatcher& = default;
    ~EventDispatcher() = default;

    FO_LTA_RUNS_SCRIPTS auto operator()(Args&&... args) -> EventDispatcher&
    {
        if (!_observer->_subscriberCallbacks.empty()) {
            for (auto& cb : _observer->_subscriberCallbacks) {
                cb(args...);
            }
        }

        return *this;
    }

private:
    ptr<ObserverType> _observer;
};

// Valid plain data for properties
template<typename T>
concept some_property_plain_type = std::is_standard_layout_v<T> && !some_strong_type<T> && !std::same_as<T, any_t> && //
    !std::is_arithmetic_v<T> && !std::is_enum_v<T> && !vector_collection<T> && !map_collection<T> && //
    std::has_unique_object_representations_v<T> && !std::is_convertible_v<T, string_view>;
static_assert(!some_property_plain_type<string>);
static_assert(!some_property_plain_type<string_view>);
static_assert(!some_property_plain_type<hstring>);
static_assert(!some_property_plain_type<any_t>);

// Generic constants
static constexpr string_view LOCAL_CONFIG_NAME {"LocalSettings.focfg"};

// Property type in network interaction
enum class NetProperty : uint8_t
{
    None = 0,
    Game, // No extra args
    Player, // No extra args
    Critter, // One extra arg: cr_id
    Chosen, // No extra args
    MapItem, // One extra arg: item_id
    CritterItem, // Two extra args: cr_id item_id
    ChosenItem, // One extra arg: item_id
    Map, // No extra args
    Location, // No extra args
    CustomEntity, // One extra arg: id
};

// Component of the map-cell position and size value types
#if FO_MAP_WIDE_COORDS
using mcoord_t = int32_t;
#else
using mcoord_t = int16_t;
#endif

// Generic fixed game settings
struct GameSettings
{
#if FO_GEOMETRY == 1
    static constexpr bool HEXAGONAL_GEOMETRY {true};
    static constexpr bool SQUARE_GEOMETRY {false};
    static constexpr int32_t MAP_DIR_COUNT {6};
#elif FO_GEOMETRY == 2
    static constexpr bool HEXAGONAL_GEOMETRY {false};
    static constexpr bool SQUARE_GEOMETRY {true};
    static constexpr int32_t MAP_DIR_COUNT {8};
#else
#error FO_GEOMETRY not specified
#endif
    static constexpr int32_t MAP_HEX_WIDTH {FO_MAP_HEX_WIDTH};
    static constexpr int32_t MAP_HEX_HEIGHT {FO_MAP_HEX_HEIGHT};
    static constexpr int32_t MAP_HEX_LINE_HEIGHT {HEXAGONAL_GEOMETRY ? (MAP_HEX_HEIGHT * 3) / 4 : MAP_HEX_HEIGHT / 2};
    static constexpr float32_t MAP_CAMERA_ANGLE {const_numeric_cast<float32_t>(FO_MAP_CAMERA_ANGLE)};
    static constexpr float32_t MIN_ZOOM {0.05f};
    static constexpr float32_t MAX_ZOOM {20.0f};
    static constexpr int32_t DEFAULT_MAP_SIZE {200};
    static constexpr int32_t MIN_MAP_SIZE {10};
    static constexpr int32_t MAX_MAP_SIZE {FO_MAP_MAX_SIZE};
    // Widest map side the engine orders at any coordinate width: the client sprite draw-order key holds a cell X in
    // 22 bits and a screen row, at most twice a side, in 24 bits (MapSpriteList::MakeDrawOrderPos)
    static constexpr int32_t MAP_SIZE_LIMIT {4194304};
    static constexpr size_t CLIENT_MAP_CHUNK_SIDE {16};
    static constexpr size_t SERVER_MAP_CHUNK_SIDE {16};
};

// Pixel positions add a hex-size bound where they are computed
static_assert(GameSettings::MAX_MAP_SIZE >= GameSettings::DEFAULT_MAP_SIZE, "FO_MAP_MAX_SIZE is below the default Mapper map size 200");
static_assert(GameSettings::MAX_MAP_SIZE <= std::numeric_limits<mcoord_t>::max(), "FO_MAP_MAX_SIZE exceeds the map coordinate type; maps above 32767 need FO_MAP_WIDE_COORDS");
static_assert(GameSettings::MAX_MAP_SIZE <= GameSettings::MAP_SIZE_LIMIT, "FO_MAP_MAX_SIZE exceeds 4194304, the widest map side the sprite draw-order key orders");

// Opaque info-message identifiers: the engine itself sends only NetLoginScriptFail, projects add their own values with `///@ Enum EngineInfoMessage Name = Value` and own their text
///@ ExportEnum
enum class EngineInfoMessage : uint16_t
{
    None = 0, // Selects no information message
    NetLoginScriptFail = 1048, // Identifies authentication rejected because a project login script failed
};

static constexpr uint32_t FO_UPDATER_VERSION {6};

#ifndef FO_UPDATE_MANIFEST_SIGNATURE_REQUIRED
#define FO_UPDATE_MANIFEST_SIGNATURE_REQUIRED 0
#endif

#ifndef FO_UPDATE_MANIFEST_MIN_RELEASE_SEQUENCE
#define FO_UPDATE_MANIFEST_MIN_RELEASE_SEQUENCE 1
#endif

#ifndef FO_UPDATE_MANIFEST_TRUSTED_PUBLIC_KEYS
#define FO_UPDATE_MANIFEST_TRUSTED_PUBLIC_KEYS ""
#endif

#ifndef FO_UPDATE_MANIFEST_DEVELOPMENT_PUBLIC_KEYS
#define FO_UPDATE_MANIFEST_DEVELOPMENT_PUBLIC_KEYS ""
#endif

#ifndef FO_UPDATE_MANIFEST_ALLOW_PACKAGED_DEVELOPMENT_KEYS
#define FO_UPDATE_MANIFEST_ALLOW_PACKAGED_DEVELOPMENT_KEYS 0
#endif

enum class UpdatePlatform : uint8_t
{
    Unknown = 0,
    Windows = 1,
    Linux = 2,
    Android = 3,
    MacOS = 4,
    IOS = 5,
    Web = 6,
};

enum class UpdateFileTarget : uint8_t
{
    ClientResources = 0,
    ClientBinaries = 1,
};

// Network messages
enum class NetMessage : uint8_t
{
    Handshake = 1,
    Disconnect = 2,
    HandshakeAnswer = 3,
    InitData = 4,
    LoginSuccess = 7,
    Ping = 15,
    PlaceToGameComplete = 17,
    GetUpdateFile = 19,
    UpdateFileData = 23,
    AddCritter = 25,
    RemoveCritter = 27,
    InfoMessage = 32,
    SendCritterDir = 41,
    CritterDir = 42,
    SendCritterMoveFinished = 44,
    SendCritterMove = 45,
    SendStopCritterMove = 46,
    CritterMove = 47,
    CritterMoveSpeed = 48,
    CritterPos = 49,
    CritterAttachments = 50,
    CritterVisibilityMode = 51,
    CritterTeleport = 52,
    SendCritterMoveLease = 53,
    CritterMoveLease = 54,
    ChosenAddItem = 65,
    ChosenRemoveItem = 66,
    AddItemOnMap = 71,
    RemoveItemFromMap = 74,
    SomeItems = 83,
    CritterInventory = 93,
    TimeSync = 107,
    LoadMap = 109,
    RemoteCall = 111,
    ViewMap = 115,
    AddCustomEntity = 116,
    RemoveCustomEntity = 117,
    Property = 120,
    SendProperty = 121,
    HashList = 122,
    UnresolvedHash = 123,
    SendLanguage = 124,
    TextList = 125,
    ReportUpdateSource = 126,
};

enum class EngineSideKind : uint8_t
{
    ServerSide,
    ClientSide,
    MapperSide,
};

static constexpr size_t MAX_CALL_ARGS {FO_MAX_CALL_ARGS};

struct StructLayoutDesc;
struct RefTypeDesc;
class PropertyRegistrar;

struct BaseTypeDesc
{
    string Name {};
    hstring HashedName {};
    bool IsObject {}; // entity, string, hstring, any, structs, ref types
    bool IsEntity {};
    bool IsGlobalEntity {};
    bool IsString {}; // string, any
    bool IsHashedString {};
    bool IsEnum {};
    bool IsPrimitive {}; // IsInt or IsFloat or IsBool
    bool IsInt {};
    bool IsSignedInt {};
    bool IsInt8 {};
    bool IsInt16 {};
    bool IsInt32 {};
    bool IsInt64 {};
    bool IsUInt8 {};
    bool IsUInt16 {};
    bool IsUInt32 {};
    bool IsUInt64 {};
    bool IsFloat {};
    bool IsSingleFloat {};
    bool IsDoubleFloat {};
    bool IsBool {};
    bool IsStruct {};
    bool IsSimpleStruct {}; // Layout size is one primitive type
    bool IsComplexStruct {}; // Layout more than one primitive
    bool IsRefType {};
    bool IsSingleton {};
    bool IsFixedType {};
    bool IsEntityProto {};
    bool IsAbstractEntity {};
    nptr<const BaseTypeDesc> EnumUnderlyingType {};
    nptr<const StructLayoutDesc> StructLayout {};
    nptr<const RefTypeDesc> RefType {};
    size_t Size {};
};

inline auto operator==(const BaseTypeDesc& left, const BaseTypeDesc& right) noexcept -> bool
{
    return left.Name == right.Name;
}

enum class ComplexTypeKind : uint8_t
{
    None = 0,
    Simple = 1,
    Array = 2,
    Dict = 3,
    DictOfArray = 4,
    Callback = 5,
};

struct ComplexTypeDesc
{
    ComplexTypeKind Kind {};
    BaseTypeDesc BaseType {};
    optional<BaseTypeDesc> KeyType {};
    shared_ptr<vector<ComplexTypeDesc>> CallbackArgs {};
    bool IsMutable {};
};

inline auto IsTypeDefined(const ComplexTypeDesc& type) noexcept -> bool
{
    return type.Kind != ComplexTypeKind::None;
}

inline auto operator==(const ComplexTypeDesc& left, const ComplexTypeDesc& right) noexcept -> bool
{
    return left.Kind == right.Kind && left.BaseType == right.BaseType && left.KeyType == right.KeyType && left.CallbackArgs == right.CallbackArgs && left.IsMutable == right.IsMutable;
}

// More synchronization-cover markers for script exports: like FO_LTA_REQUIRES_COVER and FO_LTA_PROVIDES_COVER above, they
// reach codegen and, outside the lifetime audit, never the compiler
#define FO_RETURNS_PARENT
#define FO_RETURNS_ANCESTOR

// The raw synchronization surface, marked where it is exported: naming these in the analyzer would let a
// rename here disarm a rule with nothing left to notice it
#define FO_COVER_PROBE
#if FO_LTA_ENABLED
#define FO_COVER_PRIMITIVE __attribute__((annotate("fo::locks_for_scripts"))) // The proofs do not miss a lock that serves the calling script
#define FO_SINGLETON_LOCK __attribute__((annotate("fo::locks_for_scripts")))
#else
#define FO_COVER_PRIMITIVE
#define FO_SINGLETON_LOCK
#endif

struct ArgDesc
{
    string Name {};
    ComplexTypeDesc Type {};
    bool Nullable {};
    string DefaultValue {};

    // The caller must already hold synchronization cover for this argument
    bool RequiresCover {};
};

struct FieldDesc
{
    string Name {};
    BaseTypeDesc Type {};
    size_t Offset {};
};

struct FuncCallData;

struct MethodDesc
{
    using CallType = void (*)(FuncCallData&);

    string Name {};
    vector<ArgDesc> Args {};
    ComplexTypeDesc Ret {};
    CallType Call {};
    bool GlobalGetter {};
    bool Getter {};
    bool Setter {};
    bool PassOwnership {};
    bool ReturnNullable {};
    bool Async {};
    // A query that changes no state, so a native script hook, which runs read-only, may call it
    bool ReadOnly {};

    // A downward accessor: the entities it returns live under its receiver in the sync hierarchy, so the receiver's
    // cover already covers them. Declared with FO_LTA_PROVIDES_COVER before the return type
    bool ReturnProvidesCover {};

    // An upward accessor: it returns the receiver's sync-hierarchy parent (FO_RETURNS_PARENT) or some ancestor
    // (FO_RETURNS_ANCESTOR). The receiver's own cover does not reach it; cover declared with that reach does
    bool ReturnIsParent {};
    bool ReturnIsAncestor {};

    // The raw surface script code never reaches for directly: the primitive that replaces the held set, the
    // question about what is held, and the singleton bucket lock
    bool IsCoverPrimitive {};
    bool IsCoverProbe {};
    bool IsSingletonLock {};
};

// A value type (IsStruct) is plain data: packed fields, no tail padding, and a native twin of the same size that is
// trivially copyable, so every consumer moves it with memcpy. Anything holding complex data is a ref type instead
struct StructLayoutDesc
{
    size_t NativeSize {};
    vector<FieldDesc> Fields {};
    size_t Size {};
};

struct RefTypeDesc
{
    vector<MethodDesc> Methods {};
    nptr<const PropertyRegistrar> FieldsRegistrar {};
    bool IsDynamicLayout {};
};

// Who receives an outbound remote call: the caller's own peer, or the players observing a server critter
enum class RemoteCallAudience : uint8_t
{
    Owner,
    Observers,
};

template<typename Fn>
void VisitBaseTypePrimitive(void* p, const BaseTypeDesc& type, FO_LTA_NO_SCRIPTS const Fn& fn)
{
    FO_VERIFY_AND_THROW(p, "Value pointer is null");

    if (type.IsBool) {
        fn(*cast_from_void<bool*>(p));
        return;
    }
    else if (type.IsInt && type.IsSignedInt) {
        switch (type.Size) {
        case 1: {
            fn(*cast_from_void<int8_t*>(p));
            return;
        }
        case 2: {
            fn(*cast_from_void<int16_t*>(p));
            return;
        }
        case 4: {
            fn(*cast_from_void<int32_t*>(p));
            return;
        }
        case 8: {
            fn(*cast_from_void<int64_t*>(p));
            return;
        }
        default:
            break;
        }
    }
    else if (type.IsInt && !type.IsSignedInt) {
        switch (type.Size) {
        case 1: {
            fn(*cast_from_void<uint8_t*>(p));
            return;
        }
        case 2: {
            fn(*cast_from_void<uint16_t*>(p));
            return;
        }
        case 4: {
            fn(*cast_from_void<uint32_t*>(p));
            return;
        }
        case 8: {
            fn(*cast_from_void<uint64_t*>(p));
            return;
        }
        default:
            break;
        }
    }
    else if (type.IsFloat) {
        if (type.IsSingleFloat) {
            fn(*cast_from_void<float32_t*>(p));
            return;
        }
        else if (type.IsDoubleFloat) {
            fn(*cast_from_void<float64_t*>(p));
            return;
        }
    }
    else if (type.IsHashedString) {
        fn(*cast_from_void<hstring*>(p));
        return;
    }
    else if (type.IsEnum) {
        VisitBaseTypePrimitive(p, *type.EnumUnderlyingType, fn);
        return;
    }
    else if (type.IsStruct) {
        for (const auto& field : type.StructLayout->Fields) {
            VisitBaseTypePrimitive(cast_from_void<uint8_t*>(p).get() + field.Offset, field.Type, fn);
        }

        return;
    }

    throw GenericException("Type is not visitable", type.Name);
}

template<typename Fn>
void VisitBaseTypePrimitive(const void* p, const BaseTypeDesc& type, FO_LTA_NO_SCRIPTS const Fn& fn)
{
    FO_VERIFY_AND_THROW(p, "Value pointer is null");

    if (type.IsBool) {
        fn(*cast_from_void<const bool*>(p));
        return;
    }
    else if (type.IsInt && type.IsSignedInt) {
        switch (type.Size) {
        case 1: {
            fn(*cast_from_void<const int8_t*>(p));
            return;
        }
        case 2: {
            fn(*cast_from_void<const int16_t*>(p));
            return;
        }
        case 4: {
            fn(*cast_from_void<const int32_t*>(p));
            return;
        }
        case 8: {
            fn(*cast_from_void<const int64_t*>(p));
            return;
        }
        default:
            break;
        }
    }
    else if (type.IsInt && !type.IsSignedInt) {
        switch (type.Size) {
        case 1: {
            fn(*cast_from_void<const uint8_t*>(p));
            return;
        }
        case 2: {
            fn(*cast_from_void<const uint16_t*>(p));
            return;
        }
        case 4: {
            fn(*cast_from_void<const uint32_t*>(p));
            return;
        }
        case 8: {
            fn(*cast_from_void<const uint64_t*>(p));
            return;
        }
        default:
            break;
        }
    }
    else if (type.IsFloat) {
        if (type.IsSingleFloat) {
            fn(*cast_from_void<const float32_t*>(p));
            return;
        }
        else if (type.IsDoubleFloat) {
            fn(*cast_from_void<const float64_t*>(p));
            return;
        }
    }
    else if (type.IsHashedString) {
        fn(*cast_from_void<const hstring*>(p));
        return;
    }
    else if (type.IsEnum) {
        VisitBaseTypePrimitive(p, *type.EnumUnderlyingType, fn);
        return;
    }
    else if (type.IsStruct) {
        for (const auto& field : type.StructLayout->Fields) {
            VisitBaseTypePrimitive(cast_from_void<const uint8_t*>(p).get() + field.Offset, field.Type, fn);
        }

        return;
    }

    throw GenericException("Type is not visitable", type.Name);
}

template<typename Fn>
decltype(auto) VisitBaseTypePrimitive(ptr<const void> a, ptr<const void> b, const BaseTypeDesc& type, FO_LTA_NO_SCRIPTS Fn&& fn)
{
    if (type.IsBool) {
        return fn(*cast_from_void<const bool*>(a.get()), *cast_from_void<const bool*>(b.get()));
    }
    else if (type.IsInt && type.IsSignedInt) {
        switch (type.Size) {
        case 1: {
            return fn(*cast_from_void<const int8_t*>(a.get()), *cast_from_void<const int8_t*>(b.get()));
        }
        case 2: {
            return fn(*cast_from_void<const int16_t*>(a.get()), *cast_from_void<const int16_t*>(b.get()));
        }
        case 4: {
            return fn(*cast_from_void<const int32_t*>(a.get()), *cast_from_void<const int32_t*>(b.get()));
        }
        case 8: {
            return fn(*cast_from_void<const int64_t*>(a.get()), *cast_from_void<const int64_t*>(b.get()));
        }
        default:
            break;
        }
    }
    else if (type.IsInt && !type.IsSignedInt) {
        switch (type.Size) {
        case 1: {
            return fn(*cast_from_void<const uint8_t*>(a.get()), *cast_from_void<const uint8_t*>(b.get()));
        }
        case 2: {
            return fn(*cast_from_void<const uint16_t*>(a.get()), *cast_from_void<const uint16_t*>(b.get()));
        }
        case 4: {
            return fn(*cast_from_void<const uint32_t*>(a.get()), *cast_from_void<const uint32_t*>(b.get()));
        }
        case 8: {
            return fn(*cast_from_void<const uint64_t*>(a.get()), *cast_from_void<const uint64_t*>(b.get()));
        }
        default:
            break;
        }
    }
    else if (type.IsFloat) {
        if (type.IsSingleFloat) {
            return fn(*cast_from_void<const float32_t*>(a.get()), *cast_from_void<const float32_t*>(b.get()));
        }
        else if (type.IsDoubleFloat) {
            return fn(*cast_from_void<const float64_t*>(a.get()), *cast_from_void<const float64_t*>(b.get()));
        }
    }
    else if (type.IsHashedString) {
        return fn(*cast_from_void<const hstring*>(a.get()), *cast_from_void<const hstring*>(b.get()));
    }
    else if (type.IsEnum) {
        return VisitBaseTypePrimitive(a, b, *type.EnumUnderlyingType, std::forward<Fn>(fn));
    }
    else if (type.IsSimpleStruct) {
        const auto& field {type.StructLayout->Fields.front()};
        return VisitBaseTypePrimitive(a, b, field.Type, std::forward<Fn>(fn));
    }

    throw GenericException("Type is not binary visitable", type.Name);
}

FO_DECLARE_EXCEPTION(TypeResolveException);
FO_DECLARE_EXCEPTION(EnumResolveException);

class ProtoEntity;

class NameResolver
{
public:
    [[nodiscard]] virtual auto GetBaseType(string_view type_str) const -> const BaseTypeDesc& = 0;
    [[nodiscard]] virtual auto ResolveComplexType(string_view type_str) const -> ComplexTypeDesc = 0;
    [[nodiscard]] virtual auto ResolveEnumValue(string_view enum_value_name, nptr<bool> failed = nullptr) const -> int32_t = 0;
    [[nodiscard]] virtual auto ResolveEnumValue(string_view enum_name, string_view value_name, nptr<bool> failed = nullptr) const -> int32_t = 0;
    [[nodiscard]] virtual auto ResolveEnumValueName(string_view enum_name, int32_t value, nptr<bool> failed = nullptr) const -> string_view = 0;
    [[nodiscard]] virtual auto CheckMigrationRule(hstring rule_name, hstring extra_info, hstring target) const noexcept -> optional<hstring> = 0;
    [[nodiscard]] virtual auto GetProtoEntity(hstring type_name, hstring proto_id) const noexcept -> nptr<const ProtoEntity> = 0;

    virtual ~NameResolver() = default;
};

class FrameBalancer
{
public:
    FrameBalancer() = default;
    FrameBalancer(bool enabled, int32_t frame_rate_cap);

    [[nodiscard]] auto IsEnabled() const noexcept -> bool { return _enabled; }
    [[nodiscard]] auto GetFrameRateCap() const noexcept -> int32_t { return _frameRateCap; }

    // The running loop already ends with the new cap; a changed cap starts without the time debt of the previous one
    void SetFrameRateCap(int32_t frame_rate_cap) noexcept;
    void StartLoop();
    void EndLoop();

private:
    bool _enabled {};
    int32_t _frameRateCap {};
    nanotime _loopStart {};
    timespan _loopDuration {};
    timespan _idleTimeBalance {};
};

// Interthread communication between server and client
using InterthreadDataCallback = function<void(span<const uint8_t>)>;

// What a client leaves with a listener. The server calls it while it holds locks, so it only takes the bytes
struct InterthreadClientEnd
{
    FO_LTA_NO_SCRIPTS InterthreadDataCallback Receive {};
};

using InterthreadListener = copyable_function<InterthreadDataCallback(InterthreadClientEnd)>;

// One table for the process, keyed by virtual port, so an embedded client finds the server running beside it.
// Listeners are handed out by copy and called outside the table's lock
auto AddInterthreadListener(uint16_t port, InterthreadListener listener) -> bool;
auto RemoveInterthreadListener(uint16_t port) -> bool;
auto FindInterthreadListener(uint16_t port) -> optional<InterthreadListener>;
auto HasInterthreadListener(uint16_t port) -> bool;

// Persistent critter animation posture passed to model animation resolution
///@ ExportEnum
enum class CritterStateAnim : uint16_t
{
    None = 0, // No persistent critter animation posture is selected
};

// Requested critter movement or pose animation passed to model animation resolution
///@ ExportEnum
enum class CritterActionAnim : uint16_t
{
    None = 0, // No action animation is requested
};

// Playback request context; projects choose opaque animation identifiers for each context
///@ ExportEnum
enum class CritterAnimationContext : uint8_t
{
    Default = 0, // Select the normal presentation
    Moving = 1, // Select forward locomotion
    MovingBack = 2, // Select backward locomotion
    TurnLeft = 3, // Select an in-place left turn
    TurnRight = 4, // Select an in-place right turn
    Action = 5, // Select a queued one-shot animation
};

// Independent playback controls returned by project animation selection
///@ ExportEnum
enum class CritterAnimationFlags : uint8_t
{
    None = 0, // Advance by elapsed time
    Freeze = 1, // Hold the selected normalized animation time
    Movement = 2, // Align sprite frames and visual offsets with movement displacement
};

// Perspective used by critter visibility queries: either direction or their union
///@ ExportEnum
enum class CritterSeeType : uint8_t
{
    Any = 0, // Returns the union of incoming and outgoing critter visibility relations
    WhoSeeMe = 1, // Selects critters whose visibility relation currently includes this critter
    WhoISee = 2, // Selects critters currently visible to this critter
};

// Visibility override applied to a critter independently of normal perception checks
///@ ExportEnum
enum class CritterVisibilityMode : uint8_t
{
    None = 0, // Applies no full-visibility override and uses normal perception rules
    Full = 1, // Forces the target into full visibility for the selected relation
};

// Exclusive filter for selecting critters by player-or-NPC ownership
///@ ExportEnum
enum class CritterFindType : uint8_t
{
    Any = 0, // Selects critters without filtering player ownership
    Players = 1, // Selects player-controlled critters
    NonPlayers = 2, // Selects critters not controlled by a player
};

// Current ownership location of an item: map hex, critter inventory, item container, or no owner
///@ ExportEnum
enum class ItemOwnership : uint8_t
{
    MapHex = 0, // Item is placed directly on a map hex
    CritterInventory = 1, // Item belongs directly to the inventory of its critter
    ItemContainer = 2, // Item is nested inside another item used as a container
    Nowhere = 3, // Item has no map, critter, or item-container owner
};

// Movement notifications for a critter footprint touching trigger items
///@ ExportEnum
enum class TriggerPolicyType : uint8_t
{
    GroupBoundary = 0, // Enter and leave a connected group of identical triggers once
    ItemBoundary = 1, // Enter and leave each item independently, including its whole mesh
    EachStep = 2, // Enter once per step touching the group at the destination and leave on last contact loss
};

// Wall-corner orientation used by map geometry and corner-aware rendering
///@ ExportEnum
enum class CornerType : uint8_t
{
    NorthSouth = 0, // Selects the combined north-south wall-corner orientation
    West = 1, // Selects the west-facing wall-corner orientation
    East = 2, // Selects the east-facing wall-corner orientation
    South = 3, // Selects the south-facing wall-corner orientation
    North = 4, // Selects the north-facing wall-corner orientation
    EastWest = 5, // Selects the combined east-west wall-corner orientation
};

// Policy for generating occupied hexes around a multihex prototype
///@ ExportEnum
enum class MultihexGenerationType : uint8_t
{
    None = 0, // Disables Mapper coalescing of item placements into a multihex mesh
    SameSibling = 1, // Coalesces spatially adjacent compatible sibling items into one incrementally grown multihex mesh
    AnyUnique = 2, // Coalesces compatible same-prototype items into distinct full-map groups without requiring adjacency
};

// The manual-scroll intent a view is currently under. Input decides it, the view consumes it, and the two
// never share a field: a direction is a per-frame intent, not a value anyone configures
///@ ExportEnum
enum class ScrollDirection : uint8_t
{
    None = 0, // No manual-scroll direction is active
    Left = 0x01, // Scroll toward the left edge
    Right = 0x02, // Scroll toward the right edge
    Up = 0x04, // Scroll toward the upper edge
    Down = 0x08, // Scroll toward the lower edge
};

// The layers a map view draws. The mapper hides one to work on another, so the visible set is editor state
// the view is told about - a value that changes while the tool runs is not something anyone configures
///@ ExportEnum
enum class MapLayers : uint8_t
{
    None = 0, // Draw none of the optional map layers
    Items = 0x01, // Draw map items
    Scenery = 0x02, // Draw scenery objects
    Walls = 0x04, // Draw wall objects
    Critters = 0x08, // Draw critters
    Tiles = 0x10, // Draw ground tiles
    Roof = 0x20, // Draw roof tiles
    Fast = 0x40, // Draw the fast-rendered layer
    All = 0x7F, // Draw every map layer
};

class SpriteSheet;

class AnimationResolver
{
public:
    [[nodiscard]] virtual auto ResolveCritterAnimationSprite(hstring model_name, CritterStateAnim state_anim, CritterActionAnim action_anim) -> shared_ptr<SpriteSheet> = 0;
    [[nodiscard]] virtual auto ResolveCritterAnimationSubstitute(hstring base_model_name, CritterStateAnim base_state_anim, CritterActionAnim base_action_anim, hstring& model_name, CritterStateAnim& state_anim, CritterActionAnim& action_anim) -> bool = 0;

    virtual ~AnimationResolver() = default;
};

FO_END_NAMESPACE

#endif // FO_PRECOMPILED_HEADER_GUARD
