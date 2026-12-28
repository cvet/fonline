// FOnline Engine
// SPDX-License-Identifier: MIT

#include "EngineBase.h"

#include "ImGuiStuff.h"

FO_BEGIN_NAMESPACE

// One tick of the overrun log window; a window doubles after each summary of an entry that keeps overrunning
static constexpr int32_t SCRIPT_OVERRUN_LOG_TICK_SECONDS {60};
static constexpr int32_t SCRIPT_OVERRUN_LOG_MAX_WINDOW_TICKS {15};
static constexpr size_t SCRIPT_OVERRUN_LOG_MAX_ENTRIES {256};

static void WriteScriptOverrunSummary(const ScriptOverrunLogRecord& summary, int64_t window_seconds);

static auto CreateEngineBuiltinTypes() -> unordered_map<string_view, void (*)(BaseTypeDesc&)>
{
    unordered_map<string_view, void (*)(BaseTypeDesc&)> builtin_types {};

    builtin_types = {//
        {"int8",
            [](BaseTypeDesc& type) {
                type.IsInt = true;
                type.IsInt8 = true;
                type.IsSignedInt = true;
                type.Size = sizeof(int8_t);
            }},
        {"int16",
            [](BaseTypeDesc& type) {
                type.IsInt = true;
                type.IsInt16 = true;
                type.IsSignedInt = true;
                type.Size = sizeof(int16_t);
            }},
        {"int32",
            [](BaseTypeDesc& type) {
                type.IsInt = true;
                type.IsInt32 = true;
                type.IsSignedInt = true;
                type.Size = sizeof(int32_t);
            }},
        {"int64",
            [](BaseTypeDesc& type) {
                type.IsInt = true;
                type.IsInt64 = true;
                type.IsSignedInt = true;
                type.Size = sizeof(int64_t);
            }},
        {"uint8",
            [](BaseTypeDesc& type) {
                type.IsInt = true;
                type.IsUInt8 = true;
                type.IsSignedInt = false;
                type.Size = sizeof(uint8_t);
            }},
        {"uint16",
            [](BaseTypeDesc& type) {
                type.IsInt = true;
                type.IsUInt16 = true;
                type.IsSignedInt = false;
                type.Size = sizeof(uint16_t);
            }},
        {"uint32",
            [](BaseTypeDesc& type) {
                type.IsInt = true;
                type.IsUInt32 = true;
                type.IsSignedInt = false;
                type.Size = sizeof(uint32_t);
            }},
        {"uint64",
            [](BaseTypeDesc& type) {
                type.IsInt = true;
                type.IsUInt64 = true;
                type.IsSignedInt = false;
                type.Size = sizeof(uint64_t);
            }},
        {"float32",
            [](BaseTypeDesc& type) {
                type.IsFloat = true;
                type.IsSingleFloat = true;
                type.Size = sizeof(float32_t);
            }},
        {"float64",
            [](BaseTypeDesc& type) {
                type.IsFloat = true;
                type.IsDoubleFloat = true;
                type.Size = sizeof(float64_t);
            }},
        {"bool",
            [](BaseTypeDesc& type) {
                type.IsBool = true;
                type.Size = sizeof(bool);
            }},
        {"string",
            [](BaseTypeDesc& type) {
                type.IsObject = true;
                type.IsString = true;
                type.Size = 0;
            }},
        {"any",
            [](BaseTypeDesc& type) {
                type.IsObject = true;
                type.IsString = true;
                type.Size = 0;
            }},
        {"hstring",
            [](BaseTypeDesc& type) {
                type.IsObject = true;
                type.IsHashedString = true;
                type.Size = sizeof(hstring::hash_t);
            }},
        {"Entity", [](BaseTypeDesc& type) {
             type.IsEntity = true;
             type.IsObject = true;
         }}};

    return builtin_types;
}

struct EngineBaseData
{
    // Plain function pointers: every entry is a captureless initializer, so the table needs no wrapper
    unordered_map<string_view, void (*)(BaseTypeDesc&)> BuiltinTypes {CreateEngineBuiltinTypes()};
};
FO_GLOBAL_DATA(EngineBaseData, Data);

EngineMetadata::EngineMetadata(const MetadataRegistrar& registrar) :
    _protoMngr(make_ptr(this))
{
    FO_VERIFY_AND_THROW(registrar, "Missing property registrar");

    for (const auto& name : Data->BuiltinTypes | std::views::keys) {
        RegisterBaseType(name);
    }

    registrar();
}

void EngineMetadata::RegisterSide(EngineSideKind side)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");
    FO_VERIFY_AND_THROW(_entityTypes.empty(), "Entity types must be empty before this operation");

    _side = side;
}

void EngineMetadata::RegisterMetadataVersion(string_view version)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");
    FO_VERIFY_AND_THROW(!version.empty(), "Metadata version is empty");
    FO_VERIFY_AND_THROW(_metadataVersion.empty() || _metadataVersion == version, "Metadata version differs between metadata targets", _metadataVersion, version);

    _metadataVersion = version;
}

auto EngineMetadata::HasNativeScriptLibrary(string_view role) const noexcept -> bool
{
    return std::ranges::find(_nativeScriptLibraries, role) != _nativeScriptLibraries.end();
}

void EngineMetadata::RegisterNativeScriptLibrary(string_view role)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");
    FO_VERIFY_AND_THROW(!role.empty(), "Native script library role is empty");

    if (!HasNativeScriptLibrary(role)) {
        _nativeScriptLibraries.emplace_back(role);
    }
}

auto EngineMetadata::RegisterEntityType(string_view name, bool exported, bool is_global, bool has_protos, bool has_statics, bool has_abstract) -> ptr<PropertyRegistrar>
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");

    auto it {_entityTypes.find(Hashes.to_hashed_string(name))};
    FO_VERIFY_AND_THROW(it == _entityTypes.end(), "Unexpected entry found in entity types");
    FO_VERIFY_AND_THROW(!_fixedTypesByStr.contains(name), "Entity type name conflicts with an already registered fixed type", name);
    FO_VERIFY_AND_THROW(!_baseTypes.contains(name), "Entity type name conflicts with an already registered base type", name);
    FO_VERIFY_AND_THROW(!has_protos || !_baseTypes.contains(strex("Proto{}", name)), "Entity proto type name conflicts with an already registered base type", name);
    FO_VERIFY_AND_THROW(!has_statics || !_baseTypes.contains(strex("Static{}", name)), "Entity static type name conflicts with an already registered base type", name);
    FO_VERIFY_AND_THROW(!has_abstract || !_baseTypes.contains(strex("Abstract{}", name)), "Entity abstract type name conflicts with an already registered base type", name);
    FO_VERIFY_AND_THROW(exported || _enums.count(strex("{}Property", name)) == 0, "Entity property enum type is already registered", name);
    FO_VERIFY_AND_THROW(exported || !_baseTypes.contains(strex("{}Property", name)), "Entity property type name conflicts with an already registered base type", name);

    auto registrar {safe_alloc::make_unique<PropertyRegistrar>(name, _side, &Hashes, this)};

    EntityTypeDesc desc {
        .Exported = exported,
        .IsGlobal = is_global,
        .HasProtos = has_protos,
        .HasStatics = has_statics,
        .HasAbstract = has_abstract,
        .PropRegistrar = std::move(registrar),
    };

    auto entry {_entityTypes.emplace(Hashes.to_hashed_string(name), std::move(desc))};
    _entityTypesByStr.emplace(entry.first->first.as_str(), &entry.first->second);

    if (has_protos) {
        _entityRelatives.emplace(strex("Proto{}", name), &entry.first->second);
        auto proto_type {RegisterBaseType(strex("Proto{}", name))};
        proto_type->IsEntityProto = true;
        proto_type->Size = sizeof(hstring::hash_t);
    }
    if (has_statics) {
        _entityRelatives.emplace(strex("Static{}", name), &entry.first->second);
        RegisterBaseType(strex("Static{}", name));
    }
    if (has_abstract) {
        _entityRelatives.emplace(strex("Abstract{}", name), &entry.first->second);
        auto abstract_type {RegisterBaseType(strex("Abstract{}", name))};
        abstract_type->IsAbstractEntity = true;
    }

    if (!exported) {
        RegisterEnumGroup(strex("{}Property", name), "uint16", {{"None", 0}});

        // Custom types carry every shared core property at the indices EntityProperties uses for exported types
        entry.first->second.PropRegistrar->RegisterProperty({"Common", "ident", "CustomHolderId", "Persistent", "CoreProperty", "SharedProperty"});
        entry.first->second.PropRegistrar->RegisterProperty({"Common", "hstring", "CustomHolderEntry", "Persistent", "CoreProperty", "SharedProperty"});
        entry.first->second.PropRegistrar->RegisterProperty({"Common", "bool", "ExplicitlyPersistent", "Persistent", "CoreProperty", "SharedProperty"});
    }

    auto type {RegisterBaseType(name)};

    if (is_global) {
        type->IsSingleton = true;
    }

    return entry.first->second.PropRegistrar;
}

