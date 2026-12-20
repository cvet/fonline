// FOnline Engine
// SPDX-License-Identifier: MIT

#include "NativeScriptPropertyCodec.h"

#if FO_NATIVE_SCRIPTING

#include "PropertiesSerializer.h"

FO_BEGIN_NAMESPACE

static auto IsPlainWireArray(ptr<const Property> prop) noexcept -> bool;
static auto IsSingleRefType(ptr<const Property> prop) noexcept -> bool;
static auto GetRefTypeFields(const BaseTypeDesc& type) -> ptr<const PropertyRegistrar>;
static void WriteZeroBytes(data_writer& writer, size_t size);
static void WriteDefaultProperty(data_writer& writer, ptr<const Property> prop);
static void WriteDefaultRefType(data_writer& writer, const BaseTypeDesc& type);
static void WriteAnyProperty(data_writer& writer, const AnyData::Value& value, ptr<const Property> prop, hash_resolver& hashes, const NameResolver& names);
static auto ReadAnyProperty(data_reader& reader, ptr<const Property> prop, const hash_resolver& hashes, const NameResolver& names) -> AnyData::Value;
static void WriteAnyValue(data_writer& writer, const AnyData::Value& value, const BaseTypeDesc& type, hash_resolver& hashes, const NameResolver& names);
static auto ReadAnyValue(data_reader& reader, const BaseTypeDesc& type, const hash_resolver& hashes, const NameResolver& names) -> AnyData::Value;
static void WriteAnyArray(data_writer& writer, const AnyData::Value& value, const BaseTypeDesc& type, hash_resolver& hashes, const NameResolver& names);
static auto ReadAnyArray(data_reader& reader, const BaseTypeDesc& type, const hash_resolver& hashes, const NameResolver& names) -> AnyData::Array;
static void WriteAnyKey(data_writer& writer, string_view key, const BaseTypeDesc& type, hash_resolver& hashes, const NameResolver& names);
static auto ReadAnyKey(data_reader& reader, const BaseTypeDesc& type, const hash_resolver& hashes, const NameResolver& names) -> string;
static void WriteWirePrimitive(data_writer& writer, const BaseTypeDesc& type, const AnyData::Value& value);
static auto ReadWirePrimitive(data_reader& reader, const BaseTypeDesc& type) -> AnyData::Value;
static void WriteWireInteger(data_writer& writer, size_t size, bool is_signed, int64_t value);
static auto ReadWireInteger(data_reader& reader, size_t size, bool is_signed) -> int64_t;

void WriteNativeScriptPropertyValue(data_writer& writer, ptr<const Property> prop, const_span<uint8_t> raw_data, hash_resolver& hashes, NameResolver& names)
{
    if (prop->IsPlainData()) {
        if (raw_data.empty()) {
            // An unset nullable reference reads as the zero hash
            FO_VERIFY_AND_THROW(prop->IsNullable(), "Native script plain property has no data", prop->GetName());
            WriteZeroBytes(writer, prop->GetBaseSize());
            return;
        }

        FO_VERIFY_AND_THROW(raw_data.size() == prop->GetBaseSize(), "Native script plain property size mismatch", prop->GetName(), raw_data.size());
        writer.write_bytes(raw_data);
        return;
    }

    if (prop->IsString()) {
        writer.write<int32_t>(numeric_cast<int32_t>(raw_data.size()));
        writer.write_bytes(raw_data);
        return;
    }

    if (IsPlainWireArray(prop)) {
        FO_VERIFY_AND_THROW(raw_data.size() % prop->GetBaseSize() == 0, "Native script array property size mismatch", prop->GetName(), raw_data.size());
        writer.write<int32_t>(numeric_cast<int32_t>(raw_data.size() / prop->GetBaseSize()));
        writer.write_bytes(raw_data);
        return;
    }

    FO_VERIFY_AND_THROW(!prop->IsVirtual(), "Native script virtual property type is not supported", prop->GetName());

    // A single RefType value reads its fields straight from the raw block, without AnyData
    if (IsSingleRefType(prop)) {
        auto instance {safe_alloc::make_refcounted<DynamicRefTypeInstance>(GetRefTypeFields(prop->GetBaseType()))};
        instance->LoadFromRawData(prop->GetBaseType(), raw_data);
        WriteNativeScriptRefTypeValue(writer, prop->GetBaseType(), instance.as_nptr(), hashes, names);
        return;
    }

    AnyData::Value value {PropertiesSerializer::SavePropertyToValue(prop, raw_data, hashes, names)};
    WriteAnyProperty(writer, value, prop, hashes, names);
}

