// FOnline Engine
// SPDX-License-Identifier: MIT

#include "NativeScriptManifest.h"

#if FO_NATIVE_SCRIPTING

#include "NativeScriptAbi.h"
#include "Properties.h"

FO_BEGIN_NAMESPACE

// A script RefType that holds itself has no finite value, so nesting past this depth refuses it
static constexpr size_t MAX_VALUE_REFTYPE_DEPTH {16};

auto GetServerSettingsTyped() -> vector<pair<string, string>>;
auto GetClientSettingsTyped() -> vector<pair<string, string>>;
auto GetMapperSettingsTyped() -> vector<pair<string, string>>;

static auto GetEngineSettingsTyped(string_view role) -> vector<pair<string, string>>;
static auto IsAbiType(const ComplexTypeDesc& type, bool allow_callback, size_t depth) noexcept -> bool;
static auto IsAbiBaseType(const BaseTypeDesc& type, size_t depth) noexcept -> bool;
static auto IsValueRefType(const BaseTypeDesc& type, size_t depth) noexcept -> bool;
static auto IsPropertyType(const ComplexTypeDesc& type, size_t depth) noexcept -> bool;
static auto IsScriptRefType(const BaseTypeDesc& type) noexcept -> bool;
static auto IsNativeScriptCallType(const ComplexTypeDesc& type, bool allow_callback) noexcept -> bool;
static auto GetNativeScriptPlainSize(ptr<const Property> prop) noexcept -> size_t;
static void MixManifestHash(uint64_t& hash, string_view text) noexcept;
static void MixManifestHash(uint64_t& hash, uint64_t value) noexcept;
static auto MakeArgsSignature(const vector<ArgDesc>& args) -> string;

auto GetNativeScriptLibraryRoles() -> const vector<string>&
{
    static const vector<string> roles {"Server", "Client", "Mapper", "Baker"};
    return roles;
}

auto GetNativeScriptHooks() -> const vector<NativeScriptHookDesc>&
{
    static const vector<NativeScriptHookDesc> hooks {
        {.Id = FO_NATIVE_HOOK_SERVER_CRITTER_VISIBILITY, .Role = "Server", .Name = "CritterVisibility", .Result = "CritterVisibilityMode", .Params = {{.Type = "Map", .Name = "map"}, {.Type = "Critter", .Name = "observer"}, {.Type = "Critter", .Name = "target"}}},
        {.Id = FO_NATIVE_HOOK_SERVER_ITEM_VISIBILITY, .Role = "Server", .Name = "ItemVisibility", .Result = "bool", .Params = {{.Type = "Map", .Name = "map"}, {.Type = "Critter", .Name = "observer"}, {.Type = "Item", .Name = "item"}}},
        {.Id = FO_NATIVE_HOOK_SERVER_VIEW_MAP_CRITTER_VISIBILITY, .Role = "Server", .Name = "ViewMapCritterVisibility", .Result = "CritterVisibilityMode", .Params = {{.Type = "Map", .Name = "map"}, {.Type = "Entity", .Name = "context", .Nullable = true}, {.Type = "mpos", .Name = "hex"}, {.Type = "Critter", .Name = "target"}}},
        {.Id = FO_NATIVE_HOOK_SERVER_VIEW_MAP_ITEM_VISIBILITY, .Role = "Server", .Name = "ViewMapItemVisibility", .Result = "bool", .Params = {{.Type = "Map", .Name = "map"}, {.Type = "Entity", .Name = "context", .Nullable = true}, {.Type = "mpos", .Name = "hex"}, {.Type = "Item", .Name = "item"}}},
    };

    return hooks;
}

auto GetNativeScriptHostTarget() noexcept -> string_view
{
#if FO_WINDOWS
#if defined(_M_ARM64) || defined(__aarch64__)
    return "Windows-arm64";
#elif defined(_WIN64)
    return "Windows-win64";
#else
    return "Windows-win32";
#endif
#elif FO_LINUX
#if defined(__x86_64__)
    return "Linux-x64";
#elif defined(__aarch64__)
    return "Linux-arm64";
#elif defined(__i386__)
    return "Linux-x86";
#elif defined(__arm__)
    return "Linux-arm";
#else
    return "Linux-unknown";
#endif
#elif FO_MAC
#if defined(__aarch64__)
    return "macOS-arm64";
#else
    return "macOS-x64";
#endif
#else
    return {};
#endif
}