auto EngineMetadata::RegisterFixedType(string_view name, bool exported) -> ptr<PropertyRegistrar>
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");

    auto it {_fixedTypes.find(Hashes.to_hashed_string(name))};
    FO_VERIFY_AND_THROW(it == _fixedTypes.end(), "Unexpected entry found in fixed types");
    FO_VERIFY_AND_THROW(!_entityTypesByStr.contains(name), "Fixed type name conflicts with an already registered entity type", name);
    FO_VERIFY_AND_THROW(!_baseTypes.contains(name), "Fixed type name conflicts with an already registered base type", name);

    if (!exported) {
        RegisterEnumGroup(strex("{}Property", name), "uint16", {{"None", 0}});
    }

    auto registrar {safe_alloc::make_unique<PropertyRegistrar>(name, _side, &Hashes, this)};

    EntityTypeDesc desc {
        .Exported = exported,
        .IsGlobal = false,
        .HasProtos = true,
        .HasStatics = false,
        .HasAbstract = false,
        .PropRegistrar = std::move(registrar),
    };

    auto entry {_fixedTypes.emplace(Hashes.to_hashed_string(name), std::move(desc))};
    _fixedTypesByStr.emplace(entry.first->first.as_str(), &entry.first->second);

    RegisterBaseType(name);

    return entry.first->second.PropRegistrar;
}

void EngineMetadata::RegsiterEntityHolderEntry(string_view holder_type, string_view target_type, string_view entry, EntityHolderEntrySync sync, bool persistent, string_view scope)
{
    FO_VERIFY_AND_THROW(IsValidEntityType(target_type), "Invalid migration target entity type");

    auto it {_entityTypesByStr.find(holder_type)};
    FO_VERIFY_AND_THROW(it != _entityTypesByStr.end(), "Holder entry registration references an unknown holder entity type", holder_type, target_type, entry);
    FO_VERIFY_AND_THROW(it->second->HolderEntries.count(Hashes.to_hashed_string(entry)) == 0, "Holder entity type already has an entry with this name", holder_type, target_type, entry);

    ptr<const Property> prop {RegisterEntityHolderIdsProperty(holder_type, entry, persistent, scope)};

    it->second->HolderEntries.emplace(Hashes.to_hashed_string(entry), EntityTypeDesc::HolderEntryDesc {.TargetType = Hashes.to_hashed_string(target_type), .Sync = sync, .Persistent = persistent, .IdsProperty = prop});
}

auto EngineMetadata::RegisterEntityHolderIdsProperty(string_view holder_type, string_view entry, bool persistent, string_view scope) -> ptr<const Property>
{
    string prop_name {strex("{}Ids", entry).str()};
    vector<string_view> tokens {"Server", "ident[]", prop_name, "NoPostSetter", "CoreProperty"};

    if (persistent) {
        tokens.emplace_back("Persistent");
    }
    if (!scope.empty()) {
        tokens.insert(tokens.end(), {"Scope", "=", scope});
    }

    ptr<const Property> prop {GetPropertyRegistrarForEdit(holder_type)->RegisterProperty(tokens)};
    RegisterEnumEntry(strex("{}Property", holder_type), prop_name, numeric_cast<int32_t>(prop->GetRegIndex()));
    return prop;
}

void EngineMetadata::RegisterEnumGroup(string_view name, string_view underlying_type, unordered_map<string, int32_t>&& key_values)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");
    FO_VERIFY_AND_THROW(IsValidBaseType(underlying_type), "Invalid enum underlying base type");
    FO_VERIFY_AND_THROW(_enums.count(name) == 0, "Enum type is already registered", name);
    FO_VERIFY_AND_THROW(!_baseTypes.contains(name), "Enum type name conflicts with an already registered base type", name);

    unordered_map<int32_t, string> key_values_rev {};
    unordered_map<string, int32_t> new_full_names {};

    for (auto&& [key, value] : key_values) {
        FO_VERIFY_AND_THROW(key != "None" || value <= 0, "Enum entry named None cannot have a positive value", name, key, value);
        FO_VERIFY_AND_THROW(key_values_rev.count(value) == 0, "Enum registration contains duplicate numeric values", name, key, value);
        key_values_rev.emplace(value, key);
        string full_key {static_cast<string&&>(strex("{}::{}", name, key))};
        FO_VERIFY_AND_THROW(_enumsFullName.count(full_key) == 0 && new_full_names.count(full_key) == 0, "Enum full-name entry is already registered", name, key, full_key);
        new_full_names.emplace(std::move(full_key), value);
    }

    string name_str {string(name)};
    _enums.emplace(name_str, std::move(key_values));
    _enumsRev.emplace(name_str, std::move(key_values_rev));
    _enumsUnderlyingType.emplace(std::move(name_str), &GetBaseType(underlying_type));

    for (auto&& [full_key, value] : new_full_names) {
        _enumsFullName.emplace(std::move(full_key), value);
    }

    RegisterBaseType(name);
}

void EngineMetadata::RegisterEnumEntry(string_view name, string_view entry_name, int32_t entry_value)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");
    string name_str {string(name)};
    FO_VERIFY_AND_THROW(name_str != "None" || entry_value <= 0, "Enum named None cannot register a positive entry value", name, entry_name, entry_value);
    FO_VERIFY_AND_THROW(_enums.count(name) != 0, "Enum entry registration references an unknown enum type", name, entry_name);
    FO_VERIFY_AND_THROW(_enums.at(name_str).count(entry_name) == 0, "Enum entry name is already registered for this enum type", name, entry_name);
    FO_VERIFY_AND_THROW(_enumsRev.at(name_str).count(entry_value) == 0, "Enum entry value is already registered for this enum type", name, entry_name, entry_value);
    string full_key {static_cast<string&&>(strex("{}::{}", name, entry_name))};
    FO_VERIFY_AND_THROW(_enumsFullName.count(full_key) == 0, "Enum full-name entry is already registered", name, entry_name, full_key);

    _enums.at(name_str).emplace(entry_name, entry_value);
    _enumsRev.at(name_str).emplace(entry_value, entry_name);
    _enumsFullName.emplace(std::move(full_key), entry_value);
}

void EngineMetadata::RegisterValueType(string_view name)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");
    FO_VERIFY_AND_THROW(_structLayouts.count(string(name)) == 0, "Value type is already registered", name);
    FO_VERIFY_AND_THROW(!_baseTypes.contains(name), "Value type name conflicts with an already registered base type", name);

    StructLayoutDesc layout_desc {};
    _structLayouts.emplace(name, std::move(layout_desc));
    RegisterBaseType(name);
}

void EngineMetadata::RegisterValueType(string_view name, size_t native_size)
{
    FO_VERIFY_AND_THROW(native_size != 0, "Native value type has zero size", name);

    RegisterValueType(name);

    StructLayoutDesc& layout_desc {_structLayouts.at(string(name))};
    layout_desc.NativeSize = native_size;
}

