// FOnline Engine
// SPDX-License-Identifier: MIT

#include "MetadataRegistration.h"

FO_BEGIN_NAMESPACE

static void RegisterDynamicMetadataEnums(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data);
static void RegisterDynamicMetadataEntities(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data);
static void RegisterDynamicMetadataEntityHolders(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data);
static void RegisterDynamicMetadataFixedTypes(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data);
static void RegisterDynamicMetadataValueTypes(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data);
static void RegisterDynamicMetadataRefTypes(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data);
static void RegisterDynamicMetadataProperties(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data);
static void RegisterDynamicMetadataEvents(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data);
static void RegisterDynamicMetadataRemoteCalls(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data);
static void RegisterDynamicMetadataSettings(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data);
static void RegisterDynamicMetadataMigrationRules(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data);
static void RegisterDynamicMetadataNativeScripts(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data);
static auto ParseRemoteCallLimit(string_view call_name, string_view arg_name, string_view token) -> RemoteCallLimit;
static auto ReadMetadataHeader(data_reader& reader) -> string_view;
static auto ReadMetadataSections(data_reader& reader) -> map<string_view, vector<vector<string_view>>>;

void RegisterDynamicMetadata(ptr<EngineMetadata> meta, const_span<uint8_t> metadata_bin)
{
    FO_TRACE_ZONE(Engine);

    data_reader reader {data_reader(metadata_bin)};

    meta->RegisterMetadataVersion(ReadMetadataHeader(reader));

    map<string_view, vector<vector<string_view>>> engine_data {ReadMetadataSections(reader)};

    RegisterDynamicMetadataEnums(meta, engine_data[METADATA_ENUM_SECTION]);
    RegisterDynamicMetadataEntities(meta, engine_data[METADATA_ENTITY_SECTION]);
    RegisterDynamicMetadataEntityHolders(meta, engine_data[METADATA_ENTITY_HOLDER_SECTION]);
    RegisterDynamicMetadataFixedTypes(meta, engine_data[METADATA_FIXED_TYPE_SECTION]);
    RegisterDynamicMetadataValueTypes(meta, engine_data[METADATA_VALUE_TYPE_SECTION]);
    RegisterDynamicMetadataRefTypes(meta, engine_data[METADATA_REF_TYPE_SECTION]);
    RegisterDynamicMetadataProperties(meta, engine_data[METADATA_PROPERTY_SECTION]);
    RegisterDynamicMetadataEvents(meta, engine_data[METADATA_EVENT_SECTION]);
    RegisterDynamicMetadataRemoteCalls(meta, engine_data[METADATA_REMOTE_CALL_SECTION]);
    RegisterDynamicMetadataSettings(meta, engine_data[METADATA_SETTING_SECTION]);
    RegisterDynamicMetadataMigrationRules(meta, engine_data[METADATA_MIGRATION_RULE_SECTION]);
    RegisterDynamicMetadataNativeScripts(meta, engine_data[METADATA_NATIVE_SCRIPT_SECTION]);
}

static auto ReadMetadataHeader(data_reader& reader) -> string_view
{
    auto magic {reader.read<uint32_t>()};
    FO_VERIFY_AND_THROW(magic == METADATA_FILE_MAGIC, "Baked metadata does not start with the metadata file marker", magic, METADATA_FILE_MAGIC);

    // A bake of another file version cannot be trusted field by field, and a bake with no layout version cannot be
    // verified against a peer at all - both mean the resources have to be rebaked
    auto file_version {reader.read<uint16_t>()};

    if (file_version != METADATA_FILE_VERSION) {
        throw MetadataOutdatedException("Baked metadata file version does not match the engine, resources must be rebaked", file_version, METADATA_FILE_VERSION);
    }

    auto metadata_version_size {reader.read<uint16_t>()};
    string_view metadata_version {reader.read_string_view(metadata_version_size)};

    if (metadata_version.empty()) {
        throw MetadataOutdatedException("Baked metadata carries no version, resources must be rebaked");
    }

    return metadata_version;
}

static auto ReadMetadataSections(data_reader& reader) -> map<string_view, vector<vector<string_view>>>
{
    FO_TRACE_ZONE(Engine);

    map<string_view, vector<vector<string_view>>> engine_data {};
    auto sections_count {reader.read<uint16_t>()};

    for (uint16_t i {0}; i < sections_count; i++) {
        auto section_name_size {reader.read<uint16_t>()};
        string_view section_name {reader.read_string_view(section_name_size)};

        auto entries_count {reader.read<uint32_t>()};
        vector<vector<string_view>> entries {};
        entries.reserve(entries_count);

        for (uint32_t j {0}; j < entries_count; j++) {
            auto& cur_entry {entries.emplace_back()};
            auto tokens_count {reader.read<uint32_t>()};

            for (uint32_t k {0}; k < tokens_count; k++) {
                auto token_size {reader.read<uint16_t>()};
                string_view token {reader.read_string_view(token_size)};

                cur_entry.emplace_back(token);
            }
        }

        engine_data.emplace(section_name, std::move(entries));
    }

    reader.verify_end();

    return engine_data;
}

