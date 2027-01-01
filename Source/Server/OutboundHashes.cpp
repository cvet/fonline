// FOnline Engine
// SPDX-License-Identifier: MIT

#include "OutboundHashes.h"

#include "DataSerialization.h"
#include "EngineBase.h"
#include "EntityProtos.h"
#include "Properties.h"

FO_BEGIN_NAMESPACE

// Hashes of one TextPackKey value: its collection, then its three key parts
using TextKeyHashes = array<hstring::hash_t, 4>;

// Receives what an outbound value carries: every hash, and each TextPackKey value when TextKey is set
struct OutboundValueSink
{
    FO_LTA_NO_SCRIPTS function<void(hstring::hash_t)> Hash {};
    FO_LTA_NO_SCRIPTS function<void(const TextKeyHashes&)> TextKey {};
    nptr<const StructLayoutDesc> TextKeyLayout {};
};

static auto TypeCarriesHashes(const BaseTypeDesc& type, unordered_set<string_view>& visited_ref_types) -> bool;
static auto PropertyCarriesHashes(ptr<const Property> prop, unordered_set<string_view>& visited_ref_types) -> bool;
static auto MakeRefsSink(const hash_resolver& hashes, nptr<const StructLayoutDesc> text_key_layout, const unordered_set<hstring::hash_t>& server_text_collections, OutboundRefs& refs) -> OutboundValueSink;
static auto IsTextKey(const BaseTypeDesc& type, const OutboundValueSink& sink) -> bool;
static void CollectPropertyData(ptr<const Property> prop, const_span<uint8_t> data, const OutboundValueSink& sink);
static void CollectRefTypeRawData(const BaseTypeDesc& ref_type, const_span<uint8_t> raw_data, const OutboundValueSink& sink);
static void CollectPlainData(const BaseTypeDesc& type, const_span<uint8_t> data, const OutboundValueSink& sink);
static void CollectPackedValue(const BaseTypeDesc& type, const_span<uint8_t> data, size_t& offset, const OutboundValueSink& sink);
static void CollectRemoteCallValue(const BaseTypeDesc& type, data_reader& reader, const OutboundValueSink& sink);

template<typename T>
static auto ReadValueAt(const_span<uint8_t> data, size_t offset) -> T
{
    static_assert(std::is_trivially_copyable_v<T>);
    FO_VERIFY_AND_THROW(offset <= data.size() && data.size() - offset >= sizeof(T), "Outbound value lies past the end of its data", offset, data.size(), sizeof(T));

    T value {};
    memory::copy(make_ptr(&value).template reinterpret_as<uint8_t>(), data.data() + offset, sizeof(T));
    return value;
}

void NoteOutboundRefs(NetOutBuffer& out_buf, const OutboundRefs& refs)
{
    for (hstring value : refs.Hashes) {
        out_buf.NoteHash(value);
    }

    for (TextPackKey key : refs.TextKeys) {
        out_buf.NoteText(key);
    }
}

OutboundHashCollector::OutboundHashCollector(const EngineMetadata& meta, const_span<string> server_text_collections) :
    _meta {&meta}
{
    FO_TRACE_ZONE(Network);

    // A key is recognized by its layout; metadata without the type has no text keys to find
    if (!server_text_collections.empty() && meta.IsValidBaseType("TextPackKey")) {
        const BaseTypeDesc& text_key_type {meta.GetBaseType("TextPackKey")};
        FO_VERIFY_AND_THROW(text_key_type.IsStruct && text_key_type.StructLayout, "TextPackKey metadata is not a value type");

        // Every field, the collection included, is stored as one hash
        const auto& fields {text_key_type.StructLayout->Fields};
        FO_VERIFY_AND_THROW(fields.size() == std::tuple_size_v<TextKeyHashes>, "TextPackKey metadata has an unexpected field count", fields.size());
        FO_VERIFY_AND_THROW(std::ranges::all_of(fields, [](const auto& field) { return field.Type.Size == sizeof(hstring::hash_t); }), "TextPackKey metadata has a field that is not one hash");

        _textKeyLayout = text_key_type.StructLayout;

        for (const string& collection : server_text_collections) {
            _serverTextCollections.emplace(meta.Hashes.to_hashed_string(collection).as_hash());
        }
    }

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

                CollectPropertyData(prop, props->GetRawData(prop), OutboundValueSink {.Hash = [&known_hashes](hstring::hash_t hash) { known_hashes->emplace(hash); }});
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

void OutboundHashCollector::CollectEntityRefs(const Properties& props, bool owned, OutboundRefs& refs) const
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

        CollectPropertyRefs(prop, props.GetRawData(prop), refs);
    }
}