void EngineMetadata::RegisterValueTypeLayout(string_view name, const vector<pair<string_view, string_view>>& layout)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");
    FO_VERIFY_AND_THROW(_baseTypes.count(name) != 0, "Value type layout registration cannot find the base type entry", name, _baseTypes.size());
    FO_VERIFY_AND_THROW(_structLayouts.count(name) != 0, "Value type layout registration cannot find the struct layout entry", name, _structLayouts.size());
    string name_str {string(name)};
    FO_VERIFY_AND_THROW(_structLayouts.at(name_str).Fields.empty(), "Value type layout is already registered", name, _structLayouts.at(name_str).Fields.size());

    auto& type {_baseTypes.at(name_str)};
    FO_VERIFY_AND_THROW(type.Size == 0, "Type size must be zero before layout registration");
    auto& layout_desc {_structLayouts.at(name_str)};
    FO_VERIFY_AND_THROW(layout_desc.Size == 0, "Struct layout size must be zero before field registration");

    // This is where IsStruct becomes an invariant: a value type is plain data, packed with no padding, equal in size
    // to its native twin, so every consumer may memcpy it. Data that is not plain belongs in a ref type
    vector<FieldDesc> fields {};
    size_t total_size {0};
    size_t max_field_size {0};

    for (const auto& [field_name, field_type] : layout) {
        FO_VERIFY_AND_THROW(!field_name.empty(), "Value type layout contains a field with an empty name", name, field_type, layout.size());
        FO_VERIFY_AND_THROW(IsValidBaseType(field_type), "Value type layout contains an unknown field base type", name, field_name, field_type);
        auto& field {fields.emplace_back()};
        field.Name = field_name;
        field.Type = GetBaseType(field_type);
        FO_VERIFY_AND_THROW(field.Type.IsPrimitive || field.Type.IsEnum || field.Type.IsSimpleStruct || field.Type.IsHashedString, "Struct field type is not supported in fixed layout");
        FO_VERIFY_AND_THROW(field.Type.Size != 0, "Struct field type has zero size");
        FO_VERIFY_AND_THROW(total_size % field.Type.Size == 0, "Value type layout data is not aligned", name, field.Name);
        field.Offset = total_size;
        total_size += field.Type.Size;
        max_field_size = std::max(max_field_size, field.Type.Size);
    }

    FO_VERIFY_AND_THROW(total_size != 0, "Registered type has zero size");
    // Without a tail check C++ and C# would both round the size up past what the layout records
    FO_VERIFY_AND_THROW(total_size % max_field_size == 0, "Value type layout ends with padding", name, total_size, max_field_size);
    FO_VERIFY_AND_THROW(layout_desc.NativeSize == 0 || layout_desc.NativeSize == total_size, "Native value size does not match its registered layout", name, layout_desc.NativeSize, total_size);

    layout_desc.Fields = std::move(fields);
    layout_desc.Size = total_size;
    type.Size = total_size;
    type.StructLayout = &layout_desc;
    type.IsSimpleStruct = layout_desc.Fields.size() == 1;
    type.IsComplexStruct = layout_desc.Fields.size() > 1;
}

void EngineMetadata::RegisterRefType(string_view name)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");
    FO_VERIFY_AND_THROW(_refTypes.count(name) == 0, "RefType is already registered", name);
    FO_VERIFY_AND_THROW(!_baseTypes.contains(name), "RefType name conflicts with an already registered base type", name);

    RefTypeDesc ref_type {};
    _refTypes.emplace(name, std::move(ref_type));
    RegisterBaseType(name);
}

void EngineMetadata::RegisterRefTypeLayout(string_view name, const vector<vector<string_view>>& layout)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");
    FO_VERIFY_AND_THROW(_refTypes.count(name) != 0, "RefType layout registration cannot find the RefType entry", name, _refTypes.size());
    FO_VERIFY_AND_THROW(!layout.empty(), "RefType layout registration received no fields", name);

    auto& ref_type {_refTypes[string(name)]};
    FO_VERIFY_AND_THROW(ref_type.Methods.empty(), "RefType layout registration conflicts with already registered methods", name, ref_type.Methods.size());
    FO_VERIFY_AND_THROW(!ref_type.IsDynamicLayout, "RefType layout is already registered", name, layout.size());
    FO_VERIFY_AND_THROW(!ref_type.FieldsRegistrar, "RefType layout registration found an existing fields registrar", name);
    FO_VERIFY_AND_THROW(_dynamicRefTypeRegistrars.count(string(name)) == 0, "Dynamic RefType registrar is already registered", name);

    auto fields_registrar {safe_alloc::make_unique<PropertyRegistrar>(strex("{}RefType", name), _side, &Hashes, this)};

    for (const auto& field_tokens : layout) {
        FO_VERIFY_AND_THROW(field_tokens.size() >= 2, "RefType field needs at least name and type tokens", name);

        vector<string_view> tokens {};
        tokens.reserve(field_tokens.size() + 1);
        tokens.emplace_back("Common");
        tokens.emplace_back(field_tokens[1]); // Type
        tokens.emplace_back(field_tokens[0]); // Name
        tokens.insert(tokens.end(), field_tokens.begin() + 2, field_tokens.end());

        auto field {fields_registrar->RegisterProperty(tokens)};
        FO_VERIFY_AND_THROW(!field->IsVirtual(), "RefType fields must have stored values", name, field->GetName());
    }

    ref_type.FieldsRegistrar = fields_registrar;
    ref_type.IsDynamicLayout = true;
    _dynamicRefTypeRegistrars.emplace(name, std::move(fields_registrar));
}

void EngineMetadata::RegisterRefTypeMethods(string_view name, vector<MethodDesc>&& methods)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");
    FO_VERIFY_AND_THROW(_refTypes.count(name) != 0, "RefType methods registration cannot find the RefType entry", name, _refTypes.size());

    auto& ref_type {_refTypes[string(name)]};
    FO_VERIFY_AND_THROW(ref_type.Methods.empty(), "RefType methods are already registered", name, ref_type.Methods.size());
    FO_VERIFY_AND_THROW(!ref_type.IsDynamicLayout, "RefType methods registration conflicts with a dynamic field layout", name);
    FO_VERIFY_AND_THROW(!ref_type.FieldsRegistrar, "RefType methods registration found an existing fields registrar", name);

    ref_type.Methods = std::move(methods);
}

void EngineMetadata::RegisterRefTypeMethod(string_view name, MethodDesc&& method)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");
    FO_VERIFY_AND_THROW(_refTypes.count(name) != 0, "RefType single-method registration cannot find the RefType entry", name, _refTypes.size());

    auto& ref_type {_refTypes[string(name)]};
    FO_VERIFY_AND_THROW(ref_type.Methods.empty(), "RefType single-method registration conflicts with already registered methods", name, ref_type.Methods.size(), method.Name);
    FO_VERIFY_AND_THROW(!ref_type.IsDynamicLayout, "RefType single-method registration conflicts with a dynamic field layout", name, method.Name);
    FO_VERIFY_AND_THROW(!ref_type.FieldsRegistrar, "RefType single-method registration found an existing fields registrar", name, method.Name);

    ref_type.Methods.emplace_back(std::move(method));
}

void EngineMetadata::RegisterEntityMethod(string_view entity_name, MethodDesc&& method)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");

    auto it {_entityTypesByStr.find(entity_name)};
    FO_VERIFY_AND_THROW(it != _entityTypesByStr.end(), "Lookup failed in entity types by str");
    auto entity_info {it->second};

    entity_info->Methods.emplace_back(std::move(method));
}

void EngineMetadata::RegisterEntityMethods(string_view entity_name, vector<MethodDesc>&& methods)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");

    auto it {_entityTypesByStr.find(entity_name)};
    FO_VERIFY_AND_THROW(it != _entityTypesByStr.end(), "Lookup failed in entity types by str");
    auto entity_info {it->second};

    FO_VERIFY_AND_THROW(entity_info->Methods.empty(), "Entity info methods must be empty before this operation");
    entity_info->Methods = std::move(methods);
}

void EngineMetadata::RegisterEntityEvents(string_view entity_name, vector<EntityEventDesc>&& events)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");

    auto it {_entityTypesByStr.find(entity_name)};
    FO_VERIFY_AND_THROW(it != _entityTypesByStr.end(), "Lookup failed in entity types by str");
    auto entity_info {it->second};

    FO_VERIFY_AND_THROW(entity_info->Events.empty(), "Entity info events must be empty before this operation");
    entity_info->Events = std::move(events);
}

