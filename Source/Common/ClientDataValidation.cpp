// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ClientDataValidation.h"

#include "DataSerialization.h"
#include "EngineBase.h"
#include "Properties.h"

FO_BEGIN_NAMESPACE

static void ValidateInboundRemoteCallArgData(const ComplexTypeDesc& type, const RemoteCallArgBounds& bounds, data_reader& reader, const EngineMetadata& meta);
static auto ReadInboundRemoteCallCount(const ComplexTypeDesc& type, string_view node, size_t max_count, data_reader& reader) -> int32_t;
static void ValidateInboundRemoteCallNodeData(const BaseTypeDesc& type, string_view node, size_t max_bytes, data_reader& reader, const EngineMetadata& meta);
static void ValidateInboundSimpleRemoteCallData(const BaseTypeDesc& type, data_reader& reader, const EngineMetadata& meta);
static void ValidateInboundRefTypeRawData(string_view owner_name, const BaseTypeDesc& ref_type, span<const uint8_t> raw_data, const EngineMetadata& meta);
static void ValidateInboundPlainData(const BaseTypeDesc& type, const_span<uint8_t> data, const EngineMetadata& meta);
static void ValidateInboundPackedValue(string_view owner_name, const BaseTypeDesc& type, const_span<uint8_t> data, size_t& offset, const EngineMetadata& meta);
static void ValidateInboundArrayPropertyData(ptr<const Property> prop, const_span<uint8_t> data, const EngineMetadata& meta);
static void ValidateInboundDictPropertyData(ptr<const Property> prop, const_span<uint8_t> data, const EngineMetadata& meta);

template<typename T>
static auto ReadTrivialValue(const_span<uint8_t> data) -> T
{
    static_assert(std::is_standard_layout_v<T>);
    static_assert(std::is_trivially_copyable_v<T>);
    FO_VERIFY_AND_THROW(data.size() == sizeof(T), "Trivial value payload size does not match the expected type size");

    T value {};

    if (!data.empty()) {
        auto target {make_ptr(&value).template reinterpret_as<uint8_t>()};
        memory::copy(target, data.data(), sizeof(T));
    }

    return value;
}

static auto ReadPaddedInt32(const_span<uint8_t> data) -> int32_t
{
    FO_VERIFY_AND_THROW(data.size() <= sizeof(int32_t), "Padded int32 payload is wider than a 32-bit integer");

    int32_t value {0};

    if (!data.empty()) {
        auto target {make_ptr(&value).reinterpret_as<uint8_t>()};
        memory::copy(target, data.data(), data.size());
    }

    return value;
}

// Property raw data places every fixed-size item at its natural alignment with zeroed padding bytes;
// the payload is untrusted network input, so skipped padding is verified to actually be zero
static void SkipAlignmentPadding(string_view owner_name, const_span<uint8_t> data, size_t& offset, size_t alignment)
{
    size_t aligned_offset {align_up(offset, alignment)};

    if (aligned_offset > data.size()) {
        throw ClientDataValidationException("Alignment padding extends past the end of property data", owner_name);
    }

    for (size_t i {offset}; i < aligned_offset; i++) {
        if (data[i] != 0) {
            throw ClientDataValidationException("Non-zero alignment padding byte in property data", owner_name, i);
        }
    }

    offset = aligned_offset;
}

void ValidateInboundRemoteCallData(const RemoteCallDesc& inbound_call, const_span<uint8_t> data, const EngineMetadata& meta, const GlobalSettings& settings)
{
    FO_TRACE_ZONE(Network);

    FO_VERIFY_AND_THROW(inbound_call.ArgLimits.size() == inbound_call.Args.size(), "Remote call limits do not cover every argument", inbound_call.Name, inbound_call.ArgLimits.size(), inbound_call.Args.size());

    // Limits resolve before the payload is read, so a configuration fault is never blamed on the peer
    small_vector<RemoteCallArgBounds, 16> arg_bounds {};
    arg_bounds.reserve(inbound_call.ArgLimits.size());

    for (const auto& limits : inbound_call.ArgLimits) {
        arg_bounds.emplace_back(RemoteCall::ResolveArgLimits(limits, settings));
    }

    try {
        data_reader reader {data};

        for (size_t i {0}; i < inbound_call.Args.size(); i++) {
            const auto& arg {inbound_call.Args[i]};
            const auto& bounds {arg_bounds[i]};
            size_t unread_before {reader.get_unread_size()};

            ValidateInboundRemoteCallArgData(arg.Type, bounds, reader, meta);

            size_t arg_size {unread_before - reader.get_unread_size()};

            if (bounds.Arg.MaxBytes != 0 && arg_size > bounds.Arg.MaxBytes) {
                throw ClientDataValidationException("Remote call argument exceeds structural size limit", inbound_call.Name, arg.Name, arg_size, bounds.Arg.MaxBytes);
            }
        }

        reader.verify_end();
    }
    catch (const ClientDataValidationException&) {
        throw;
    }
    catch (const DataReadingException& ex) {
        throw ClientDataValidationException("Malformed remote call payload", inbound_call.Name, ex.what());
    }
    catch (const std::exception& ex) {
        throw ClientDataValidationException("Invalid remote call data", inbound_call.Name, ex.what());
    }
}

