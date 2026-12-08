// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Application.h"

FO_BEGIN_NAMESPACE

static constexpr timespan IDLE_TIME_BALANCE_FLOOR {-std::chrono::milliseconds {1000}};

struct InterthreadData
{
    mutex ListenersLocker {};
    map<uint16_t, InterthreadListener> Listeners FO_TSA_GUARDED_BY(ListenersLocker) {};
};
FO_GLOBAL_DATA(InterthreadData, Interthread);

bool IsTestingInProgress {};

auto CommandLineArgs::GetSettingValue(string_view name, optional<string_view> implicit_value) const -> optional<string_view>
{
    for (size_t i {_args.size()}; i > 0; --i) {
        optional<CommandLineSetting> setting {GetSetting(i - 1)};

        if (!setting || setting->Name != name) {
            continue;
        }

        if (setting->Value) {
            return setting->Value;
        }

        if (implicit_value) {
            return implicit_value;
        }
    }

    return std::nullopt;
}

auto CommandLineArgs::GetSettings(string_view name) const -> vector<CommandLineSetting>
{
    vector<CommandLineSetting> result {};

    for (size_t i {0}; i < _args.size(); i++) {
        optional<CommandLineSetting> setting {GetSetting(i)};

        if (setting && (name.empty() || setting->Name == name)) {
            result.emplace_back(setting.value());
        }
    }

    return result;
}

auto CommandLineArgs::GetSetting(size_t index) const noexcept -> optional<CommandLineSetting>
{
    if (index >= _args.size()) {
        return std::nullopt;
    }

    string_view arg {Get(index)};

    if (!IsOption(arg)) {
        return std::nullopt;
    }

    string_view name {strvex(arg.substr(arg.starts_with("--") ? 2 : 1)).trim().strv()};
    optional<string_view> value {};

    // Checked on the raw next argument, so a negative number stays a value
    if (index + 1 < _args.size() && !IsOption(Get(index + 1))) {
        value = Get(index + 1);
    }

    return CommandLineSetting {name, value};
}

ProgramArgs::ProgramArgs(int32_t argc, nptr<char*> argv)
{
    optional<vector<string>> platform_args {platform::get_command_line_args()};

    if (platform_args.has_value()) {
        _values = std::move(platform_args.value());
    }
    else {
        CommandLineArgs narrow_args {argc, argv};

        for (size_t i {0}; i < narrow_args.size(); i++) {
            _values.emplace_back(narrow_args.Get(i));
        }
    }

    _pointers.reserve(_values.size());

    for (string& value : _values) {
        _pointers.emplace_back(value.data());
    }
}

auto AddInterthreadListener(uint16_t port, InterthreadListener listener) -> bool
{
    scoped_lock locker {Interthread->ListenersLocker};

    return Interthread->Listeners.emplace(port, std::move(listener)).second;
}

auto RemoveInterthreadListener(uint16_t port) -> bool
{
    scoped_lock locker {Interthread->ListenersLocker};

    return Interthread->Listeners.erase(port) != 0;
}

auto FindInterthreadListener(uint16_t port) -> optional<InterthreadListener>
{
    scoped_lock locker {Interthread->ListenersLocker};

    auto it {Interthread->Listeners.find(port)};

    if (it == Interthread->Listeners.end()) {
        return std::nullopt;
    }

    return it->second;
}

auto HasInterthreadListener(uint16_t port) -> bool
{
    scoped_lock locker {Interthread->ListenersLocker};

    return Interthread->Listeners.contains(port);
}

auto GetRemoteCallSimpleValueMinWireSize(const BaseTypeDesc& type) -> size_t
{
    if (type.IsPrimitive || type.IsEnum) {
        FO_VERIFY_AND_THROW(type.Size != 0, "Remote call plain argument type has zero size", type.Name);
        return type.Size;
    }
    if (type.IsString || type.IsRefType) {
        return sizeof(uint32_t);
    }
    if (type.IsHashedString) {
        return sizeof(hstring::hash_t);
    }
    if (type.IsStruct) {
        FO_VERIFY_AND_THROW(type.StructLayout, "Remote call struct layout is null", type.Name);

        size_t min_size {0};

        for (const auto& field : type.StructLayout->Fields) {
            size_t field_min_size {GetRemoteCallSimpleValueMinWireSize(field.Type)};
            FO_VERIFY_AND_THROW(field_min_size <= std::numeric_limits<size_t>::max() - min_size, "Remote call struct minimum serialized size overflows", type.Name);
            min_size += field_min_size;
        }

        return min_size;
    }

    throw NotSupportedException("Unsupported simple remote call argument type", type.Name);
}

auto HasRemoteCallFixedWireSize(const BaseTypeDesc& type) -> bool
{
    return type.IsPrimitive || type.IsEnum || type.IsHashedString || type.IsStruct;
}