void EngineMetadata::RegisterEntityEvent(string_view entity_name, EntityEventDesc&& event)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");

    auto it {_entityTypesByStr.find(entity_name)};
    FO_VERIFY_AND_THROW(it != _entityTypesByStr.end(), "Lookup failed in entity types by str");
    auto entity_info {it->second};

    entity_info->Events.emplace_back(std::move(event));
}

void EngineMetadata::RegisterOutboundRemoteCall(RemoteCallDesc&& remote_call)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");
    FO_VERIFY_AND_THROW(!_outboundRemoteCalls.contains(remote_call.Name), "Outbound remote call is already registered", remote_call.Name, remote_call.SubsystemHint);

    _outboundRemoteCalls.emplace(remote_call.Name, std::move(remote_call));
}

void EngineMetadata::RegisterInboundRemoteCall(RemoteCallDesc&& remote_call)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");
    FO_VERIFY_AND_THROW(!_inboundRemoteCalls.contains(remote_call.Name), "Inbound remote call is already registered", remote_call.Name, remote_call.SubsystemHint);

    _inboundRemoteCalls.emplace(remote_call.Name, std::move(remote_call));
}

void EngineMetadata::RegisterGameSetting(string_view name, const BaseTypeDesc& type)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");
    FO_VERIFY_AND_THROW(!_gameSettings.contains(name), "Game setting is already registered", name);

    _gameSettings.emplace(name, &type);
}

void EngineMetadata::RegisterMigrationRules(unordered_map<hstring, unordered_map<hstring, unordered_map<hstring, hstring>>>&& migration_rules)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");
    FO_VERIFY_AND_THROW(_migrationRules.empty(), "Migration rules must be empty before this operation");

    for (const auto& [name1, rules_by_info] : migration_rules) {
        for (const auto& [name2, rules] : rules_by_info) {
            for (const auto& [target, replacement] : rules) {
                FO_VERIFY_AND_THROW(target != replacement, "Migration target and replacement fields are identical");

                unordered_set<hstring> visited {};
                visited.emplace(target);

                hstring current {replacement};

                while (true) {
                    const auto [name3, inserted] {visited.emplace(current)};
                    ignore_unused(name3);
                    FO_VERIFY_AND_THROW(inserted, "Migration rule chain contains a cycle while finalizing registration", name1, name2, target, replacement, current);

                    auto it {rules.find(current)};

                    if (it == rules.end()) {
                        break;
                    }

                    current = it->second;
                }
            }
        }
    }

    _migrationRules = std::move(migration_rules);
}

void EngineMetadata::RegisterMigrationRule(string_view rule_name, string_view extra_info, string_view target, string_view replacement)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");

    hstring hrule_name {Hashes.to_hashed_string(rule_name)};
    hstring hextra_info {Hashes.to_hashed_string(extra_info)};
    hstring htarget {Hashes.to_hashed_string(target)};
    hstring hreplacement {Hashes.to_hashed_string(replacement)};

    auto& rules {_migrationRules[hrule_name][hextra_info]};

    FO_VERIFY_AND_THROW(!rules.contains(htarget), "Migration rule target is already registered", rule_name, extra_info, target, replacement);
    FO_VERIFY_AND_THROW(htarget != hreplacement, "Migration target and replacement hashes are identical");

    unordered_set<hstring> visited {};
    visited.emplace(htarget);

    hstring current {hreplacement};

    while (true) {
        const auto [name, inserted] {visited.emplace(current)};
        ignore_unused(name);
        FO_VERIFY_AND_THROW(inserted, "Migration rule chain contains a cycle", rule_name, extra_info, target, replacement, current);

        auto it {rules.find(current)};

        if (it == rules.end()) {
            break;
        }

        current = it->second;
    }

    rules.emplace(htarget, hreplacement);
}

void EngineMetadata::RegisterPropertyMigrationRule(string_view owner, string_view action, string_view target, string_view replacement)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");

    if (action == "Rename" || action == "Remove") {
        FO_VERIFY_AND_THROW(!target.empty(), "Property migration source is empty", owner, action);
        FO_VERIFY_AND_THROW(action == "Remove" ? replacement.empty() : !replacement.empty() && replacement != "__remove__", "Invalid Property migration replacement", action, replacement);

        RegisterMigrationRule("Property", owner, target, replacement);
    }
    else {
        FO_VERIFY_AND_THROW(action == "Transform", "Unknown Property migration action", owner, action);

        auto registrar {GetPropertyRegistrar(Hashes.to_hashed_string(owner))};
        FO_VERIFY_AND_THROW(registrar, "Property Transform migration owner does not exist", owner);

        auto prop {registrar->FindProperty(target)};
        FO_VERIFY_AND_THROW(prop, "Property Transform migration target does not exist", owner, target);

        prop->SetMigratorName(replacement);
    }
}

void EngineMetadata::RegisterProtoMigrationRule(string_view owner, string_view action, string_view target, string_view replacement)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");
    FO_VERIFY_AND_THROW(!owner.empty() && !target.empty(), "Proto migration requires an owner and source");

    hstring type {Hashes.to_hashed_string(owner)};
    hstring source {Hashes.to_hashed_string(target)};
    auto functions {_protoMigrators.find(type)};
    FO_VERIFY_AND_THROW(functions == _protoMigrators.end() || !functions->second.contains(source), "Proto migration source is already registered", owner, target);

    if (action == "Rename" || action == "Remove") {
        FO_VERIFY_AND_THROW(action == "Remove" ? replacement.empty() : !replacement.empty() && replacement != "__remove__", "Invalid Proto migration replacement", action, replacement);

        RegisterMigrationRule("Proto", owner, target, replacement);
    }
    else {
        FO_VERIFY_AND_THROW(action == "Transform", "Unknown Proto migration action", owner, action);
        FO_VERIFY_AND_THROW(GetEntityType(type).HasProtos, "Proto Transform owner must have prototypes", owner);
        FO_VERIFY_AND_THROW(!replacement.empty(), "Proto Transform requires a function", owner, target);
        FO_VERIFY_AND_THROW(!CheckMigrationRule(Hashes.to_hashed_string("Proto"), type, source), "Proto migration source is already registered", owner, target);

        _protoMigrators[type].emplace(source, ProtoMigrator {string {replacement}, {}});
    }
}

void EngineMetadata::BindProtoMigrator(hstring owner, hstring target, function<optional<hstring>(hstring, const AnyData::Document&)> callback)
{
    auto& migrator {_protoMigrators.at(owner).at(target)};
    FO_VERIFY_AND_THROW(callback && !migrator.Callback, "Proto migrator is already bound or empty", owner, target);

    migrator.Callback = std::move(callback);
}

auto EngineMetadata::ResolveDocumentProto(hstring owner, hstring target, const AnyData::Document& document) const -> hstring
{
    hstring rule {Hashes.to_hashed_string("Proto")};
    auto functions {_protoMigrators.find(owner)};

    if (!CheckMigrationRule(rule, owner, target).has_value() && (functions == _protoMigrators.end() || !functions->second.contains(target))) {
        return target;
    }

    unordered_set<hstring> visited {};

    while (target) {
        bool first_visit {visited.emplace(target).second};
        FO_VERIFY_AND_THROW(first_visit, "Document Proto migration contains a cycle", owner, target);

        if (auto renamed {CheckMigrationRule(rule, owner, target)}; renamed.has_value()) {
            target = *renamed;
            continue;
        }

        if (functions != _protoMigrators.end()) {
            if (auto function {functions->second.find(target)}; function != functions->second.end()) {
                FO_VERIFY_AND_THROW(function->second.Callback, "Proto migrator is not bound", owner, target, function->second.Name);

                auto replacement {function->second.Callback(target, document)};

                if (replacement.has_value() && *replacement != target) {
                    target = *replacement;
                    continue;
                }
            }
        }

        break;
    }

    return target;
}