auto ReadNativeScriptPropertyValue(data_reader& reader, ptr<const Property> prop, hash_resolver& hashes, NameResolver& names) -> vector<uint8_t>
{
    vector<uint8_t> raw_data {};

    if (prop->IsPlainData()) {
        const_span<uint8_t> bytes {reader.read_bytes(prop->GetBaseSize())};
        VerifyNativeScriptPlainHashes(bytes, prop->GetBaseType(), hashes);
        raw_data.assign(bytes.begin(), bytes.end());
        return raw_data;
    }

    if (prop->IsString()) {
        int32_t length {reader.read<int32_t>()};
        FO_VERIFY_AND_THROW(length >= 0, "Native script string length is negative", prop->GetName(), length);
        const_span<uint8_t> bytes {reader.read_bytes(numeric_cast<size_t>(length))};
        raw_data.assign(bytes.begin(), bytes.end());
        return raw_data;
    }

    if (IsPlainWireArray(prop)) {
        int32_t count {reader.read<int32_t>()};
        FO_VERIFY_AND_THROW(count >= 0, "Native script array length is negative", prop->GetName(), count);
        reader.verify_payload_count(numeric_cast<size_t>(count), prop->GetBaseSize());
        const_span<uint8_t> bytes {reader.read_bytes(checked_mul(numeric_cast<size_t>(count), prop->GetBaseSize()))};

        for (size_t offset {0}; offset < bytes.size(); offset += prop->GetBaseSize()) {
            VerifyNativeScriptPlainHashes(bytes.subspan(offset, prop->GetBaseSize()), prop->GetBaseType(), hashes);
        }

        raw_data.assign(bytes.begin(), bytes.end());
        return raw_data;
    }

    FO_VERIFY_AND_THROW(!prop->IsVirtual(), "Native script virtual property type is not supported", prop->GetName());

    if (IsSingleRefType(prop)) {
        refcount_ptr<DynamicRefTypeInstance> instance {ReadNativeScriptRefTypeValue(reader, prop->GetBaseType(), hashes, names)};
        const_span<uint8_t> bytes {instance->GetSerializedRawData(prop->GetBaseType())};
        raw_data.assign(bytes.begin(), bytes.end());
        return raw_data;
    }

    AnyData::Value value {ReadAnyProperty(reader, prop, hashes, names)};
    PropertiesSerializer::LoadPropertyFromValue(prop, value, [&raw_data](const_span<uint8_t> data) { raw_data.assign(data.begin(), data.end()); }, hashes, names);
    return raw_data;
}

void WriteNativeScriptRefTypeValue(data_writer& writer, const BaseTypeDesc& type, nptr<const DynamicRefTypeInstance> value, hash_resolver& hashes, NameResolver& names)
{
    if (!value) {
        WriteDefaultRefType(writer, type);
        return;
    }

    ptr<const PropertyRegistrar> fields {GetRefTypeFields(type)};

    for (size_t i {1}; i < fields->GetPropertiesCount(); i++) {
        ptr<const Property> field {fields->GetPropertyByIndexUnsafe(i)};
        WriteNativeScriptPropertyValue(writer, field, value->GetRawData(field), hashes, names);
    }
}

auto ReadNativeScriptRefTypeValue(data_reader& reader, const BaseTypeDesc& type, hash_resolver& hashes, NameResolver& names) -> refcount_ptr<DynamicRefTypeInstance>
{
    ptr<const PropertyRegistrar> fields {GetRefTypeFields(type)};
    auto instance {safe_alloc::make_refcounted<DynamicRefTypeInstance>(fields)};

    for (size_t i {1}; i < fields->GetPropertiesCount(); i++) {
        ptr<const Property> field {fields->GetPropertyByIndexUnsafe(i)};
        vector<uint8_t> raw_data {ReadNativeScriptPropertyValue(reader, field, hashes, names)};

        PropertyRawData field_data {};
        field_data.Set(raw_data.data(), raw_data.size());
        instance->SetValue(field, field_data);
    }

    return instance;
}