auto GetNativeScriptLibraryExtension(string_view target) -> string_view
{
    if (target.starts_with("Windows-")) {
        return "dll";
    }
    if (target.starts_with("Linux-")) {
        return "so";
    }
    if (target.starts_with("macOS-")) {
        return "dylib";
    }

    throw NativeScriptManifestException("Native script libraries are not loaded dynamically on this target", target);
}

auto MakeNativeScriptResourceDir(string_view role) -> string
{
    return strex("NativeScripts/NativeScripts-{}", strex(role).lower()).str();
}

auto MakeNativeScriptLibraryFileName(string_view pack_name, string_view role, string_view target) -> string
{
    return strex("{}.{}.{}.{}", pack_name, role, target, GetNativeScriptLibraryExtension(target)).str();
}

auto IsNativeScriptAbiType(const ComplexTypeDesc& type, bool allow_callback) noexcept -> bool
{
    return IsAbiType(type, allow_callback, 0);
}

static auto IsAbiType(const ComplexTypeDesc& type, bool allow_callback, size_t depth) noexcept -> bool
{
    if (type.Kind != ComplexTypeKind::Callback) {
        if (type.KeyType.has_value() && type.KeyType->IsRefType) {
            return false;
        }

        // A RefType object crosses alone: containers and mutable slots would hand references over implicitly
        if (type.BaseType.IsRefType && !IsScriptRefType(type.BaseType)) {
            return type.Kind == ComplexTypeKind::Simple && !type.IsMutable && IsNativeScriptAbiRefType(type.BaseType);
        }

        // A script RefType value is a copy, which a mutable argument could not put back into the slot of another backend
        if (type.BaseType.IsRefType && type.IsMutable) {
            return false;
        }
    }

    switch (type.Kind) {
    case ComplexTypeKind::Simple:
    case ComplexTypeKind::Array:
        return IsAbiBaseType(type.BaseType, depth);
    case ComplexTypeKind::Dict:
    case ComplexTypeKind::DictOfArray:
        return type.KeyType.has_value() && IsAbiBaseType(*type.KeyType, depth) && !type.KeyType->IsEntity && !type.KeyType->IsEntityProto && IsAbiBaseType(type.BaseType, depth);
    case ComplexTypeKind::Callback:
        if (!allow_callback || !type.CallbackArgs || type.CallbackArgs->empty()) {
            return false;
        }

        for (size_t i {0}; i < type.CallbackArgs->size(); i++) {
            const ComplexTypeDesc& arg {(*type.CallbackArgs)[i]};

            // The first entry is the return type, which is undefined for void; a library function returns no RefType,
            // as nothing would own the reference it hands back to the slot of another backend
            if (i == 0 && !IsTypeDefined(arg)) {
                continue;
            }
            if (i == 0 && arg.BaseType.IsRefType) {
                return false;
            }
            if (!IsAbiType(arg, false, depth) || arg.IsMutable) {
                return false;
            }
        }

        return true;
    case ComplexTypeKind::None:
        return false;
    }

    return false;
}

auto IsNativeScriptAbiMethod(const MethodDesc& method) noexcept -> bool
{
    if (method.Async || method.IsCoverPrimitive || method.IsCoverProbe || method.IsSingletonLock) {
        return false;
    }
    if (IsTypeDefined(method.Ret) && !IsNativeScriptCallType(method.Ret, false)) {
        return false;
    }

    return std::ranges::all_of(method.Args, [](const ArgDesc& arg) { return IsNativeScriptCallType(arg.Type, true); });
}

auto IsNativeScriptAbiEvent(const EntityEventDesc& event) noexcept -> bool
{
    return std::ranges::all_of(event.Args, [](const ArgDesc& arg) { return IsNativeScriptCallType(arg.Type, false); });
}

auto IsNativeScriptAbiRemoteCall(const RemoteCallDesc& call) noexcept -> bool
{
    return std::ranges::all_of(call.Args, [](const ArgDesc& arg) {
        const BaseTypeDesc& base {arg.Type.BaseType};
        return !arg.Type.IsMutable && arg.Type.Kind != ComplexTypeKind::Callback && IsNativeScriptCallType(arg.Type, false) && !base.IsEntity && !base.IsEntityProto && !base.IsFixedType && (!base.IsRefType || IsNativeScriptAbiValueRefType(base));
    });
}