static void RegisterDynamicMetadataEnums(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data)
{
    FO_TRACE_ZONE(Engine);

    for (const auto& tokens : engine_data) {
        FO_VERIFY_AND_THROW(tokens.size() >= 2, "Enum metadata record is missing enum name or underlying type", tokens.size());
        FO_VERIFY_AND_THROW(tokens.size() % 2 == 0, "Enum metadata record must contain key/value token pairs after the header", tokens[0], tokens.size());
        const auto& enum_name {tokens[0]};
        const auto& enum_underlying_type {tokens[1]};

        if (!enum_underlying_type.empty()) {
            unordered_map<string, int32_t> key_values {};

            for (size_t i {2}; i < tokens.size(); i += 2) {
                auto key {tokens[i]};
                int32_t value {strvex(tokens[i + 1]).to_int32()};
                key_values.emplace(key, value);
            }

            meta->RegisterEnumGroup(enum_name, enum_underlying_type, std::move(key_values));
        }
        else {
            for (size_t i {2}; i < tokens.size(); i += 2) {
                auto key {tokens[i]};
                int32_t value {strvex(tokens[i + 1]).to_int32()};

                meta->RegisterEnumEntry(enum_name, key, value);
            }
        }
    }
}

static void RegisterDynamicMetadataEntities(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data)
{
    FO_TRACE_ZONE(Engine);

    for (const auto& tokens : engine_data) {
        FO_VERIFY_AND_THROW(!tokens.empty(), "Entity metadata record is empty and cannot provide an entity type name", engine_data.size());
        auto name {tokens[0]};
        auto flags {span(tokens).subspan(1)};
        bool is_global {std::ranges::any_of(flags, [](auto&& f) { return f == "Global"; })};
        bool has_protos {std::ranges::any_of(flags, [](auto&& f) { return f == "HasProtos"; })};
        bool has_statics {std::ranges::any_of(flags, [](auto&& f) { return f == "HasStatics"; })};
        bool has_abstract {std::ranges::any_of(flags, [](auto&& f) { return f == "HasAbstract"; })};

        meta->RegisterEntityType(name, false, is_global, has_protos, has_statics, has_abstract);
    }
}

static void RegisterDynamicMetadataEntityHolders(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data)
{
    FO_TRACE_ZONE(Engine);

    for (const auto& tokens : engine_data) {
        FO_VERIFY_AND_THROW(tokens.size() >= 4, "EntityHolder metadata record is missing target, holder entity, target entity or entry name", tokens.size());
        auto target {tokens[0]};
        auto holder_entity {tokens[1]};
        auto target_entity {tokens[2]};
        auto entry {tokens[3]};
        bool has_owner_sync {};
        bool has_public_sync {};
        bool has_persistent {};
        string_view scope {};

        // The scope goes with its value, because a role may be named like a flag
        for (size_t i {4}; i < tokens.size(); i++) {
            if (tokens[i] == "Scope") {
                FO_VERIFY_AND_THROW(i + 2 < tokens.size() && tokens[i + 1] == "=", "EntityHolder metadata record has a scope without a value", holder_entity, entry, i, tokens.size());
                scope = tokens[i + 2];
                i += 2;
            }
            else if (tokens[i] == "OwnerSync") {
                has_owner_sync = true;
            }
            else if (tokens[i] == "PublicSync") {
                has_public_sync = true;
            }
            else if (tokens[i] == "Persistent") {
                has_persistent = true;
            }
        }

        auto sync {has_public_sync ? EntityHolderEntrySync::PublicSync : (has_owner_sync ? EntityHolderEntrySync::OwnerSync : EntityHolderEntrySync::NoSync)};

        if (target != "Stub") {
            meta->RegsiterEntityHolderEntry(holder_entity, target_entity, entry, sync, has_persistent, scope);
        }
        else {
            // The list of an entry of another side only keeps its place here, so every server has its own empty one
            string_view stub_scope {meta->GetSide() == EngineSideKind::ServerSide && holder_entity == "Game" ? "Node" : ""};
            meta->RegisterEntityHolderIdsProperty(holder_entity, entry, has_persistent, stub_scope);
        }
    }
}