void OutboundHashCollector::CollectPropertyRefs(ptr<const Property> prop, const_span<uint8_t> data, OutboundRefs& refs) const
{
    CollectPropertyData(prop, data, MakeRefsSink(_meta->Hashes, _textKeyLayout, _serverTextCollections, refs));
}

void OutboundHashCollector::CollectRemoteCallRefs(const RemoteCallDesc& remote_call, const_span<uint8_t> data, OutboundRefs& refs) const
{
    FO_TRACE_ZONE(Network);

    OutboundValueSink sink {MakeRefsSink(_meta->Hashes, _textKeyLayout, _serverTextCollections, refs)};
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

// Resolves what a value carries into refs: every hash, and each key of a collection the server keeps to itself
static auto MakeRefsSink(const hash_resolver& hashes, nptr<const StructLayoutDesc> text_key_layout, const unordered_set<hstring::hash_t>& server_text_collections, OutboundRefs& refs) -> OutboundValueSink
{
    OutboundValueSink sink {};
    sink.Hash = [&hashes, &refs](hstring::hash_t hash) { refs.Hashes.emplace_back(hashes.resolve_hash(hash)); };

    if (text_key_layout) {
        sink.TextKeyLayout = text_key_layout;
        sink.TextKey = [&hashes, &server_text_collections, &refs](const TextKeyHashes& key_hashes) {
            if (server_text_collections.contains(key_hashes[0])) {
                refs.TextKeys.emplace_back(TextPackName {hashes.resolve_hash(key_hashes[0])}, hashes.resolve_hash(key_hashes[1]), hashes.resolve_hash(key_hashes[2]), hashes.resolve_hash(key_hashes[3]));
            }
        };
    }

    return sink;
}

static auto IsTextKey(const BaseTypeDesc& type, const OutboundValueSink& sink) -> bool
{
    return sink.TextKey && sink.TextKeyLayout && type.StructLayout == sink.TextKeyLayout;
}

// Raw property data follows the layout ClientDataValidation checks on the way in: plain values at fixed offsets,
// collections and reference types with aligned, length-prefixed items
static void CollectPropertyData(ptr<const Property> prop, const_span<uint8_t> data, const OutboundValueSink& sink)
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

static void CollectRefTypeRawData(const BaseTypeDesc& ref_type, const_span<uint8_t> raw_data, const OutboundValueSink& sink)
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

static void CollectPlainData(const BaseTypeDesc& type, const_span<uint8_t> data, const OutboundValueSink& sink)
{
    if (type.IsHashedString || type.IsFixedType || type.IsEntityProto) {
        hstring::hash_t hash {ReadValueAt<hstring::hash_t>(data, 0)};

        if (hash != hstring::hash_t {}) {
            sink.Hash(hash);
        }
    }
    else if (type.IsStruct) {
        for (const auto& field : type.StructLayout->Fields) {
            CollectPlainData(field.Type, data.subspan(field.Offset, field.Type.Size), sink);
        }

        if (IsTextKey(type, sink)) {
            TextKeyHashes key_hashes {};

            for (size_t i {0}; i < key_hashes.size(); i++) {
                key_hashes[i] = ReadValueAt<hstring::hash_t>(data, type.StructLayout->Fields[i].Offset);
            }

            sink.TextKey(key_hashes);
        }
    }
}

static void CollectPackedValue(const BaseTypeDesc& type, const_span<uint8_t> data, size_t& offset, const OutboundValueSink& sink)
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

// Mirrors RemoteCall::WriteSimple
static void CollectRemoteCallValue(const BaseTypeDesc& type, data_reader& reader, const OutboundValueSink& sink)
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
            sink.Hash(hash);
        }
    }
    else if (type.IsRefType) {
        uint32_t raw_size {reader.read<uint32_t>()};
        CollectRefTypeRawData(type, reader.read_bytes(raw_size), sink);
    }
    else if (IsTextKey(type, sink)) {
        // Its fields travel one after another, each a single hash
        TextKeyHashes key_hashes {};

        for (hstring::hash_t& hash : key_hashes) {
            hash = reader.read<hstring::hash_t>();

            if (hash != hstring::hash_t {}) {
                sink.Hash(hash);
            }
        }

        sink.TextKey(key_hashes);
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