void ValidateInboundPropertyData(ptr<const Property> prop, const_span<uint8_t> data, const EngineMetadata& meta)
{
    FO_TRACE_ZONE(Network);

    if (prop->IsPlainData()) {
        if (data.size() != prop->GetBaseSize()) {
            throw ClientDataValidationException("Property plain data size mismatch", prop->GetName(), data.size(), prop->GetBaseSize());
        }

        ValidateInboundPlainData(prop->GetBaseType(), data, meta);
        return;
    }

    // Empty payload means default value (empty string/array/dict/ref) — always valid
    if (data.empty()) {
        return;
    }

    const auto& base_type {prop->GetBaseType()};

    if (prop->IsString()) {
        string_view str {span_to_string(data)};

        if (!strvex(str).is_valid_utf8()) {
            throw ClientDataValidationException("Property string is not valid UTF-8", prop->GetName());
        }
        if (str.find('\0') != string_view::npos) {
            throw ClientDataValidationException("Property string contains NUL character", prop->GetName());
        }

        return;
    }

    if (base_type.IsRefType && !prop->IsArray() && !prop->IsDict()) {
        ValidateInboundRefTypeRawData(prop->GetName(), base_type, data, meta);
        return;
    }

    if (prop->IsArray()) {
        ValidateInboundArrayPropertyData(prop, data, meta);
        return;
    }

    if (prop->IsDict()) {
        ValidateInboundDictPropertyData(prop, data, meta);
        return;
    }

    throw ClientDataValidationException("Unsupported property layout", prop->GetName());
}

static void ValidateInboundRemoteCallArgData(const ComplexTypeDesc& type, const RemoteCallArgBounds& bounds, data_reader& reader, const EngineMetadata& meta)
{
    if (type.Kind == ComplexTypeKind::Simple) {
        ValidateInboundSimpleRemoteCallData(type.BaseType, reader, meta);
    }
    else if (type.Kind == ComplexTypeKind::Array) {
        int32_t arr_size {ReadInboundRemoteCallCount(type, "", bounds.Arg.MaxCount, reader)};
        reader.verify_payload_count(numeric_cast<size_t>(arr_size), RemoteCall::GetSimpleValueMinWireSize(type.BaseType));

        for (int32_t i {0}; i < arr_size; i++) {
            ValidateInboundRemoteCallNodeData(type.BaseType, "Item", bounds.Item.MaxBytes, reader, meta);
        }
    }
    else if (type.Kind == ComplexTypeKind::Dict) {
        int32_t dict_size {ReadInboundRemoteCallCount(type, "", bounds.Arg.MaxCount, reader)};

        size_t key_min_size {RemoteCall::GetSimpleValueMinWireSize(type.KeyType.value())};
        size_t value_min_size {RemoteCall::GetSimpleValueMinWireSize(type.BaseType)};
        FO_VERIFY_AND_THROW(value_min_size <= std::numeric_limits<size_t>::max() - key_min_size, "Remote call dict entry minimum serialized size overflows", type.BaseType.Name);
        reader.verify_payload_count(numeric_cast<size_t>(dict_size), key_min_size + value_min_size);

        for (int32_t i {0}; i < dict_size; i++) {
            ValidateInboundRemoteCallNodeData(type.KeyType.value(), "Key", bounds.Key.MaxBytes, reader, meta);
            ValidateInboundRemoteCallNodeData(type.BaseType, "Value", bounds.Value.MaxBytes, reader, meta);
        }
    }
    else if (type.Kind == ComplexTypeKind::DictOfArray) {
        int32_t dict_size {ReadInboundRemoteCallCount(type, "", bounds.Arg.MaxCount, reader)};

        size_t key_min_size {RemoteCall::GetSimpleValueMinWireSize(type.KeyType.value())};
        FO_VERIFY_AND_THROW(sizeof(int32_t) <= std::numeric_limits<size_t>::max() - key_min_size, "Remote call dict-of-array entry minimum serialized size overflows", type.BaseType.Name);
        reader.verify_payload_count(numeric_cast<size_t>(dict_size), key_min_size + sizeof(int32_t));

        for (int32_t i {0}; i < dict_size; i++) {
            ValidateInboundRemoteCallNodeData(type.KeyType.value(), "Key", bounds.Key.MaxBytes, reader, meta);

            size_t unread_before {reader.get_unread_size()};
            int32_t arr_size {ReadInboundRemoteCallCount(type, "Value", bounds.Value.MaxCount, reader)};
            reader.verify_payload_count(numeric_cast<size_t>(arr_size), RemoteCall::GetSimpleValueMinWireSize(type.BaseType));

            for (int32_t j {0}; j < arr_size; j++) {
                ValidateInboundRemoteCallNodeData(type.BaseType, "Value.Item", bounds.Item.MaxBytes, reader, meta);
            }

            size_t nested_size {unread_before - reader.get_unread_size()};

            if (bounds.Value.MaxBytes != 0 && nested_size > bounds.Value.MaxBytes) {
                throw ClientDataValidationException("Nested array exceeds structural remote-call size limit", type.BaseType.Name, nested_size, bounds.Value.MaxBytes);
            }
        }
    }
    else {
        int32_t type_kind {static_cast<int32_t>(type.Kind)};
        throw ClientDataValidationException("Unsupported remote call container type", type_kind);
    }
}