auto ResolveNativeScriptHash(const hash_resolver& hashes, hstring::hash_t hash) -> string
{
    if (hash == 0) {
        return {};
    }

    bool failed {false};
    hstring value {hashes.resolve_hash(hash, &failed)};
    FO_VERIFY_AND_THROW(!failed, "Native script hash is not registered", hash);
    return string {value.as_str()};
}

void VerifyNativeScriptPlainHashes(const_span<uint8_t> data, const BaseTypeDesc& type, const hash_resolver& hashes)
{
    if (type.IsHashedString || type.IsFixedType || type.IsEntityProto) {
        data_reader reader {data};
        (void)ResolveNativeScriptHash(hashes, reader.read<hstring::hash_t>());
    }
    else if (type.IsStruct) {
        FO_VERIFY_AND_THROW(type.StructLayout, "Native script value type has no layout", type.Name);

        for (const FieldDesc& field : type.StructLayout->Fields) {
            FO_VERIFY_AND_THROW(field.Offset + field.Type.Size <= data.size(), "Native script value type field exceeds its data", type.Name, field.Name);
            VerifyNativeScriptPlainHashes(data.subspan(field.Offset, field.Type.Size), field.Type, hashes);
        }
    }
}

static auto IsPlainWireArray(ptr<const Property> prop) noexcept -> bool
{
    const BaseTypeDesc& base_type {prop->GetBaseType()};
    return prop->IsArray() && !prop->IsArrayOfString() && !base_type.IsRefType && !base_type.IsString && base_type.Size != 0;
}

static auto IsSingleRefType(ptr<const Property> prop) noexcept -> bool
{
    return prop->GetBaseType().IsRefType && !prop->IsArray() && !prop->IsDict();
}

static auto GetRefTypeFields(const BaseTypeDesc& type) -> ptr<const PropertyRegistrar>
{
    FO_VERIFY_AND_THROW(type.IsRefType && type.RefType && type.RefType->FieldsRegistrar, "Native script RefType has no fields", type.Name);
    return ptr<const PropertyRegistrar> {type.RefType->FieldsRegistrar};
}

static void WriteZeroBytes(data_writer& writer, size_t size)
{
    for (size_t i {0}; i < size; i++) {
        writer.write<uint8_t>(uint8_t {0});
    }
}

// The default of a field the stored value leaves out: zero bytes, an empty count or default nested fields
static void WriteDefaultProperty(data_writer& writer, ptr<const Property> prop)
{
    if (prop->IsPlainData()) {
        WriteZeroBytes(writer, prop->GetBaseSize());
    }
    else if (IsSingleRefType(prop)) {
        WriteDefaultRefType(writer, prop->GetBaseType());
    }
    else {
        writer.write<int32_t>(0);
    }
}

static void WriteDefaultRefType(data_writer& writer, const BaseTypeDesc& type)
{
    ptr<const PropertyRegistrar> fields {GetRefTypeFields(type)};

    for (size_t i {1}; i < fields->GetPropertiesCount(); i++) {
        WriteDefaultProperty(writer, fields->GetPropertyByIndexUnsafe(i));
    }
}

static void WriteAnyProperty(data_writer& writer, const AnyData::Value& value, ptr<const Property> prop, hash_resolver& hashes, const NameResolver& names)
{
    const BaseTypeDesc& base_type {prop->GetBaseType()};

    if (prop->IsArray()) {
        WriteAnyArray(writer, value, base_type, hashes, names);
    }
    else if (prop->IsDict()) {
        const AnyData::Dict& dict {value.AsDict()};
        writer.write<int32_t>(numeric_cast<int32_t>(dict.Size()));

        for (const auto& [key, entry] : dict) {
            WriteAnyKey(writer, key, prop->GetDictKeyType(), hashes, names);

            if (prop->IsDictOfArray()) {
                WriteAnyArray(writer, entry, base_type, hashes, names);
            }
            else {
                WriteAnyValue(writer, entry, base_type, hashes, names);
            }
        }
    }
    else {
        WriteAnyValue(writer, value, base_type, hashes, names);
    }
}