void EngineMetadata::VerifyDocumentMigrators() const
{
    FO_TRACE_ZONE(Engine);

    for (const auto& [owner, entity] : _entityTypes) {
        for (size_t index {1}; index < entity.PropRegistrar->GetPropertiesCount(); index++) {
            auto prop {entity.PropRegistrar->GetPropertyByIndexUnsafe(index)};

            if (!prop->GetMigratorName().empty() && !prop->IsDisabled()) {
                FO_VERIFY_AND_THROW(prop->GetMigrator(), "Property migrator function is missing in every script backend", owner, prop->GetName(), prop->GetMigratorName());
            }
        }
    }

    for (const auto& [owner, functions] : _protoMigrators) {
        for (const auto& [source, migrator] : functions) {
            FO_VERIFY_AND_THROW(migrator.Callback, "Proto migrator function is missing in every script backend", owner, source, migrator.Name);
        }
    }
}

auto EngineMetadata::RegisterBaseType(string_view type_str) -> ptr<BaseTypeDesc>
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");
    FO_VERIFY_AND_THROW(!_baseTypes.contains(type_str), "Base type is already registered", type_str);

    if (type_str.empty()) {
        throw TypeResolveException("Invalid base type, empty type string", type_str);
    }
    if (type_str == "void") {
        throw TypeResolveException("Invalid base type, void type", type_str);
    }

    BaseTypeDesc type {};
    type.Name = type_str;
    type.HashedName = Hashes.to_hashed_string(type_str);

    if (auto it {Data->BuiltinTypes.find(type_str)}; it != Data->BuiltinTypes.end()) {
        it->second(type);
    }
    else if (auto it2 {_enumsUnderlyingType.find(type_str)}; it2 != _enumsUnderlyingType.end()) {
        type.IsEnum = true;
        type.EnumUnderlyingType = it2->second;
        type.Size = it2->second->Size;
    }
    else if (auto it3 {_structLayouts.find(type_str)}; it3 != _structLayouts.end()) {
        type.IsStruct = true;
        type.IsObject = true;
    }
    else if (auto it4 {_refTypes.find(type_str)}; it4 != _refTypes.end()) {
        type.IsRefType = true;
        type.IsObject = true;
        type.RefType = &it4->second;
    }
    else if (auto it5 {_entityTypesByStr.find(type_str)}; it5 != _entityTypesByStr.end()) {
        type.IsEntity = true;
        type.IsObject = true;
        type.IsGlobalEntity = it5->second->IsGlobal;
    }
    else if (auto it6 {_entityRelatives.find(type_str)}; it6 != _entityRelatives.end()) {
        type.IsEntity = true;
        type.IsObject = true;
        type.IsGlobalEntity = it6->second->IsGlobal;
    }
    else if (auto it7 {_fixedTypesByStr.find(type_str)}; it7 != _fixedTypesByStr.end()) {
        type.IsFixedType = true;
        type.IsObject = true;
        type.Size = sizeof(hstring::hash_t);
    }
    else {
        throw TypeResolveException("Invalid base type", type_str);
    }

    type.IsPrimitive = type.IsInt || type.IsFloat || type.IsBool;
    return &_baseTypes.emplace(type_str, std::move(type)).first->second;
}

void EngineMetadata::FinalizeRegistration()
{
    FO_TRACE_ZONE(Engine);

    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");
    FO_VERIFY_AND_THROW(!std::ranges::any_of(_structLayouts, [](auto&& e) { return e.second.Fields.empty(); }), "Registered struct layout has no fields");
    FO_VERIFY_AND_THROW(!std::ranges::any_of(_refTypes, [](auto&& e) { return e.second.Methods.empty() && !e.second.FieldsRegistrar; }), "Registered reference type has no methods or field registrar");

    // A name leaves circulation for good: stored data under a migrated name must never meet a registered one
    for (const auto& [rule_name, rules_by_scope] : _migrationRules) {
        for (const auto& [scope_name, rules] : rules_by_scope) {
            for (hstring target : rules | std::views::keys) {
                bool registered {false};

                if (rule_name.as_str() == "Property") {
                    nptr<const PropertyRegistrar> registrar {GetPropertyRegistrar(scope_name)};

                    for (const RefTypeDesc& ref_type : _refTypes | std::views::values) {
                        if (!registrar && ref_type.FieldsRegistrar && ref_type.FieldsRegistrar->GetTypeName() == scope_name) {
                            registrar = ref_type.FieldsRegistrar;
                        }
                    }

                    registered = registrar && registrar->FindProperty(target.as_str());

                    auto replacement {rules.at(target)};
                    FO_VERIFY_AND_THROW(registrar, "Property migration owner does not exist", scope_name, target);
                    FO_VERIFY_AND_THROW(!replacement || registrar->FindProperty(replacement.as_str()), "Property Rename migration destination does not exist", scope_name, target, replacement);
                }
                else if (rule_name.as_str() == "Proto") {
                    // Prototype lookup always applies the rule, so a registered prototype under the old id would be unreachable
                    const auto& protos {_protoMngr.GetAllProtos()};
                    auto it {protos.find(scope_name)};
                    registered = it != protos.end() && it->second.contains(target);
                }
                else if (rule_name.as_str() == "Enum") {
                    // Enum resolution consults the rule only for an unknown name, so a registered entry would take the old stored meaning
                    auto it {_enums.find(scope_name.as_str())};
                    registered = it != _enums.end() && it->second.contains(target.as_str());
                }

                FO_VERIFY_AND_THROW(!registered, "Migration rule retires a name that is still registered", rule_name, scope_name, target);
            }
        }
    }

    _registrationFinalized = true;
}

auto EngineMetadata::GetPropertyRegistrar(hstring type_name) const noexcept -> nptr<const PropertyRegistrar>
{
    auto it {_entityTypes.find(type_name)};

    if (it != _entityTypes.end()) {
        return it->second.PropRegistrar;
    }

    auto it2 {_fixedTypes.find(type_name)};

    if (it2 != _fixedTypes.end()) {
        return it2->second.PropRegistrar;
    }

    return nullptr;
}

auto EngineMetadata::GetPropertyRegistrar(string_view type_name) const noexcept -> nptr<const PropertyRegistrar>
{
    hstring type_name_hashed {Hashes.to_hashed_string(type_name)};

    return GetPropertyRegistrar(type_name_hashed);
}

auto EngineMetadata::GetPropertyRegistrarForEdit(string_view type_name) -> ptr<PropertyRegistrar>
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");

    auto it {_entityTypesByStr.find(type_name)};

    if (it != _entityTypesByStr.end()) {
        return it->second->PropRegistrar;
    }

    auto it2 {_fixedTypesByStr.find(type_name)};
    FO_VERIFY_AND_THROW(it2 != _fixedTypesByStr.end(), "Lookup failed in fixed types by str");
    return it2->second->PropRegistrar;
}

auto EngineMetadata::IsValidBaseType(string_view type_str) const noexcept -> bool
{
    return _baseTypes.contains(type_str);
}

auto EngineMetadata::IsValidEntityType(hstring type_name) const noexcept -> bool
{
    return _entityTypes.contains(type_name);
}

auto EngineMetadata::IsValidEntityType(string_view type_name) const noexcept -> bool
{
    return _entityTypesByStr.contains(type_name);
}

auto EngineMetadata::GetEntityType(hstring type_name) const -> const EntityTypeDesc&
{
    auto it {_entityTypes.find(type_name)};
    FO_VERIFY_AND_THROW(it != _entityTypes.end(), "Lookup failed in entity types");

    return it->second;
}

auto EngineMetadata::GetEntityTypes() const noexcept -> const map<hstring, EntityTypeDesc>&
{
    return _entityTypes;
}

auto EngineMetadata::IsFixedType(hstring type_name) const noexcept -> bool
{
    return _fixedTypes.contains(type_name);
}

auto EngineMetadata::IsFixedType(string_view type_name) const noexcept -> bool
{
    return _fixedTypesByStr.contains(type_name);
}

auto EngineMetadata::GetFixedType(hstring type_name) const -> const EntityTypeDesc&
{
    auto it {_fixedTypes.find(type_name)};
    FO_VERIFY_AND_THROW(it != _fixedTypes.end(), "Lookup failed in fixed types");

    return it->second;
}

auto EngineMetadata::GetFixedTypes() const noexcept -> const map<hstring, EntityTypeDesc>&
{
    return _fixedTypes;
}