// The node names the declaration selector whose MaxCount applies: empty for the argument itself, Value for a nested array
static auto ReadInboundRemoteCallCount(const ComplexTypeDesc& type, string_view node, size_t max_count, data_reader& reader) -> int32_t
{
    int32_t count {reader.read<int32_t>()};

    if (count < 0) {
        throw ClientDataValidationException("Negative collection size", type.BaseType.Name, node, count);
    }
    if (max_count != 0 && numeric_cast<size_t>(count) > max_count) {
        throw ClientDataValidationException("Collection size exceeds structural remote-call limit", type.BaseType.Name, node, count, max_count);
    }

    return count;
}

static void ValidateInboundRemoteCallNodeData(const BaseTypeDesc& type, string_view node, size_t max_bytes, data_reader& reader, const EngineMetadata& meta)
{
    size_t unread_before {reader.get_unread_size()};

    ValidateInboundSimpleRemoteCallData(type, reader, meta);

    size_t node_size {unread_before - reader.get_unread_size()};

    if (max_bytes != 0 && node_size > max_bytes) {
        throw ClientDataValidationException("Remote call value exceeds structural size limit", type.Name, node, node_size, max_bytes);
    }
}

static void ValidateInboundSimpleRemoteCallData(const BaseTypeDesc& type, data_reader& reader, const EngineMetadata& meta)
{
    if (type.IsBool) {
        uint8_t value {reader.read<uint8_t>()};

        if (value > 1) {
            throw ClientDataValidationException("Invalid bool value", type.Name, value);
        }
    }
    else if (type.IsInt) {
        (void)reader.read_bytes(type.Size);
    }
    else if (type.IsFloat) {
        if (type.IsSingleFloat) {
            float32_t value {reader.read<float32_t>()};

            if (!std::isfinite(value)) {
                throw ClientDataValidationException("Invalid float32 value", type.Name, value);
            }
        }
        else if (type.IsDoubleFloat) {
            float64_t value {reader.read<float64_t>()};

            if (!std::isfinite(value)) {
                throw ClientDataValidationException("Invalid float64 value", type.Name, value);
            }
        }
        else {
            FO_UNREACHABLE_PLACE();
        }
    }
    else if (type.IsEnum) {
        FO_VERIFY_AND_THROW(type.EnumUnderlyingType, "Missing required enum underlying type");
        FO_VERIFY_AND_THROW(type.EnumUnderlyingType->IsInt, "Enum underlying type is not integer");
        // Supported enum underlying types are uint8/uint16/uint32/int32 — none of them are narrow signed,
        // so memory::copy into a zero-initialized int32 gives the correct numeric value for any size
        FO_VERIFY_AND_THROW(type.Size <= sizeof(int32_t), "Enum payload is wider than the validation scratch integer", type.Name, type.Size, sizeof(int32_t));

        int32_t value {ReadPaddedInt32(reader.read_bytes(type.Size))};

        bool failed {false};
        string_view hstr {meta.ResolveEnumValueName(type.Name, value, &failed)};
        ignore_unused(hstr);

        if (failed) {
            throw ClientDataValidationException("Invalid enum value", type.Name, value);
        }
    }
    else if (type.IsString) {
        int32_t str_len {reader.read<int32_t>()};

        if (str_len < 0) {
            throw ClientDataValidationException("Negative string length", type.Name, str_len);
        }

        size_t str_size {numeric_cast<size_t>(str_len)};
        const_span<uint8_t> str_data {reader.read_bytes(str_size)};
        string_view str {span_to_string(str_data)};

        if (!strvex(str).is_valid_utf8()) {
            throw ClientDataValidationException("String is not valid UTF-8", type.Name);
        }
        if (str.find('\0') != string_view::npos) {
            throw ClientDataValidationException("String contains NUL character", type.Name);
        }
    }
    else if (type.IsHashedString) {
        hstring::hash_t hash {reader.read<hstring::hash_t>()};
        bool failed {false};
        hstring hstr {meta.Hashes.resolve_hash(hash, &failed)};
        ignore_unused(hstr);

        if (failed) {
            throw ClientDataValidationException("Unknown hashed string value", type.Name, hash);
        }
    }
    else if (type.IsRefType) {
        uint32_t raw_size {reader.read<uint32_t>()};
        const_span<uint8_t> ref_raw_data {reader.read_bytes(raw_size)};
        ValidateInboundRefTypeRawData(type.Name, type, ref_raw_data, meta);
    }
    else if (type.IsStruct) {
        for (const auto& field : type.StructLayout->Fields) {
            ValidateInboundSimpleRemoteCallData(field.Type, reader, meta);
        }
    }
    else {
        throw ClientDataValidationException("Unsupported remote call argument type", type.Name);
    }
}