auto IsNativeScriptAbiRefType(const BaseTypeDesc& type) noexcept -> bool
{
    if (!type.IsRefType || !type.RefType || type.RefType->FieldsRegistrar) {
        return false;
    }

    return FindNativeScriptRefTypeMethod(*type.RefType, "__AddRef") && FindNativeScriptRefTypeMethod(*type.RefType, "__Release");
}

auto IsNativeScriptAbiValueRefType(const BaseTypeDesc& type) noexcept -> bool
{
    return IsValueRefType(type, 0);
}

auto FindNativeScriptRefTypeMethod(const RefTypeDesc& ref_type, string_view name) noexcept -> nptr<const MethodDesc>
{
    for (const MethodDesc& method : ref_type.Methods) {
        if (method.Name == name) {
            return &method;
        }
    }

    return nullptr;
}

auto MakeNativeScriptTypeSignature(const ComplexTypeDesc& type) -> string
{
    string result {};

    switch (type.Kind) {
    case ComplexTypeKind::None:
        result = "void";
        break;
    case ComplexTypeKind::Simple:
        result = type.BaseType.Name;
        break;
    case ComplexTypeKind::Array:
        result = strex("{}[]", type.BaseType.Name);
        break;
    case ComplexTypeKind::Dict:
        FO_VERIFY_AND_THROW(type.KeyType.has_value(), "Dictionary type has no key type", type.BaseType.Name);
        result = strex("{}=>{}", type.KeyType->Name, type.BaseType.Name);
        break;
    case ComplexTypeKind::DictOfArray:
        FO_VERIFY_AND_THROW(type.KeyType.has_value(), "Dictionary type has no key type", type.BaseType.Name);
        result = strex("{}=>{}[]", type.KeyType->Name, type.BaseType.Name);
        break;
    case ComplexTypeKind::Callback: {
        FO_VERIFY_AND_THROW(type.CallbackArgs && !type.CallbackArgs->empty(), "Callback type has no signature");
        result = "callback(";

        for (size_t i {0}; i < type.CallbackArgs->size(); i++) {
            if (i != 0) {
                result += ",";
            }

            result += MakeNativeScriptTypeSignature((*type.CallbackArgs)[i]);
        }

        result += ")";
        break;
    }
    }

    if (type.IsMutable) {
        result += "&";
    }

    return result;
}

auto MakeNativeScriptPropertyType(ptr<const Property> prop) -> ComplexTypeDesc
{
    ComplexTypeDesc type {};
    type.BaseType = prop->GetBaseType();

    if (prop->IsDict()) {
        type.Kind = prop->IsDictOfArray() ? ComplexTypeKind::DictOfArray : ComplexTypeKind::Dict;
        type.KeyType = prop->GetDictKeyType();
    }
    else if (prop->IsArray()) {
        type.Kind = ComplexTypeKind::Array;
    }
    else {
        type.Kind = ComplexTypeKind::Simple;
    }

    return type;
}