auto EngineMetadata::GetEntityHolderIdsProp(ptr<const Entity> holder, hstring entry) const -> ptr<const Property>
{
    const auto& holder_entries {GetEntityType(holder->GetTypeName()).HolderEntries};
    auto it {holder_entries.find(entry)};
    FO_VERIFY_AND_THROW(it != holder_entries.end() && it->second.IdsProperty, "Missing required holder property", holder->GetTypeName(), entry);

    return it->second.IdsProperty;
}

void EngineMetadata::ValidateHolderEntryAvailable(ptr<const Entity> holder, hstring entry) const
{
    // Only Game has values of a role, entities of any other holder belong to its part
    if (holder->IsGlobal()) {
        GetEntityHolderIdsProp(holder, entry)->ValidateAvailable();
    }
}

auto EngineMetadata::GetEnumUnderlyingType(string_view name) const noexcept -> nptr<const BaseTypeDesc>
{
    auto it {_enumsUnderlyingType.find(name)};
    return it != _enumsUnderlyingType.end() ? nptr<const BaseTypeDesc> {it->second} : nullptr;
}

auto EngineMetadata::GetBaseType(string_view type_str) const -> const BaseTypeDesc&
{
    auto it {_baseTypes.find(type_str)};

    if (it == _baseTypes.end()) {
        throw TypeResolveException("Invalid base type", type_str);
    }

    return it->second;
}

auto EngineMetadata::ResolveComplexType(string_view type_str) const -> ComplexTypeDesc
{
    auto tokens {strvex(type_str).tokenize()};
    const auto& [type, tokens_len] {ResolveComplexType(tokens)};

    if (tokens_len != tokens.size()) {
        throw TypeResolveException("Provided tokens are more then needed for type parsing", type_str);
    }

    return type;
}

auto EngineMetadata::ResolveComplexType(span<const string_view> tokens) const -> pair<ComplexTypeDesc, size_t>
{
    if (tokens.empty()) {
        throw TypeResolveException("Invalid complex type syntax, no tokens provided", strex(" ").join(tokens));
    }

    ComplexTypeDesc type {};
    size_t tokens_len {0};

    if (tokens.size() >= 2 && tokens[1] == "=") {
        if (tokens.size() == 2) {
            throw TypeResolveException("Invalid complex type syntax, expected '>' for dict", strex(" ").join(tokens));
        }
        if (tokens.size() >= 3 && tokens[2] != ">") {
            throw TypeResolveException("Invalid complex type syntax, expected '>' for dict", strex(" ").join(tokens));
        }
        if (tokens.size() == 3) {
            throw TypeResolveException("Invalid complex type syntax, expected type", strex(" ").join(tokens));
        }

        const auto& [type2, tokens_len2] {ResolveComplexType(tokens.subspan(3))};

        if (type2.Kind == ComplexTypeKind::Simple) {
            type.Kind = ComplexTypeKind::Dict;
        }
        else if (type2.Kind == ComplexTypeKind::Array) {
            type.Kind = ComplexTypeKind::DictOfArray;
        }
        else {
            throw TypeResolveException("Invalid complex type syntax, dict value must be simple type or array", strex(" ").join(tokens));
        }

        type.KeyType = GetBaseType(tokens[0]);
        type.BaseType = type2.BaseType;
        type.IsMutable = type2.IsMutable;
        tokens_len = 3 + tokens_len2;
    }
    else if (tokens.size() >= 2 && tokens[1] == "[") {
        if (tokens.size() == 2) {
            throw TypeResolveException("Invalid complex type syntax, expected ']' for array", strex(" ").join(tokens));
        }
        if (tokens[2] != "]") {
            throw TypeResolveException("Invalid complex type syntax, expected ']' for array", strex(" ").join(tokens));
        }

        type.Kind = ComplexTypeKind::Array;
        type.BaseType = GetBaseType(tokens[0]);
        type.IsMutable = tokens.size() >= 4 && tokens[3] == "&";
        tokens_len = 3 + (type.IsMutable ? 1 : 0);
    }
    else if (tokens[0] == "callback") {
        if (tokens.size() < 4) {
            throw TypeResolveException("Invalid complex type syntax, insufficient parameters for callback", strex(" ").join(tokens));
        }
        if (tokens[1] != "(") {
            throw TypeResolveException("Invalid complex type syntax, expected '(' for callback", strex(" ").join(tokens));
        }

        tokens_len += 2;
        auto args {safe_alloc::make_shared<vector<ComplexTypeDesc>>()};

        while (true) {
            bool is_first_arg {tokens_len == 2}; // First argument is return type

            if (is_first_arg && tokens[tokens_len] == "void") {
                args->emplace_back();
                tokens_len += 1;
            }
            else {
                auto&& [type2, tokens_len2] {ResolveComplexType(tokens.subspan(tokens_len))};

                if (is_first_arg && type2.IsMutable) {
                    throw TypeResolveException("Invalid complex type syntax, callback return type cannot be mutable", strex(" ").join(tokens));
                }
                if (type2.Kind == ComplexTypeKind::Callback) {
                    throw TypeResolveException("Invalid complex type syntax, callback cannot be used as argument type", strex(" ").join(tokens));
                }

                args->emplace_back(std::move(type2));
                tokens_len += tokens_len2;
            }

            if (tokens_len == tokens.size() || (tokens[tokens_len] != "," && tokens[tokens_len] != ")")) {
                throw TypeResolveException("Invalid complex type syntax, expected ',' or ')' for callback", strex(" ").join(tokens));
            }

            if (tokens[tokens_len++] == ")") {
                break;
            }
        }

        if (tokens_len < tokens.size() && tokens[tokens_len] == "&") {
            throw TypeResolveException("Invalid complex type syntax, callback cannot be mutable", strex(" ").join(tokens));
        }

        type.Kind = ComplexTypeKind::Callback;
        type.CallbackArgs = std::move(args);
    }
    else {
        type.Kind = ComplexTypeKind::Simple;
        type.BaseType = GetBaseType(tokens[0]);
        type.IsMutable = tokens.size() >= 2 && tokens[1] == "&";
        tokens_len = 1 + (type.IsMutable ? 1 : 0);
    }

    return pair(type, tokens_len);
}

auto EngineMetadata::ResolveEnumValue(string_view enum_value_name, nptr<bool> failed) const -> int32_t
{
    auto it {_enumsFullName.find(enum_value_name)};

    if (it == _enumsFullName.end()) {
        if (failed) {
            *failed = true;
            return 0;
        }

        throw EnumResolveException("Invalid enum full value", enum_value_name);
    }

    return it->second;
}

auto EngineMetadata::ResolveEnumValue(string_view enum_name, string_view value_name, nptr<bool> failed) const -> int32_t
{
    auto enum_it {_enums.find(enum_name)};

    if (enum_it == _enums.end()) {
        if (failed) {
            *failed = true;
            return 0;
        }

        throw EnumResolveException("Invalid enum", enum_name, value_name);
    }

    auto value_it {enum_it->second.find(value_name)};

    if (value_it == enum_it->second.end()) {
        if (failed) {
            *failed = true;
            return 0;
        }

        throw EnumResolveException("Invalid enum value", enum_name, value_name);
    }

    return value_it->second;
}

auto EngineMetadata::ResolveEnumValueName(string_view enum_name, int32_t value, nptr<bool> failed) const -> string_view
{
    auto enum_it {_enumsRev.find(enum_name)};

    if (enum_it == _enumsRev.end()) {
        if (failed) {
            *failed = true;
            return _emptyStr;
        }

        throw EnumResolveException("Invalid enum for resolve value", enum_name, value);
    }

    auto value_it {enum_it->second.find(value)};

    if (value_it == enum_it->second.end()) {
        if (failed) {
            *failed = true;
            return _emptyStr;
        }

        throw EnumResolveException("Can't resolve value for enum", enum_name, value);
    }

    return value_it->second;
}

auto EngineMetadata::GetGameSetting(string_view name) const -> const BaseTypeDesc&
{
    auto it {_gameSettings.find(name)};

    if (it == _gameSettings.end()) {
        throw TypeResolveException("Setting not found", name);
    }

    return *it->second;
}

