// FOnline Engine
// SPDX-License-Identifier: MIT

#include "RemoteCall.h"

#include "Settings.h"

FO_BEGIN_NAMESPACE

static auto GetRemoteCallArgMaxWireSize(const ComplexTypeDesc& type, const RemoteCallArgBounds& bounds) -> optional<size_t>;
static auto GetRemoteCallNodeMaxWireSize(const BaseTypeDesc& type, size_t max_bytes) -> optional<size_t>;
static auto NarrowRemoteCallWireSize(optional<size_t> size, size_t max_bytes) -> optional<size_t>;
static void ReadRemoteCallStructFields(data_reader& reader, const BaseTypeDesc& type, const hash_resolver& hashes, RemoteCallReadStorage& storage, ptr<uint8_t> destination);

RemoteCallReadStorage::~RemoteCallReadStorage()
{
    for (ptr<hstring> value : _structHashes) {
        std::destroy_at(value.get());
    }
}

auto RemoteCallReadStorage::StoreStructBytes(size_t size) -> ptr<uint8_t>
{
    FO_VERIFY_AND_THROW(size != 0, "Remote-call struct size is zero");
    auto buffer {make_unique_del_ptr(safe_alloc::malloc_aligned_raw(size, alignof(std::max_align_t)).as_ptr(), [](nptr<void> data) noexcept { safe_alloc::free_aligned_raw(data); })};
    ptr<uint8_t> bytes {make_ptr(buffer.get()).reinterpret_as<uint8_t>()};
    memory::fill(bytes, 0, size);
    _items.emplace_back(std::move(buffer));
    return bytes;
}

void RemoteCallReadStorage::StoreStructHash(ptr<uint8_t> address, hstring value)
{
    FO_VERIFY_AND_THROW(address.as_uintptr() % alignof(hstring) == 0, "Remote-call hashed field is not aligned");
    ptr<hstring> field {new (address.get()) hstring(value)};
    _structHashes.emplace_back(field);
}

auto RemoteCall::GetSimpleValueMinWireSize(const BaseTypeDesc& type) -> size_t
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
            size_t field_min_size {RemoteCall::GetSimpleValueMinWireSize(field.Type)};
            FO_VERIFY_AND_THROW(field_min_size <= std::numeric_limits<size_t>::max() - min_size, "Remote call struct minimum serialized size overflows", type.Name);
            min_size += field_min_size;
        }

        return min_size;
    }

    throw NotSupportedException("Unsupported simple remote call argument type", type.Name);
}

auto RemoteCall::HasFixedWireSize(const BaseTypeDesc& type) -> bool
{
    return type.IsPrimitive || type.IsEnum || type.IsHashedString || type.IsStruct;
}