static void ValidateInboundRefTypeRawData(string_view owner_name, const BaseTypeDesc& ref_type, span<const uint8_t> raw_data, const EngineMetadata& meta)
{
    FO_VERIFY_AND_THROW(ref_type.IsRefType, "Type is not a reference type");
    FO_VERIFY_AND_THROW(ref_type.RefType, "Missing required reference type descriptor");
    FO_VERIFY_AND_THROW(ref_type.RefType->FieldsRegistrar, "Reference type has no fields registrar");

    auto fields_registrar {ref_type.RefType->FieldsRegistrar};
    FO_VERIFY_AND_THROW(fields_registrar, "Reference type fields registrar is null");
    size_t offset {0};

    for (size_t i {1}; i < fields_registrar->GetPropertiesCount(); i++) {
        auto field_prop {fields_registrar->GetPropertyByIndexUnsafe(i)};

        if (offset >= raw_data.size()) {
            // Remaining fields take their default values
            continue;
        }

        SkipAlignmentPadding(owner_name, raw_data, offset, sizeof(uint32_t));

        if (raw_data.size() - offset < sizeof(uint32_t)) {
            throw ClientDataValidationException("Corrupted ref type payload", owner_name, field_prop->GetName());
        }

        uint32_t field_size {ReadTrivialValue<uint32_t>(raw_data.subspan(offset, sizeof(uint32_t)))};
        offset += sizeof(field_size);

        if (field_prop->IsPlainData() && field_size != 0 && field_size != field_prop->GetBaseSize()) {
            throw ClientDataValidationException("Wrong ref field raw size", owner_name, field_prop->GetName(), field_size);
        }

        if (field_size != 0) {
            SkipAlignmentPadding(owner_name, raw_data, offset, field_prop->GetDataAlignment());

            if (raw_data.size() - offset < field_size) {
                throw ClientDataValidationException("Corrupted ref type payload", owner_name, field_prop->GetName());
            }

            ValidateInboundPropertyData(field_prop, raw_data.subspan(offset, field_size), meta);
            offset += field_size;
        }
    }

    if (offset != raw_data.size()) {
        throw ClientDataValidationException("Corrupted ref type payload", owner_name);
    }
}