static auto ReadAnyProperty(data_reader& reader, ptr<const Property> prop, const hash_resolver& hashes, const NameResolver& names) -> AnyData::Value
{
    const BaseTypeDesc& base_type {prop->GetBaseType()};

    if (prop->IsArray()) {
        return ReadAnyArray(reader, base_type, hashes, names);
    }

    if (prop->IsDict()) {
        int32_t count {reader.read<int32_t>()};
        FO_VERIFY_AND_THROW(count >= 0, "Native script dictionary length is negative", prop->GetName(), count);
        reader.verify_payload_count(numeric_cast<size_t>(count), 2);

        AnyData::Dict dict {};

        for (int32_t i {0}; i < count; i++) {
            string key {ReadAnyKey(reader, prop->GetDictKeyType(), hashes, names)};

            if (prop->IsDictOfArray()) {
                dict.Assign(key, ReadAnyArray(reader, base_type, hashes, names));
            }
            else {
                dict.Assign(key, ReadAnyValue(reader, base_type, hashes, names));
            }
        }

        return dict;
    }

    return ReadAnyValue(reader, base_type, hashes, names);
}

static void WriteAnyValue(data_writer& writer, const AnyData::Value& value, const BaseTypeDesc& type, hash_resolver& hashes, const NameResolver& names)
{
    if (type.IsString) {
        string_view text {value.AsString()};
        writer.write<int32_t>(numeric_cast<int32_t>(text.size()));
        writer.write_string_bytes(text);
    }
    else if (type.IsHashedString || type.IsFixedType || type.IsEntityProto) {
        writer.write<hstring::hash_t>(hashes.to_hashed_string(value.AsString()).as_hash());
    }
    else if (type.IsEnum) {
        bool failed {false};
        int32_t enum_value {names.ResolveEnumValue(type.Name, value.AsString(), &failed)};
        FO_VERIFY_AND_THROW(!failed, "Native script enum value is unknown", type.Name, value.AsString());
        FO_VERIFY_AND_THROW(type.EnumUnderlyingType, "Native script enum has no underlying type", type.Name);
        WriteWireInteger(writer, type.Size, type.EnumUnderlyingType->IsSignedInt, enum_value);
    }
    else if (type.IsPrimitive) {
        WriteWirePrimitive(writer, type, value);
    }
    else if (type.IsSimpleStruct) {
        FO_VERIFY_AND_THROW(type.StructLayout && type.StructLayout->Fields.size() == 1, "Native script simple value type has no single field", type.Name);
        WriteAnyValue(writer, value, type.StructLayout->Fields.front().Type, hashes, names);
    }
    else if (type.IsComplexStruct) {
        FO_VERIFY_AND_THROW(type.StructLayout, "Native script value type has no layout", type.Name);
        const AnyData::Array& fields {value.AsArray()};
        FO_VERIFY_AND_THROW(fields.Size() == type.StructLayout->Fields.size(), "Native script value type field count mismatch", type.Name);

        for (size_t i {0}; i < fields.Size(); i++) {
            WriteAnyValue(writer, fields[i], type.StructLayout->Fields[i].Type, hashes, names);
        }
    }
    else if (type.IsRefType) {
        // A stored value lists the fields that differ from their defaults
        ptr<const PropertyRegistrar> fields {GetRefTypeFields(type)};
        const AnyData::Dict& dict {value.AsDict()};

        for (size_t i {1}; i < fields->GetPropertiesCount(); i++) {
            ptr<const Property> field {fields->GetPropertyByIndexUnsafe(i)};
            string field_name {field->GetNameWithoutComponent()};

            if (dict.Contains(field_name)) {
                WriteAnyProperty(writer, dict[field_name], field, hashes, names);
            }
            else {
                WriteDefaultProperty(writer, field);
            }
        }
    }
    else {
        throw NativeScriptValueException("Native script property value type is not supported", type.Name);
    }
}

