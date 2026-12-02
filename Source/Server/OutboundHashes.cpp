// FOnline Engine
// SPDX-License-Identifier: MIT

#include "OutboundHashes.h"

#include "DataSerialization.h"
#include "EngineBase.h"
#include "EntityProtos.h"
#include "Properties.h"

FO_BEGIN_NAMESPACE

using HashSink = function<void(hstring::hash_t)>;

static auto TypeCarriesHashes(const BaseTypeDesc& type, unordered_set<string_view>& visited_ref_types) -> bool;
static auto PropertyCarriesHashes(ptr<const Property> prop, unordered_set<string_view>& visited_ref_types) -> bool;
static void CollectPropertyData(ptr<const Property> prop, const_span<uint8_t> data, const HashSink& sink);
static void CollectRefTypeRawData(const BaseTypeDesc& ref_type, const_span<uint8_t> raw_data, const HashSink& sink);
static void CollectPlainData(const BaseTypeDesc& type, const_span<uint8_t> data, const HashSink& sink);
static void CollectPackedValue(const BaseTypeDesc& type, const_span<uint8_t> data, size_t& offset, const HashSink& sink);
static void CollectRemoteCallValue(const BaseTypeDesc& type, data_reader& reader, const HashSink& sink);

template<typename T>
static auto ReadValueAt(const_span<uint8_t> data, size_t offset) -> T
{
    static_assert(std::is_trivially_copyable_v<T>);
    FO_VERIFY_AND_THROW(offset <= data.size() && data.size() - offset >= sizeof(T), "Outbound value lies past the end of its data", offset, data.size(), sizeof(T));

    T value {};
    memory::copy(make_ptr(&value).template reinterpret_as<uint8_t>(), data.data() + offset, sizeof(T));
    return value;
}

OutboundHashCollector::OutboundHashCollector(const EngineMetadata& meta) :
    _meta {&meta}
{
    FO_TRACE_ZONE(Network);

    for (const auto& [type_name, type_desc] : meta.GetEntityTypes()) {
        ptr<const PropertyRegistrar> registrar {type_desc.PropRegistrar.get()};
        vector<ptr<const Property>> hash_props {};

        for (size_t i {1}; i < registrar->GetPropertiesCount(); i++) {
            auto prop {registrar->GetPropertyByIndexUnsafe(i)};
            unordered_set<string_view> visited_ref_types {};

            if (!prop->IsDisabled() && prop->IsSynced() && PropertyCarriesHashes(prop, visited_ref_types)) {
                hash_props.emplace_back(prop);
            }
        }

        if (!hash_props.empty()) {
            _syncedHashProperties.emplace(type_name, std::move(hash_props));
        }
    }

    // What the client hashes by itself from its baked packs: remote call names from its metadata, names of the
    // engine prototypes and the plain hashed values of their shared properties. Anything else is delivered
    auto known_hashes {safe_alloc::make_shared<unordered_set<hstring::hash_t>>()};

    for (hstring remote_call_name : *meta.GetOutboundRemoteCalls() | std::views::keys) {
        known_hashes->emplace(remote_call_name.as_hash());
    }

    for (const auto& [type_name, type_desc] : meta.GetEntityTypes()) {
        if (!type_desc.Exported || !type_desc.HasProtos) {
            continue;
        }

        for (const auto& [proto_id, proto] : meta.GetProtoEntities(type_name)) {
            known_hashes->emplace(proto_id.as_hash());

            auto props {proto->GetProperties()};
            auto registrar {props->GetRegistrar()};

            for (size_t i {1}; i < registrar->GetPropertiesCount(); i++) {
                auto prop {registrar->GetPropertyByIndexUnsafe(i)};

                if (prop->IsDisabled() || prop->IsVirtual() || prop->IsServerOnly() || prop->GetBaseType().IsRefType || prop->GetBaseType().IsStruct) {
                    continue;
                }

                CollectPropertyData(prop, props->GetRawData(prop), [&known_hashes](hstring::hash_t hash) { known_hashes->emplace(hash); });
            }
        }
    }

    known_hashes->erase(hstring::hash_t {});
    _clientKnownHashes = std::move(known_hashes);
}

auto OutboundHashCollector::MakeHashDelivery() const -> unique_ptr<NetHashDelivery>
{
    return safe_alloc::make_unique<NetHashDelivery>(_clientKnownHashes);
}

void OutboundHashCollector::CollectEntityHashes(const Properties& props, bool owned, vector<hstring>& hashes) const
{
    FO_TRACE_ZONE(Network);

    auto it {_syncedHashProperties.find(props.GetRegistrar()->GetTypeName())};

    if (it == _syncedHashProperties.end()) {
        return;
    }

    for (ptr<const Property> prop : it->second) {
        if (prop->IsOwnerSync() && !owned) {
            continue;
        }

        CollectPropertyHashes(prop, props.GetRawData(prop), hashes);
    }
}