static void ValidateInboundPackedValue(string_view owner_name, const BaseTypeDesc& type, const_span<uint8_t> data, size_t& offset, const EngineMetadata& meta)
{
    FO_VERIFY_AND_THROW(offset <= data.size(), "Packed value read offset is past the end of the data buffer");

    if (type.IsString) {
        SkipAlignmentPadding(owner_name, data, offset, sizeof(uint32_t));

        if (data.size() - offset < sizeof(uint32_t)) {
            throw ClientDataValidationException("Corrupted string in packed property data", owner_name);
        }

        uint32_t str_len {ReadTrivialValue<uint32_t>(data.subspan(offset, sizeof(uint32_t)))};
        offset += sizeof(str_len);

        if (data.size() - offset < str_len) {
            throw ClientDataValidationException("Corrupted string in packed property data", owner_name);
        }

        const_span<uint8_t> str_data {data.subspan(offset, str_len)};
        string_view str {span_to_string(str_data)};

        if (!strvex(str).is_valid_utf8()) {
            throw ClientDataValidationException("String in packed property data is not valid UTF-8", owner_name);
        }
        if (str.find('\0') != string_view::npos) {
            throw ClientDataValidationException("String in packed property data contains NUL character", owner_name);
        }

        offset += str_data.size();
    }
    else if (type.IsRefType) {
        SkipAlignmentPadding(owner_name, data, offset, sizeof(uint32_t));

        if (data.size() - offset < sizeof(uint32_t)) {
            throw ClientDataValidationException("Corrupted ref in packed property data", owner_name);
        }

        uint32_t ref_size {ReadTrivialValue<uint32_t>(data.subspan(offset, sizeof(uint32_t)))};
        offset += sizeof(ref_size);

        if (ref_size != 0) {
            SkipAlignmentPadding(owner_name, data, offset, MAX_SERIALIZED_ALIGNMENT);
        }

        if (data.size() - offset < ref_size) {
            throw ClientDataValidationException("Corrupted ref in packed property data", owner_name);
        }

        ValidateInboundRefTypeRawData(owner_name, type, data.subspan(offset, ref_size), meta);
        offset += ref_size;
    }
    else {
        // Plain primitive or struct — fixed bytes equal to type.Size
        if (type.Size == 0) {
            throw ClientDataValidationException("Zero-sized value in packed property data", owner_name, type.Name);
        }

        SkipAlignmentPadding(owner_name, data, offset, alignment_for_size(type.Size));

        if (data.size() - offset < type.Size) {
            throw ClientDataValidationException("Corrupted value in packed property data", owner_name, type.Name);
        }

        ValidateInboundPlainData(type, data.subspan(offset, type.Size), meta);
        offset += type.Size;
    }
}

static void ValidateInboundArrayPropertyData(ptr<const Property> prop, const_span<uint8_t> data, const EngineMetadata& meta)
{
    const auto& base_type {prop->GetBaseType()};
    uint32_t arr_size {0};
    size_t offset {0};

    if (prop->IsArrayOfString() || base_type.IsRefType) {
        if (data.size() - offset < sizeof(uint32_t)) {
            throw ClientDataValidationException("Corrupted array property data", prop->GetName());
        }

        arr_size = ReadTrivialValue<uint32_t>(data.subspan(offset, sizeof(uint32_t)));
        offset += sizeof(arr_size);
    }
    else {
        if (base_type.Size == 0 || data.size() % base_type.Size != 0) {
            throw ClientDataValidationException("Array property data size not aligned to element size", prop->GetName(), data.size(), base_type.Size);
        }

        arr_size = numeric_cast<uint32_t>(data.size() / base_type.Size);
    }

    for (uint32_t i {0}; i < arr_size; i++) {
        ValidateInboundPackedValue(prop->GetName(), base_type, data, offset, meta);
    }

    if (offset != data.size()) {
        throw ClientDataValidationException("Corrupted array property data", prop->GetName());
    }
}