auto BuildNativeScriptManifest(const EngineMetadata& meta, string_view role) -> NativeScriptManifest
{
    FO_TRACE_ZONE(Script);

    FO_VERIFY_AND_THROW(vec_exists(GetNativeScriptLibraryRoles(), string {role}), "Unknown native script library role", role);

    NativeScriptManifest manifest {};
    manifest.Role = role;
    manifest.MetadataVersion = meta.GetMetadataVersion();

    uint64_t hash {0};
    MixManifestHash(hash, "FONativeScriptManifest");
    MixManifestHash(hash, numeric_cast<uint64_t>(FO_NATIVE_SCRIPT_ABI_VERSION));
    MixManifestHash(hash, role);

    // Enumerations and value types reach the library as compiled-in constants and layouts, so they shape the hash
    for (const auto& [enum_name, entries] : meta.GetAllEnums()) {
        manifest.Enums.emplace_back(enum_name);
    }

    std::ranges::sort(manifest.Enums);

    for (const string& enum_name : manifest.Enums) {
        nptr<const BaseTypeDesc> underlying {meta.GetEnumUnderlyingType(enum_name)};
        FO_VERIFY_AND_THROW(underlying, "Enum has no underlying type", enum_name);
        MixManifestHash(hash, "enum");
        MixManifestHash(hash, enum_name);
        MixManifestHash(hash, underlying->Name);

        vector<pair<string, int32_t>> entries {};

        for (const auto& [entry_name, entry_value] : meta.GetAllEnums().at(enum_name)) {
            entries.emplace_back(entry_name, entry_value);
        }

        std::ranges::sort(entries);

        for (const auto& [entry_name, entry_value] : entries) {
            MixManifestHash(hash, entry_name);
            MixManifestHash(hash, std::bit_cast<uint64_t>(numeric_cast<int64_t>(entry_value)));
        }
    }

    for (const auto& [type_name, layout] : meta.GetStructLayouts()) {
        manifest.ValueTypes.emplace_back(type_name);
    }

    std::ranges::sort(manifest.ValueTypes);

    for (const string& type_name : manifest.ValueTypes) {
        const StructLayoutDesc& layout {meta.GetStructLayouts().at(type_name)};
        MixManifestHash(hash, "value");
        MixManifestHash(hash, type_name);
        MixManifestHash(hash, numeric_cast<uint64_t>(layout.Size));

        for (const FieldDesc& field : layout.Fields) {
            MixManifestHash(hash, field.Name);
            MixManifestHash(hash, field.Type.Name);
            MixManifestHash(hash, numeric_cast<uint64_t>(field.Offset));
        }
    }

    // The baker library runs without an engine instance or game settings, so it reaches only constants and layouts
    if (role == "Baker") {
        manifest.Hash = hash;
        return manifest;
    }

    // Script and engine settings of the role alike are read-only configuration
    map<string, string> settings {};

    for (const auto& [setting_name, setting_type] : meta.GetGameSettings()) {
        settings.emplace(setting_name, setting_type->Name);
    }

    for (const auto& [setting_name, type_name] : GetEngineSettingsTyped(role)) {
        settings.emplace(setting_name, type_name);
    }

    for (const auto& [setting_name, type_name] : settings) {
        NativeScriptManifestSetting setting {};
        setting.Id = numeric_cast<int32_t>(manifest.Settings.size());
        setting.Name = setting_name;
        setting.TypeName = type_name;
        MixManifestHash(hash, "setting");
        MixManifestHash(hash, setting.Name);
        MixManifestHash(hash, setting.TypeName);
        manifest.Settings.emplace_back(std::move(setting));
    }

    // Entity types come first, then fixed types, each sorted by name
    vector<tuple<string, ptr<const EntityTypeDesc>, bool>> entity_types {};

    for (const auto& [type_name, desc] : meta.GetEntityTypes()) {
        entity_types.emplace_back(string {type_name.as_str()}, &desc, false);
    }

    std::ranges::sort(entity_types, {}, [](const auto& entry) -> const string& { return std::get<0>(entry); });
    size_t entity_types_count {entity_types.size()};

    for (const auto& [type_name, desc] : meta.GetFixedTypes()) {
        entity_types.emplace_back(string {type_name.as_str()}, &desc, true);
    }

    std::ranges::sort(entity_types.begin() + numeric_cast<ptrdiff_t>(entity_types_count), entity_types.end(), {}, [](const auto& entry) -> const string& { return std::get<0>(entry); });

    for (const auto& [type_name, desc, is_fixed_type] : entity_types) {
        NativeScriptManifestEntity entity {.Desc = desc};
        entity.Id = numeric_cast<int32_t>(manifest.Entities.size());
        entity.Name = type_name;
        entity.IsGlobal = desc->IsGlobal;
        entity.HasProtos = desc->HasProtos;
        entity.IsFixedType = is_fixed_type;
        MixManifestHash(hash, is_fixed_type ? "fixed" : "entity");
        MixManifestHash(hash, entity.Name);
        MixManifestHash(hash, numeric_cast<uint64_t>(entity.IsGlobal ? 1 : 0));
        MixManifestHash(hash, numeric_cast<uint64_t>(entity.HasProtos ? 1 : 0));
        manifest.Entities.emplace_back(std::move(entity));

        vector<pair<hstring, ptr<const EntityTypeDesc::HolderEntryDesc>>> holder_entries {};

        for (const auto& [entry_name, holder_entry] : desc->HolderEntries) {
            holder_entries.emplace_back(entry_name, &holder_entry);
        }

        std::ranges::sort(holder_entries, {}, [](const auto& entry) -> string_view { return entry.first.as_str(); });

        for (const auto& [entry_name, holder_entry] : holder_entries) {
            NativeScriptManifestHolderEntry entry {};
            entry.Id = numeric_cast<int32_t>(manifest.HolderEntries.size());
            entry.Owner = type_name;
            entry.Name = entry_name.as_str();
            entry.Target = holder_entry->TargetType.as_str();
            entry.Entry = entry_name;
            MixManifestHash(hash, "holder");
            MixManifestHash(hash, entry.Owner);
            MixManifestHash(hash, entry.Name);
            MixManifestHash(hash, entry.Target);
            manifest.HolderEntries.emplace_back(std::move(entry));
        }

        ptr<const PropertyRegistrar> registrar {desc->PropRegistrar.get()};

        for (size_t prop_index {0}; prop_index < registrar->GetPropertiesCount(); prop_index++) {
            nptr<const Property> prop {registrar->GetPropertyByIndex(numeric_cast<int32_t>(prop_index))};

            if (!prop || prop->IsDisabled()) {
                continue;
            }

            ComplexTypeDesc prop_type {MakeNativeScriptPropertyType(prop.as_ptr())};

            if (!IsPropertyType(prop_type, 0)) {
                continue;
            }

            NativeScriptManifestProperty entry {.Prop = prop.as_ptr()};
            entry.Id = numeric_cast<int32_t>(manifest.Properties.size());
            entry.Owner = type_name;
            entry.Name = prop->GetName();
            entry.Type = std::move(prop_type);
            entry.IsComponent = prop->IsComponentItself();
            // Core properties without the mutable flag belong to the engine: holder entries, custom holder links
            entry.Writable = !entry.IsComponent && !is_fixed_type && prop->IsMutable();
            entry.PlainSize = GetNativeScriptPlainSize(prop.as_ptr());
            MixManifestHash(hash, entry.IsComponent ? "component" : "property");
            MixManifestHash(hash, entry.Owner);
            MixManifestHash(hash, entry.Name);
            MixManifestHash(hash, MakeNativeScriptTypeSignature(entry.Type));
            MixManifestHash(hash, numeric_cast<uint64_t>(entry.Writable ? 1 : 0));
            MixManifestHash(hash, numeric_cast<uint64_t>(entry.PlainSize));
            // Property callbacks depend on these: only a virtual property takes a getter, an engine one no setter
            MixManifestHash(hash, numeric_cast<uint64_t>((prop->IsVirtual() ? 1 : 0) | (prop->IsCoreProperty() ? 2 : 0)));
            manifest.Properties.emplace_back(std::move(entry));
        }

        for (size_t method_index {0}; method_index < desc->Methods.size(); method_index++) {
            const MethodDesc& method {desc->Methods[method_index]};

            if (!IsNativeScriptAbiMethod(method)) {
                continue;
            }

            NativeScriptManifestMethod entry {.Method = &method};
            entry.Id = numeric_cast<int32_t>(manifest.Methods.size());
            entry.Owner = type_name;
            entry.OwnerIndex = method_index;
            MixManifestHash(hash, "method");
            MixManifestHash(hash, entry.Owner);
            MixManifestHash(hash, method.Name);
            MixManifestHash(hash, MakeNativeScriptTypeSignature(method.Ret));
            MixManifestHash(hash, MakeArgsSignature(method.Args));
            manifest.Methods.emplace_back(std::move(entry));
        }

        for (const EntityEventDesc& event : desc->Events) {
            if (!IsNativeScriptAbiEvent(event)) {
                continue;
            }

            NativeScriptManifestEvent entry {.Event = &event};
            entry.Id = numeric_cast<int32_t>(manifest.Events.size());
            entry.Owner = type_name;
            entry.IsGlobal = desc->IsGlobal;
            MixManifestHash(hash, "event");
            MixManifestHash(hash, entry.Owner);
            MixManifestHash(hash, event.Name);
            MixManifestHash(hash, MakeArgsSignature(event.Args));
            manifest.Events.emplace_back(std::move(entry));
        }
    }

    // Engine RefTypes follow, sorted by name; their methods join the method list, apart from reference counting and
    // the factory, which have their own entries
    vector<pair<string, ptr<const RefTypeDesc>>> ref_types {};

    for (const auto& [type_name, ref_type] : meta.GetRefTypes()) {
        ref_types.emplace_back(type_name, &ref_type);
    }

    std::ranges::sort(ref_types, {}, [](const auto& entry) -> const string& { return entry.first; });

    for (const auto& [type_name, ref_type] : ref_types) {
        nptr<const MethodDesc> add_ref {FindNativeScriptRefTypeMethod(*ref_type, "__AddRef")};
        nptr<const MethodDesc> release {FindNativeScriptRefTypeMethod(*ref_type, "__Release")};

        if (ref_type->FieldsRegistrar || !add_ref || !release) {
            continue;
        }

        NativeScriptManifestRefType entry {.Desc = ref_type, .AddRef = add_ref.as_ptr(), .Release = release.as_ptr(), .Factory = FindNativeScriptRefTypeMethod(*ref_type, "__Factory")};
        entry.Id = numeric_cast<int32_t>(manifest.RefTypes.size());
        entry.Name = type_name;
        MixManifestHash(hash, "reftype");
        MixManifestHash(hash, entry.Name);
        MixManifestHash(hash, numeric_cast<uint64_t>(entry.Factory ? 1 : 0));
        manifest.RefTypes.emplace_back(std::move(entry));

        for (size_t method_index {0}; method_index < ref_type->Methods.size(); method_index++) {
            const MethodDesc& method {ref_type->Methods[method_index]};

            if (method.Name.starts_with("__") || !IsNativeScriptAbiMethod(method)) {
                continue;
            }

            NativeScriptManifestMethod method_entry {.Method = &method};
            method_entry.Id = numeric_cast<int32_t>(manifest.Methods.size());
            method_entry.Owner = type_name;
            method_entry.OwnerIndex = method_index;
            method_entry.OnRefType = true;
            MixManifestHash(hash, "refmethod");
            MixManifestHash(hash, method_entry.Owner);
            MixManifestHash(hash, method.Name);
            MixManifestHash(hash, numeric_cast<uint64_t>((method.Getter ? 1 : 0) | (method.Setter ? 2 : 0)));
            MixManifestHash(hash, MakeNativeScriptTypeSignature(method.Ret));
            MixManifestHash(hash, MakeArgsSignature(method.Args));
            manifest.Methods.emplace_back(std::move(method_entry));
        }
    }

    // Script RefTypes follow, sorted by name, each with its fields in registrar order, the order of their wire
    for (const auto& [type_name, ref_type] : ref_types) {
        if (ref_type->FieldsRegistrar && IsNativeScriptAbiValueRefType(meta.GetBaseType(type_name))) {
            manifest.ValueRefTypes.emplace_back(type_name);
        }
    }

    for (const string& type_name : manifest.ValueRefTypes) {
        ptr<const PropertyRegistrar> fields {meta.GetRefTypes().at(type_name).FieldsRegistrar};
        MixManifestHash(hash, "valuereftype");
        MixManifestHash(hash, type_name);

        for (size_t i {1}; i < fields->GetPropertiesCount(); i++) {
            ptr<const Property> field {fields->GetPropertyByIndexUnsafe(i)};
            MixManifestHash(hash, field->GetName());
            MixManifestHash(hash, MakeNativeScriptTypeSignature(MakeNativeScriptPropertyType(field)));
        }
    }

    auto append_remote_calls {[&](ptr<const unordered_map<hstring, RemoteCallDesc>> calls, bool inbound) {
        vector<pair<string, ptr<const RemoteCallDesc>>> sorted_calls {};

        for (const auto& [call_name, call] : *calls) {
            if (IsNativeScriptAbiRemoteCall(call)) {
                sorted_calls.emplace_back(string {call_name.as_str()}, &call);
            }
        }

        std::ranges::sort(sorted_calls, {}, [](const auto& entry) -> const string& { return entry.first; });

        for (const auto& [call_name, call] : sorted_calls) {
            NativeScriptManifestRemoteCall entry {.Call = call};
            entry.Id = numeric_cast<int32_t>(manifest.RemoteCalls.size());
            entry.Name = call_name;
            entry.Inbound = inbound;
            MixManifestHash(hash, inbound ? "inbound" : "outbound");
            MixManifestHash(hash, entry.Name);
            MixManifestHash(hash, MakeArgsSignature(call->Args));
            manifest.RemoteCalls.emplace_back(std::move(entry));
        }
    }};

    append_remote_calls(meta.GetInboundRemoteCalls(), true);
    append_remote_calls(meta.GetOutboundRemoteCalls(), false);

    manifest.Hash = hash;
    return manifest;
}