static void RegisterDynamicMetadataFixedTypes(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data)
{
    FO_TRACE_ZONE(Engine);

    for (const auto& tokens : engine_data) {
        FO_VERIFY_AND_THROW(!tokens.empty(), "FixedType metadata record is empty and cannot provide a type name", engine_data.size());

        meta->RegisterFixedType(tokens[0], false);
    }
}

static void RegisterDynamicMetadataValueTypes(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data)
{
    FO_TRACE_ZONE(Engine);

    for (const auto& tokens : engine_data) {
        FO_VERIFY_AND_THROW(tokens.size() >= 3, "ValueType metadata record is missing type name or at least one field/type pair", tokens.size());
        FO_VERIFY_AND_THROW(tokens.size() % 2 == 1, "Dynamic value type metadata must contain a type name followed by field/type pairs", tokens[0], tokens.size());

        const auto& name {tokens[0]};
        vector<pair<string_view, string_view>> layout {};
        layout.reserve((tokens.size() - 1) / 2);

        for (size_t i {1}; i < tokens.size(); i += 2) {
            FO_VERIFY_AND_THROW(meta->IsValidBaseType(tokens[i + 1]), "ValueType metadata field has an invalid base type", tokens[i + 1], tokens[i], name);
            layout.emplace_back(tokens[i], tokens[i + 1]);
        }

        meta->RegisterValueType(name);
        meta->RegisterValueTypeLayout(name, layout);
    }
}

static void RegisterDynamicMetadataRefTypes(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data)
{
    FO_TRACE_ZONE(Engine);

    for (const auto& tokens : engine_data) {
        FO_VERIFY_AND_THROW(!tokens.empty(), "RefType metadata record is empty and cannot provide a type name", engine_data.size());

        meta->RegisterRefType(tokens[0]);
    }

    for (const auto& tokens : engine_data) {
        FO_VERIFY_AND_THROW(!tokens.empty(), "RefType layout metadata record is empty and cannot provide a type name", engine_data.size());

        const auto& name {tokens[0]};
        vector<vector<string_view>> layout {};

        for (size_t i {1}; i < tokens.size();) {
            FO_VERIFY_AND_THROW(i + 2 < tokens.size(), "RefType metadata field record is truncated", name);

            auto field_name {tokens[i]};
            auto field_type {tokens[i + 1]};
            int32_t flag_count_signed {strex(tokens[i + 2]).to_int32()};
            FO_VERIFY_AND_THROW(flag_count_signed >= 0, "RefType metadata field has a negative flag count", field_name, name);
            auto flag_count {numeric_cast<size_t>(flag_count_signed)};

            FO_VERIFY_AND_THROW(i + 3 + flag_count <= tokens.size(), "RefType metadata field flags are truncated", field_name, name);

            auto type {meta->ResolveComplexType(field_type)};
            FO_VERIFY_AND_THROW(!type.IsMutable, "RefType metadata field has a mutable type", field_type, field_name, name);
            FO_VERIFY_AND_THROW(type.Kind != ComplexTypeKind::Callback, "RefType metadata field cannot use a callback type", field_name, name);
            FO_VERIFY_AND_THROW(!type.BaseType.IsEntity || type.BaseType.IsFixedType || type.BaseType.IsEntityProto, "RefType metadata field cannot reference a runtime entity type", field_name, name);
            FO_VERIFY_AND_THROW(!type.KeyType.has_value() || !type.KeyType->IsEntity, "RefType metadata dictionary key cannot reference a runtime entity type", field_type, field_name, name);

            vector<string_view> field_tokens {};
            field_tokens.reserve(2 + flag_count);
            field_tokens.emplace_back(field_name);
            field_tokens.emplace_back(field_type);

            for (size_t k {0}; k < flag_count; k++) {
                field_tokens.emplace_back(tokens[i + 3 + k]);
            }

            layout.emplace_back(std::move(field_tokens));
            i += 3 + flag_count;
        }

        meta->RegisterRefTypeLayout(name, layout);
    }
}

static void RegisterDynamicMetadataProperties(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data)
{
    FO_TRACE_ZONE(Engine);

    for (const auto& tokens : engine_data) {
        FO_VERIFY_AND_THROW(tokens.size() >= 4, "Property metadata record is missing entity name or property declaration tokens", tokens.size());
        auto entity_name {tokens[0]};
        auto prop_registrar {meta->GetPropertyRegistrarForEdit(entity_name)};
        auto prop_tokens {span(tokens).subspan(1)};

        auto prop {prop_registrar->RegisterProperty(prop_tokens)};
        string prop_enum_name {prop->IsInComponent() ? strex("{}_{}", prop->GetComponentName(), prop->GetNameWithoutComponent()).str() : string {prop->GetName()}};
        meta->RegisterEnumEntry(strex("{}Property", entity_name), prop_enum_name, numeric_cast<int32_t>(prop->GetRegIndex()));
    }
}