static void ValidateInboundDictPropertyData(ptr<const Property> prop, const_span<uint8_t> data, const EngineMetadata& meta)
{
    const auto& base_type {prop->GetBaseType()};
    const auto& dict_key_type_raw {prop->GetDictKeyType()};
    const auto& dict_key_type {dict_key_type_raw.IsSimpleStruct ? dict_key_type_raw.StructLayout->Fields.front().Type : dict_key_type_raw};

    size_t offset {0};

    while (offset < data.size()) {
        ValidateInboundPackedValue(prop->GetName(), dict_key_type, data, offset, meta);

        if (prop->IsDictOfArray()) {
            SkipAlignmentPadding(prop->GetName(), data, offset, sizeof(uint32_t));

            if (data.size() - offset < sizeof(uint32_t)) {
                throw ClientDataValidationException("Corrupted dict-of-array property data", prop->GetName());
            }

            uint32_t arr_size {ReadTrivialValue<uint32_t>(data.subspan(offset, sizeof(uint32_t)))};
            offset += sizeof(arr_size);

            for (uint32_t i {0}; i < arr_size; i++) {
                ValidateInboundPackedValue(prop->GetName(), base_type, data, offset, meta);
            }
        }
        else {
            ValidateInboundPackedValue(prop->GetName(), base_type, data, offset, meta);
        }
    }
}

static void ValidateInboundPlainData(const BaseTypeDesc& type, const_span<uint8_t> data, const EngineMetadata& meta)
{
    if (data.size() != type.Size) {
        throw ClientDataValidationException("Plain data size mismatch", type.Name, data.size(), type.Size);
    }

    if (type.IsBool) {
        uint8_t value {data[0]};

        if (value > 1) {
            throw ClientDataValidationException("Invalid bool value", type.Name, value);
        }
    }
    else if (type.IsFloat) {
        if (type.IsSingleFloat) {
            float32_t value {ReadTrivialValue<float32_t>(data)};

            if (!std::isfinite(value)) {
                throw ClientDataValidationException("Invalid float32 value", type.Name, value);
            }
        }
        else if (type.IsDoubleFloat) {
            float64_t value {ReadTrivialValue<float64_t>(data)};

            if (!std::isfinite(value)) {
                throw ClientDataValidationException("Invalid float64 value", type.Name, value);
            }
        }
        else {
            FO_UNREACHABLE_PLACE();
        }
    }
    else if (type.IsEnum) {
        FO_VERIFY_AND_THROW(type.EnumUnderlyingType, "Missing required enum underlying type");
        FO_VERIFY_AND_THROW(type.EnumUnderlyingType->IsInt, "Enum underlying type is not integer");
        FO_VERIFY_AND_THROW(type.Size <= sizeof(int32_t), "Enum payload is wider than the validation scratch integer", type.Name, type.Size, sizeof(int32_t));

        int32_t value {ReadPaddedInt32(data)};

        bool failed {false};
        string_view hstr {meta.ResolveEnumValueName(type.Name, value, &failed)};
        ignore_unused(hstr);

        if (failed) {
            throw ClientDataValidationException("Invalid enum value", type.Name, value);
        }
    }
    else if (type.IsHashedString || type.IsFixedType || type.IsEntityProto) {
        hstring::hash_t hash {ReadTrivialValue<hstring::hash_t>(data)};
        bool failed {false};
        hstring hstr {meta.Hashes.resolve_hash(hash, &failed)};

        if (failed) {
            throw ClientDataValidationException("Unknown hashed value", type.Name, hash);
        }

        if ((type.IsFixedType || type.IsEntityProto) && hstr) {
            hstring hname {meta.Hashes.to_hashed_string(type.Name)};
            auto proto {meta.GetProtoEntity(hname, hstr)};

            if (!proto) {
                throw ClientDataValidationException("Unknown proto for type", type.Name, hstr);
            }
        }
    }
    else if (type.IsStruct) {
        for (const auto& field : type.StructLayout->Fields) {
            FO_VERIFY_AND_THROW(field.Offset <= data.size(), "Struct field offset is past the end of the data buffer");
            FO_VERIFY_AND_THROW(data.size() - field.Offset >= field.Type.Size, "Struct field extends past the end of the data buffer");

            ValidateInboundPlainData(field.Type, data.subspan(field.Offset, field.Type.Size), meta);
        }
    }
    else if (type.IsInt) {
        // Any int value is valid
    }
    else {
        throw ClientDataValidationException("Unsupported plain data type", type.Name);
    }
}

void ValidateInboundSenderStamp(int64_t sender_ms)
{
    // The link-delay estimator converts the stamp to the native nanosecond clock
    constexpr int64_t max_stamp_ms {std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::nanoseconds::max()).count()};
    constexpr int64_t min_stamp_ms {std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::nanoseconds::min()).count()};

    if (sender_ms < min_stamp_ms || sender_ms > max_stamp_ms) {
        throw ClientDataValidationException("Sender timestamp is outside the native clock range", sender_ms);
    }
}