static auto ReadAnyValue(data_reader& reader, const BaseTypeDesc& type, const hash_resolver& hashes, const NameResolver& names) -> AnyData::Value
{
    if (type.IsString) {
        int32_t length {reader.read<int32_t>()};
        FO_VERIFY_AND_THROW(length >= 0, "Native script string length is negative", length);
        return string {reader.read_string_view(numeric_cast<size_t>(length))};
    }
    if (type.IsHashedString || type.IsFixedType || type.IsEntityProto) {
        return ResolveNativeScriptHash(hashes, reader.read<hstring::hash_t>());
    }
    if (type.IsEnum) {
        FO_VERIFY_AND_THROW(type.EnumUnderlyingType, "Native script enum has no underlying type", type.Name);
        int32_t enum_value {numeric_cast<int32_t>(ReadWireInteger(reader, type.Size, type.EnumUnderlyingType->IsSignedInt))};
        bool failed {false};
        string_view value_name {names.ResolveEnumValueName(type.Name, enum_value, &failed)};
        FO_VERIFY_AND_THROW(!failed, "Native script enum value is unknown", type.Name, enum_value);
        return string {value_name};
    }
    if (type.IsPrimitive) {
        return ReadWirePrimitive(reader, type);
    }
    if (type.IsSimpleStruct) {
        FO_VERIFY_AND_THROW(type.StructLayout && type.StructLayout->Fields.size() == 1, "Native script simple value type has no single field", type.Name);
        return ReadAnyValue(reader, type.StructLayout->Fields.front().Type, hashes, names);
    }
    if (type.IsComplexStruct) {
        FO_VERIFY_AND_THROW(type.StructLayout, "Native script value type has no layout", type.Name);
        AnyData::Array fields {};
        fields.Reserve(type.StructLayout->Fields.size());

        for (const FieldDesc& field : type.StructLayout->Fields) {
            fields.EmplaceBack(ReadAnyValue(reader, field.Type, hashes, names));
        }

        return fields;
    }
    if (type.IsRefType) {
        ptr<const PropertyRegistrar> fields {GetRefTypeFields(type)};
        AnyData::Dict dict {};

        for (size_t i {1}; i < fields->GetPropertiesCount(); i++) {
            ptr<const Property> field {fields->GetPropertyByIndexUnsafe(i)};
            dict.Assign(string {field->GetNameWithoutComponent()}, ReadAnyProperty(reader, field, hashes, names));
        }

        return dict;
    }

    throw NativeScriptValueException("Native script property value type is not supported", type.Name);
}

static void WriteAnyArray(data_writer& writer, const AnyData::Value& value, const BaseTypeDesc& type, hash_resolver& hashes, const NameResolver& names)
{
    const AnyData::Array& array {value.AsArray()};
    writer.write<int32_t>(numeric_cast<int32_t>(array.Size()));

    for (const AnyData::Value& element : array) {
        WriteAnyValue(writer, element, type, hashes, names);
    }
}

static auto ReadAnyArray(data_reader& reader, const BaseTypeDesc& type, const hash_resolver& hashes, const NameResolver& names) -> AnyData::Array
{
    int32_t count {reader.read<int32_t>()};
    FO_VERIFY_AND_THROW(count >= 0, "Native script array length is negative", type.Name, count);
    reader.verify_payload_count(numeric_cast<size_t>(count), 1);

    AnyData::Array array {};
    array.Reserve(numeric_cast<size_t>(count));

    for (int32_t i {0}; i < count; i++) {
        array.EmplaceBack(ReadAnyValue(reader, type, hashes, names));
    }

    return array;
}

static void WriteAnyKey(data_writer& writer, string_view key, const BaseTypeDesc& type, hash_resolver& hashes, const NameResolver& names)
{
    if (type.IsString || type.IsHashedString || type.IsEnum) {
        WriteAnyValue(writer, string {key}, type, hashes, names);
    }
    else if (type.IsSimpleStruct) {
        FO_VERIFY_AND_THROW(type.StructLayout && type.StructLayout->Fields.size() == 1, "Native script simple value type has no single field", type.Name);
        WriteAnyKey(writer, key, type.StructLayout->Fields.front().Type, hashes, names);
    }
    else if (type.IsBool) {
        WriteWirePrimitive(writer, type, key == "True");
    }
    else if (type.IsFloat) {
        WriteWirePrimitive(writer, type, strvex(key).to_float64());
    }
    else if (type.IsInt) {
        WriteWirePrimitive(writer, type, strvex(key).to_int64());
    }
    else {
        throw NativeScriptValueException("Native script dictionary key type is not supported", type.Name);
    }
}