auto EngineMetadata::CheckMigrationRule(hstring rule_name, hstring extra_info, hstring target) const noexcept -> optional<hstring>
{
    if (_migrationRules.empty()) {
        return std::nullopt;
    }

    auto it_rules {_migrationRules.find(rule_name)};

    if (it_rules == _migrationRules.end()) {
        return std::nullopt;
    }

    auto it_rules2 {it_rules->second.find(extra_info)};

    if (it_rules2 == it_rules->second.end()) {
        return std::nullopt;
    }

    auto it_target {it_rules2->second.find(target)};

    if (it_target == it_rules2->second.end()) {
        return std::nullopt;
    }

    hstring result {it_target->second};

    while (true) {
        auto it_target2 {it_rules2->second.find(result)};

        if (it_target2 == it_rules2->second.end()) {
            break;
        }

        result = it_target2->second;
    }

    return result;
}

auto EngineMetadata::GetProtoItem(hstring proto_id) const noexcept -> nptr<const ProtoItem>
{
    return _protoMngr.GetProtoItem(proto_id);
}

auto EngineMetadata::GetProtoCritter(hstring proto_id) const noexcept -> nptr<const ProtoCritter>
{
    return _protoMngr.GetProtoCritter(proto_id);
}

auto EngineMetadata::GetProtoMap(hstring proto_id) const noexcept -> nptr<const ProtoMap>
{
    return _protoMngr.GetProtoMap(proto_id);
}

auto EngineMetadata::GetProtoLocation(hstring proto_id) const noexcept -> nptr<const ProtoLocation>
{
    return _protoMngr.GetProtoLocation(proto_id);
}

auto EngineMetadata::GetProtoEntity(hstring type_name, hstring proto_id) const noexcept -> nptr<const ProtoEntity>
{
    if (auto it {_entityRelatives.find(type_name.as_str())}; it != _entityRelatives.end()) {
        type_name = it->second->PropRegistrar->GetTypeName();
    }

    return _protoMngr.GetProtoEntity(type_name, proto_id);
}

auto EngineMetadata::GetProtoEntities(hstring type_name) const noexcept -> const unordered_map<hstring, refcount_ptr<ProtoEntity>>&
{
    if (auto it {_entityRelatives.find(type_name.as_str())}; it != _entityRelatives.end()) {
        type_name = it->second->PropRegistrar->GetTypeName();
    }

    return _protoMngr.GetProtoEntities(type_name);
}

auto EngineMetadata::GetAnimationInfo(hstring resource_name) const noexcept -> nptr<const AnimationInfo>
{
    auto anim_it {_animationInfos.find(resource_name)};

    if (anim_it == _animationInfos.end()) {
        return nullptr;
    }

    return make_nptr(&anim_it->second);
}

auto EngineMetadata::GetSpriteGeometry(hstring resource_name) const noexcept -> nptr<const SpriteGeometry>
{
    auto geometry_it {_spriteGeometries.find(resource_name)};

    if (geometry_it == _spriteGeometries.end()) {
        return nullptr;
    }

    return make_nptr(&geometry_it->second);
}

auto EngineMetadata::GetSpriteGeometries() const -> vector<pair<hstring, ptr<const SpriteGeometry>>>
{
    vector<pair<hstring, ptr<const SpriteGeometry>>> geometries {};
    geometries.reserve(_spriteGeometries.size());

    for (const auto& [resource_name, geometry] : _spriteGeometries) {
        geometries.emplace_back(resource_name, make_ptr(&geometry));
    }

    std::ranges::sort(geometries, [](const auto& left, const auto& right) { return left.first.as_str() < right.first.as_str(); });

    return geometries;
}

void EngineMetadata::RegisterProto(hstring type_name, refcount_ptr<ProtoEntity> proto)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");

    _protoMngr.AddProto(type_name, std::move(proto));
}

void EngineMetadata::RegisterProtos(const FileSystem& resources)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");

    _protoMngr.LoadFromResources(resources);
}

void EngineMetadata::RegisterAnimationInfo(const FileSystem& resources)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");

    _animationInfos = ReadAnimationInfo(resources, Hashes);
}

void EngineMetadata::RegisterSpriteGeometry(const FileSystem& resources)
{
    FO_VERIFY_AND_THROW(!_registrationFinalized, "Registration is already finalized");

    _spriteGeometries = SpriteGeometryHelper::ReadAll(resources, Hashes);
}

BaseEngine::BaseEngine(ptr<GlobalSettings> settings, FileSystem&& resources, const MetadataRegistrar& registrar) :
    EngineMetadata(registrar),
    ScriptSystem(),
    Entity(GetPropertyRegistrarForEdit(ENTITY_TYPE_NAME), nullptr, nullptr),
    GameProperties(*GetInitRef()),
    Settings {settings},
    Resources {std::move(resources)},
    GameTime(Settings),
    TimeEventMngr(make_ptr(this)),
    _imgui {safe_alloc::make_refcounted<ScriptImGui>(make_ptr(this))}
{
    FO_TRACE_ZONE(Engine);

    RegisterProtos(Resources);
    RegisterAnimationInfo(Resources);
    RegisterSpriteGeometry(Resources);
    FinalizeRegistration();
}

BaseEngine::~BaseEngine()
{
    // All script producers have stopped. Include the unfinished tick without waiting for another frame
    int64_t partial_seconds {_scriptOverrunLogTimer.get_duration().seconds()};

    for (const ScriptOverrunLogRecord& record : _scriptOverrunLog) {
        if (record.Repeats != 0) {
            int64_t ticks {numeric_cast<int64_t>(record.WindowTicks - record.TicksLeft)};
            WriteScriptOverrunSummary(record, ticks * SCRIPT_OVERRUN_LOG_TICK_SECONDS + partial_seconds);
        }
    }
}

void BaseEngine::FinishStartingUp()
{
    FO_VERIFY_AND_THROW(_startingUp, "Engine start-up is already finished");

    _startingUp = false;
}

void BaseEngine::FrameAdvance(bool process_backends)
{
    GameTime.FrameAdvance(is_run_in_debugger() || Settings->ServerNetwork.DisableNetworking);

    {
        LockForPropertyAccess();
        auto unlock {scope_exit([this]() noexcept { UnlockForPropertyAccess(); })};

        SetFrameTime(GameTime.GetFrameTime());
        SetFrameDeltaTime(GameTime.GetFrameDeltaTime());
        SetFramesPerSecond(GameTime.GetFramesPerSecond());

        if (GameTime.IsTimeSynchronized()) {
            SetSynchronizedTime(GameTime.GetSynchronizedTime());
        }
    }

    if (process_backends) {
        ProcessBackends();
    }

    if (_scriptOverrunLogTimer.get_duration() >= timespan {std::chrono::seconds {SCRIPT_OVERRUN_LOG_TICK_SECONDS}}) {
        _scriptOverrunLogTimer = time_meter {};
        FlushScriptOverrunLog();
    }
}

void BaseEngine::RegisterScriptOverrun(string_view entry, timespan execution, timespan lock_wait)
{
    constexpr size_t max_distinct_entries {32};

    scoped_lock locker {_scriptOverrunLocker};

    for (ScriptOverrunRecord& record : _scriptOverruns) {
        if (record.Entry == entry) {
            record.MaxExecution = std::max(record.MaxExecution, execution);
            record.MaxLockWait = std::max(record.MaxLockWait, lock_wait);
            record.Count++;
            return;
        }
    }

    // An unknown entry beyond the cap is dropped rather than evicting a measured one: the consumer drains every
    // frame, so reaching this at all means the reporter itself stopped running
    if (_scriptOverruns.size() < max_distinct_entries) {
        _scriptOverruns.push_back(ScriptOverrunRecord {string(entry), execution, lock_wait, 1});
    }
}

auto BaseEngine::TakeScriptOverruns() -> vector<ScriptOverrunRecord>
{
    scoped_lock locker {_scriptOverrunLocker};

    return std::exchange(_scriptOverruns, {});
}