void ValidateInboundMoveLease(float32_t lease_distance, bool allow_zero)
{
    // No honest plan is longer than its 16-bit step count carries, and the bound keeps the lease duration far from
    // the range of the clock it is evaluated in
    constexpr float32_t max_lease_distance {static_cast<float32_t>(std::numeric_limits<uint16_t>::max()) * static_cast<float32_t>(GameSettings::MAP_HEX_WIDTH + GameSettings::MAP_HEX_HEIGHT * 2)};

    if (!std::isfinite(lease_distance) || lease_distance < 0.0f || lease_distance > max_lease_distance || (lease_distance == 0.0f && !allow_zero)) {
        throw ClientDataValidationException("Movement lease distance is not a finite value in the plan range", lease_distance);
    }
}

void ValidateInboundMovePlan(msize map_size, mpos start_hex, const vector<mdir>& steps, const vector<uint16_t>& control_steps, int32_t max_steps)
{
    if (std::cmp_greater(steps.size(), max_steps)) {
        throw ClientDataValidationException("Movement plan is longer than a route may be", steps.size(), max_steps);
    }

    // A plan is a walk from its start hex, split into control-step segments that end where the walk does
    size_t last_control_step {control_steps.empty() ? size_t {0} : size_t {control_steps.back()}};

    if (last_control_step != steps.size()) {
        throw ClientDataValidationException("Movement control steps do not end with the plan", steps.size(), last_control_step);
    }

    if (steps.empty()) {
        if (!control_steps.empty()) {
            throw ClientDataValidationException("Movement plan without steps has control steps", control_steps.size());
        }

        return;
    }

    // Every segment walks at least one step, so there are no more of them than steps
    uint16_t previous {0};

    for (uint16_t control_step : control_steps) {
        if (control_step <= previous) {
            throw ClientDataValidationException("Movement control steps are not ordered", control_step, previous);
        }

        previous = control_step;
    }

    if (!map_size.is_valid_pos(start_hex)) {
        throw ClientDataValidationException("Movement plan starts outside the map", start_hex, map_size);
    }

    // The hexes of a planned or traced way keep within one hex of its line
    constexpr float64_t max_line_dist {GameSettings::MAP_HEX_WIDTH * 2.0};

    mpos hex {start_hex};
    size_t step_index {0};
    vector<ipos32> hex_places {}; // Of the hexes of a segment, from its first one

    for (uint16_t control_step : control_steps) {
        mpos segment_start_hex {hex};
        size_t segment_steps {control_step - step_index};
        hex_places.clear();

        for (; step_index < control_step; step_index++) {
            if (!GeometryHelper::MoveHexByDir(hex, steps[step_index], map_size)) {
                throw ClientDataValidationException("Movement plan leaves the map", start_hex, map_size, steps.size());
            }

            hex_places.emplace_back(GeometryHelper::GetHexOffset(segment_start_hex, hex));
        }

        // A segment takes the time of the straight line between its ends, so a winding one would run through hexes the
        // critter has no time to walk
        if (std::cmp_not_equal(GeometryHelper::GetDistance(segment_start_hex, hex), segment_steps)) {
            throw ClientDataValidationException("Movement plan is not straight between its control steps", segment_start_hex, hex, segment_steps);
        }

        // The critter is drawn on that line while the game goes by its hexes, so a bend would part the two
        for (size_t i {0}; i < segment_steps; i++) {
            float64_t part {numeric_cast<float64_t>(i + 1) / numeric_cast<float64_t>(segment_steps)};
            float64_t line_dx {numeric_cast<float64_t>(hex_places[i].x) - numeric_cast<float64_t>(hex_places.back().x) * part};
            float64_t line_dy {(numeric_cast<float64_t>(hex_places[i].y) - numeric_cast<float64_t>(hex_places.back().y) * part) * numeric_cast<float64_t>(GeometryHelper::GetYProj())};

            if (std::sqrt(line_dx * line_dx + line_dy * line_dy) > max_line_dist) {
                throw ClientDataValidationException("Movement plan bends between its control steps", segment_start_hex, hex, segment_steps);
            }
        }
    }
}

void ValidateInboundDir(mdir dir)
{
    if (dir.angle() < 0 || dir.angle() > 359) {
        throw ClientDataValidationException("Direction angle is outside its normalized range", dir.angle());
    }
}

FO_END_NAMESPACE