static void RegisterDynamicMetadataEvents(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data)
{
    FO_TRACE_ZONE(Engine);

    for (const auto& tokens : engine_data) {
        FO_VERIFY_AND_THROW(tokens.size() >= 2, "Event metadata record is missing entity name or event name", tokens.size());
        FO_VERIFY_AND_THROW((tokens.size() - 2) % 3 == 0, "Event metadata arguments must be encoded as type/nullability/name triples", tokens[0], tokens[1], tokens.size());
        auto entity_name {tokens[0]};
        EntityEventDesc event {};
        event.Name = tokens[1];

        for (size_t i {2}; i + 3 <= tokens.size(); i += 3) {
            auto arg_type {meta->ResolveComplexType(tokens[i])};
            bool arg_nullable {tokens[i + 1] == "?"};
            string arg_name {string(tokens[i + 2])};
            event.Args.emplace_back(std::move(arg_name), std::move(arg_type), arg_nullable);
        }

        meta->RegisterEntityEvent(entity_name, std::move(event));
    }
}

static void RegisterDynamicMetadataRemoteCalls(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data)
{
    FO_TRACE_ZONE(Engine);

    for (const auto& tokens : engine_data) {
        FO_VERIFY_AND_THROW(tokens.size() >= 3, "RemoteCall metadata record is missing call name, subsystem hint or direction", tokens.size());
        FO_VERIFY_AND_THROW(tokens[2] == "In" || tokens[2] == "Out", "RemoteCall metadata direction must be In or Out", tokens[0], tokens[2]);
        RemoteCallDesc remote_call {};
        remote_call.Name = meta->Hashes.to_hashed_string(tokens[0]);
        remote_call.SubsystemHint = tokens[1];
        bool inbound {tokens[2] == "In"};

        // Each argument is type, nullability, name, then the count of its limits and a selector/value pair per limit
        for (size_t i {3}; i < tokens.size();) {
            FO_VERIFY_AND_THROW(tokens.size() - i >= 4, "RemoteCall metadata argument record is truncated", tokens[0], i, tokens.size());
            optional<int64_t> limits_count {RemoteCall::ParseLimitValue(tokens[i + 3])};
            FO_VERIFY_AND_THROW(limits_count.has_value(), "RemoteCall metadata argument limit count is not a number", tokens[0], tokens[i + 2], tokens[i + 3]);
            size_t limits_end {checked_add(i + 4, checked_mul(numeric_cast<size_t>(limits_count.value()), size_t {2}))};
            FO_VERIFY_AND_THROW(limits_end <= tokens.size(), "RemoteCall metadata argument limits are truncated", tokens[0], tokens[i + 2], limits_count.value());

            auto arg_type {meta->ResolveComplexType(tokens[i])};
            bool arg_nullable {tokens[i + 1] == "?"};
            string arg_name {string(tokens[i + 2])};

            RemoteCallArgLimits arg_limits {};

            for (size_t j {i + 4}; j < limits_end; j += 2) {
                nptr<RemoteCallLimit> limit {RemoteCall::FindLimit(arg_limits, arg_type, tokens[j])};
                FO_VERIFY_AND_THROW(limit, "RemoteCall metadata argument limit does not apply to the argument type", tokens[0], arg_name, tokens[j]);
                FO_VERIFY_AND_THROW(limit->Value == 0 && limit->SettingName.empty(), "RemoteCall metadata argument limit is duplicated", tokens[0], arg_name, tokens[j]);
                *limit = ParseRemoteCallLimit(tokens[0], arg_name, tokens[j + 1]);
            }

            remote_call.Args.emplace_back(std::move(arg_name), std::move(arg_type), arg_nullable);
            remote_call.ArgLimits.emplace_back(std::move(arg_limits));
            i = limits_end;
        }

        if (inbound) {
            meta->RegisterInboundRemoteCall(std::move(remote_call));
        }
        else {
            meta->RegisterOutboundRemoteCall(std::move(remote_call));
        }
    }
}