// Engine settings live outside the baked metadata, so their typed list comes from the engine codegen
static auto GetEngineSettingsTyped(string_view role) -> vector<pair<string, string>>
{
    if (role == "Server") {
        return GetServerSettingsTyped();
    }
    if (role == "Client") {
        return GetClientSettingsTyped();
    }
    if (role == "Mapper") {
        return GetMapperSettingsTyped();
    }

    return {};
}

static auto IsAbiBaseType(const BaseTypeDesc& type, size_t depth) noexcept -> bool
{
    if (type.IsPrimitive || type.IsEnum || type.IsString || type.IsHashedString || type.IsFixedType || type.IsEntityProto || type.IsEntity) {
        return true;
    }
    if (type.IsRefType) {
        return IsNativeScriptAbiRefType(type) || IsValueRefType(type, depth);
    }
    // A value type without fields has no wire representation the library could mirror
    if (type.IsStruct && type.StructLayout && !type.StructLayout->Fields.empty()) {
        return std::ranges::all_of(type.StructLayout->Fields, [depth](const FieldDesc& field) { return field.Type.IsPrimitive || field.Type.IsEnum || field.Type.IsHashedString || (field.Type.IsStruct && IsAbiBaseType(field.Type, depth)); });
    }

    return false;
}

static auto IsValueRefType(const BaseTypeDesc& type, size_t depth) noexcept -> bool
{
    if (!IsScriptRefType(type) || depth > MAX_VALUE_REFTYPE_DEPTH) {
        return false;
    }

    ptr<const PropertyRegistrar> fields {type.RefType->FieldsRegistrar};

    for (size_t i {1}; i < fields->GetPropertiesCount(); i++) {
        if (!IsPropertyType(MakeNativeScriptPropertyType(fields->GetPropertyByIndexUnsafe(i)), depth + 1)) {
            return false;
        }
    }

    return true;
}