void OutboundHashCollector::CollectPropertyHashes(ptr<const Property> prop, const_span<uint8_t> data, vector<hstring>& hashes) const
{
    CollectPropertyData(prop, data, [&](hstring::hash_t hash) { hashes.emplace_back(_meta->Hashes.resolve_hash(hash)); });
}

void OutboundHashCollector::CollectRemoteCallHashes(const RemoteCallDesc& remote_call, const_span<uint8_t> data, vector<hstring>& hashes) const
{
    FO_TRACE_ZONE(Network);

    HashSink sink {[&](hstring::hash_t hash) { hashes.emplace_back(_meta->Hashes.resolve_hash(hash)); }};
    data_reader reader {data};

    for (const auto& arg : remote_call.Args) {
        const ComplexTypeDesc& type {arg.Type};

        if (type.Kind == ComplexTypeKind::Simple) {
            CollectRemoteCallValue(type.BaseType, reader, sink);
        }
        else if (type.Kind == ComplexTypeKind::Array) {
            int32_t arr_size {reader.read<int32_t>()};

            for (int32_t i {0}; i < arr_size; i++) {
                CollectRemoteCallValue(type.BaseType, reader, sink);
            }
        }
        else if (type.Kind == ComplexTypeKind::Dict) {
            int32_t dict_size {reader.read<int32_t>()};

            for (int32_t i {0}; i < dict_size; i++) {
                CollectRemoteCallValue(type.KeyType.value(), reader, sink);
                CollectRemoteCallValue(type.BaseType, reader, sink);
            }
        }
        else if (type.Kind == ComplexTypeKind::DictOfArray) {
            int32_t dict_size {reader.read<int32_t>()};

            for (int32_t i {0}; i < dict_size; i++) {
                CollectRemoteCallValue(type.KeyType.value(), reader, sink);

                int32_t arr_size {reader.read<int32_t>()};

                for (int32_t j {0}; j < arr_size; j++) {
                    CollectRemoteCallValue(type.BaseType, reader, sink);
                }
            }
        }
        else {
            throw NotSupportedException("Outbound remote call argument container is not supported", remote_call.Name, static_cast<int32_t>(type.Kind));
        }
    }

    reader.verify_end();
}

static auto TypeCarriesHashes(const BaseTypeDesc& type, unordered_set<string_view>& visited_ref_types) -> bool
{
    if (type.IsHashedString || type.IsFixedType || type.IsEntityProto) {
        return true;
    }

    if (type.IsStruct) {
        return std::ranges::any_of(type.StructLayout->Fields, [&](const auto& field) { return TypeCarriesHashes(field.Type, visited_ref_types); });
    }

    if (type.IsRefType) {
        // A self-referencing layout carries hashes only through its other fields, which the first visit inspects
        if (!visited_ref_types.emplace(type.Name).second) {
            return false;
        }

        auto fields_registrar {type.RefType->FieldsRegistrar};
        FO_VERIFY_AND_THROW(fields_registrar, "Reference type has no fields registrar", type.Name);

        for (size_t i {1}; i < fields_registrar->GetPropertiesCount(); i++) {
            if (PropertyCarriesHashes(fields_registrar->GetPropertyByIndexUnsafe(i), visited_ref_types)) {
                return true;
            }
        }
    }

    return false;
}

static auto PropertyCarriesHashes(ptr<const Property> prop, unordered_set<string_view>& visited_ref_types) -> bool
{
    if (prop->IsDict() && TypeCarriesHashes(prop->GetDictKeyType(), visited_ref_types)) {
        return true;
    }

    return TypeCarriesHashes(prop->GetBaseType(), visited_ref_types);
}

// Raw property data follows the layout ClientDataValidation checks on the way in: plain values at fixed offsets,
// collections and reference types with aligned, length-prefixed items
static void CollectPropertyData(ptr<const Property> prop, const_span<uint8_t> data, const HashSink& sink)
{
    if (prop->IsPlainData()) {
        if (!data.empty()) {
            CollectPlainData(prop->GetBaseType(), data, sink);
        }

        return;
    }

    if (data.empty() || prop->IsString()) {
        return;
    }

    const auto& base_type {prop->GetBaseType()};

    if (base_type.IsRefType && !prop->IsArray() && !prop->IsDict()) {
        CollectRefTypeRawData(base_type, data, sink);
    }
    else if (prop->IsArray()) {
        size_t offset {0};
        uint32_t arr_size {};

        if (prop->IsArrayOfString() || base_type.IsRefType) {
            arr_size = ReadValueAt<uint32_t>(data, offset);
            offset += sizeof(arr_size);
        }
        else {
            FO_VERIFY_AND_THROW(base_type.Size != 0 && data.size() % base_type.Size == 0, "Outbound array data is not a whole number of elements", prop->GetName());
            arr_size = numeric_cast<uint32_t>(data.size() / base_type.Size);
        }

        for (uint32_t i {0}; i < arr_size; i++) {
            CollectPackedValue(base_type, data, offset, sink);
        }
    }
    else if (prop->IsDict()) {
        const auto& dict_key_type_raw {prop->GetDictKeyType()};
        const auto& dict_key_type {dict_key_type_raw.IsSimpleStruct ? dict_key_type_raw.StructLayout->Fields.front().Type : dict_key_type_raw};
        size_t offset {0};

        while (offset < data.size()) {
            CollectPackedValue(dict_key_type, data, offset, sink);

            if (prop->IsDictOfArray()) {
                offset = align_up(offset, sizeof(uint32_t));
                uint32_t arr_size {ReadValueAt<uint32_t>(data, offset)};
                offset += sizeof(arr_size);

                for (uint32_t i {0}; i < arr_size; i++) {
                    CollectPackedValue(base_type, data, offset, sink);
                }
            }
            else {
                CollectPackedValue(base_type, data, offset, sink);
            }
        }
    }
}