static auto ReadAnyKey(data_reader& reader, const BaseTypeDesc& type, const hash_resolver& hashes, const NameResolver& names) -> string
{
    if (type.IsString || type.IsHashedString || type.IsEnum) {
        AnyData::Value value {ReadAnyValue(reader, type, hashes, names)};
        return string {value.AsString()};
    }
    if (type.IsSimpleStruct) {
        FO_VERIFY_AND_THROW(type.StructLayout && type.StructLayout->Fields.size() == 1, "Native script simple value type has no single field", type.Name);
        return ReadAnyKey(reader, type.StructLayout->Fields.front().Type, hashes, names);
    }
    if (type.IsPrimitive) {
        AnyData::Value value {ReadWirePrimitive(reader, type)};
        return AnyData::ValueToString(value);
    }

    throw NativeScriptValueException("Native script dictionary key type is not supported", type.Name);
}

static void WriteWirePrimitive(data_writer& writer, const BaseTypeDesc& type, const AnyData::Value& value)
{
    if (type.IsBool) {
        writer.write<bool>(value.AsBool());
    }
    else if (type.IsSingleFloat) {
        writer.write<float32_t>(numeric_cast<float32_t>(value.AsDouble()));
    }
    else if (type.IsDoubleFloat) {
        writer.write<float64_t>(value.AsDouble());
    }
    else if (type.IsInt) {
        WriteWireInteger(writer, type.Size, type.IsSignedInt, value.AsInt64());
    }
    else {
        throw NativeScriptValueException("Native script primitive type is not supported", type.Name);
    }
}

static auto ReadWirePrimitive(data_reader& reader, const BaseTypeDesc& type) -> AnyData::Value
{
    if (type.IsBool) {
        return reader.read<bool>();
    }
    if (type.IsSingleFloat) {
        return numeric_cast<float64_t>(reader.read<float32_t>());
    }
    if (type.IsDoubleFloat) {
        return reader.read<float64_t>();
    }
    if (type.IsInt) {
        return ReadWireInteger(reader, type.Size, type.IsSignedInt);
    }

    throw NativeScriptValueException("Native script primitive type is not supported", type.Name);
}

static void WriteWireInteger(data_writer& writer, size_t size, bool is_signed, int64_t value)
{
    switch (size) {
    case 1:
        is_signed ? writer.write<int8_t>(numeric_cast<int8_t>(value)) : writer.write<uint8_t>(numeric_cast<uint8_t>(value));
        return;
    case 2:
        is_signed ? writer.write<int16_t>(numeric_cast<int16_t>(value)) : writer.write<uint16_t>(numeric_cast<uint16_t>(value));
        return;
    case 4:
        is_signed ? writer.write<int32_t>(numeric_cast<int32_t>(value)) : writer.write<uint32_t>(numeric_cast<uint32_t>(value));
        return;
    case 8:
        writer.write<int64_t>(value);
        return;
    default:
        break;
    }

    throw NativeScriptValueException("Native script integer size is not supported", size);
}

static auto ReadWireInteger(data_reader& reader, size_t size, bool is_signed) -> int64_t
{
    switch (size) {
    case 1:
        return is_signed ? numeric_cast<int64_t>(reader.read<int8_t>()) : numeric_cast<int64_t>(reader.read<uint8_t>());
    case 2:
        return is_signed ? numeric_cast<int64_t>(reader.read<int16_t>()) : numeric_cast<int64_t>(reader.read<uint16_t>());
    case 4:
        return is_signed ? numeric_cast<int64_t>(reader.read<int32_t>()) : numeric_cast<int64_t>(reader.read<uint32_t>());
    case 8:
        return reader.read<int64_t>();
    default:
        break;
    }

    throw NativeScriptValueException("Native script integer size is not supported", size);
}

FO_END_NAMESPACE

#endif