// A property stores prototypes and fixed types by name, but holds no reference to a live entity or engine object
static auto IsPropertyType(const ComplexTypeDesc& type, size_t depth) noexcept -> bool
{
    const BaseTypeDesc& base {type.BaseType};

    if ((base.IsEntity && !base.IsEntityProto) || (base.IsRefType && !IsScriptRefType(base))) {
        return false;
    }

    return IsAbiType(type, false, depth);
}

static auto IsScriptRefType(const BaseTypeDesc& type) noexcept -> bool
{
    return type.IsRefType && type.RefType && type.RefType->FieldsRegistrar;
}

// Calls pass dictionary values through the data accessor as plain values, which an array value is not
static auto IsNativeScriptCallType(const ComplexTypeDesc& type, bool allow_callback) noexcept -> bool
{
    return type.Kind != ComplexTypeKind::DictOfArray && IsNativeScriptAbiType(type, allow_callback);
}

// Numbers, enumerations, names stored as their hash and value types, which are packed without padding, keep the same
// bytes in a property and in the library
static auto GetNativeScriptPlainSize(ptr<const Property> prop) noexcept -> size_t
{
    if (!prop->IsPlainData()) {
        return 0;
    }
    if (prop->IsBaseTypePrimitive() || prop->IsBaseTypeEnum() || prop->IsBaseTypeHash() || prop->IsBaseTypeProtoReference() || prop->IsBaseTypeStruct()) {
        return prop->GetBaseSize();
    }

    return 0;
}

static auto MakeArgsSignature(const vector<ArgDesc>& args) -> string
{
    string result {"("};

    for (size_t i {0}; i < args.size(); i++) {
        if (i != 0) {
            result += ",";
        }

        result += MakeNativeScriptTypeSignature(args[i].Type);

        if (args[i].Nullable) {
            result += "?";
        }
    }

    result += ")";
    return result;
}

static void MixManifestHash(uint64_t& hash, uint64_t value) noexcept
{
    uint64_t part {hashing::detail::hash_bytes(&value, sizeof(value))};
    hash ^= part + 0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2);
}

static void MixManifestHash(uint64_t& hash, string_view text) noexcept
{
    MixManifestHash(hash, numeric_cast<uint64_t>(text.size()));

    if (!text.empty()) {
        uint64_t part {hashing::detail::hash_bytes(text.data(), text.size())};
        hash ^= part + 0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2);
    }
}

FO_END_NAMESPACE

#endif