auto RemoteCall::FindLimit(RemoteCallArgLimits& limits, const ComplexTypeDesc& type, string_view selector) -> nptr<RemoteCallLimit>
{
    bool is_collection {type.Kind == ComplexTypeKind::Array || type.Kind == ComplexTypeKind::Dict || type.Kind == ComplexTypeKind::DictOfArray};
    bool is_dict {type.Kind == ComplexTypeKind::Dict || type.Kind == ComplexTypeKind::DictOfArray};
    bool value_size_varies {type.Kind == ComplexTypeKind::DictOfArray || (type.Kind == ComplexTypeKind::Dict && !RemoteCall::HasFixedWireSize(type.BaseType))};
    bool item_size_varies {!RemoteCall::HasFixedWireSize(type.BaseType)};

    // MaxBytes of a whole collection of fixed-size items stays valid: it narrows the bound its counts give
    if (selector == "MaxBytes" && (is_collection || (type.Kind == ComplexTypeKind::Simple && !RemoteCall::HasFixedWireSize(type.BaseType)))) {
        return &limits.Arg.MaxBytes;
    }
    if (selector == "MaxCount" && is_collection) {
        return &limits.Arg.MaxCount;
    }
    if (selector == "Key.MaxBytes" && is_dict && !RemoteCall::HasFixedWireSize(type.KeyType.value())) {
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

auto RemoteCall::IsArgBounded(const ComplexTypeDesc& type, const RemoteCallArgLimits& limits) -> bool
{
    auto is_declared {[](const RemoteCallLimit& limit) { return limit.Value != 0 || !limit.SettingName.empty(); }};
    auto is_node_bounded {[&](const BaseTypeDesc& node_type, const RemoteCallNodeLimits& node) { return RemoteCall::HasFixedWireSize(node_type) || is_declared(node.MaxBytes); }};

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

auto RemoteCall::ParseLimitValue(string_view text) -> optional<int64_t>
{
    // Eighteen digits always fit int64_t, so the conversion below cannot overflow
    if (text.empty() || text.size() > 18 || !std::ranges::all_of(text, [](char ch) { return ch >= '0' && ch <= '9'; })) {
        return std::nullopt;
    }

    return strvex(text).to_int64();
}

auto RemoteCall::ResolveLimit(const RemoteCallLimit& limit, const GlobalSettings& settings) -> size_t
{
    if (limit.SettingName.empty()) {
        return limit.Value;
    }

    string setting_value {settings.GetRuntimeSetting(limit.SettingName)};
    optional<int64_t> value {RemoteCall::ParseLimitValue(setting_value)};

    if (!value.has_value() || value.value() == 0) {
        throw SettingsException("Remote call limit setting must hold a positive integer", limit.SettingName, setting_value);
    }

    return numeric_cast<size_t>(value.value());
}

auto RemoteCall::ResolveArgLimits(const RemoteCallArgLimits& limits, const GlobalSettings& settings) -> RemoteCallArgBounds
{
    RemoteCallArgBounds bounds {};
    bounds.Arg.MaxBytes = RemoteCall::ResolveLimit(limits.Arg.MaxBytes, settings);
    bounds.Arg.MaxCount = RemoteCall::ResolveLimit(limits.Arg.MaxCount, settings);
    bounds.Key.MaxBytes = RemoteCall::ResolveLimit(limits.Key.MaxBytes, settings);
    bounds.Key.MaxCount = RemoteCall::ResolveLimit(limits.Key.MaxCount, settings);
    bounds.Value.MaxBytes = RemoteCall::ResolveLimit(limits.Value.MaxBytes, settings);
    bounds.Value.MaxCount = RemoteCall::ResolveLimit(limits.Value.MaxCount, settings);
    bounds.Item.MaxBytes = RemoteCall::ResolveLimit(limits.Item.MaxBytes, settings);
    bounds.Item.MaxCount = RemoteCall::ResolveLimit(limits.Item.MaxCount, settings);

    return bounds;
}

auto RemoteCall::GetMaxPayloadSize(const RemoteCallDesc& remote_call, const GlobalSettings& settings) -> optional<size_t>
{
    FO_VERIFY_AND_THROW(remote_call.ArgLimits.size() == remote_call.Args.size(), "Remote call limits do not cover every argument", remote_call.Name, remote_call.ArgLimits.size(), remote_call.Args.size());

    size_t max_payload_size {0};

    for (size_t i {0}; i < remote_call.Args.size(); i++) {
        RemoteCallArgBounds bounds {RemoteCall::ResolveArgLimits(remote_call.ArgLimits[i], settings)};
        optional<size_t> arg_max_size {GetRemoteCallArgMaxWireSize(remote_call.Args[i].Type, bounds)};

        if (!arg_max_size.has_value()) {
            return std::nullopt;
        }

        max_payload_size = checked_add(max_payload_size, arg_max_size.value());
    }

    return max_payload_size;
}

void RemoteCall::WriteSimple(data_writer& writer, ptr<void> value, const BaseTypeDesc& type, const RemoteCallWireHooks& hooks)
{
    if (type.IsPrimitive) {
        VisitBaseTypePrimitive(value.get(), type, [&](auto&& v) {
            using t = std::decay_t<decltype(v)>;
            writer.write<t>(v);
        });
    }
    else if (type.IsEnum) {
        FO_VERIFY_AND_THROW(type.EnumUnderlyingType, "Enum type has no underlying type to serialize");
        FO_VERIFY_AND_THROW(type.EnumUnderlyingType->IsInt, "Enum underlying type must be integral to serialize");
        writer.write_bytes(make_const_span(value.reinterpret_as<const uint8_t>(), type.Size));
    }
    else if (type.IsString) {
        const auto& str {*value.reinterpret_as<const string>()};
        writer.write<int32_t>(numeric_cast<int32_t>(str.length()));
        writer.write_string_bytes(str);
    }
    else if (type.IsHashedString) {
        const auto& hstr {*value.reinterpret_as<const hstring>()};
        writer.write<hstring::hash_t>(hstr.as_hash());
    }
    else if (type.IsRefType) {
        auto raw_data {hooks.RefTypeToRaw(type, value)};
        writer.write<uint32_t>(numeric_cast<uint32_t>(raw_data.size()));

        if (!raw_data.empty()) {
            writer.write_bytes(make_const_span(raw_data));
        }
    }
    else if (type.IsStruct) {
        for (const auto& field : type.StructLayout->Fields) {
            RemoteCall::WriteSimple(writer, value.reinterpret_as<uint8_t>().offset(field.Offset), field.Type, hooks);
        }
    }
    else {
        throw NotSupportedException(FO_LINE_STR);
    }
}

auto RemoteCall::ReadSimple(data_reader& reader, const BaseTypeDesc& type, const hash_resolver& hashes, RemoteCallReadStorage& storage, const RemoteCallWireHooks& hooks) -> ptr<void>
{
    // Copy primitive/enum bytes out of the transient reader buffer into aligned per-call storage; the call site
    // dereferences the returned pointer as the primitive's type, which requires natural alignment
    auto read_plain {[&](size_t size) -> ptr<void> {
        FO_VERIFY_AND_THROW(size <= sizeof(uint64_t), "Remote call plain argument is too large", size, sizeof(uint64_t));
        ptr<uint8_t> buf {storage.StorePlainBytes()};
        reader.read_bytes(make_span(buf, size));
        return ptr<void> {buf};
    }};

    if (type.IsPrimitive) {
        return read_plain(type.Size);
    }
    else if (type.IsEnum) {
        FO_VERIFY_AND_THROW(type.EnumUnderlyingType, "Enum type has no underlying type to deserialize");
        FO_VERIFY_AND_THROW(type.EnumUnderlyingType->IsInt, "Enum underlying type must be integral to deserialize");
        return read_plain(type.Size);
    }
    else if (type.IsString) {
        int32_t str_len {reader.read<int32_t>()};
        FO_VERIFY_AND_THROW(str_len >= 0, "Wire string length must be non-negative");
        return storage.StoreString(string {reader.read_string_view(numeric_cast<size_t>(str_len))});
    }
    else if (type.IsHashedString) {
        auto hash {reader.read<hstring::hash_t>()};
        return storage.StoreHashed(hashes.resolve_hash(hash));
    }
    else if (type.IsRefType) {
        uint32_t raw_size {reader.read<uint32_t>()};
        const_span<uint8_t> raw_data {reader.read_bytes(raw_size)};
        return hooks.RawToRefType(type, raw_data);
    }
    else if (type.IsStruct) {
        ptr<uint8_t> buf {storage.StoreStructBytes(type.Size)};
        ReadRemoteCallStructFields(reader, type, hashes, storage, buf);
        return ptr<void> {buf};
    }
    else {
        FO_UNREACHABLE_PLACE();
    }
}

// Counts times the largest item, key and value give a collection's bound; a declared MaxBytes of a node narrows it
static auto GetRemoteCallArgMaxWireSize(const ComplexTypeDesc& type, const RemoteCallArgBounds& bounds) -> optional<size_t>
{
    if (type.Kind == ComplexTypeKind::Simple) {
        return GetRemoteCallNodeMaxWireSize(type.BaseType, bounds.Arg.MaxBytes);
    }

    optional<size_t> entry_size {};

    if (type.Kind == ComplexTypeKind::Array) {
        entry_size = GetRemoteCallNodeMaxWireSize(type.BaseType, bounds.Item.MaxBytes);
    }
    else if (type.Kind == ComplexTypeKind::Dict) {
        optional<size_t> key_size {GetRemoteCallNodeMaxWireSize(type.KeyType.value(), bounds.Key.MaxBytes)};
        optional<size_t> value_size {GetRemoteCallNodeMaxWireSize(type.BaseType, bounds.Value.MaxBytes)};

        if (key_size.has_value() && value_size.has_value()) {
            entry_size = checked_add(key_size.value(), value_size.value());
        }
    }
    else if (type.Kind == ComplexTypeKind::DictOfArray) {
        optional<size_t> key_size {GetRemoteCallNodeMaxWireSize(type.KeyType.value(), bounds.Key.MaxBytes)};
        optional<size_t> item_size {GetRemoteCallNodeMaxWireSize(type.BaseType, bounds.Item.MaxBytes)};
        optional<size_t> nested_size {};

        if (item_size.has_value() && bounds.Value.MaxCount != 0) {
            nested_size = checked_add(sizeof(int32_t), checked_mul(bounds.Value.MaxCount, item_size.value()));
        }

        nested_size = NarrowRemoteCallWireSize(nested_size, bounds.Value.MaxBytes);

        if (key_size.has_value() && nested_size.has_value()) {
            entry_size = checked_add(key_size.value(), nested_size.value());
        }
    }

    optional<size_t> counted_size {};

    if (entry_size.has_value() && bounds.Arg.MaxCount != 0) {
        counted_size = checked_add(sizeof(int32_t), checked_mul(bounds.Arg.MaxCount, entry_size.value()));
    }

    return NarrowRemoteCallWireSize(counted_size, bounds.Arg.MaxBytes);
}

static auto GetRemoteCallNodeMaxWireSize(const BaseTypeDesc& type, size_t max_bytes) -> optional<size_t>
{
    if (RemoteCall::HasFixedWireSize(type)) {
        return RemoteCall::GetSimpleValueMinWireSize(type);
    }
    if (max_bytes != 0) {
        return max_bytes;
    }

    return std::nullopt;
}

static auto NarrowRemoteCallWireSize(optional<size_t> size, size_t max_bytes) -> optional<size_t>
{
    if (max_bytes == 0) {
        return size;
    }

    return size.has_value() ? std::min(size.value(), max_bytes) : max_bytes;
}

static void ReadRemoteCallStructFields(data_reader& reader, const BaseTypeDesc& type, const hash_resolver& hashes, RemoteCallReadStorage& storage, ptr<uint8_t> destination)
{
    FO_VERIFY_AND_THROW(type.StructLayout, "Remote-call struct layout is missing", type.Name);

    for (const FieldDesc& field : type.StructLayout->Fields) {
        FO_VERIFY_AND_THROW(field.Offset <= type.Size && field.Type.Size <= type.Size - field.Offset, "Remote-call field exceeds struct storage", type.Name, field.Name);
        ptr<uint8_t> field_destination {destination.offset(field.Offset)};

        if (field.Type.IsHashedString) {
            storage.StoreStructHash(field_destination, hashes.resolve_hash(reader.read<hstring::hash_t>()));
        }
        else if (field.Type.IsStruct) {
            ReadRemoteCallStructFields(reader, field.Type, hashes, storage, field_destination);
        }
        else {
            FO_VERIFY_AND_THROW(field.Type.IsPrimitive || field.Type.IsEnum, "Unsupported remote-call struct field", type.Name, field.Name);
            reader.read_bytes({field_destination.get(), field.Type.Size});
        }
    }
}

FO_END_NAMESPACE