static void CollectRefTypeRawData(const BaseTypeDesc& ref_type, const_span<uint8_t> raw_data, const HashSink& sink)
{
    FO_VERIFY_AND_THROW(ref_type.RefType, "Missing reference type descriptor", ref_type.Name);

    auto fields_registrar {ref_type.RefType->FieldsRegistrar};
    FO_VERIFY_AND_THROW(fields_registrar, "Reference type has no fields registrar", ref_type.Name);
    size_t offset {0};

    for (size_t i {1}; i < fields_registrar->GetPropertiesCount() && offset < raw_data.size(); i++) {
        auto field_prop {fields_registrar->GetPropertyByIndexUnsafe(i)};

        offset = align_up(offset, sizeof(uint32_t));
        uint32_t field_size {ReadValueAt<uint32_t>(raw_data, offset)};
        offset += sizeof(field_size);

        if (field_size != 0) {
            offset = align_up(offset, field_prop->GetDataAlignment());
            FO_VERIFY_AND_THROW(raw_data.size() - offset >= field_size, "Outbound reference type field lies past the end of its data", ref_type.Name, field_prop->GetName());
            CollectPropertyData(field_prop, raw_data.subspan(offset, field_size), sink);
            offset += field_size;
        }
    }
}

static void CollectPlainData(const BaseTypeDesc& type, const_span<uint8_t> data, const HashSink& sink)
{
    if (type.IsHashedString || type.IsFixedType || type.IsEntityProto) {
        hstring::hash_t hash {ReadValueAt<hstring::hash_t>(data, 0)};

        if (hash != hstring::hash_t {}) {
            sink(hash);
        }
    }
    else if (type.IsStruct) {
        for (const auto& field : type.StructLayout->Fields) {
            CollectPlainData(field.Type, data.subspan(field.Offset, field.Type.Size), sink);
        }
    }
}

static void CollectPackedValue(const BaseTypeDesc& type, const_span<uint8_t> data, size_t& offset, const HashSink& sink)
{
    if (type.IsString) {
        offset = align_up(offset, sizeof(uint32_t));
        uint32_t str_len {ReadValueAt<uint32_t>(data, offset)};
        offset += sizeof(str_len) + str_len;
    }
    else if (type.IsRefType) {
        offset = align_up(offset, sizeof(uint32_t));
        uint32_t ref_size {ReadValueAt<uint32_t>(data, offset)};
        offset += sizeof(ref_size);

        if (ref_size != 0) {
            offset = align_up(offset, MAX_SERIALIZED_ALIGNMENT);
            FO_VERIFY_AND_THROW(data.size() - offset >= ref_size, "Outbound packed reference value lies past the end of its data", type.Name);
            CollectRefTypeRawData(type, data.subspan(offset, ref_size), sink);
            offset += ref_size;
        }
    }
    else {
        offset = align_up(offset, alignment_for_size(type.Size));
        FO_VERIFY_AND_THROW(offset <= data.size() && data.size() - offset >= type.Size, "Outbound packed value lies past the end of its data", type.Name);
        CollectPlainData(type, data.subspan(offset, type.Size), sink);
        offset += type.Size;
    }
}

// Mirrors WriteRemoteCallSimple
static void CollectRemoteCallValue(const BaseTypeDesc& type, data_reader& reader, const HashSink& sink)
{
    if (type.IsPrimitive || type.IsEnum) {
        (void)reader.read_bytes(type.Size);
    }
    else if (type.IsString) {
        int32_t str_len {reader.read<int32_t>()};
        (void)reader.read_bytes(numeric_cast<size_t>(str_len));
    }
    else if (type.IsHashedString) {
        hstring::hash_t hash {reader.read<hstring::hash_t>()};

        if (hash != hstring::hash_t {}) {
            sink(hash);
        }
    }
    else if (type.IsRefType) {
        uint32_t raw_size {reader.read<uint32_t>()};
        CollectRefTypeRawData(type, reader.read_bytes(raw_size), sink);
    }
    else if (type.IsStruct) {
        for (const auto& field : type.StructLayout->Fields) {
            CollectRemoteCallValue(field.Type, reader, sink);
        }
    }
    else {
        throw NotSupportedException("Outbound remote call value type is not supported", type.Name);
    }
}

FO_END_NAMESPACE