auto FindRemoteCallLimit(RemoteCallArgLimits& limits, const ComplexTypeDesc& type, string_view selector) -> nptr<RemoteCallLimit>
{
    bool is_collection {type.Kind == ComplexTypeKind::Array || type.Kind == ComplexTypeKind::Dict || type.Kind == ComplexTypeKind::DictOfArray};
    bool is_dict {type.Kind == ComplexTypeKind::Dict || type.Kind == ComplexTypeKind::DictOfArray};
    bool value_size_varies {type.Kind == ComplexTypeKind::DictOfArray || (type.Kind == ComplexTypeKind::Dict && !HasRemoteCallFixedWireSize(type.BaseType))};
    bool item_size_varies {!HasRemoteCallFixedWireSize(type.BaseType)};

    // MaxBytes of a whole collection of fixed-size items stays valid: it narrows the bound its counts give
    if (selector == "MaxBytes" && (is_collection || (type.Kind == ComplexTypeKind::Simple && !HasRemoteCallFixedWireSize(type.BaseType)))) {
        return &limits.Arg.MaxBytes;
    }
    if (selector == "MaxCount" && is_collection) {
        return &limits.Arg.MaxCount;
    }
    if (selector == "Key.MaxBytes" && is_dict && !HasRemoteCallFixedWireSize(type.KeyType.value())) {
        return &limits.Key.MaxBytes;
    }
    if (selector == "Value.MaxBytes" && value_size_varies) {
        return &limits.Value.MaxBytes;
    }
    if (selector == "Value.MaxCount" && type.Kind == ComplexTypeKind::DictOfArray) {
        return &limits.Value.MaxCount;
    }
    if (selector == "Item.MaxBytes" && type.Kind == ComplexTypeKind::Array && item_size_varies) {
        return &limits.Item.MaxBytes;
    }
    if (selector == "Value.Item.MaxBytes" && type.Kind == ComplexTypeKind::DictOfArray && item_size_varies) {
        return &limits.Item.MaxBytes;
    }

    return nullptr;
}

auto IsRemoteCallArgBounded(const ComplexTypeDesc& type, const RemoteCallArgLimits& limits) -> bool
{
    auto is_declared {[](const RemoteCallLimit& limit) { return limit.Value != 0 || !limit.SettingName.empty(); }};
    auto is_node_bounded {[&](const BaseTypeDesc& node_type, const RemoteCallNodeLimits& node) { return HasRemoteCallFixedWireSize(node_type) || is_declared(node.MaxBytes); }};

    // A whole-argument MaxBytes does not count: each level needs its own count and each value of variable size its own size
    if (type.Kind == ComplexTypeKind::Simple) {
        return is_node_bounded(type.BaseType, limits.Arg);
    }
    if (type.Kind == ComplexTypeKind::Array) {
        return is_declared(limits.Arg.MaxCount) && is_node_bounded(type.BaseType, limits.Item);
    }
    if (type.Kind == ComplexTypeKind::Dict) {
        return is_declared(limits.Arg.MaxCount) && is_node_bounded(type.KeyType.value(), limits.Key) && is_node_bounded(type.BaseType, limits.Value);
    }
    if (type.Kind == ComplexTypeKind::DictOfArray) {
        return is_declared(limits.Arg.MaxCount) && is_node_bounded(type.KeyType.value(), limits.Key) && is_declared(limits.Value.MaxCount) && is_node_bounded(type.BaseType, limits.Item);
    }

    return false;
}

auto ParseRemoteCallLimitValue(string_view text) -> optional<int64_t>
{
    // Eighteen digits always fit int64_t, so the conversion below cannot overflow
    if (text.empty() || text.size() > 18 || !std::ranges::all_of(text, [](char ch) { return ch >= '0' && ch <= '9'; })) {
        return std::nullopt;
    }

    return strvex(text).to_int64();
}

FrameBalancer::FrameBalancer(bool enabled, int32_t sleep, int32_t fixed_fps) :
    _enabled {enabled && (sleep >= 0 || fixed_fps > 0)},
    _sleep {std::chrono::milliseconds {std::max(sleep, 0)}},
    _yieldAfterLoop {sleep == 0},
    _fixedFps {fixed_fps}
{
}

void FrameBalancer::StartLoop()
{
    if (!_enabled) {
        return;
    }

    _loopStart = nanotime::now();
}

void FrameBalancer::EndLoop()
{
    FO_TRACE_ZONE(App);

    if (!_enabled) {
        return;
    }

    _loopDuration = nanotime::now() - _loopStart;

    // A frame rate cap outranks the plain per-frame sleep, so a config that keeps Sleep 0 can still be capped
    if (_fixedFps > 0) {
        timespan target_time {std::chrono::nanoseconds(iround<uint64_t>(1000.0 / numeric_cast<float64_t>(_fixedFps) * 1000000.0))};
        timespan idle_time {target_time - _loopDuration + _idleTimeBalance};

        if (idle_time > timespan::zero) {
            nanotime sleep_start {nanotime::now()};

            precise_sleep(idle_time.value());

            timespan sleep_duration {nanotime::now() - sleep_start};

            _idleTimeBalance += (target_time - _loopDuration) - sleep_duration;
        }
        else {
            _idleTimeBalance += target_time - _loopDuration;

            if (_idleTimeBalance < IDLE_TIME_BALANCE_FLOOR) {
                _idleTimeBalance = IDLE_TIME_BALANCE_FLOOR;
            }
        }
    }
    else if (_yieldAfterLoop) {
        std::this_thread::yield();
    }
    else if (_sleep > timespan::zero) {
        coarse_sleep(_sleep.value());
    }
}

FO_END_NAMESPACE