void BaseEngine::ReportScriptOverrun(string_view entry, timespan execution, timespan lock_wait, timespan total, timespan report_time)
{
    bool execution_overrun {execution >= report_time};
    bool lock_wait_overrun {lock_wait >= report_time};

    if (!execution_overrun && !lock_wait_overrun) {
        return;
    }

    RegisterScriptOverrun(entry, execution, lock_wait);

    {
        scoped_lock locker {_scriptOverrunLogLocker};

        for (ScriptOverrunLogRecord& record : _scriptOverrunLog) {
            if (record.Entry != entry) {
                continue;
            }

            record.Repeats++;
            record.ExecutionOverruns += execution_overrun ? 1 : 0;
            record.LockWaitOverruns += lock_wait_overrun ? 1 : 0;
            record.MaxExecution = std::max(record.MaxExecution, execution);
            record.MaxLockWait = std::max(record.MaxLockWait, lock_wait);
            record.MaxTotal = std::max(record.MaxTotal, total);
            return;
        }

        // An entry beyond the cap is reported every time instead of evicting a counted one
        if (_scriptOverrunLog.size() < SCRIPT_OVERRUN_LOG_MAX_ENTRIES) {
            _scriptOverrunLog.push_back(ScriptOverrunLogRecord {string(entry)});
        }
    }

    if (execution_overrun) {
        logging::write("Script execution overrun: {} (execution: {}, lock wait: {}, total: {})", entry, execution, lock_wait, total);
    }

    if (lock_wait_overrun) {
        logging::write("Script lock wait overrun: {} (lock wait: {}, execution: {}, total: {})", entry, lock_wait, execution, total);
    }
}

static auto HasNoPendingScriptOverruns(const ScriptOverrunLogRecord& record) -> bool
{
    return record.Repeats == 0;
}

void BaseEngine::FlushScriptOverrunLog()
{
    vector<ScriptOverrunLogRecord> summaries {};

    {
        scoped_lock locker {_scriptOverrunLogLocker};

        // A quiet tick ends a run and frees its slot. Keep entries that still owe a summary
        std::erase_if(_scriptOverrunLog, HasNoPendingScriptOverruns);

        for (ScriptOverrunLogRecord& record : _scriptOverrunLog) {
            record.TicksLeft--;

            if (record.TicksLeft != 0) {
                continue;
            }

            summaries.push_back(record);

            int32_t next_window {std::min(record.WindowTicks * 2, SCRIPT_OVERRUN_LOG_MAX_WINDOW_TICKS)};

            record.MaxExecution = {};
            record.MaxLockWait = {};
            record.MaxTotal = {};
            record.Repeats = 0;
            record.ExecutionOverruns = 0;
            record.LockWaitOverruns = 0;
            record.WindowTicks = next_window;
            record.TicksLeft = next_window;
        }
    }

    for (const ScriptOverrunLogRecord& summary : summaries) {
        WriteScriptOverrunSummary(summary, numeric_cast<int64_t>(summary.WindowTicks) * SCRIPT_OVERRUN_LOG_TICK_SECONDS);
    }
}

static void WriteScriptOverrunSummary(const ScriptOverrunLogRecord& summary, int64_t window_seconds)
{
    logging::write("Script overrun repeats: {} (repeats: {} in {} sec, execution overruns: {}, lock wait overruns: {}, execution: {}, lock wait: {}, total: {})", //
        summary.Entry, summary.Repeats, window_seconds, summary.ExecutionOverruns, summary.LockWaitOverruns, summary.MaxExecution, summary.MaxLockWait, summary.MaxTotal);
}

auto BaseEngine::Random(int32_t min_value, int32_t max_value) const -> int32_t
{
    FO_VERIFY_AND_THROW(min_value <= max_value, "Engine random integer range has an inverted min/max", min_value, max_value);

    scoped_lock locker {_randomGeneratorLocker};

    return _randomGenerator.next_between(min_value, max_value);
}

auto BaseEngine::CaptureRandomState() const -> random_generator::state_data
{
    scoped_lock locker {_randomGeneratorLocker};

    return _randomGenerator.capture_state();
}

void BaseEngine::RestoreRandomState(const random_generator::state_data& state)
{
    scoped_lock locker {_randomGeneratorLocker};

    _randomGenerator.restore_state(state);
}

void BaseEngine::ScheduleDelayedCallback(timespan delay, function<void()> body)
{
    ignore_unused(delay, body);

    throw InvalidCallException("ScheduleDelayedCallback not supported on this engine");
}

auto BaseEngine::RunScriptContext(const function<void()>& callback) -> timespan
{
    callback();
    return timespan::zero;
}

void BaseEngine::SendRemoteCall(hstring name, ptr<Entity> caller, const_span<uint8_t> data, RemoteCallAudience audience)
{
    FO_VERIFY_AND_THROW(caller.get(), "Remote call requires a non-null caller entity");

    HandleOutboundRemoteCall(name, caller, data, audience);
}

auto BaseEngine::HasRemoteCallHandler(hstring name) const -> bool
{
    return _inboundRemoteCallHandlers.contains(name);
}

void BaseEngine::SetRemoteCallHandler(hstring name, RemoteCallHandler handler, RemoteCallHandlerMode mode)
{
    FO_VERIFY_AND_THROW(handler, "Inbound remote call handler is empty", name);

    auto it {_inboundRemoteCallHandlers.find(name)};

    if (mode == RemoteCallHandlerMode::OverrideFallback && it != _inboundRemoteCallHandlers.end()) {
        FO_VERIFY_AND_THROW(_fallbackInboundRemoteCallHandlers.contains(name), "Inbound remote call handler is already authoritative", name);
        size_t erased {_fallbackInboundRemoteCallHandlers.erase(name)};
        FO_STRONG_ASSERT(erased == 1, "Fallback inbound remote call handler bookkeeping is inconsistent", name);
        it->second = std::move(handler);
        return;
    }

    FO_VERIFY_AND_THROW(it == _inboundRemoteCallHandlers.end(), "Inbound remote call handler is already registered", name);
    bool inserted {_inboundRemoteCallHandlers.emplace(name, std::move(handler)).second};
    FO_STRONG_ASSERT(inserted, "Inbound remote call handler insertion failed", name);

    if (mode == RemoteCallHandlerMode::Fallback) {
        bool fallback_inserted {_fallbackInboundRemoteCallHandlers.emplace(name).second};
        FO_STRONG_ASSERT(fallback_inserted, "Fallback inbound remote call handler insertion failed", name);
    }
}

void BaseEngine::VerifyBindedRemoteCalls() const noexcept(false)
{
    FO_VERIFY_AND_THROW(_inboundRemoteCallHandlers.size() == GetInboundRemoteCalls()->size(), "Inbound remote call handler table does not cover every registered remote call", _inboundRemoteCallHandlers.size(), GetInboundRemoteCalls()->size());
    FO_VERIFY_AND_THROW(std::ranges::all_of(_fallbackInboundRemoteCallHandlers, [this](hstring name) { return _inboundRemoteCallHandlers.contains(name); }), "Fallback inbound remote call handler table contains an unknown call");
}

void BaseEngine::VerifyInboundRemoteCallLimits() const
{
    FO_TRACE_ZONE(Engine);

    // Configuration that cannot bound a call fails the engine here rather than every peer that sends it
    for (const auto& remote_call : *GetInboundRemoteCalls() | std::views::values) {
        for (const auto& arg_limits : remote_call.ArgLimits) {
            (void)RemoteCall::ResolveArgLimits(arg_limits, *Settings);
        }
    }
}

void BaseEngine::HandleInboundRemoteCall(hstring name, nptr<Entity> caller, span<uint8_t> data, shared_ptr<ScriptCallCompletion> completion)
{
    FO_TRACE_ZONE(Script);

    auto it {_inboundRemoteCallHandlers.find(name)};
    FO_VERIFY_AND_THROW(it != _inboundRemoteCallHandlers.end(), "Lookup failed in inbound remote call handlers");
    it->second(name, caller, data, std::move(completion));
}

void BaseEngine::ReportRemoteCallHandlerFault(hstring name, nptr<Entity> caller, const std::exception& ex) const noexcept
{
    ignore_unused(name, caller);

    exceptions::report_and_continue(ex);
}

FO_END_NAMESPACE