// A limit token is a positive literal or the Group.Name setting the receiving side reads
static auto ParseRemoteCallLimit(string_view call_name, string_view arg_name, string_view token) -> RemoteCallLimit
{
    RemoteCallLimit limit {};

    if (optional<int64_t> value {RemoteCall::ParseLimitValue(token)}; value.has_value()) {
        FO_VERIFY_AND_THROW(value.value() != 0, "RemoteCall metadata limit must be positive", call_name, arg_name, token);
        limit.Value = numeric_cast<size_t>(value.value());
        return limit;
    }

    size_t dot_pos {token.find('.')};
    FO_VERIFY_AND_THROW(dot_pos != string_view::npos && dot_pos != 0 && dot_pos + 1 != token.size(), "RemoteCall metadata limit must be a positive integer or a Group.Name setting", call_name, arg_name, token);
    limit.SettingName = token;

    return limit;
}

static void RegisterDynamicMetadataSettings(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data)
{
    FO_TRACE_ZONE(Engine);

    for (const auto& tokens : engine_data) {
        FO_VERIFY_AND_THROW(tokens.size() == 2, "Setting metadata record must contain setting name and value type", tokens.size());
        auto name {tokens[0]};
        const auto& type {meta->GetBaseType(tokens[1])};

        meta->RegisterGameSetting(name, type);
    }
}

static void RegisterDynamicMetadataMigrationRules(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data)
{
    FO_TRACE_ZONE(Engine);

    for (const auto& tokens : engine_data) {
        if (!tokens.empty() && (tokens[0] == "Property" || tokens[0] == "Proto")) {
            FO_VERIFY_AND_THROW((tokens.size() == 4 && tokens[2] == "Remove") || (tokens.size() == 5 && tokens[2] != "Remove"), "Invalid MigrationRule action metadata record", tokens[0], tokens.size());
            string_view replacement {tokens.size() == 5 ? tokens[4] : string_view {}};

            if (tokens[0] == "Property") {
                meta->RegisterPropertyMigrationRule(tokens[1], tokens[2], tokens[3], replacement);
            }
            else {
                meta->RegisterProtoMigrationRule(tokens[1], tokens[2], tokens[3], replacement);
            }
        }
        else {
            FO_VERIFY_AND_THROW(tokens.size() == 4, "Invalid MigrationRule metadata record", tokens.size());
            meta->RegisterMigrationRule(tokens[0], tokens[1], tokens[2], tokens[3]);
        }
    }
}

static void RegisterDynamicMetadataNativeScripts(ptr<EngineMetadata> meta, const vector<vector<string_view>>& engine_data)
{
    FO_TRACE_ZONE(Engine);

#if FO_NATIVE_SCRIPTING
    for (const auto& tokens : engine_data) {
        FO_VERIFY_AND_THROW(tokens.size() == 1, "NativeScript metadata record must contain one role", tokens.size());
        meta->RegisterNativeScriptLibrary(tokens[0]);
    }

#else
    ignore_unused(meta);

    // Running such resources without their library would silently drop the native part of the game
    if (!engine_data.empty()) {
        const auto& tokens {engine_data.front()};
        FO_VERIFY_AND_THROW(tokens.size() == 1, "NativeScript metadata record must contain one role", tokens.size());
        throw MetadataOutdatedException("Resources are baked with a native script library, which this build can't run; build with FO_NATIVE_SCRIPTING", tokens[0]);
    }
#endif
}

auto ReadMetadataBin(ptr<const FileSystem> resources, string_view target) -> vector<uint8_t>
{
    string target_lower {static_cast<string&&>(strex(target).lower())};
    string metadata_file_name {strex("Metadata.fometa-{}", target_lower).str()};

    if (auto restore_info {resources->ReadFile(metadata_file_name)}) {
        return restore_info.GetData();
    }
    else {
        throw MetadataNotFoundException("Baked metadata file is not present in the resources", metadata_file_name);
    }
}

auto ReadMetadataVersion(const_span<uint8_t> metadata_bin) -> string
{
    // Header only: the updater compares its own resource pack against the server before any engine exists, and it
    // has no reason to walk the sections to do that
    data_reader reader {data_reader(metadata_bin)};

    return string(ReadMetadataHeader(reader));
}

auto MakeMetadataHeader(string_view metadata_version) -> vector<uint8_t>
{
    FO_VERIFY_AND_THROW(!metadata_version.empty(), "Metadata version is empty");

    vector<uint8_t> metadata_bin {};
    data_writer writer {data_writer(metadata_bin)};

    writer.write<uint32_t>(METADATA_FILE_MAGIC);
    writer.write<uint16_t>(METADATA_FILE_VERSION);
    writer.write<uint16_t>(numeric_cast<uint16_t>(metadata_version.length()));
    writer.write_string_bytes(metadata_version);

    return metadata_bin;
}

FO_END_NAMESPACE
