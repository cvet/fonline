// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "DataSerialization.h"
#include "EngineBase.h"
#include "EntityProtos.h"
#include "Properties.h"
#include "PropertiesSerializer.h"

FO_BEGIN_NAMESPACE

namespace
{
    class TestNameResolver final : public NameResolver
    {
    public:
        TestNameResolver()
        {
            auto make_int8 {[]() {
                BaseTypeDesc type {};
                type.Name = "int8";
                type.IsPrimitive = true;
                type.IsInt = true;
                type.IsSignedInt = true;
                type.IsInt8 = true;
                type.Size = sizeof(int8_t);
                return type;
            }};

            auto make_int16 {[]() {
                BaseTypeDesc type {};
                type.Name = "int16";
                type.IsPrimitive = true;
                type.IsInt = true;
                type.IsSignedInt = true;
                type.IsInt16 = true;
                type.Size = sizeof(int16_t);
                return type;
            }};

            auto make_int32 {[]() {
                BaseTypeDesc type {};
                type.Name = "int32";
                type.IsPrimitive = true;
                type.IsInt = true;
                type.IsSignedInt = true;
                type.IsInt32 = true;
                type.Size = sizeof(int32_t);
                return type;
            }};

            auto make_int64 {[]() {
                BaseTypeDesc type {};
                type.Name = "int64";
                type.IsPrimitive = true;
                type.IsInt = true;
                type.IsSignedInt = true;
                type.IsInt64 = true;
                type.Size = sizeof(int64_t);
                return type;
            }};

            auto make_uint8 {[]() {
                BaseTypeDesc type {};
                type.Name = "uint8";
                type.IsPrimitive = true;
                type.IsInt = true;
                type.IsSignedInt = false;
                type.IsUInt8 = true;
                type.Size = sizeof(uint8_t);
                return type;
            }};

            auto make_uint16 {[]() {
                BaseTypeDesc type {};
                type.Name = "uint16";
                type.IsPrimitive = true;
                type.IsInt = true;
                type.IsSignedInt = false;
                type.IsUInt16 = true;
                type.Size = sizeof(uint16_t);
                return type;
            }};

            auto make_uint32 {[]() {
                BaseTypeDesc type {};
                type.Name = "uint32";
                type.IsPrimitive = true;
                type.IsInt = true;
                type.IsSignedInt = false;
                type.IsUInt32 = true;
                type.Size = sizeof(uint32_t);
                return type;
            }};

            auto make_bool {[]() {
                BaseTypeDesc type {};
                type.Name = "bool";
                type.IsPrimitive = true;
                type.IsBool = true;
                type.Size = sizeof(bool);
                return type;
            }};

            auto make_float32 {[]() {
                BaseTypeDesc type {};
                type.Name = "float32";
                type.IsPrimitive = true;
                type.IsFloat = true;
                type.IsSingleFloat = true;
                type.Size = sizeof(float32_t);
                return type;
            }};

            auto make_float64 {[]() {
                BaseTypeDesc type {};
                type.Name = "float64";
                type.IsPrimitive = true;
                type.IsFloat = true;
                type.IsDoubleFloat = true;
                type.Size = sizeof(float64_t);
                return type;
            }};

            auto make_string {[]() {
                BaseTypeDesc type {};
                type.Name = "string";
                type.IsObject = true;
                type.IsString = true;
                return type;
            }};

            auto make_hstring {[]() {
                BaseTypeDesc type {};
                type.Name = "hstring";
                type.IsObject = true;
                type.IsHashedString = true;
                type.Size = sizeof(hstring::hash_t);
                return type;
            }};

            auto make_fixed_hash {[]() {
                BaseTypeDesc type {};
                type.Name = "FixedHash";
                type.IsObject = true;
                type.IsFixedType = true;
                type.IsHashedString = true;
                type.Size = sizeof(hstring::hash_t);
                return type;
            }};

            auto make_proto {[](string_view name) {
                BaseTypeDesc type {};
                type.Name = string(name);
                type.IsObject = true;
                type.IsEntity = true;
                type.IsEntityProto = true;
                type.Size = sizeof(hstring::hash_t);
                return type;
            }};

            auto make_mode {[this]() {
                BaseTypeDesc type {};
                type.Name = "Mode";
                type.IsEnum = true;
                type.IsPrimitive = true;
                type.IsInt = true;
                type.IsSignedInt = true;
                type.IsInt32 = true;
                type.Size = sizeof(int32_t);
                auto int32_type {make_nptr(&_types.at("int32"))};
                type.EnumUnderlyingType = int32_type;
                return type;
            }};

            auto make_waypoint {[this]() {
                StructLayoutDesc layout {};

                auto& id_field {layout.Fields.emplace_back()};
                id_field.Name = "Id";
                id_field.Type = _types.at("int32");
                id_field.Offset = layout.Size;
                layout.Size += id_field.Type.Size;

                auto& distance_field {layout.Fields.emplace_back()};
                distance_field.Name = "Distance";
                distance_field.Type = _types.at("float32");
                distance_field.Offset = layout.Size;
                layout.Size += distance_field.Type.Size;

                auto& active_field {layout.Fields.emplace_back()};
                active_field.Name = "Active";
                active_field.Type = _types.at("bool");
                active_field.Offset = layout.Size;
                layout.Size += active_field.Type.Size;

                _layouts.emplace("Waypoint", std::move(layout));

                BaseTypeDesc type {};
                type.Name = "Waypoint";
                auto waypoint_layout {make_nptr(&_layouts.at("Waypoint"))};
                type.StructLayout = waypoint_layout;
                type.Size = type.StructLayout->Size;
                type.IsStruct = true;
                type.IsComplexStruct = true;
                return type;
            }};

            auto make_perf_waypoint {[this]() {
                StructLayoutDesc layout {};

                auto& id_field {layout.Fields.emplace_back()};
                id_field.Name = "Id";
                id_field.Type = _types.at("int32");
                id_field.Offset = layout.Size;
                layout.Size += id_field.Type.Size;

                auto& distance_field {layout.Fields.emplace_back()};
                distance_field.Name = "Distance";
                distance_field.Type = _types.at("float32");
                distance_field.Offset = layout.Size;
                layout.Size += distance_field.Type.Size;

                _layouts.emplace("PerfWaypoint", std::move(layout));

                BaseTypeDesc type {};
                type.Name = "PerfWaypoint";
                type.StructLayout = make_nptr(&_layouts.at("PerfWaypoint"));
                type.Size = type.StructLayout->Size;
                type.IsStruct = true;
                type.IsComplexStruct = true;
                return type;
            }};

            auto make_route_snapshot {[this]() {
                auto [registrar_it, inserted] {_ref_type_registrars.try_emplace("RouteSnapshot", "RouteSnapshotRefType", EngineSideKind::ServerSide, &_proto_hashes, this)};
                FO_VERIFY_AND_THROW(inserted, "RouteSnapshot registrar already registered");

                PropertyRegistrar& fields_registrar {registrar_it->second};
                (void)fields_registrar.RegisterProperty({"Common", "int32[]", "Values"});
                (void)fields_registrar.RegisterProperty({"Common", "hstring[]", "Tags"});
                (void)fields_registrar.RegisterProperty({"Common", "Waypoint", "Anchor"});
                (void)fields_registrar.RegisterProperty({"Common", "string", "Note"});

                auto& ref_type {_ref_types["RouteSnapshot"]};
                ref_type.FieldsRegistrar = &fields_registrar;
                ref_type.IsDynamicLayout = true;

                BaseTypeDesc type {};
                type.Name = "RouteSnapshot";
                type.IsRefType = true;
                type.IsObject = true;
                auto resolved_ref_type {make_nptr(&_ref_types.at("RouteSnapshot"))};
                type.RefType = resolved_ref_type;
                return type;
            }};

            auto make_route_envelope {[this]() {
                auto [registrar_it, inserted] {_ref_type_registrars.try_emplace("RouteEnvelope", "RouteEnvelopeRefType", EngineSideKind::ServerSide, &_proto_hashes, this)};
                FO_VERIFY_AND_THROW(inserted, "RouteEnvelope registrar already registered");

                PropertyRegistrar& fields_registrar {registrar_it->second};
                (void)fields_registrar.RegisterProperty({"Common", "RouteSnapshot", "Primary"});
                (void)fields_registrar.RegisterProperty({"Common", "RouteSnapshot", "Backup"});
                (void)fields_registrar.RegisterProperty({"Common", "string", "Title"});

                auto& ref_type {_ref_types["RouteEnvelope"]};
                ref_type.FieldsRegistrar = &fields_registrar;
                ref_type.IsDynamicLayout = true;

                BaseTypeDesc type {};
                type.Name = "RouteEnvelope";
                type.IsRefType = true;
                type.IsObject = true;
                auto resolved_ref_type {make_nptr(&_ref_types.at("RouteEnvelope"))};
                type.RefType = resolved_ref_type;
                return type;
            }};

            _types.emplace("int8", make_int8());
            _types.emplace("int16", make_int16());
            _types.emplace("int32", make_int32());
            _types.emplace("int64", make_int64());
            _types.emplace("uint8", make_uint8());
            _types.emplace("uint16", make_uint16());
            _types.emplace("uint32", make_uint32());
            _types.emplace("bool", make_bool());
            _types.emplace("float32", make_float32());
            _types.emplace("float64", make_float64());
            _types.emplace("string", make_string());
            _types.emplace("hstring", make_hstring());
            _types.emplace("FixedHash", make_fixed_hash());
            _types.emplace("ProtoItem", make_proto("ProtoItem"));
            _types.emplace("ProtoCritter", make_proto("ProtoCritter"));
            _types.emplace("ProtoMap", make_proto("ProtoMap"));
            _types.emplace("ProtoLocation", make_proto("ProtoLocation"));
            _types.emplace("Mode", make_mode());
            _types.emplace("Waypoint", make_waypoint());
            _types.emplace("PerfWaypoint", make_perf_waypoint());
            _types.emplace("RouteSnapshot", make_route_snapshot());
            _types.emplace("RouteEnvelope", make_route_envelope());

            _types.at("ProtoItem").HashedName = _proto_hashes.to_hashed_string("ProtoItem");
            _types.at("ProtoCritter").HashedName = _proto_hashes.to_hashed_string("ProtoCritter");
            _types.at("ProtoMap").HashedName = _proto_hashes.to_hashed_string("ProtoMap");
            _types.at("ProtoLocation").HashedName = _proto_hashes.to_hashed_string("ProtoLocation");

            _enum_values.emplace("ModeA", 1);
            _enum_values.emplace("ModeB", 2);
            _enum_names.emplace(1, "ModeA");
            _enum_names.emplace(2, "ModeB");

            _proto_registrar.emplace("ProtoResolverEntity", EngineSideKind::ServerSide, &_proto_hashes, this);

            AddProto("ProtoItem", "knife");
            AddProto("ProtoItem", "pistol");
            AddProto("ProtoMap", "wasteland");
        }

        [[nodiscard]] auto GetBaseType(string_view type_str) const -> const BaseTypeDesc& override
        {
            if (auto it {_types.find(string(type_str))}; it != _types.end()) {
                return it->second;
            }

            throw TypeResolveException("Unknown test type", string(type_str));
        }

        [[nodiscard]] auto ResolveComplexType(string_view type_str) const -> ComplexTypeDesc override
        {
            ComplexTypeDesc type {};

            if (auto dict_pos {type_str.find("=>")}; dict_pos != string_view::npos) {
                auto key_type {type_str.substr(0, dict_pos)};
                auto value_type {type_str.substr(dict_pos + 2)};

                type.KeyType = GetBaseType(key_type);

                if (value_type.size() > 2 && value_type.substr(value_type.size() - 2) == "[]") {
                    type.Kind = ComplexTypeKind::DictOfArray;
                    type.BaseType = GetBaseType(value_type.substr(0, value_type.size() - 2));
                }
                else {
                    type.Kind = ComplexTypeKind::Dict;
                    type.BaseType = GetBaseType(value_type);
                }
            }
            else if (type_str.size() > 2 && type_str.substr(type_str.size() - 2) == "[]") {
                type.Kind = ComplexTypeKind::Array;
                type.BaseType = GetBaseType(type_str.substr(0, type_str.size() - 2));
            }
            else {
                type.Kind = ComplexTypeKind::Simple;
                type.BaseType = GetBaseType(type_str);
            }

            return type;
        }

        [[nodiscard]] auto ResolveEnumValue(string_view value_name, nptr<bool> failed = nullptr) const -> int32_t override
        {
            if (auto it {_enum_values.find(string(value_name))}; it != _enum_values.end()) {
                if (failed) {
                    *failed = false;
                }

                return it->second;
            }

            if (failed) {
                *failed = true;
                return 0;
            }

            throw EnumResolveException("Enum value is not supported in test resolver");
        }

        [[nodiscard]] auto ResolveEnumValue(string_view, string_view value_name, nptr<bool> failed = nullptr) const -> int32_t override { return ResolveEnumValue(value_name, failed); }

        [[nodiscard]] auto ResolveEnumValueName(string_view, int32_t enum_value, nptr<bool> failed = nullptr) const -> string_view override
        {
            if (auto it {_enum_names.find(enum_value)}; it != _enum_names.end()) {
                if (failed) {
                    *failed = false;
                }

                return it->second;
            }

            if (failed) {
                *failed = true;
                return _empty;
            }

            throw EnumResolveException("Enum name is not supported in test resolver");
        }

        [[nodiscard]] auto CheckMigrationRule(hstring rule_name, hstring extra_info, hstring target) const noexcept -> optional<hstring> override
        {
            if (auto it {_migration_rules.find(rule_name)}; it != _migration_rules.end()) {
                if (auto it2 {it->second.find(extra_info)}; it2 != it->second.end()) {
                    if (auto it3 {it2->second.find(target)}; it3 != it2->second.end()) {
                        return it3->second;
                    }
                }
            }

            return std::nullopt;
        }

        [[nodiscard]] auto GetProtoEntity(hstring type_name, hstring proto_id) const noexcept -> nptr<const ProtoEntity> override
        {
            auto type_it {_protos.find(type_name.as_hash())};

            if (type_it == _protos.end()) {
                return nullptr;
            }

            auto proto_it {type_it->second.find(proto_id.as_hash())};
            if (proto_it != type_it->second.end()) {
                return proto_it->second;
            }

            return nullptr;
        }

        void AddMigrationRule(hstring rule_name, hstring extra_info, hstring target, hstring replacement) { _migration_rules[rule_name][extra_info][target] = replacement; }

        void AddProto(string_view type_name, string_view proto_id)
        {
            hstring type_hname {_proto_hashes.to_hashed_string(type_name)};
            hstring proto_hname {_proto_hashes.to_hashed_string(proto_id)};
            FO_VERIFY_AND_THROW(_proto_registrar.has_value(), "Proto registrar not initialized");
            auto proto_registrar {make_ptr(&*_proto_registrar)};

            _protos[type_hname.as_hash()].emplace(proto_hname.as_hash(), safe_alloc::make_refcounted<ProtoCustomEntity>(proto_hname, proto_registrar, nullptr));
        }

    private:
        unordered_map<string, BaseTypeDesc> _types {};
        unordered_map<string, StructLayoutDesc> _layouts {};
        unordered_map<string, RefTypeDesc> _ref_types {};
        unordered_map<string, int32_t> _enum_values {};
        unordered_map<int32_t, string> _enum_names {};
        unordered_map<hstring, unordered_map<hstring, unordered_map<hstring, hstring>>> _migration_rules {};
        hash_storage _proto_hashes {};
        optional<PropertyRegistrar> _proto_registrar {};
        unordered_map<string, PropertyRegistrar> _ref_type_registrars {};
        unordered_map<hstring::hash_t, unordered_map<hstring::hash_t, refcount_ptr<ProtoCustomEntity>>> _protos {};
        string _empty {};
    };

    auto MakeOwnedStoreData(const Properties::StoredData& stored_data) -> vector<vector<uint8_t>>
    {
        const auto& raw_data {*stored_data.Data};
        const auto& raw_sizes {*stored_data.Sizes};

        vector<vector<uint8_t>> result {};
        result.reserve(raw_data.size());

        for (size_t i {0}; i < raw_data.size(); i++) {
            auto data {raw_data[i]};
            auto size {raw_sizes[i]};

            if (size == 0) {
                result.emplace_back();
            }
            else {
                REQUIRE(data);
                auto data_span {make_const_span(data, size)};
                result.emplace_back(data_span.begin(), data_span.end());
            }
        }

        return result;
    }

    auto MakeRawUInt16(uint16_t value) -> vector<uint8_t>
    {
        vector<uint8_t> result {vector<uint8_t>(sizeof(value))};
        memory::copy(result.data(), &value, sizeof(value));
        return result;
    }

    auto MakeRawInt32(int32_t value) -> vector<uint8_t>
    {
        vector<uint8_t> result {vector<uint8_t>(sizeof(value))};
        memory::copy(result.data(), &value, sizeof(value));
        return result;
    }

    enum class PerfPropertyKind
    {
        PublicInt,
        PublicString,
        OwnerBool,
        PublicFloat,
        LocalInt,
    };

    struct PerfPropertySpec
    {
        nptr<const Property> Prop {};
        PerfPropertyKind Kind {};
        int Index {};
    };

    class PropertiesStorageStrategyPerfFixture
    {
    public:
        PropertiesStorageStrategyPerfFixture(int total_props, int fill_percent) :
            _registrar("PerfStorageEntity", EngineSideKind::ServerSide, &_hashes, &_resolver),
            _proto(&_registrar),
            _packedSource(&_registrar, &_proto),
            _fullSource(&_registrar)
        {
            FO_VERIFY_AND_THROW(total_props > 0, "Total properties must be positive");
            FO_VERIFY_AND_THROW(fill_percent > 0, "Fill percent must be positive");

            _props.reserve(numeric_cast<size_t>(total_props));

            for (int i {0}; i < total_props; i++) {
                auto kind {static_cast<PerfPropertyKind>(i % 5)};
                auto prop {RegisterProperty(kind, i)};

                _props.emplace_back(PerfPropertySpec {prop, kind, i});

                if (!_probeIntProp && kind == PerfPropertyKind::PublicInt) {
                    _probeIntProp = prop;
                }
                if (!_probeStringProp && kind == PerfPropertyKind::PublicString) {
                    _probeStringProp = prop;
                }
            }

            FO_VERIFY_AND_THROW(_probeIntProp, "No public int property was registered for probing");
            FO_VERIFY_AND_THROW(_probeStringProp, "No public string property was registered for probing");

            _proto.AllocData();
            _fullSource.AllocData();

            for (const auto& spec : _props) {
                SetProtoValue(_proto, spec);
            }

            _fullSource.CopyFrom(_proto);

            int32_t override_count {std::max(1, total_props * fill_percent / 100)};
            _overrideProps.reserve(numeric_cast<size_t>(override_count));

            for (int i {0}; i < override_count; i++) {
                const auto& spec {_props[numeric_cast<size_t>(i)]};
                _overrideProps.emplace_back(spec);
                SetOverrideValue(_packedSource, spec);
                SetOverrideValue(_fullSource, spec);
            }

            auto packed_public_data {_packedSource.StoreData(false)};
            _packedPublicChunks = MakeOwnedStoreData(packed_public_data);
            _packedPublicBytes = CalcTotalBytes(_packedPublicChunks);

            auto full_public_data {_fullSource.StoreData(false)};
            _fullPublicChunks = MakeOwnedStoreData(full_public_data);
            _fullPublicBytes = CalcTotalBytes(_fullPublicChunks);

            set<hstring> str_hashes {};
            _packedSource.StoreAllData(_packedAllData, str_hashes);
            _fullSource.StoreAllData(_fullAllData, str_hashes);
        }

        PropertiesStorageStrategyPerfFixture(const PropertiesStorageStrategyPerfFixture&) = delete;
        PropertiesStorageStrategyPerfFixture(PropertiesStorageStrategyPerfFixture&&) = delete;
        auto operator=(const PropertiesStorageStrategyPerfFixture&) -> PropertiesStorageStrategyPerfFixture& = delete;
        auto operator=(PropertiesStorageStrategyPerfFixture&&) -> PropertiesStorageStrategyPerfFixture& = delete;

        [[nodiscard]] auto GetRegistrar() const -> ptr<const PropertyRegistrar> { return &_registrar; }

        [[nodiscard]] auto GetProto() const -> ptr<const Properties> { return &_proto; }

        [[nodiscard]] auto GetPackedSource() -> Properties& { return _packedSource; }

        [[nodiscard]] auto GetFullSource() -> Properties& { return _fullSource; }

        [[nodiscard]] auto HasProbeIntProp() const -> bool { return static_cast<bool>(_probeIntProp); }

        [[nodiscard]] auto HasProbeStringProp() const -> bool { return static_cast<bool>(_probeStringProp); }

        [[nodiscard]] auto GetProbeIntProp() const -> ptr<const Property>
        {
            FO_VERIFY_AND_THROW(_probeIntProp, "Probe int property not registered");
            return _probeIntProp;
        }

        [[nodiscard]] auto GetProbeStringProp() const -> ptr<const Property>
        {
            FO_VERIFY_AND_THROW(_probeStringProp, "Probe string property not registered");
            return _probeStringProp;
        }

        [[nodiscard]] auto GetOverrideCount() const -> size_t { return _overrideProps.size(); }

        [[nodiscard]] auto GetPackedPublicChunks() const -> const vector<vector<uint8_t>>& { return _packedPublicChunks; }

        [[nodiscard]] auto GetFullPublicChunks() const -> const vector<vector<uint8_t>>& { return _fullPublicChunks; }

        [[nodiscard]] auto GetPackedAllData() const -> const vector<uint8_t>& { return _packedAllData; }

        [[nodiscard]] auto GetFullAllData() const -> const vector<uint8_t>& { return _fullAllData; }

        [[nodiscard]] auto GetPackedPublicBytes() const -> size_t { return _packedPublicBytes; }

        [[nodiscard]] auto GetFullPublicBytes() const -> size_t { return _fullPublicBytes; }

        auto DiagnoseTextSerializationFailure(const Properties& props) -> string
        {
            for (size_t i {1}; i < _registrar.GetPropertiesCount(); i++) {
                auto prop {_registrar.GetPropertyByIndex(numeric_cast<int32_t>(i))};

                if (prop->IsDisabled() || !prop->IsPersistent()) {
                    continue;
                }

                try {
                    string text {PropertiesSerializer::SavePropertyToText(&props, prop.get(), _hashes, _resolver)};
                    static_cast<void>(text);
                }
                catch (const std::exception& ex) {
                    return strex("{} ({})", prop->GetName(), ex.what()).str();
                }
            }

            return {};
        }

        void ApplyOverrides(Properties& props) const
        {
            for (const auto& spec : _overrideProps) {
                SetOverrideValue(props, spec);
            }
        }

        auto TryBuildTextData(const Properties& props, map<string, string>& text_data, size_t& text_chars, string& error) -> bool
        {
            try {
                text_data = props.SaveToText(nullptr);
                text_chars = 0;

                for (const auto& [name, value] : text_data) {
                    text_chars += name.size();
                    text_chars += value.size();
                }

                error.clear();
                return true;
            }
            catch (const std::exception& ex) {
                error = ex.what();
                return false;
            }
        }

    private:
        static auto CalcTotalBytes(const vector<vector<uint8_t>>& chunks) -> size_t
        {
            size_t total {0};

            for (const auto& chunk : chunks) {
                total += chunk.size();
            }

            return total;
        }

        auto RegisterProperty(PerfPropertyKind kind, int index) -> ptr<const Property>
        {
            string prop_name {};

            switch (kind) {
            case PerfPropertyKind::PublicInt:
                prop_name = strex("PublicValue{}", index);
                return _registrar.RegisterProperty({"Common", "int32", prop_name, "Mutable", "Persistent", "PublicSync"});
            case PerfPropertyKind::PublicString:
                prop_name = strex("PublicName{}", index);
                return _registrar.RegisterProperty({"Common", "string", prop_name, "Mutable", "Persistent", "PublicSync"});
            case PerfPropertyKind::OwnerBool:
                prop_name = strex("OwnerFlag{}", index);
                return _registrar.RegisterProperty({"Common", "bool", prop_name, "Mutable", "Persistent", "OwnerSync"});
            case PerfPropertyKind::PublicFloat:
                prop_name = strex("PublicRatio{}", index);
                return _registrar.RegisterProperty({"Common", "float32", prop_name, "Mutable", "Persistent", "PublicSync"});
            case PerfPropertyKind::LocalInt:
                prop_name = strex("LocalMarker{}", index);
                return _registrar.RegisterProperty({"Common", "int32", prop_name, "Mutable", "Persistent", "NoSync"});
            }

            throw std::runtime_error("Unknown perf property kind");
        }

        static void SetProtoValue(Properties& props, const PerfPropertySpec& spec)
        {
            auto prop {GetSpecProp(spec)};

            switch (spec.Kind) {
            case PerfPropertyKind::PublicInt:
                props.SetValue<int32_t>(prop, numeric_cast<int32_t>(spec.Index * 2));
                break;
            case PerfPropertyKind::PublicString:
                props.SetValue<string>(prop, strex("proto-{}-squad", spec.Index));
                break;
            case PerfPropertyKind::OwnerBool:
                props.SetValue<bool>(prop, spec.Index % 2 == 0);
                break;
            case PerfPropertyKind::PublicFloat:
                props.SetValue<float32_t>(prop, static_cast<float32_t>(spec.Index) * 0.25f);
                break;
            case PerfPropertyKind::LocalInt:
                props.SetValue<int32_t>(prop, numeric_cast<int32_t>(spec.Index % 100));
                break;
            }
        }

        static void SetOverrideValue(Properties& props, const PerfPropertySpec& spec)
        {
            auto prop {GetSpecProp(spec)};

            switch (spec.Kind) {
            case PerfPropertyKind::PublicInt:
                props.SetValue<int32_t>(prop, numeric_cast<int32_t>(1000 + spec.Index * 3));
                break;
            case PerfPropertyKind::PublicString:
                props.SetValue<string>(prop, strex("override-{}-payload", spec.Index));
                break;
            case PerfPropertyKind::OwnerBool:
                props.SetValue<bool>(prop, spec.Index % 3 == 0);
                break;
            case PerfPropertyKind::PublicFloat:
                props.SetValue<float32_t>(prop, 10.0f + static_cast<float32_t>(spec.Index) * 0.5f);
                break;
            case PerfPropertyKind::LocalInt:
                props.SetValue<int32_t>(prop, numeric_cast<int32_t>((spec.Index * 7) % 300));
                break;
            }
        }

        static auto GetSpecProp(const PerfPropertySpec& spec) -> ptr<const Property>
        {
            FO_VERIFY_AND_THROW(spec.Prop, "Perf property spec has no property");
            return spec.Prop;
        }

        hash_storage _hashes {};
        TestNameResolver _resolver {};
        PropertyRegistrar _registrar;
        vector<PerfPropertySpec> _props {};
        vector<PerfPropertySpec> _overrideProps {};
        nptr<const Property> _probeIntProp {};
        nptr<const Property> _probeStringProp {};
        Properties _proto;
        Properties _packedSource;
        Properties _fullSource;
        vector<vector<uint8_t>> _packedPublicChunks {};
        vector<vector<uint8_t>> _fullPublicChunks {};
        vector<uint8_t> _packedAllData {};
        vector<uint8_t> _fullAllData {};
        size_t _packedPublicBytes {};
        size_t _fullPublicBytes {};
    };

    class PropertiesComplexStrategyPerfFixture
    {
    public:
        PropertiesComplexStrategyPerfFixture() :
            _registrar("PerfComplexStorageEntity", EngineSideKind::ServerSide, &_hashes, &_resolver),
            _patrolWaypointsProp(_registrar.RegisterProperty({"Common", "int32=>Waypoint[]", "PatrolWaypoints", "Mutable", "Persistent", "PublicSync"})),
            _modeSetsProp(_registrar.RegisterProperty({"Common", "string=>Mode[]", "ModeSets", "Mutable", "Persistent", "PublicSync"})),
            _proto(&_registrar),
            _packedSource(&_registrar, &_proto),
            _fullSource(&_registrar)
        {
            _patrolProtoText = MakePatrolValue(1, 2);
            _patrolOverrideTextA = MakePatrolValue(10, 20);
            _patrolOverrideTextB = MakePatrolValue(30, 40);
            _modeProtoText = MakeModeSetsValue("primary", "reserve");
            _modeOverrideTextA = MakeModeSetsValue("alpha", "beta");
            _modeOverrideTextB = MakeModeSetsValue("gamma", "delta");

            _proto.SetValueAsAnyProps(_patrolWaypointsProp->GetRegIndex(), any_t {_patrolProtoText});
            _proto.SetValueAsAnyProps(_modeSetsProp->GetRegIndex(), any_t {_modeProtoText});

            _fullSource.CopyFrom(_proto);

            _packedSource.SetValueAsAnyProps(_patrolWaypointsProp->GetRegIndex(), any_t {_patrolOverrideTextA});
            _packedSource.SetValueAsAnyProps(_modeSetsProp->GetRegIndex(), any_t {_modeOverrideTextA});
            _fullSource.SetValueAsAnyProps(_patrolWaypointsProp->GetRegIndex(), any_t {_patrolOverrideTextA});
            _fullSource.SetValueAsAnyProps(_modeSetsProp->GetRegIndex(), any_t {_modeOverrideTextA});
        }

        PropertiesComplexStrategyPerfFixture(const PropertiesComplexStrategyPerfFixture&) = delete;
        PropertiesComplexStrategyPerfFixture(PropertiesComplexStrategyPerfFixture&&) = delete;
        auto operator=(const PropertiesComplexStrategyPerfFixture&) -> PropertiesComplexStrategyPerfFixture& = delete;
        auto operator=(PropertiesComplexStrategyPerfFixture&&) -> PropertiesComplexStrategyPerfFixture& = delete;

        [[nodiscard]] auto GetRegistrar() const -> ptr<const PropertyRegistrar> { return &_registrar; }

        [[nodiscard]] auto GetHashes() -> hash_storage& { return _hashes; }

        [[nodiscard]] auto GetResolver() -> TestNameResolver& { return _resolver; }

        [[nodiscard]] auto GetProto() const -> ptr<const Properties> { return &_proto; }

        [[nodiscard]] auto GetPackedSource() -> Properties& { return _packedSource; }

        [[nodiscard]] auto GetFullSource() -> Properties& { return _fullSource; }

        [[nodiscard]] auto GetPatrolWaypointsProp() const -> ptr<const Property>
        {
            FO_VERIFY_AND_THROW(_patrolWaypointsProp, "Patrol waypoints property not registered");
            return _patrolWaypointsProp;
        }

        [[nodiscard]] auto GetModeSetsProp() const -> ptr<const Property>
        {
            FO_VERIFY_AND_THROW(_modeSetsProp, "Mode sets property not registered");
            return _modeSetsProp;
        }

        [[nodiscard]] auto GetPatrolOverrideTextA() const -> const string& { return _patrolOverrideTextA; }

        [[nodiscard]] auto GetPatrolOverrideTextB() const -> const string& { return _patrolOverrideTextB; }

        [[nodiscard]] auto GetModeOverrideTextA() const -> const string& { return _modeOverrideTextA; }

        [[nodiscard]] auto GetModeOverrideTextB() const -> const string& { return _modeOverrideTextB; }

    private:
        static auto MakePatrolValue(int first_base, int second_base) -> string
        {
            AnyData::Array first_path {};

            AnyData::Array first_a {};
            first_a.EmplaceBack(int64_t {first_base});
            first_a.EmplaceBack(float64_t {0.5});
            first_a.EmplaceBack(true);
            first_path.EmplaceBack(AnyData::Value {std::move(first_a)});

            AnyData::Array first_b {};
            first_b.EmplaceBack(int64_t {first_base + 1});
            first_b.EmplaceBack(float64_t {1.25});
            first_b.EmplaceBack(false);
            first_path.EmplaceBack(AnyData::Value {std::move(first_b)});

            AnyData::Array second_path {};

            AnyData::Array second_a {};
            second_a.EmplaceBack(int64_t {second_base});
            second_a.EmplaceBack(float64_t {2.5});
            second_a.EmplaceBack(true);
            second_path.EmplaceBack(AnyData::Value {std::move(second_a)});

            AnyData::Dict patrols {};
            patrols.Emplace("1", AnyData::Value {std::move(first_path)});
            patrols.Emplace("2", AnyData::Value {std::move(second_path)});

            return AnyData::ValueToString(AnyData::Value {std::move(patrols)});
        }

        static auto MakeModeSetsValue(string_view primary_name, string_view reserve_name) -> string
        {
            AnyData::Array primary_modes {};
            primary_modes.EmplaceBack(string {"ModeA"});
            primary_modes.EmplaceBack(string {"ModeB"});

            AnyData::Array reserve_modes {};
            reserve_modes.EmplaceBack(string {"ModeB"});
            reserve_modes.EmplaceBack(string {"ModeA"});

            AnyData::Dict mode_sets {};
            mode_sets.Emplace(string {primary_name}, AnyData::Value {std::move(primary_modes)});
            mode_sets.Emplace(string {reserve_name}, AnyData::Value {std::move(reserve_modes)});

            return AnyData::ValueToString(AnyData::Value {std::move(mode_sets)});
        }

        hash_storage _hashes {};
        TestNameResolver _resolver {};
        PropertyRegistrar _registrar;
        nptr<const Property> _patrolWaypointsProp {};
        nptr<const Property> _modeSetsProp {};
        string _patrolProtoText {};
        string _patrolOverrideTextA {};
        string _patrolOverrideTextB {};
        string _modeProtoText {};
        string _modeOverrideTextA {};
        string _modeOverrideTextB {};
        Properties _proto;
        Properties _packedSource;
        Properties _fullSource;
    };

    class PropertiesPerfFixture
    {
    public:
        PropertiesPerfFixture() :
            _registrar("PerfEntity", EngineSideKind::ServerSide, &_hashes, &_resolver),
            _publicIntProps {RegisterPublicIntProperties(_registrar)},
            _publicStringProps {RegisterPublicStringProperties(_registrar)},
            _ownerBoolProps {RegisterOwnerBoolProperties(_registrar)},
            _proto(&_registrar),
            _full(&_registrar),
            _derivedSource(&_registrar, &_proto)
        {
            for (size_t i {0}; i < _publicIntProps.size(); i++) {
                _proto.SetValue<int32_t>(_publicIntProps[i], numeric_cast<int32_t>(i));
                _full.SetValue<int32_t>(_publicIntProps[i], numeric_cast<int32_t>(i * 3 + 1));
            }

            for (size_t i {0}; i < _publicStringProps.size(); i++) {
                string proto_value {"proto-"};
                proto_value += std::to_string(i).c_str();
                string full_value {"full-"};
                full_value += std::to_string(i).c_str();
                _proto.SetValue<string>(_publicStringProps[i], proto_value);
                _full.SetValue<string>(_publicStringProps[i], full_value);
            }

            for (size_t i {0}; i < _ownerBoolProps.size(); i++) {
                _proto.SetValue<bool>(_ownerBoolProps[i], false);
                _full.SetValue<bool>(_ownerBoolProps[i], i % 2 == 0);
            }

            for (size_t i {0}; i < _publicIntProps.size(); i++) {
                _derivedSource.SetValue<int32_t>(_publicIntProps[i], numeric_cast<int32_t>(100 + i));
            }

            for (size_t i {0}; i < _publicStringProps.size(); i++) {
                string override_value {"derived-"};
                override_value += std::to_string(i).c_str();
                _derivedSource.SetValue<string>(_publicStringProps[i], override_value);
            }

            for (size_t i {0}; i < _ownerBoolProps.size(); i++) {
                _derivedSource.SetValue<bool>(_ownerBoolProps[i], i % 3 == 0);
            }

            auto derived_public_data {_derivedSource.StoreData(false)};
            _derivedPublicChunks = MakeOwnedStoreData(derived_public_data);

            (void)_full.StoreData(false);

            set<hstring> str_hashes {};
            _full.StoreAllData(_fullAllData, str_hashes);
            _derivedSource.StoreAllData(_derivedAllData, str_hashes);
        }

        PropertiesPerfFixture(const PropertiesPerfFixture&) = delete;
        PropertiesPerfFixture(PropertiesPerfFixture&&) = delete;
        auto operator=(const PropertiesPerfFixture&) -> PropertiesPerfFixture& = delete;
        auto operator=(PropertiesPerfFixture&&) -> PropertiesPerfFixture& = delete;

        [[nodiscard]] auto GetRegistrar() const -> ptr<const PropertyRegistrar> { return &_registrar; }

        [[nodiscard]] auto GetProto() const -> ptr<const Properties> { return &_proto; }

        [[nodiscard]] auto GetFull() -> Properties& { return _full; }

        [[nodiscard]] auto GetDerivedSource() -> Properties& { return _derivedSource; }

        [[nodiscard]] auto GetPublicIntProps() const -> const vector<ptr<const Property>>& { return _publicIntProps; }

        [[nodiscard]] auto GetPublicStringProps() const -> const vector<ptr<const Property>>& { return _publicStringProps; }

        [[nodiscard]] auto GetDerivedPublicChunks() const -> const vector<vector<uint8_t>>& { return _derivedPublicChunks; }

        [[nodiscard]] auto GetFullAllData() const -> const vector<uint8_t>& { return _fullAllData; }

        [[nodiscard]] auto GetDerivedAllData() const -> const vector<uint8_t>& { return _derivedAllData; }

    private:
        static auto RegisterPublicIntProperties(PropertyRegistrar& registrar) -> vector<ptr<const Property>>
        {
            vector<ptr<const Property>> result {};
            result.reserve(48);

            for (size_t i {0}; i < 48; i++) {
                string prop_name {"Value"};
                prop_name += std::to_string(i).c_str();
                array<string_view, 6> tokens {"Common", "int32", prop_name, "Mutable", "Persistent", "PublicSync"};
                result.emplace_back(registrar.RegisterProperty(tokens));
            }

            return result;
        }

        static auto RegisterPublicStringProperties(PropertyRegistrar& registrar) -> vector<ptr<const Property>>
        {
            vector<ptr<const Property>> result {};
            result.reserve(12);

            for (size_t i {0}; i < 12; i++) {
                string prop_name {"Name"};
                prop_name += std::to_string(i).c_str();
                array<string_view, 6> tokens {"Common", "string", prop_name, "Mutable", "Persistent", "PublicSync"};
                result.emplace_back(registrar.RegisterProperty(tokens));
            }

            return result;
        }

        static auto RegisterOwnerBoolProperties(PropertyRegistrar& registrar) -> vector<ptr<const Property>>
        {
            vector<ptr<const Property>> result {};
            result.reserve(8);

            for (size_t i {0}; i < 8; i++) {
                string prop_name {"OwnerFlag"};
                prop_name += std::to_string(i).c_str();
                array<string_view, 6> tokens {"Common", "bool", prop_name, "Mutable", "Persistent", "OwnerSync"};
                result.emplace_back(registrar.RegisterProperty(tokens));
            }

            return result;
        }

        hash_storage _hashes {};
        TestNameResolver _resolver {};
        PropertyRegistrar _registrar;
        vector<ptr<const Property>> _publicIntProps {};
        vector<ptr<const Property>> _publicStringProps {};
        vector<ptr<const Property>> _ownerBoolProps {};
        Properties _proto;
        Properties _full;
        Properties _derivedSource;
        vector<vector<uint8_t>> _derivedPublicChunks {};
        vector<uint8_t> _fullAllData {};
        vector<uint8_t> _derivedAllData {};
    };

    class PropertiesDictPerfFixture
    {
    public:
        PropertiesDictPerfFixture() :
            _registrar("PerfDictEntity", EngineSideKind::ServerSide, &_hashes, &_resolver),
            _floatLabelsProp(_registrar.RegisterProperty({"Common", "float32=>string", "Labels", "Mutable", "Persistent", "PublicSync"})),
            _patrolWaypointsProp(_registrar.RegisterProperty({"Common", "int32=>Waypoint[]", "PatrolWaypoints", "Mutable", "Persistent", "PublicSync"})),
            _modeSetsProp(_registrar.RegisterProperty({"Common", "string=>Mode[]", "ModeSets", "Mutable", "Persistent", "PublicSync"})),
            _source(&_registrar),
            _patrolOnlySource(&_registrar)
        {
            auto labels_value {[]() {
                AnyData::Dict labels {};
                labels.Emplace("-0.5", string {"low"});
                labels.Emplace("1.25", string {"high tide"});
                labels.Emplace("3.75", string {"fallback route"});
                return AnyData::Value {std::move(labels)};
            }()};

            auto patrol_value {[]() {
                AnyData::Array first_path {};

                AnyData::Array first_path_point_a {};
                first_path_point_a.EmplaceBack(int64_t {1});
                first_path_point_a.EmplaceBack(float64_t {0.5});
                first_path_point_a.EmplaceBack(true);
                first_path.EmplaceBack(AnyData::Value {std::move(first_path_point_a)});

                AnyData::Array first_path_point_b {};
                first_path_point_b.EmplaceBack(int64_t {2});
                first_path_point_b.EmplaceBack(float64_t {1.25});
                first_path_point_b.EmplaceBack(false);
                first_path.EmplaceBack(AnyData::Value {std::move(first_path_point_b)});

                AnyData::Array second_path {};

                AnyData::Array second_path_point_a {};
                second_path_point_a.EmplaceBack(int64_t {7});
                second_path_point_a.EmplaceBack(float64_t {4.75});
                second_path_point_a.EmplaceBack(true);
                second_path.EmplaceBack(AnyData::Value {std::move(second_path_point_a)});

                AnyData::Array second_path_point_b {};
                second_path_point_b.EmplaceBack(int64_t {8});
                second_path_point_b.EmplaceBack(float64_t {9.5});
                second_path_point_b.EmplaceBack(false);
                second_path.EmplaceBack(AnyData::Value {std::move(second_path_point_b)});

                AnyData::Dict patrols {};
                patrols.Emplace("1", AnyData::Value {std::move(first_path)});
                patrols.Emplace("2", AnyData::Value {std::move(second_path)});
                return AnyData::Value {std::move(patrols)};
            }()};

            auto mode_sets_value {[]() {
                AnyData::Array primary_modes {};
                primary_modes.EmplaceBack(string {"ModeA"});
                primary_modes.EmplaceBack(string {"ModeB"});

                AnyData::Array reserve_modes {};
                reserve_modes.EmplaceBack(string {"ModeB"});
                reserve_modes.EmplaceBack(string {"ModeA"});

                AnyData::Dict mode_sets {};
                mode_sets.Emplace("primary", AnyData::Value {std::move(primary_modes)});
                mode_sets.Emplace("reserve squad", AnyData::Value {std::move(reserve_modes)});
                return AnyData::Value {std::move(mode_sets)};
            }()};

            _source.SetValueAsAnyProps(_floatLabelsProp->GetRegIndex(), any_t {AnyData::ValueToString(labels_value)});
            _source.SetValueAsAnyProps(_patrolWaypointsProp->GetRegIndex(), any_t {AnyData::ValueToString(patrol_value)});
            _source.SetValueAsAnyProps(_modeSetsProp->GetRegIndex(), any_t {AnyData::ValueToString(mode_sets_value)});

            _patrolOnlySource.SetValueAsAnyProps(_patrolWaypointsProp->GetRegIndex(), any_t {AnyData::ValueToString(patrol_value)});

            _textData = _source.SaveToText(nullptr);
            _patrolWaypointsValue.emplace(PropertiesSerializer::SavePropertyToValue(&_source, GetPatrolWaypointsProp(), _hashes, _resolver));
        }

        PropertiesDictPerfFixture(const PropertiesDictPerfFixture&) = delete;
        PropertiesDictPerfFixture(PropertiesDictPerfFixture&&) = delete;
        auto operator=(const PropertiesDictPerfFixture&) -> PropertiesDictPerfFixture& = delete;
        auto operator=(PropertiesDictPerfFixture&&) -> PropertiesDictPerfFixture& = delete;

        [[nodiscard]] auto GetRegistrar() const -> ptr<const PropertyRegistrar> { return &_registrar; }

        [[nodiscard]] auto GetHashes() -> hash_storage& { return _hashes; }

        [[nodiscard]] auto GetResolver() -> TestNameResolver& { return _resolver; }

        [[nodiscard]] auto GetSource() -> Properties& { return _source; }

        [[nodiscard]] auto GetPatrolOnlySource() -> Properties& { return _patrolOnlySource; }

        [[nodiscard]] auto GetTextData() const -> const map<string, string>& { return _textData; }

        [[nodiscard]] auto GetFloatLabelsProp() const -> ptr<const Property>
        {
            FO_VERIFY_AND_THROW(_floatLabelsProp, "Float labels property not registered");
            return _floatLabelsProp;
        }

        [[nodiscard]] auto GetPatrolWaypointsProp() const -> ptr<const Property>
        {
            FO_VERIFY_AND_THROW(_patrolWaypointsProp, "Patrol waypoints property not registered");
            return _patrolWaypointsProp;
        }

        [[nodiscard]] auto GetModeSetsProp() const -> ptr<const Property>
        {
            FO_VERIFY_AND_THROW(_modeSetsProp, "Mode sets property not registered");
            return _modeSetsProp;
        }

        [[nodiscard]] auto GetPatrolWaypointsValue() const -> ptr<const AnyData::Value>
        {
            FO_VERIFY_AND_THROW(_patrolWaypointsValue.has_value(), "Patrol waypoints value not computed");
            return &*_patrolWaypointsValue;
        }

    private:
        hash_storage _hashes {};
        TestNameResolver _resolver {};
        PropertyRegistrar _registrar;
        nptr<const Property> _floatLabelsProp {};
        nptr<const Property> _patrolWaypointsProp {};
        nptr<const Property> _modeSetsProp {};
        Properties _source;
        Properties _patrolOnlySource;
        map<string, string> _textData {};
        optional<AnyData::Value> _patrolWaypointsValue {};
    };

    class PropertiesDictTwoFieldFixture
    {
    public:
        PropertiesDictTwoFieldFixture() :
            _registrar("PerfDictEntity", EngineSideKind::ServerSide, &_hashes, &_resolver),
            _floatLabelsProp(_registrar.RegisterProperty({"Common", "float32=>string", "Labels", "Mutable", "Persistent", "PublicSync"})),
            _patrolWaypointsProp(_registrar.RegisterProperty({"Common", "int32=>PerfWaypoint[]", "PatrolWaypoints", "Mutable", "Persistent", "PublicSync"})),
            _modeSetsProp(_registrar.RegisterProperty({"Common", "string=>Mode[]", "ModeSets", "Mutable", "Persistent", "PublicSync"})),
            _source(&_registrar),
            _patrolOnlySource(&_registrar)
        {
            auto labels_value {[]() {
                AnyData::Dict labels {};
                labels.Emplace("-0.5", string {"low"});
                labels.Emplace("1.25", string {"high tide"});
                labels.Emplace("3.75", string {"fallback route"});
                return AnyData::Value {std::move(labels)};
            }()};

            auto patrol_value {[]() {
                AnyData::Array first_path {};

                AnyData::Array first_path_point_a {};
                first_path_point_a.EmplaceBack(int64_t {1});
                first_path_point_a.EmplaceBack(float64_t {0.5});
                first_path.EmplaceBack(AnyData::Value {std::move(first_path_point_a)});

                AnyData::Array first_path_point_b {};
                first_path_point_b.EmplaceBack(int64_t {2});
                first_path_point_b.EmplaceBack(float64_t {1.25});
                first_path.EmplaceBack(AnyData::Value {std::move(first_path_point_b)});

                AnyData::Array second_path {};

                AnyData::Array second_path_point_a {};
                second_path_point_a.EmplaceBack(int64_t {7});
                second_path_point_a.EmplaceBack(float64_t {4.75});
                second_path.EmplaceBack(AnyData::Value {std::move(second_path_point_a)});

                AnyData::Array second_path_point_b {};
                second_path_point_b.EmplaceBack(int64_t {8});
                second_path_point_b.EmplaceBack(float64_t {9.5});
                second_path.EmplaceBack(AnyData::Value {std::move(second_path_point_b)});

                AnyData::Dict patrols {};
                patrols.Emplace("1", AnyData::Value {std::move(first_path)});
                patrols.Emplace("2", AnyData::Value {std::move(second_path)});
                return AnyData::Value {std::move(patrols)};
            }()};

            auto mode_sets_value {[]() {
                AnyData::Array primary_modes {};
                primary_modes.EmplaceBack(string {"ModeA"});
                primary_modes.EmplaceBack(string {"ModeB"});

                AnyData::Array reserve_modes {};
                reserve_modes.EmplaceBack(string {"ModeB"});
                reserve_modes.EmplaceBack(string {"ModeA"});

                AnyData::Dict mode_sets {};
                mode_sets.Emplace("primary", AnyData::Value {std::move(primary_modes)});
                mode_sets.Emplace("reserve squad", AnyData::Value {std::move(reserve_modes)});
                return AnyData::Value {std::move(mode_sets)};
            }()};

            _expectedPatrolWaypointsValue.emplace(patrol_value.Copy());
            _source.SetValueAsAnyProps(_floatLabelsProp->GetRegIndex(), any_t {AnyData::ValueToString(labels_value)});
            _source.SetValueAsAnyProps(_patrolWaypointsProp->GetRegIndex(), any_t {AnyData::ValueToString(patrol_value)});
            _source.SetValueAsAnyProps(_modeSetsProp->GetRegIndex(), any_t {AnyData::ValueToString(mode_sets_value)});

            _patrolOnlySource.SetValueAsAnyProps(_patrolWaypointsProp->GetRegIndex(), any_t {AnyData::ValueToString(patrol_value)});

            _textData = _source.SaveToText(nullptr);
            _patrolWaypointsValue.emplace(PropertiesSerializer::SavePropertyToValue(&_source, GetPatrolWaypointsProp(), _hashes, _resolver));
        }

        PropertiesDictTwoFieldFixture(const PropertiesDictTwoFieldFixture&) = delete;
        PropertiesDictTwoFieldFixture(PropertiesDictTwoFieldFixture&&) = delete;
        auto operator=(const PropertiesDictTwoFieldFixture&) -> PropertiesDictTwoFieldFixture& = delete;
        auto operator=(PropertiesDictTwoFieldFixture&&) -> PropertiesDictTwoFieldFixture& = delete;

        [[nodiscard]] auto GetRegistrar() const -> ptr<const PropertyRegistrar> { return &_registrar; }

        [[nodiscard]] auto GetHashes() -> hash_storage& { return _hashes; }

        [[nodiscard]] auto GetResolver() -> TestNameResolver& { return _resolver; }

        [[nodiscard]] auto GetSource() -> Properties& { return _source; }

        [[nodiscard]] auto GetPatrolOnlySource() -> Properties& { return _patrolOnlySource; }

        [[nodiscard]] auto GetTextData() const -> const map<string, string>& { return _textData; }

        [[nodiscard]] auto GetFloatLabelsProp() const -> ptr<const Property>
        {
            FO_VERIFY_AND_THROW(_floatLabelsProp, "Float labels property not registered");
            return _floatLabelsProp;
        }

        [[nodiscard]] auto GetPatrolWaypointsProp() const -> ptr<const Property>
        {
            FO_VERIFY_AND_THROW(_patrolWaypointsProp, "Patrol waypoints property not registered");
            return _patrolWaypointsProp;
        }

        [[nodiscard]] auto GetModeSetsProp() const -> ptr<const Property>
        {
            FO_VERIFY_AND_THROW(_modeSetsProp, "Mode sets property not registered");
            return _modeSetsProp;
        }

        [[nodiscard]] auto GetPatrolWaypointsValue() const -> ptr<const AnyData::Value>
        {
            FO_VERIFY_AND_THROW(_patrolWaypointsValue.has_value(), "Patrol waypoints value not computed");
            return &*_patrolWaypointsValue;
        }

        [[nodiscard]] auto GetExpectedPatrolWaypointsValue() const -> ptr<const AnyData::Value>
        {
            FO_VERIFY_AND_THROW(_expectedPatrolWaypointsValue.has_value(), "Expected patrol waypoints value not set");
            return &*_expectedPatrolWaypointsValue;
        }

    private:
        hash_storage _hashes {};
        TestNameResolver _resolver {};
        PropertyRegistrar _registrar;
        nptr<const Property> _floatLabelsProp {};
        nptr<const Property> _patrolWaypointsProp {};
        nptr<const Property> _modeSetsProp {};
        Properties _source;
        Properties _patrolOnlySource;
        map<string, string> _textData {};
        optional<AnyData::Value> _patrolWaypointsValue {};
        optional<AnyData::Value> _expectedPatrolWaypointsValue {};
    };
}

TEST_CASE("PropertiesOverlay")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"TestEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto value_prop {registrar.RegisterProperty({"Common", "int32", "Value", "Mutable", "Persistent", "PublicSync"})};
    auto flag_prop {registrar.RegisterProperty({"Common", "bool", "Flag", "Mutable", "Persistent", "PublicSync"})};
    auto name_prop {registrar.RegisterProperty({"Common", "string", "Name", "Mutable", "Persistent", "PublicSync"})};

    Properties proto {&registrar};
    proto.SetValue<int32_t>(value_prop, 10);
    proto.SetValue<bool>(flag_prop, true);
    proto.SetValue<string>(name_prop, "proto-name");

    SECTION("ReadsInheritedValuesAndDropsMatchingOverride")
    {
        Properties props {&registrar, &proto};

        CHECK(props.HasBaseProperties());
        CHECK(props.GetValue<int32_t>(value_prop) == 10);
        CHECK(props.GetValue<bool>(flag_prop));
        CHECK(props.GetValue<string>(name_prop) == "proto-name");

        props.SetValue<int32_t>(value_prop, 25);
        CHECK(props.GetValue<int32_t>(value_prop) == 25);
        CHECK(proto.GetValue<int32_t>(value_prop) == 10);

        props.SetValue<int32_t>(value_prop, 10);
        CHECK(props.GetValue<int32_t>(value_prop) == 10);

        props.SetValue<string>(name_prop, "proto-name");
        CHECK(props.GetValue<string>(name_prop) == "proto-name");
        CHECK(props.SaveToText(nptr<const Properties>(&proto)).empty());
    }

    SECTION("StoresAndRestoresSparseOverrides")
    {
        Properties props {&registrar, &proto};
        props.SetValue<int32_t>(value_prop, 42);
        props.SetValue<bool>(flag_prop, false);
        props.SetValue<string>(name_prop, "");

        auto diff {props.SaveToText(nptr<const Properties>(&proto))};
        CHECK(diff.contains("Value"));
        CHECK(diff.contains("Flag"));
        CHECK(diff.contains("Name"));

        auto stored_data {props.StoreData(false)};
        auto owned_chunks {MakeOwnedStoreData(stored_data)};

        Properties restored {&registrar, &proto};
        restored.RestoreData(owned_chunks);

        CHECK(restored.GetValue<int32_t>(value_prop) == 42);
        CHECK_FALSE(restored.GetValue<bool>(flag_prop));
        CHECK(restored.GetValue<string>(name_prop).empty());

        auto copied {props.Copy()};
        CHECK(copied.HasBaseProperties());
        CHECK(copied.GetValue<int32_t>(value_prop) == 42);
        CHECK_FALSE(copied.GetValue<bool>(flag_prop));
        CHECK(copied.GetValue<string>(name_prop).empty());

        Properties snapshot {&registrar};
        snapshot.CopyFrom(props);
        snapshot.CopyFrom(props);
        CHECK(snapshot.GetValue<int32_t>(value_prop) == 42);
        CHECK_FALSE(snapshot.GetValue<bool>(flag_prop));
        CHECK(snapshot.GetValue<string>(name_prop).empty());

        props.SetValue<string>(name_prop, "mutated-source");
        CHECK(snapshot.GetValue<string>(name_prop).empty());
    }

    SECTION("CopyFromFullSourceBuildsCanonicalDerivedOverlay")
    {
        Properties source {&registrar};
        source.SetValue<int32_t>(value_prop, 42);
        source.SetValue<bool>(flag_prop, true);
        source.SetValue<string>(name_prop, "full-name");

        Properties derived {&registrar, &proto};
        derived.CopyFrom(source);
        derived.CopyFrom(source);

        CHECK(derived.GetValue<int32_t>(value_prop) == 42);
        CHECK(derived.GetValue<bool>(flag_prop));
        CHECK(derived.GetValue<string>(name_prop) == "full-name");

        vector<uint8_t> all_data {};
        set<hstring> str_hashes {};
        derived.StoreAllData(all_data, str_hashes);

        data_reader reader {all_data};
        CHECK(reader.read<uint32_t>() == registrar.GetWholeDataSize());
        CHECK(reader.read<bool>());
        CHECK(reader.read<uint32_t>() == 2);
    }

    SECTION("StoreAllDataUsesOverlayBaseBackedData")
    {
        Properties props {&registrar, &proto};
        props.SetValue<int32_t>(value_prop, 77);
        props.SetValue<bool>(flag_prop, false);
        props.SetValue<string>(name_prop, "override-name");

        vector<uint8_t> all_data {};
        set<hstring> str_hashes {};
        props.StoreAllData(all_data, str_hashes);

        data_reader reader {all_data};
        CHECK(reader.read<uint32_t>() == registrar.GetWholeDataSize());
        CHECK(reader.read<bool>());

        CHECK(reader.read<uint32_t>() == 3);

        auto expected_size {sizeof(uint32_t) + sizeof(bool) + sizeof(uint32_t) + 3 * (sizeof(uint16_t) + sizeof(uint32_t)) + props.GetRawData(value_prop).size() + props.GetRawData(flag_prop).size() + props.GetRawData(name_prop).size()};
        CHECK(all_data.size() == expected_size);

        Properties restored {&registrar, &proto};
        restored.RestoreAllData(all_data);

        CHECK(restored.GetValue<int32_t>(value_prop) == 77);
        CHECK_FALSE(restored.GetValue<bool>(flag_prop));
        CHECK(restored.GetValue<string>(name_prop) == "override-name");
    }

    SECTION("RepeatedPlainWritesKeepCanonicalOverlayState")
    {
        Properties props {&registrar, &proto};

        props.SetValue<bool>(flag_prop, false);
        props.SetValue<bool>(flag_prop, false);
        props.SetValue<int32_t>(value_prop, 77);
        props.SetValue<int32_t>(value_prop, 77);

        vector<uint8_t> all_data {};
        set<hstring> str_hashes {};
        props.StoreAllData(all_data, str_hashes);

        data_reader reader {all_data};
        CHECK(reader.read<uint32_t>() == registrar.GetWholeDataSize());
        CHECK(reader.read<bool>());
        CHECK(reader.read<uint32_t>() == 2);

        props.SetValue<bool>(flag_prop, true);
        props.SetValue<bool>(flag_prop, true);
        props.SetValue<int32_t>(value_prop, 10);
        props.SetValue<int32_t>(value_prop, 10);

        props.StoreAllData(all_data, str_hashes);

        data_reader empty_reader {all_data};
        CHECK(empty_reader.read<uint32_t>() == registrar.GetWholeDataSize());
        CHECK(empty_reader.read<bool>());
        CHECK(empty_reader.read<uint32_t>() == 0);
        empty_reader.verify_end();
    }

    SECTION("RestoreAllDataRejectsMismatchedStorageMode")
    {
        vector<uint8_t> full_data {};
        set<hstring> str_hashes {};
        proto.StoreAllData(full_data, str_hashes);
        Properties derived {&registrar, &proto};
        CHECK_THROWS(derived.RestoreAllData(full_data));

        Properties derived_data {&registrar, &proto};
        derived_data.SetValue<int32_t>(value_prop, 55);

        vector<uint8_t> diff_data {};
        derived_data.StoreAllData(diff_data, str_hashes);

        Properties full_props {&registrar};
        CHECK_THROWS(full_props.RestoreAllData(diff_data));
    }
}

TEST_CASE("PropertiesRawDataCopy")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"RawCopyEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto value_prop {registrar.RegisterProperty({"Common", "uint16", "Value", "Mutable", "Persistent", "PublicSync"})};
    auto prefix_prop {registrar.RegisterProperty({"Common", "uint32", "Prefix", "Mutable", "Persistent", "PublicSync"})};
    auto short_array_prop {registrar.RegisterProperty({"Common", "int16[]", "ShortArray", "Mutable", "Persistent", "PublicSync"})};
    auto flag_prop {registrar.RegisterProperty({"Common", "bool", "Flag", "Mutable", "Persistent", "PublicSync"})};
    auto name_prop {registrar.RegisterProperty({"Common", "string", "Name", "Mutable", "Persistent", "PublicSync"})};

    Properties props {&registrar};
    string first_value {string(4096, 'A')};
    string second_value {string(8192, 'B')};

    SECTION("CopyOwnsStableBuffer")
    {
        props.SetValue<string>(name_prop, first_value);

        PropertyRawData copied_data {};
        props.CopyRawData(name_prop, copied_data);

        props.SetValue<string>(name_prop, second_value);

        REQUIRE(copied_data.GetSize() == first_value.size());
        auto copied_chars {copied_data.GetPtrAs<char>()};

        for (size_t i {0}; i < copied_data.GetSize(); i++) {
            CHECK(copied_chars[i] == 'A');
        }
    }

    SECTION("ConcurrentCopyDoesNotTear")
    {
        props.SetValue<string>(name_prop, first_value);
        Properties derived {&registrar, &props};
        bool use_overlay {GENERATE(false, true)};
        Properties& target {use_overlay ? derived : props};

        std::atomic_bool writer_done {false};
        bool torn_copy {false};
        thread writer {run_thread("PropertiesRawCopy", [&] {
            for (int32_t i {0}; i < 10000; i++) {
                target.SetValue<string>(name_prop, i % 2 == 0 ? first_value : second_value);
            }

            writer_done.store(true, std::memory_order_release);
        })};

        do {
            PropertyRawData copied_data {};
            target.CopyRawData(name_prop, copied_data);

            size_t copied_size {copied_data.GetSize()};
            bool is_first {copied_size == first_value.size()};
            bool is_second {copied_size == second_value.size()};

            if (!is_first && !is_second) {
                torn_copy = true;
                break;
            }

            char expected {is_first ? 'A' : 'B'};
            auto copied_chars {copied_data.GetPtrAs<char>()};

            for (size_t i {0}; i < copied_size; i++) {
                if (copied_chars[i] != expected) {
                    torn_copy = true;
                    break;
                }
            }

            if (torn_copy) {
                break;
            }
        } while (!writer_done.load(std::memory_order_acquire));

        writer.join();
        CHECK_FALSE(torn_copy);
    }

    SECTION("PassedRawDataCanBeMaterialized")
    {
        auto raw_value {MakeRawUInt16(0x1234)};

        PropertyRawData passed_data {};
        passed_data.Pass(raw_value);
        CHECK(passed_data.GetSize() == raw_value.size());

        passed_data.StoreIfPassed();
        raw_value[0] = 0;
        raw_value[1] = 0;

        CHECK(passed_data.GetAs<uint16_t>() == 0x1234);
    }

    SECTION("RawDataSizeAndOverlaySetRawDataPaths")
    {
        props.SetValue<uint16_t>(value_prop, 0x1234);
        props.SetValue<bool>(flag_prop, true);
        props.SetValue<string>(name_prop, "");

        Properties derived {&registrar, &props};
        auto string_bytes {[](string_view value) -> span<const uint8_t> { return {reinterpret_cast<const uint8_t*>(value.data()), value.size()}; }};

        CHECK(props.GetRawDataSize(value_prop) == sizeof(uint16_t));
        CHECK(props.GetRawDataSize(flag_prop) == sizeof(bool));
        CHECK(props.GetRawDataSize(name_prop) == 0);
        CHECK(derived.GetRawDataSize(value_prop) == sizeof(uint16_t));
        CHECK(derived.GetRawDataSize(name_prop) == 0);

        PropertyRawData fallback_name {};
        derived.CopyRawData(name_prop, fallback_name);
        CHECK(fallback_name.GetSize() == 0);

        auto same_value {MakeRawUInt16(0x1234)};
        derived.SetRawData(value_prop, same_value);
        CHECK(derived.GetValue<uint16_t>(value_prop) == 0x1234);

        bool same_flag_value {true};
        derived.SetRawData(flag_prop, {reinterpret_cast<const uint8_t*>(&same_flag_value), sizeof(same_flag_value)});
        CHECK(derived.GetValue<bool>(flag_prop));

        derived.SetRawData(name_prop, {});
        CHECK(derived.GetValue<string>(name_prop).empty());

        auto override_value {MakeRawUInt16(0x2222)};
        derived.SetRawData(value_prop, override_value);
        CHECK(derived.GetValue<uint16_t>(value_prop) == 0x2222);
        CHECK(derived.GetRawDataSize(value_prop) == sizeof(uint16_t));

        derived.SetRawData(value_prop, override_value);
        CHECK(derived.GetValue<uint16_t>(value_prop) == 0x2222);

        auto replacement_value {MakeRawUInt16(0x3333)};
        derived.SetRawData(value_prop, replacement_value);
        CHECK(derived.GetValue<uint16_t>(value_prop) == 0x3333);

        string overlay_name {"raw"};
        derived.SetRawData(name_prop, string_bytes(overlay_name));
        CHECK(derived.GetValue<string>(name_prop) == overlay_name);
        CHECK(derived.GetRawDataSize(name_prop) == overlay_name.size());

        PropertyRawData overlay_name_copy {};
        derived.CopyRawData(name_prop, overlay_name_copy);
        REQUIRE(overlay_name_copy.GetSize() == overlay_name.size());
        CHECK(string_view(overlay_name_copy.GetPtrAs<char>().get(), overlay_name_copy.GetSize()) == overlay_name);

        derived.SetRawData(name_prop, string_bytes(overlay_name));
        CHECK(derived.GetValue<string>(name_prop) == overlay_name);

        derived.SetRawData(name_prop, {});
        CHECK(derived.GetValue<string>(name_prop).empty());
        CHECK(derived.GetRawDataSize(name_prop) == 0);
    }

    SECTION("RawDataComparisonSupportsNaturallyAlignedOverlayPayloads")
    {
        vector<int16_t> values {1, 2, 3, 4};

        auto check_natural_layout {[&](const Properties& target) {
            auto prefix_raw_data {target.GetRawData(prefix_prop)};
            auto short_array_raw_data {target.GetRawData(short_array_prop)};

            REQUIRE(prefix_raw_data.size() == sizeof(uint32_t));
            REQUIRE(short_array_raw_data.size() == sizeof(int16_t) * values.size());
            CHECK(short_array_raw_data.data() == prefix_raw_data.data() + prefix_raw_data.size());
            CHECK(reinterpret_cast<uintptr_t>(short_array_raw_data.data()) % alignof(int16_t) == 0);
            CHECK(reinterpret_cast<uintptr_t>(short_array_raw_data.data()) % alignof(uint64_t) != 0);
            CHECK(target.GetValue<vector<int16_t>>(short_array_prop) == values);
        }};

        Properties derived {&registrar, &props};
        derived.SetValue<uint32_t>(prefix_prop, 0x1020304);
        derived.SetValue(short_array_prop, values);
        check_natural_layout(derived);

        // The 8-byte payload starts at a naturally aligned address that is not uint64-aligned
        derived.SetValue(short_array_prop, values);
        check_natural_layout(derived);

        vector<uint8_t> snapshot {};
        set<hstring> snapshot_hashes {};
        derived.StoreAllData(snapshot, snapshot_hashes);

        Properties restored {&registrar, &props};
        restored.RestoreAllData(snapshot);
        check_natural_layout(restored);

        derived.SetValue<string>(name_prop, string(300, 'x'));
        check_natural_layout(derived);

        Properties full_source {&registrar};
        full_source.SetValue<uint32_t>(prefix_prop, 0x1020304);
        full_source.SetValue(short_array_prop, values);

        Properties rebuilt {&registrar, &props};
        rebuilt.CopyFrom(full_source);
        check_natural_layout(rebuilt);
    }
}

TEST_CASE("PropertiesRestoreRejectsForeignMetadata")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"MetadataEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto value_prop {registrar.RegisterProperty({"Common", "int32", "Value", "Mutable", "Persistent", "PublicSync"})};
    auto name_prop {registrar.RegisterProperty({"Common", "string", "Name", "Mutable", "Persistent", "PublicSync"})};
    auto client_prop {registrar.RegisterProperty({"Client", "int32", "ClientValue", "Mutable"})};
    auto local_prop {registrar.RegisterProperty({"Server", "int32", "LocalValue", "Mutable"})};

    Properties proto {&registrar};
    proto.SetValue<int32_t>(value_prop, 10);
    proto.SetValue<string>(name_prop, "base");

    SECTION("PlainPropertyPayloadOfAnotherPropertySize")
    {
        Properties props {&registrar, &proto};
        props.SetValue<int32_t>(value_prop, 42);

        auto owned_chunks {MakeOwnedStoreData(props.StoreData(true))};

        // A client baked from another revision resolves the sent index to a property of its own layout, which is
        // how a complex payload ends up addressed to a plain int32 one
        REQUIRE(owned_chunks.size() == 3);
        owned_chunks.back().assign(1292, uint8_t {0x5A});

        // Synced overrides are dropped by contract before the payload is applied, so the survivor is an unsynced
        // property: keeping its value proves the rejected payload was not partially written
        Properties restored {&registrar, &proto};
        restored.SetValue<int32_t>(local_prop, 77);

        CHECK_THROWS_AS(restored.RestoreData(owned_chunks), VerificationException);
        CHECK(restored.GetValue<int32_t>(local_prop) == 77);
        CHECK(restored.GetValue<int32_t>(value_prop) == 10);
    }

    SECTION("PlainPropertyPayloadInFullDataSnapshot")
    {
        Properties props {&registrar, &proto};
        props.SetValue<int32_t>(value_prop, 42);

        vector<uint8_t> all_data {};
        data_writer writer {all_data};
        writer.write<uint32_t>(numeric_cast<uint32_t>(registrar.GetWholeDataSize()));
        writer.write<bool>(true);
        writer.write<uint32_t>(const_numeric_cast<uint32_t>(1));
        writer.write<uint16_t>(value_prop->GetRegIndex());
        writer.write<uint32_t>(const_numeric_cast<uint32_t>(1292));
        vector<uint8_t> foreign_payload {vector<uint8_t>(1292, uint8_t {0x5A})};
        writer.write_bytes(foreign_payload);

        Properties restored {&registrar, &proto};
        CHECK_THROWS_AS(restored.RestoreAllData(all_data), VerificationException);
        CHECK(restored.GetValue<int32_t>(value_prop) == 10);
    }

    SECTION("PayloadForPropertyDisabledOnThisSide")
    {
        vector<uint8_t> all_data {};
        data_writer writer {all_data};
        writer.write<uint32_t>(numeric_cast<uint32_t>(registrar.GetWholeDataSize()));
        writer.write<bool>(true);
        writer.write<uint32_t>(const_numeric_cast<uint32_t>(1));
        writer.write<uint16_t>(client_prop->GetRegIndex());
        writer.write<uint32_t>(const_numeric_cast<uint32_t>(sizeof(int32_t)));
        int32_t payload_value {7};
        writer.write_bytes(make_const_span(&payload_value, sizeof(payload_value)));

        Properties restored {&registrar, &proto};
        CHECK_THROWS_AS(restored.RestoreAllData(all_data), VerificationException);
    }
}

TEST_CASE("PropertiesOverlayFiltersAndCopies")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"SyncEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto public_value_prop {registrar.RegisterProperty({"Common", "int32", "PublicValue", "Mutable", "Persistent", "PublicSync"})};
    auto owner_flag_prop {registrar.RegisterProperty({"Common", "bool", "OwnerFlag", "Mutable", "Persistent", "OwnerSync"})};
    auto public_name_prop {registrar.RegisterProperty({"Common", "string", "PublicName", "Mutable", "Persistent", "PublicSync"})};

    Properties proto {&registrar};
    proto.SetValue<int32_t>(public_value_prop, 10);
    proto.SetValue<bool>(owner_flag_prop, true);
    proto.SetValue<string>(public_name_prop, "base");

    SECTION("StoreDataPublicOnlySkipsOwnerSyncOverrides")
    {
        Properties props {&registrar, &proto};
        props.SetValue<int32_t>(public_value_prop, 42);
        props.SetValue<bool>(owner_flag_prop, false);
        props.SetValue<string>(public_name_prop, "public-override");

        auto stored_data {props.StoreData(false)};
        const auto& raw_data {*stored_data.Data};
        const auto& raw_sizes {*stored_data.Sizes};

        REQUIRE(raw_data.size() == 4);
        REQUIRE(raw_sizes.size() == 4);
        CHECK(raw_sizes[0] == sizeof(uint8_t));
        CHECK(raw_sizes[1] == sizeof(uint16_t) * 2);

        uint8_t store_type {0xFF};
        REQUIRE(raw_data.at(0));
        auto store_type_data {raw_data.at(0)};
        FO_VERIFY_AND_THROW(store_type_data, "Store type data is null");
        memory::copy(&store_type, store_type_data, sizeof(store_type));
        CHECK(store_type == 1);

        auto owned_chunks {MakeOwnedStoreData(stored_data)};

        Properties restored {&registrar, &proto};
        restored.RestoreData(owned_chunks);

        CHECK(restored.GetValue<int32_t>(public_value_prop) == 42);
        CHECK(restored.GetValue<bool>(owner_flag_prop));
        CHECK(restored.GetValue<string>(public_name_prop) == "public-override");

        Properties restored_full {&registrar};
        restored_full.CopyFrom(proto);
        restored_full.RestoreData(owned_chunks);

        CHECK(restored_full.GetValue<int32_t>(public_value_prop) == 42);
        CHECK(restored_full.GetValue<bool>(owner_flag_prop));
        CHECK(restored_full.GetValue<string>(public_name_prop) == "public-override");
    }

    SECTION("StoreDataWithProtectedKeepsOwnerSyncOverrides")
    {
        Properties props {&registrar, &proto};
        props.SetValue<int32_t>(public_value_prop, 42);
        props.SetValue<bool>(owner_flag_prop, false);
        props.SetValue<string>(public_name_prop, "public-override");

        auto stored_data {props.StoreData(true)};
        const auto& raw_data {*stored_data.Data};
        const auto& raw_sizes {*stored_data.Sizes};

        REQUIRE(raw_data.size() == 5);
        REQUIRE(raw_sizes.size() == 5);
        CHECK(raw_sizes[0] == sizeof(uint8_t));
        CHECK(raw_sizes[1] == sizeof(uint16_t) * 3);

        uint8_t store_type {0xFF};
        REQUIRE(raw_data.at(0));
        auto store_type_data {raw_data.at(0)};
        FO_VERIFY_AND_THROW(store_type_data, "Store type data is null");
        memory::copy(&store_type, store_type_data, sizeof(store_type));
        CHECK(store_type == 1);

        auto owned_chunks {MakeOwnedStoreData(stored_data)};

        Properties restored {&registrar, &proto};
        restored.RestoreData(owned_chunks);

        CHECK(restored.GetValue<int32_t>(public_value_prop) == 42);
        CHECK_FALSE(restored.GetValue<bool>(owner_flag_prop));
        CHECK(restored.GetValue<string>(public_name_prop) == "public-override");

        Properties restored_full {&registrar};
        restored_full.CopyFrom(proto);
        restored_full.RestoreData(owned_chunks);

        CHECK(restored_full.GetValue<int32_t>(public_value_prop) == 42);
        CHECK_FALSE(restored_full.GetValue<bool>(owner_flag_prop));
        CHECK(restored_full.GetValue<string>(public_name_prop) == "public-override");
    }

    SECTION("StoreDataPreservesZeroSizedOverlayEntry")
    {
        Properties props {&registrar, &proto};
        props.SetValue<string>(public_name_prop, "");

        auto stored_data {props.StoreData(false)};
        const auto& raw_data {*stored_data.Data};
        const auto& raw_sizes {*stored_data.Sizes};

        REQUIRE(raw_data.size() == 3);
        REQUIRE(raw_sizes.size() == 3);
        CHECK(raw_sizes[0] == sizeof(uint8_t));
        CHECK(raw_sizes[1] == sizeof(uint16_t));
        CHECK(raw_sizes[2] == 0);

        uint8_t store_type {0xFF};
        REQUIRE(raw_data.at(0));
        auto store_type_data {raw_data.at(0)};
        FO_VERIFY_AND_THROW(store_type_data, "Store type data is null");
        memory::copy(&store_type, store_type_data, sizeof(store_type));
        CHECK(store_type == 1);

        auto owned_chunks {MakeOwnedStoreData(stored_data)};

        Properties restored {&registrar, &proto};
        restored.RestoreData(owned_chunks);

        CHECK(restored.GetValue<string>(public_name_prop).empty());
    }

    SECTION("StoreDataKeepsSeparateCachesPerProtectionMode")
    {
        Properties props {&registrar, &proto};
        props.SetValue<int32_t>(public_value_prop, 42);
        props.SetValue<bool>(owner_flag_prop, false);
        props.SetValue<string>(public_name_prop, "public-override");

        auto public_data {props.StoreData(false)};
        auto protected_data {props.StoreData(true)};
        auto public_data_again {props.StoreData(false)};

        CHECK(public_data.Data != protected_data.Data);
        CHECK(public_data.Sizes != protected_data.Sizes);
        CHECK(public_data.Data == public_data_again.Data);
        CHECK(public_data.Sizes == public_data_again.Sizes);

        auto public_chunks {MakeOwnedStoreData(public_data)};
        auto protected_chunks {MakeOwnedStoreData(protected_data)};

        Properties restored_public {&registrar, &proto};
        restored_public.RestoreData(public_chunks);
        CHECK(restored_public.GetValue<int32_t>(public_value_prop) == 42);
        CHECK(restored_public.GetValue<bool>(owner_flag_prop));
        CHECK(restored_public.GetValue<string>(public_name_prop) == "public-override");

        Properties restored_protected {&registrar, &proto};
        restored_protected.RestoreData(protected_chunks);
        CHECK(restored_protected.GetValue<int32_t>(public_value_prop) == 42);
        CHECK_FALSE(restored_protected.GetValue<bool>(owner_flag_prop));
        CHECK(restored_protected.GetValue<string>(public_name_prop) == "public-override");
    }

    SECTION("StoreDataCacheInvalidatesAfterMutationAndRestore")
    {
        Properties derived {&registrar, &proto};
        derived.SetValue<int32_t>(public_value_prop, 42);

        auto derived_before_data {derived.StoreData(false)};
        auto derived_before_chunks {MakeOwnedStoreData(derived_before_data)};

        derived.SetValue<string>(public_name_prop, "changed");

        auto derived_after_data {derived.StoreData(false)};
        auto derived_after_chunks {MakeOwnedStoreData(derived_after_data)};

        Properties restored_before {&registrar, &proto};
        restored_before.RestoreData(derived_before_chunks);
        CHECK(restored_before.GetValue<int32_t>(public_value_prop) == 42);
        CHECK(restored_before.GetValue<string>(public_name_prop) == "base");

        Properties restored_after {&registrar, &proto};
        restored_after.RestoreData(derived_after_chunks);
        CHECK(restored_after.GetValue<int32_t>(public_value_prop) == 42);
        CHECK(restored_after.GetValue<string>(public_name_prop) == "changed");

        Properties full_target {&registrar};
        full_target.SetValue<int32_t>(public_value_prop, 10);
        full_target.SetValue<bool>(owner_flag_prop, true);
        full_target.SetValue<string>(public_name_prop, "base");

        (void)full_target.StoreData(false);

        Properties full_source {&registrar};
        full_source.SetValue<int32_t>(public_value_prop, 77);
        full_source.SetValue<bool>(owner_flag_prop, false);
        full_source.SetValue<string>(public_name_prop, "restored");

        auto full_source_data {full_source.StoreData(false)};
        auto full_source_chunks {MakeOwnedStoreData(full_source_data)};

        full_target.RestoreData(full_source_chunks);

        auto full_after_data {full_target.StoreData(false)};
        auto full_after_chunks {MakeOwnedStoreData(full_after_data)};

        Properties full_restored {&registrar};
        full_restored.RestoreData(full_after_chunks);
        CHECK(full_restored.GetValue<int32_t>(public_value_prop) == 77);
        CHECK_FALSE(full_restored.GetValue<bool>(owner_flag_prop));
        CHECK(full_restored.GetValue<string>(public_name_prop) == "restored");
    }

    SECTION("StoreDataCacheInvalidatesOnOwnerOnlyMutation")
    {
        Properties props {&registrar};
        props.SetValue<int32_t>(public_value_prop, 42);
        props.SetValue<bool>(owner_flag_prop, false);
        props.SetValue<string>(public_name_prop, "public-override");

        auto public_before_data {props.StoreData(false)};
        auto public_before_chunks {MakeOwnedStoreData(public_before_data)};

        auto protected_before_data {props.StoreData(true)};
        auto protected_before_chunks {MakeOwnedStoreData(protected_before_data)};

        props.SetValue<bool>(owner_flag_prop, true);

        auto public_after_data {props.StoreData(false)};
        auto public_after_chunks {MakeOwnedStoreData(public_after_data)};

        auto protected_after_data {props.StoreData(true)};
        auto protected_after_chunks {MakeOwnedStoreData(protected_after_data)};

        Properties restored_public_before {&registrar};
        restored_public_before.RestoreData(public_before_chunks);
        CHECK(restored_public_before.GetValue<int32_t>(public_value_prop) == 42);
        CHECK_FALSE(restored_public_before.GetValue<bool>(owner_flag_prop));
        CHECK(restored_public_before.GetValue<string>(public_name_prop) == "public-override");

        Properties restored_public_after {&registrar};
        restored_public_after.RestoreData(public_after_chunks);
        CHECK(restored_public_after.GetValue<int32_t>(public_value_prop) == 42);
        CHECK_FALSE(restored_public_after.GetValue<bool>(owner_flag_prop));
        CHECK(restored_public_after.GetValue<string>(public_name_prop) == "public-override");

        Properties restored_protected_before {&registrar};
        restored_protected_before.RestoreData(protected_before_chunks);
        CHECK(restored_protected_before.GetValue<int32_t>(public_value_prop) == 42);
        CHECK_FALSE(restored_protected_before.GetValue<bool>(owner_flag_prop));
        CHECK(restored_protected_before.GetValue<string>(public_name_prop) == "public-override");

        Properties restored_protected_after {&registrar};
        restored_protected_after.RestoreData(protected_after_chunks);
        CHECK(restored_protected_after.GetValue<int32_t>(public_value_prop) == 42);
        CHECK(restored_protected_after.GetValue<bool>(owner_flag_prop));
        CHECK(restored_protected_after.GetValue<string>(public_name_prop) == "public-override");
    }

    SECTION("StoreAllDataHandlesEmptyOverlay")
    {
        Properties props {&registrar, &proto};

        vector<uint8_t> all_data {};
        set<hstring> str_hashes {};
        props.StoreAllData(all_data, str_hashes);

        data_reader reader {all_data};
        CHECK(reader.read<uint32_t>() == registrar.GetWholeDataSize());
        CHECK(reader.read<bool>());
        CHECK(reader.read<uint32_t>() == 0);
        reader.verify_end();

        Properties restored {&registrar, &proto};
        restored.RestoreAllData(all_data);

        CHECK(restored.GetValue<int32_t>(public_value_prop) == 10);
        CHECK(restored.GetValue<bool>(owner_flag_prop));
        CHECK(restored.GetValue<string>(public_name_prop) == "base");
    }

    SECTION("CopyFromRebasesInheritedDerivedValuesToAnotherBase")
    {
        Properties source_base {&registrar};
        source_base.SetValue<int32_t>(public_value_prop, 5);
        source_base.SetValue<bool>(owner_flag_prop, false);
        source_base.SetValue<string>(public_name_prop, "source");

        Properties target_base {&registrar};
        target_base.SetValue<int32_t>(public_value_prop, 100);
        target_base.SetValue<bool>(owner_flag_prop, true);
        target_base.SetValue<string>(public_name_prop, "target");

        Properties source_props {&registrar, &source_base};
        source_props.SetValue<int32_t>(public_value_prop, 77);

        Properties target_props {&registrar, &target_base};
        target_props.CopyFrom(source_props);
        target_props.CopyFrom(source_props);

        CHECK(target_props.GetValue<int32_t>(public_value_prop) == 77);
        CHECK_FALSE(target_props.GetValue<bool>(owner_flag_prop));
        CHECK(target_props.GetValue<string>(public_name_prop) == "source");

        vector<uint8_t> all_data {};
        set<hstring> str_hashes {};
        target_props.StoreAllData(all_data, str_hashes);

        data_reader reader {all_data};
        CHECK(reader.read<uint32_t>() == registrar.GetWholeDataSize());
        CHECK(reader.read<bool>());
        CHECK(reader.read<uint32_t>() == 3);
    }

    SECTION("CopyFromRebasesDerivedValuesToAnotherBase")
    {
        Properties source_base {&registrar};
        source_base.SetValue<int32_t>(public_value_prop, 5);
        source_base.SetValue<bool>(owner_flag_prop, false);
        source_base.SetValue<string>(public_name_prop, "source");

        Properties target_base {&registrar};
        target_base.SetValue<int32_t>(public_value_prop, 100);
        target_base.SetValue<bool>(owner_flag_prop, true);
        target_base.SetValue<string>(public_name_prop, "target");

        Properties source_props {&registrar, &source_base};
        source_props.SetValue<int32_t>(public_value_prop, 77);
        source_props.SetValue<bool>(owner_flag_prop, true);
        source_props.SetValue<string>(public_name_prop, "custom");

        Properties target_props {&registrar, &target_base};
        target_props.CopyFrom(source_props);
        target_props.CopyFrom(source_props);

        CHECK(target_props.GetValue<int32_t>(public_value_prop) == 77);
        CHECK(target_props.GetValue<bool>(owner_flag_prop));
        CHECK(target_props.GetValue<string>(public_name_prop) == "custom");

        vector<uint8_t> all_data {};
        set<hstring> str_hashes {};
        target_props.StoreAllData(all_data, str_hashes);

        data_reader reader {all_data};
        CHECK(reader.read<uint32_t>() == registrar.GetWholeDataSize());
        CHECK(reader.read<bool>());
        CHECK(reader.read<uint32_t>() == 2);
    }
}

TEST_CASE("PropertiesFullStorageRoundTrip")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"FullEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto value_prop {registrar.RegisterProperty({"Common", "int32", "Value", "Mutable", "Persistent", "PublicSync"})};
    auto flag_prop {registrar.RegisterProperty({"Common", "bool", "Flag", "Mutable", "Persistent", "PublicSync"})};
    auto name_prop {registrar.RegisterProperty({"Common", "string", "Name", "Mutable", "Persistent", "PublicSync"})};

    Properties props {&registrar};
    props.SetValue<int32_t>(value_prop, 123);
    props.SetValue<bool>(flag_prop, true);
    props.SetValue<string>(name_prop, "full-roundtrip");

    vector<uint8_t> all_data {};
    set<hstring> str_hashes {};
    props.StoreAllData(all_data, str_hashes);

    Properties restored {&registrar};
    restored.RestoreAllData(all_data);

    CHECK(restored.GetValue<int32_t>(value_prop) == 123);
    CHECK(restored.GetValue<bool>(flag_prop));
    CHECK(restored.GetValue<string>(name_prop) == "full-roundtrip");

    auto copied {props.Copy()};
    CHECK(copied.GetValue<int32_t>(value_prop) == 123);
    CHECK(copied.GetValue<bool>(flag_prop));
    CHECK(copied.GetValue<string>(name_prop) == "full-roundtrip");

    props.SetValue<string>(name_prop, "changed-after-copy");
    CHECK(copied.GetValue<string>(name_prop) == "full-roundtrip");

    SECTION("StoreAllDataPreservesZeroSizedString")
    {
        Properties empty_string_props {&registrar};
        empty_string_props.SetValue<int32_t>(value_prop, 123);
        empty_string_props.SetValue<bool>(flag_prop, true);
        empty_string_props.SetValue<string>(name_prop, "");

        vector<uint8_t> empty_string_data {};
        set<hstring> empty_string_hashes {};
        empty_string_props.StoreAllData(empty_string_data, empty_string_hashes);

        Properties restored_empty_string {&registrar};
        restored_empty_string.RestoreAllData(empty_string_data);

        CHECK(restored_empty_string.GetValue<int32_t>(value_prop) == 123);
        CHECK(restored_empty_string.GetValue<bool>(flag_prop));
        CHECK(restored_empty_string.GetValue<string>(name_prop).empty());
    }
}

TEST_CASE("PropertiesFullStorageCopyFrom")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"FullCopyEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto value_prop {registrar.RegisterProperty({"Common", "int32", "Value", "Mutable", "Persistent", "PublicSync"})};
    auto flag_prop {registrar.RegisterProperty({"Common", "bool", "Flag", "Mutable", "Persistent", "PublicSync"})};
    auto name_prop {registrar.RegisterProperty({"Common", "string", "Name", "Mutable", "Persistent", "PublicSync"})};

    Properties source {&registrar};
    source.SetValue<int32_t>(value_prop, 321);
    source.SetValue<bool>(flag_prop, true);
    source.SetValue<string>(name_prop, "copy-source");

    Properties target {&registrar};
    target.SetValue<int32_t>(value_prop, 111);
    target.SetValue<bool>(flag_prop, false);
    target.SetValue<string>(name_prop, "copy-target");

    target.CopyFrom(source);

    CHECK(target.GetValue<int32_t>(value_prop) == 321);
    CHECK(target.GetValue<bool>(flag_prop));
    CHECK(target.GetValue<string>(name_prop) == "copy-source");

    source.SetValue<string>(name_prop, "source-mutated");
    CHECK(target.GetValue<string>(name_prop) == "copy-source");
}

TEST_CASE("PropertiesOverlayPreservesUnsyncedLocalOverridesOnRestore")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"ClientLocalEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto synced_value_prop {registrar.RegisterProperty({"Common", "int32", "SyncedValue", "Mutable", "Persistent", "PublicSync"})};
    auto local_value_prop {registrar.RegisterProperty({"Common", "int32", "LocalValue", "Mutable", "Persistent", "NoSync"})};

    Properties proto {&registrar};
    proto.SetValue<int32_t>(synced_value_prop, 10);
    proto.SetValue<int32_t>(local_value_prop, 0);

    SECTION("EmptyRestoreKeepsUnsyncedOverride")
    {
        Properties props {&registrar, &proto};
        props.SetValue<int32_t>(local_value_prop, 1);

        vector<vector<uint8_t>> empty_data {};
        props.RestoreData(empty_data);

        CHECK(props.GetValue<int32_t>(synced_value_prop) == 10);
        CHECK(props.GetValue<int32_t>(local_value_prop) == 1);
    }

    SECTION("NetworkRestoreKeepsUnsyncedOverride")
    {
        Properties server_state {&registrar, &proto};
        server_state.SetValue<int32_t>(synced_value_prop, 42);

        auto stored_data {server_state.StoreData(false)};
        auto owned_chunks {MakeOwnedStoreData(stored_data)};

        Properties client_state {&registrar, &proto};
        client_state.SetValue<int32_t>(local_value_prop, 1);
        client_state.RestoreData(owned_chunks);

        CHECK(client_state.GetValue<int32_t>(synced_value_prop) == 42);
        CHECK(client_state.GetValue<int32_t>(local_value_prop) == 1);
    }

    SECTION("EmptyRestoreClearsSyncedOverrideButKeepsUnsyncedOverride")
    {
        Properties client_state {&registrar, &proto};
        client_state.SetValue<int32_t>(synced_value_prop, 99);
        client_state.SetValue<int32_t>(local_value_prop, 1);

        vector<vector<uint8_t>> empty_data {};
        client_state.RestoreData(empty_data);

        CHECK(client_state.GetValue<int32_t>(synced_value_prop) == 10);
        CHECK(client_state.GetValue<int32_t>(local_value_prop) == 1);
    }

    SECTION("RestoreAllDataEmptySnapshotClearsUnsyncedOverride")
    {
        Properties server_snapshot {&registrar, &proto};
        vector<uint8_t> all_data {};
        set<hstring> str_hashes {};
        server_snapshot.StoreAllData(all_data, str_hashes);

        Properties client_state {&registrar, &proto};
        client_state.SetValue<int32_t>(synced_value_prop, 99);
        client_state.SetValue<int32_t>(local_value_prop, 1);
        client_state.RestoreAllData(all_data);

        CHECK(client_state.GetValue<int32_t>(synced_value_prop) == 10);
        CHECK(client_state.GetValue<int32_t>(local_value_prop) == 0);
    }

    SECTION("RestoreAllDataRestoresUnsyncedOverrideFromSnapshot")
    {
        Properties server_snapshot {&registrar, &proto};
        server_snapshot.SetValue<int32_t>(synced_value_prop, 42);
        server_snapshot.SetValue<int32_t>(local_value_prop, 7);

        vector<uint8_t> all_data {};
        set<hstring> str_hashes {};
        server_snapshot.StoreAllData(all_data, str_hashes);

        Properties client_state {&registrar, &proto};
        client_state.SetValue<int32_t>(synced_value_prop, 99);
        client_state.SetValue<int32_t>(local_value_prop, 1);
        client_state.RestoreAllData(all_data);

        CHECK(client_state.GetValue<int32_t>(synced_value_prop) == 42);
        CHECK(client_state.GetValue<int32_t>(local_value_prop) == 7);
    }
}

TEST_CASE("PropertiesRestoreDataRejectsMalformedPayloads")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"MalformedRestoreEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto value_prop {registrar.RegisterProperty({"Common", "int32", "Value", "Mutable", "Persistent", "PublicSync"})};
    auto name_prop {registrar.RegisterProperty({"Common", "string", "Name", "Mutable", "Persistent", "PublicSync"})};

    Properties props {&registrar};
    props.SetValue<int32_t>(value_prop, 10);
    props.SetValue<string>(name_prop, "valid");

    uint8_t full_store_type {0};
    uint8_t separate_store_type {1};
    uint8_t invalid_store_type {0xFE};
    int32_t payload_value {42};

    SECTION("PointerAndSizeListsMustMatch")
    {
        vector<nptr<const uint8_t>> payload {&full_store_type};
        vector<uint32_t> sizes {};

        CHECK_THROWS(props.RestoreData(payload, sizes));
    }

    SECTION("StoreTypeMarkerMustBeOneByte")
    {
        vector<nptr<const uint8_t>> payload {&full_store_type};
        vector<uint32_t> sizes {numeric_cast<uint32_t>(sizeof(uint16_t))};

        CHECK_THROWS(props.RestoreData(payload, sizes));
    }

    SECTION("StoreTypeMustBeKnown")
    {
        vector<nptr<const uint8_t>> payload {&invalid_store_type};
        vector<uint32_t> sizes {numeric_cast<uint32_t>(sizeof(invalid_store_type))};

        CHECK_THROWS(props.RestoreData(payload, sizes));
    }

    SECTION("SeparateIndexTableMustBeAligned")
    {
        array<uint8_t, 1> misaligned_index_table {0};
        vector<nptr<const uint8_t>> payload {&separate_store_type, misaligned_index_table.data()};
        vector<uint32_t> sizes {numeric_cast<uint32_t>(sizeof(separate_store_type)), numeric_cast<uint32_t>(misaligned_index_table.size())};

        CHECK_THROWS(props.RestoreData(payload, sizes));
    }

    SECTION("SeparatePayloadCountMustMatchIndexTable")
    {
        auto index_table {MakeRawUInt16(value_prop->GetRegIndex())};
        vector<nptr<const uint8_t>> payload {&separate_store_type, index_table.data()};
        vector<uint32_t> sizes {numeric_cast<uint32_t>(sizeof(separate_store_type)), numeric_cast<uint32_t>(index_table.size())};

        CHECK_THROWS(props.RestoreData(payload, sizes));
    }

    SECTION("SeparateIndexMustPointAtARealProperty")
    {
        auto payload_value_data {MakeRawInt32(payload_value)};
        auto zero_index_table {MakeRawUInt16(0)};
        vector<nptr<const uint8_t>> zero_payload {&separate_store_type, zero_index_table.data(), payload_value_data.data()};
        vector<uint32_t> zero_sizes {numeric_cast<uint32_t>(sizeof(separate_store_type)), numeric_cast<uint32_t>(zero_index_table.size()), numeric_cast<uint32_t>(payload_value_data.size())};

        CHECK_THROWS(props.RestoreData(zero_payload, zero_sizes));

        auto out_of_bounds_index_table {MakeRawUInt16(999)};
        vector<nptr<const uint8_t>> out_of_bounds_payload {&separate_store_type, out_of_bounds_index_table.data(), payload_value_data.data()};
        vector<uint32_t> out_of_bounds_sizes {numeric_cast<uint32_t>(sizeof(separate_store_type)), numeric_cast<uint32_t>(out_of_bounds_index_table.size()), numeric_cast<uint32_t>(payload_value_data.size())};

        CHECK_THROWS(props.RestoreData(out_of_bounds_payload, out_of_bounds_sizes));
    }

    SECTION("FullPayloadMustContainPodData")
    {
        vector<nptr<const uint8_t>> payload {&full_store_type};
        vector<uint32_t> sizes {numeric_cast<uint32_t>(sizeof(full_store_type))};

        CHECK_THROWS(props.RestoreData(payload, sizes));
    }

    SECTION("FullPodDataSizeMustMatchASectionBoundary")
    {
        array<uint8_t, 1> pod_data {0};
        vector<nptr<const uint8_t>> payload {&full_store_type, pod_data.data()};
        vector<uint32_t> sizes {numeric_cast<uint32_t>(sizeof(full_store_type)), numeric_cast<uint32_t>(pod_data.size())};

        CHECK_THROWS(props.RestoreData(payload, sizes));
    }

    SECTION("FullComplexIndexTableMustContainValidComplexProperties")
    {
        auto stored_data {props.StoreData(false)};
        auto chunks {MakeOwnedStoreData(stored_data)};
        REQUIRE(chunks.size() == 4);

        auto zero_entry_chunks {chunks};
        zero_entry_chunks[2].clear();
        CHECK_THROWS(props.RestoreData(zero_entry_chunks));

        auto zero_index_chunks {chunks};
        zero_index_chunks[2] = MakeRawUInt16(0);
        CHECK_THROWS(props.RestoreData(zero_index_chunks));

        auto plain_index_chunks {chunks};
        plain_index_chunks[2] = MakeRawUInt16(value_prop->GetRegIndex());
        CHECK_THROWS(props.RestoreData(plain_index_chunks));

        auto out_of_bounds_chunks {chunks};
        out_of_bounds_chunks[2] = MakeRawUInt16(999);
        CHECK_THROWS(props.RestoreData(out_of_bounds_chunks));
    }
}

TEST_CASE("PropertiesRestoreAllDataRejectsOutOfBoundsPodSection")
{
    // The record offsets come straight from the blob, so a hostile snapshot whose size header still matches must
    // not drive an out-of-bounds copy: they are validated against the POD layout
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"OobPodRestoreEntity", EngineSideKind::ServerSide, &hashes, &resolver};
    registrar.RegisterProperty({"Common", "int32", "A", "Mutable", "Persistent", "PublicSync"});
    registrar.RegisterProperty({"Common", "int32", "B", "Mutable", "Persistent", "PublicSync"});

    auto whole {numeric_cast<uint32_t>(registrar.GetWholeDataSize())};

    vector<uint8_t> blob {};
    auto append_u32 {[&blob](uint32_t value) {
        const uint8_t* bytes {reinterpret_cast<const uint8_t*>(&value)};
        blob.insert(blob.end(), bytes, bytes + sizeof(value));
    }};

    append_u32(whole); // layout-size header — matches the registrar, so the top-level guard passes
    blob.push_back(uint8_t {0}); // bool: full-data (no overlay) storage mode
    append_u32(whole); // start_pos: exactly at the end of _podData — out of bounds
    append_u32(32U); // len: 32 bytes copied from the buffer end, well past the allocation
    blob.insert(blob.end(), 32, uint8_t {0}); // the matching in-bounds source payload
    append_u32(0U); // POD record list terminator (start_pos, len) == (0, 0)
    append_u32(0U);
    append_u32(0U); // complex property count (this registrar has none)

    Properties restored {&registrar};
    CHECK_THROWS(restored.RestoreAllData(blob));
}

TEST_CASE("PropertiesCompareData")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"CompareEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto value_prop {registrar.RegisterProperty({"Common", "int32", "Value", "Mutable", "Persistent", "PublicSync"})};
    auto flag_prop {registrar.RegisterProperty({"Common", "bool", "Flag", "Mutable", "Persistent", "PublicSync"})};
    auto name_prop {registrar.RegisterProperty({"Common", "string", "Name", "Mutable", "Persistent", "PublicSync"})};
    auto temp_prop {registrar.RegisterProperty({"Common", "int32", "Temp", "Mutable", "NoSync"})};

    SECTION("FullStorageFastPath")
    {
        Properties left {&registrar};
        left.SetValue<int32_t>(value_prop, 10);
        left.SetValue<bool>(flag_prop, true);
        left.SetValue<string>(name_prop, "same");

        Properties right {&registrar};
        right.SetValue<int32_t>(value_prop, 10);
        right.SetValue<bool>(flag_prop, true);
        right.SetValue<string>(name_prop, "same");

        CHECK(left.CompareData(right, {}, false));

        right.SetValue<string>(name_prop, "diff");
        CHECK_FALSE(left.CompareData(right, {}, false));
    }

    SECTION("DerivedSameBaseFastPath")
    {
        Properties proto {&registrar};
        proto.SetValue<int32_t>(value_prop, 1);
        proto.SetValue<bool>(flag_prop, false);
        proto.SetValue<string>(name_prop, "proto");

        Properties left {&registrar, &proto};
        left.SetValue<int32_t>(value_prop, 20);
        left.SetValue<string>(name_prop, "override");

        Properties right {&registrar, &proto};
        right.SetValue<string>(name_prop, "override");
        right.SetValue<int32_t>(value_prop, 20);

        CHECK(left.CompareData(right, {}, false));

        right.SetValue<bool>(flag_prop, true);
        CHECK_FALSE(left.CompareData(right, {}, false));
    }

    SECTION("IgnoreTemporaryAndIgnorePropsUseFallback")
    {
        Properties left {&registrar};
        left.SetValue<int32_t>(value_prop, 10);
        left.SetValue<int32_t>(temp_prop, 1);

        Properties right {&registrar};
        right.SetValue<int32_t>(value_prop, 99);
        right.SetValue<int32_t>(temp_prop, 2);

        array<ptr<const Property>, 1> ignored_props {{value_prop}};
        const_span<ptr<const Property>> ignored_props_span {ignored_props.data(), ignored_props.size()};

        CHECK(left.CompareData(right, ignored_props_span, true));
        CHECK_FALSE(left.CompareData(right, {}, true));
        CHECK_FALSE(left.CompareData(right, ignored_props_span, false));
    }

    SECTION("SelfCompareReturnsTrue")
    {
        Properties props {&registrar};
        props.SetValue<int32_t>(value_prop, 10);
        props.SetValue<string>(name_prop, "self");

        CHECK(props.CompareData(props, {}, false));
    }

    SECTION("MixedFullAndDerivedUseFallback")
    {
        Properties proto {&registrar};
        proto.SetValue<int32_t>(value_prop, 1);
        proto.SetValue<bool>(flag_prop, false);
        proto.SetValue<string>(name_prop, "proto");

        Properties derived {&registrar, &proto};
        derived.SetValue<int32_t>(value_prop, 10);
        derived.SetValue<string>(name_prop, "override");

        Properties full {&registrar};
        full.SetValue<int32_t>(value_prop, 10);
        full.SetValue<bool>(flag_prop, false);
        full.SetValue<string>(name_prop, "override");

        CHECK(derived.CompareData(full, {}, false));
        CHECK(full.CompareData(derived, {}, false));

        full.SetValue<bool>(flag_prop, true);
        CHECK_FALSE(derived.CompareData(full, {}, false));
        CHECK_FALSE(full.CompareData(derived, {}, false));
    }
}

TEST_CASE("PropertiesStoreAllDataSkipsVirtualHashProperties")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"VirtualHashEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto stored_prop {registrar.RegisterProperty({"Common", "hstring", "StoredTag", "Mutable", "Persistent", "PublicSync"})};
    auto virtual_prop {registrar.RegisterProperty({"Common", "hstring", "VirtualTag", "Virtual"})};
    CHECK(virtual_prop->IsVirtual());

    Properties props {&registrar};
    props.SetValue<hstring>(stored_prop, hashes.to_hashed_string("stored-tag"));

    // A virtual property has no storage to serialize, so only the stored hash is collected
    vector<uint8_t> all_data {};
    set<hstring> str_hashes {};
    REQUIRE_NOTHROW(props.StoreAllData(all_data, str_hashes));
    CHECK(str_hashes.contains(hashes.to_hashed_string("stored-tag")));
}

TEST_CASE("EnginePropertiesAcceptPostSettersOnly")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"EngineSetterEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto engine_prop {registrar.RegisterProperty({"Common", "int32", "EngineValue", "Persistent", "CoreProperty"})};
    auto game_prop {registrar.RegisterProperty({"Server", "int32", "GameValue", "Mutable", "Persistent"})};
    REQUIRE(engine_prop->IsCoreProperty());
    REQUIRE_FALSE(game_prop->IsCoreProperty());

    CHECK_THROWS_AS(engine_prop->AddSetter([](nptr<Entity>, ptr<const Property>, PropertyRawData&) { }), VerificationException);
    CHECK(engine_prop->GetSetters()->empty());
    CHECK_NOTHROW(engine_prop->AddPostSetter([](nptr<Entity>, ptr<const Property>) { }));
    CHECK_NOTHROW(game_prop->AddSetter([](nptr<Entity>, ptr<const Property>, PropertyRawData&) { }));
    CHECK(game_prop->GetSetters()->size() == 1);
}

TEST_CASE("EnginePropertiesSynchronizeWithoutScriptWrites")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"EngineSyncEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto engine_prop {registrar.RegisterProperty({"Common", "int32", "EngineValue", "PublicSync", "Persistent", "CoreProperty"})};
    CHECK(engine_prop->IsSynced());
    CHECK_FALSE(engine_prop->IsMutable());

    // A game property still needs Mutable to synchronize, and a client never writes a property scripts cannot
    CHECK_THROWS_AS(registrar.RegisterProperty({"Common", "int32", "GameValue", "PublicSync"}), VerificationException);
    CHECK_THROWS_AS(registrar.RegisterProperty({"Common", "int32", "ClientValue", "PublicSync", "ModifiableByClient", "CoreProperty"}), VerificationException);
}

TEST_CASE("PropertiesCustomAccessors")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"AccessorEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto plain_prop {registrar.RegisterProperty({"Common", "int32", "Value", "Mutable", "Persistent", "PublicSync"})};
    auto virtual_prop {registrar.RegisterProperty({"Common", "int32", "VirtualValue", "Mutable", "Virtual"})};
    auto virtual_without_setter_prop {registrar.RegisterProperty({"Common", "int32", "VirtualWithoutSetter", "Mutable", "Virtual"})};

    Properties props {&registrar};
    props.SetEntity(reinterpret_cast<Entity*>(size_t {1}));

    int32_t setter_calls {0};
    int32_t post_setter_calls {0};
    int32_t virtual_value {7};

    plain_prop->AddSetter([&](nptr<Entity>, ptr<const Property>, PropertyRawData& prop_data) {
        setter_calls++;
        prop_data.SetAs<int32_t>(prop_data.GetAs<int32_t>() + 5);
    });

    plain_prop->AddPostSetter([&](nptr<Entity>, ptr<const Property>) { post_setter_calls++; });

    virtual_prop->SetGetter([&](nptr<Entity>, ptr<const Property>) {
        PropertyRawData prop_data {};
        prop_data.SetAs<int32_t>(virtual_value);
        return prop_data;
    });

    virtual_prop->AddSetter([&](nptr<Entity>, ptr<const Property>, PropertyRawData& prop_data) { virtual_value = prop_data.GetAs<int32_t>(); });

    props.SetValue<int32_t>(plain_prop, 10);
    CHECK(props.GetValue<int32_t>(plain_prop) == 15);
    CHECK(setter_calls == 1);
    CHECK(post_setter_calls == 1);

    CHECK(props.GetValue<int32_t>(virtual_prop) == 7);
    props.SetValue<int32_t>(virtual_prop, 21);
    CHECK(virtual_value == 21);
    CHECK(props.GetValue<int32_t>(virtual_prop) == 21);

    PropertyRawData prop_data {};
    prop_data.SetAs<int32_t>(1);
    CHECK_THROWS(props.SetValue(virtual_without_setter_prop, prop_data));

    PropertyRawData same_data {};
    same_data.SetAs<int32_t>(15);
    props.SetValue(plain_prop, same_data);
    CHECK(props.GetValue<int32_t>(plain_prop) == 15);
    CHECK(setter_calls == 1);
    CHECK(post_setter_calls == 1);

    PropertyRawData changed_data {};
    changed_data.SetAs<int32_t>(30);
    props.SetValueFromData(plain_prop, changed_data);
    CHECK(props.GetValue<int32_t>(plain_prop) == 35);
    CHECK(setter_calls == 2);
    CHECK(post_setter_calls == 2);
}

TEST_CASE("PropertyRawDataStorageModes")
{
    SECTION("SmallAllocAndSetAsUseOwnedStorage")
    {
        PropertyRawData data {};

        data.SetAs<int32_t>(1234);

        CHECK(data.GetSize() == sizeof(int32_t));
        CHECK(data.GetAs<int32_t>() == 1234);

        *data.GetPtrAs<int32_t>() = 4321;
        CHECK(data.GetAs<int32_t>() == 4321);
    }

    SECTION("PassAliasesExternalDataUntilStoreIfPassed")
    {
        int32_t external_value {55};
        PropertyRawData data {};

        data.Pass(&external_value, sizeof(external_value));

        CHECK(data.GetAs<int32_t>() == 55);

        external_value = 77;
        CHECK(data.GetAs<int32_t>() == 77);

        data.StoreIfPassed();
        CHECK(data.GetAs<int32_t>() == 77);

        external_value = 99;
        CHECK(data.GetAs<int32_t>() == 77);

        *data.GetPtrAs<int32_t>() = 101;
        CHECK(data.GetAs<int32_t>() == 101);
        CHECK(external_value == 99);
    }

    SECTION("LargeAllocUsesDynamicOwnedBuffer")
    {
        PropertyRawData data {};
        array<uint8_t, PropertyRawData::LOCAL_BUF_SIZE + 8> source {};

        for (size_t i {0}; i < source.size(); i++) {
            source[i] = numeric_cast<uint8_t>(i % 251);
        }

        data.Set(source.data(), source.size());

        CHECK(data.GetSize() == source.size());

        auto stored {data.GetPtrAs<uint8_t>()};
        CHECK(std::equal(source.begin(), source.end(), stored.get()));

        source[0] = 255;
        source.back() = 254;
        CHECK(stored[0] != source[0]);
        CHECK(stored[data.GetSize() - 1] != source.back());
    }
}

TEST_CASE("PropertiesOverlayIndexMaintenance")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"OverlayIndexEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    vector<ptr<const Property>> props {};
    props.reserve(20);

    for (int32_t i {0}; i < 20; i++) {
        string prop_name {static_cast<string&&>(strex("Value{}", i))};
        props.emplace_back(registrar.RegisterProperty({"Common", "string", prop_name, "Mutable", "Persistent", "PublicSync"}));
    }

    Properties base {&registrar};
    Properties derived {&registrar, &base};

    auto string_bytes {[](string_view value) -> span<const uint8_t> { return {reinterpret_cast<const uint8_t*>(value.data()), value.size()}; }};
    string large_value {string(5000, 'L')};

    for (size_t i {0}; i < 17; i++) {
        string value {i == 0 ? large_value : strex("value-{}", i).str()};
        derived.SetRawData(props[i], string_bytes(value));
    }

    CHECK(derived.GetValue<string>(props[0]) == large_value);
    CHECK(derived.GetValue<string>(props[16]) == "value-16");

    derived.SetRawData(props[1], {});
    CHECK(derived.GetValue<string>(props[1]).empty());
    CHECK(derived.GetValue<string>(props[16]) == "value-16");

    derived.SetRawData(props[0], {});
    CHECK(derived.GetValue<string>(props[0]).empty());
    CHECK(derived.GetValue<string>(props[16]) == "value-16");

    string tail_value {"tail-after-index-release"};
    derived.SetRawData(props[19], string_bytes(tail_value));
    CHECK(derived.GetValue<string>(props[19]) == tail_value);
}

TEST_CASE("PropertiesOverlayDataKeepsNaturalAlignment")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"OverlayAlignedEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto flag_prop {registrar.RegisterProperty({"Common", "bool", "Flag", "Mutable", "Persistent", "PublicSync"})};
    auto hash_prop {registrar.RegisterProperty({"Common", "hstring", "HashValue", "Mutable", "Persistent", "PublicSync"})};
    auto wide_prop {registrar.RegisterProperty({"Common", "int64", "WideValue", "Mutable", "Persistent", "PublicSync"})};
    auto arr_prop {registrar.RegisterProperty({"Common", "int32[]", "ArrValue", "Mutable", "Persistent", "PublicSync"})};
    auto name_prop {registrar.RegisterProperty({"Common", "string", "Name", "Mutable", "Persistent", "PublicSync"})};
    auto ref_arr_prop {registrar.RegisterProperty({"Common", "RouteSnapshot[]", "RefArrValue", "Mutable", "Persistent", "PublicSync"})};
    auto dict_prop {registrar.RegisterProperty({"Common", "int32=>int32", "DictValue", "Mutable", "Persistent", "PublicSync"})};

    CHECK(flag_prop->GetDataAlignment() == 1);
    CHECK(hash_prop->GetDataAlignment() == sizeof(hstring::hash_t));
    CHECK(wide_prop->GetDataAlignment() == sizeof(int64_t));
    CHECK(arr_prop->GetDataAlignment() == sizeof(int32_t));
    CHECK(name_prop->GetDataAlignment() == 1);
    CHECK(ref_arr_prop->GetDataAlignment() == MAX_SERIALIZED_ALIGNMENT);
    CHECK(dict_prop->GetDataAlignment() == sizeof(int32_t));

    hstring base_hash {hashes.to_hashed_string("base-hash")};
    hstring overlay_hash {hashes.to_hashed_string("overlay-hash")};
    constexpr int64_t base_wide_value {0x1111111111111111};
    constexpr int64_t overlay_wide_value {0x2222222222222222};
    vector<int32_t> overlay_arr_value {1, 2, 3};

    Properties base {&registrar};
    base.SetValue<bool>(flag_prop, false);
    base.SetValue<hstring>(hash_prop, base_hash);
    base.SetValue<int64_t>(wide_prop, base_wide_value);

    auto is_aligned {[](const uint8_t* data, size_t alignment) -> bool { return reinterpret_cast<uintptr_t>(data) % alignment == 0; }};

    auto check_overlay_values {[&](const Properties& props) {
        auto flag_raw_data {props.GetRawData(flag_prop)};
        auto hash_raw_data {props.GetRawData(hash_prop)};
        auto wide_raw_data {props.GetRawData(wide_prop)};
        auto arr_raw_data {props.GetRawData(arr_prop)};

        REQUIRE(flag_raw_data.size() == sizeof(bool));
        REQUIRE(hash_raw_data.size() == sizeof(hstring::hash_t));
        REQUIRE(wide_raw_data.size() == sizeof(int64_t));
        REQUIRE(arr_raw_data.size() == overlay_arr_value.size() * sizeof(int32_t));
        CHECK(is_aligned(hash_raw_data.data(), sizeof(hstring::hash_t)));
        CHECK(is_aligned(wide_raw_data.data(), sizeof(int64_t)));
        CHECK(is_aligned(arr_raw_data.data(), sizeof(int32_t)));
        CHECK(props.GetValue<bool>(flag_prop));
        CHECK(props.GetValueFast<bool>(flag_prop));
        CHECK(props.GetValue<hstring>(hash_prop) == overlay_hash);
        CHECK(props.GetValueFast<hstring>(hash_prop) == overlay_hash);
        CHECK(props.GetValue<int64_t>(wide_prop) == overlay_wide_value);
        CHECK(props.GetValueFast<int64_t>(wide_prop) == overlay_wide_value);
        CHECK(props.GetValue<vector<int32_t>>(arr_prop) == overlay_arr_value);
    }};

    Properties derived {&registrar, &base};
    derived.SetValue<bool>(flag_prop, true);
    derived.SetValue<hstring>(hash_prop, overlay_hash);
    derived.SetValue<int64_t>(wide_prop, overlay_wide_value);
    derived.SetValue(arr_prop, overlay_arr_value);

    check_overlay_values(derived);

    Properties full_source {&registrar};
    full_source.SetValue<bool>(flag_prop, true);
    full_source.SetValue<hstring>(hash_prop, overlay_hash);
    full_source.SetValue<int64_t>(wide_prop, overlay_wide_value);
    full_source.SetValue(arr_prop, overlay_arr_value);

    Properties rebuilt_from_full {&registrar, &base};
    rebuilt_from_full.CopyFrom(full_source);

    check_overlay_values(rebuilt_from_full);

    // Rebuilt layout packs entries alignment-descending (stable by property index) with zero padding:
    // hash (8-byte hash storage) and wide share the strictest alignment, then arr, then flag
    {
        auto flag_raw_data {rebuilt_from_full.GetRawData(flag_prop)};
        auto hash_raw_data {rebuilt_from_full.GetRawData(hash_prop)};
        auto wide_raw_data {rebuilt_from_full.GetRawData(wide_prop)};
        auto arr_raw_data {rebuilt_from_full.GetRawData(arr_prop)};
        CHECK(wide_raw_data.data() == hash_raw_data.data() + hash_raw_data.size());
        CHECK(arr_raw_data.data() == wide_raw_data.data() + wide_raw_data.size());
        CHECK(flag_raw_data.data() == arr_raw_data.data() + arr_raw_data.size());
    }

    Properties cloned {rebuilt_from_full.Copy()};
    check_overlay_values(cloned);
}

TEST_CASE("PropertiesOverlayGrowthAccountsForRepackAlignment")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"OverlayGrowthEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto first_aligned_prop {registrar.RegisterProperty({"Common", "hstring[]", "FirstAligned", "Mutable", "Persistent", "PublicSync"})};
    auto second_aligned_prop {registrar.RegisterProperty({"Common", "hstring[]", "SecondAligned", "Mutable", "Persistent", "PublicSync"})};
    auto tail_prop {registrar.RegisterProperty({"Common", "string", "Tail", "Mutable", "Persistent", "PublicSync"})};
    auto growing_prop {registrar.RegisterProperty({"Common", "hstring[]", "Growing", "Mutable", "Persistent", "PublicSync"})};
    Properties base {&registrar};
    Properties derived {&registrar, &base};

    array<uint8_t, 1> first_data {1};
    array<uint8_t, 7> second_data {2, 2, 2, 2, 2, 2, 2};
    array<uint8_t, 5> tail_data {3, 3, 3, 3, 3};
    array<uint8_t, 16> growing_data {4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4};

    // Allocation order produces a 14-byte tail. Stable alignment-first repacking changes it to
    // 20 bytes, so a capacity selected only from the old tail is too small for the growing block
    derived.SetRawData(second_aligned_prop, second_data);
    derived.SetRawData(first_aligned_prop, first_data);
    derived.SetRawData(tail_prop, tail_data);

    CHECK_NOTHROW(derived.SetRawData(growing_prop, growing_data));
    CHECK(derived.GetRawData(growing_prop).size() == growing_data.size());
    CHECK(std::ranges::equal(derived.GetRawData(growing_prop), growing_data));
}

TEST_CASE("PropertiesOverlayDataReusesAlignmentPaddings")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"OverlayPaddingEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto first_flag_prop {registrar.RegisterProperty({"Common", "bool", "FirstFlag", "Mutable", "Persistent", "PublicSync"})};
    auto second_flag_prop {registrar.RegisterProperty({"Common", "bool", "SecondFlag", "Mutable", "Persistent", "PublicSync"})};
    auto short_prop {registrar.RegisterProperty({"Common", "uint16", "ShortValue", "Mutable", "Persistent", "PublicSync"})};
    auto int_prop {registrar.RegisterProperty({"Common", "uint32", "IntValue", "Mutable", "Persistent", "PublicSync"})};
    auto wide_prop {registrar.RegisterProperty({"Common", "int64", "WideValue", "Mutable", "Persistent", "PublicSync"})};

    Properties base {&registrar};
    Properties derived {&registrar, &base};

    // Tail extension keeps natural alignment and leaves paddings behind
    derived.SetValue<bool>(first_flag_prop, true);
    derived.SetValue<int64_t>(wide_prop, 0x2222222222222222);

    auto first_flag_data {derived.GetRawData(first_flag_prop).data()};
    CHECK(derived.GetRawData(wide_prop).data() == first_flag_data + 8);

    // Following allocations fill the alignment paddings instead of extending the overlay
    derived.SetValue<uint32_t>(int_prop, 0x33333333);
    CHECK(derived.GetRawData(int_prop).data() == first_flag_data + 4);

    derived.SetValue<uint16_t>(short_prop, 0x4444);
    CHECK(derived.GetRawData(short_prop).data() == first_flag_data + 2);

    derived.SetValue<bool>(second_flag_prop, true);
    CHECK(derived.GetRawData(second_flag_prop).data() == first_flag_data + 1);

    CHECK(derived.GetValue<bool>(first_flag_prop));
    CHECK(derived.GetValue<bool>(second_flag_prop));
    CHECK(derived.GetValue<uint16_t>(short_prop) == 0x4444);
    CHECK(derived.GetValue<uint32_t>(int_prop) == 0x33333333);
    CHECK(derived.GetValue<int64_t>(wide_prop) == 0x2222222222222222);

    // Freed hole is reused by the next allocation with a matching alignment
    derived.SetValue<int64_t>(wide_prop, 0);
    CHECK(derived.GetRawData(wide_prop).data() != first_flag_data + 8);

    derived.SetValue<int64_t>(wide_prop, 0x5555555555555555);
    CHECK(derived.GetRawData(wide_prop).data() == first_flag_data + 8);
    CHECK(derived.GetValue<int64_t>(wide_prop) == 0x5555555555555555);

    // Cloned overlay keeps the garbage accounting, so the freed hole stays reusable in the copy
    derived.SetValue<int64_t>(wide_prop, 0);

    Properties cloned {derived.Copy()};
    auto cloned_flag_data {cloned.GetRawData(first_flag_prop).data()};
    cloned.SetValue<int64_t>(wide_prop, 0x6666666666666666);
    CHECK(cloned.GetRawData(wide_prop).data() == cloned_flag_data + 8);
    CHECK(cloned.GetValue<int64_t>(wide_prop) == 0x6666666666666666);
}

TEST_CASE("PropertiesOverlayDataPrefersBestFitHole")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"OverlayBestFitEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto wide_prop {registrar.RegisterProperty({"Common", "int64", "WideValue", "Mutable", "Persistent", "PublicSync"})};
    auto flag_prop {registrar.RegisterProperty({"Common", "bool", "Flag", "Mutable", "Persistent", "PublicSync"})};
    auto first_int_prop {registrar.RegisterProperty({"Common", "uint32", "FirstIntValue", "Mutable", "Persistent", "PublicSync"})};
    auto second_int_prop {registrar.RegisterProperty({"Common", "uint32", "SecondIntValue", "Mutable", "Persistent", "PublicSync"})};
    auto short_prop {registrar.RegisterProperty({"Common", "uint16", "ShortValue", "Mutable", "Persistent", "PublicSync"})};
    auto third_int_prop {registrar.RegisterProperty({"Common", "uint32", "ThirdIntValue", "Mutable", "Persistent", "PublicSync"})};

    Properties base {&registrar};
    Properties derived {&registrar, &base};

    // Build the layout wide@0, first-int@8, flag@12, second-int@16 with a 3-byte padding hole at 13
    derived.SetValue<int64_t>(wide_prop, 0x2222222222222222);
    derived.SetValue<bool>(flag_prop, true);
    derived.SetValue<uint32_t>(first_int_prop, 0x33333333);
    derived.SetValue<uint32_t>(second_int_prop, 0x44444444);

    auto wide_data {derived.GetRawData(wide_prop).data()};
    auto flag_data {derived.GetRawData(flag_prop).data()};
    REQUIRE(derived.GetRawData(first_int_prop).data() == wide_data + 8);
    REQUIRE(flag_data == wide_data + 12);
    REQUIRE(derived.GetRawData(second_int_prop).data() == wide_data + 16);

    // Freeing the first int opens a 4-byte hole at 8 before the padding hole at 13
    derived.SetValue<uint32_t>(first_int_prop, 0);

    // Best-fit placement picks the smaller padding hole at 14, not the first fitting hole at 8
    derived.SetValue<uint16_t>(short_prop, 0x5555);
    CHECK(derived.GetRawData(short_prop).data() == flag_data + 2);

    // The exact-size hole at 8 is then reused by the next int
    derived.SetValue<uint32_t>(third_int_prop, 0x66666666);
    CHECK(derived.GetRawData(third_int_prop).data() == wide_data + 8);

    CHECK(derived.GetValue<int64_t>(wide_prop) == 0x2222222222222222);
    CHECK(derived.GetValue<bool>(flag_prop));
    CHECK(derived.GetValue<uint16_t>(short_prop) == 0x5555);
    CHECK(derived.GetValue<uint32_t>(second_int_prop) == 0x44444444);
    CHECK(derived.GetValue<uint32_t>(third_int_prop) == 0x66666666);
}

TEST_CASE("PropertiesOverlayDataStaysAlignedThroughRepack")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"OverlayRepackEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto flag_prop {registrar.RegisterProperty({"Common", "bool", "Flag", "Mutable", "Persistent", "PublicSync"})};
    auto int_prop {registrar.RegisterProperty({"Common", "uint32", "IntValue", "Mutable", "Persistent", "PublicSync"})};
    auto wide_prop {registrar.RegisterProperty({"Common", "int64", "WideValue", "Mutable", "Persistent", "PublicSync"})};
    auto name_prop {registrar.RegisterProperty({"Common", "string", "Name", "Mutable", "Persistent", "PublicSync"})};

    Properties base {&registrar};
    Properties derived {&registrar, &base};

    derived.SetValue<bool>(flag_prop, true);
    derived.SetValue<uint32_t>(int_prop, 0x33333333);
    derived.SetValue<int64_t>(wide_prop, 0x2222222222222222);

    auto is_aligned {[](const uint8_t* data, size_t alignment) -> bool { return reinterpret_cast<uintptr_t>(data) % alignment == 0; }};

    // Growing and shrinking string payloads force tail growth, garbage buildup and repacks
    for (size_t str_size : {100, 300, 50, 1000, 10, 500}) {
        derived.SetValue<string>(name_prop, string(str_size, 'x'));

        CHECK(derived.GetValue<string>(name_prop) == string(str_size, 'x'));
        CHECK(is_aligned(derived.GetRawData(int_prop).data(), sizeof(uint32_t)));
        CHECK(is_aligned(derived.GetRawData(wide_prop).data(), sizeof(int64_t)));
        CHECK(derived.GetValue<bool>(flag_prop));
        CHECK(derived.GetValue<uint32_t>(int_prop) == 0x33333333);
        CHECK(derived.GetValue<int64_t>(wide_prop) == 0x2222222222222222);
    }
}

TEST_CASE("NoDataBasePropertyStaysInTextAndLeavesDataBaseDocuments")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"NoDataBaseEntity", EngineSideKind::ServerSide, &hashes, &resolver};
    auto position {registrar.RegisterProperty({"Common", "int32", "Position", "Persistent", "NoDataBase", "CoreProperty"})};
    auto health {registrar.RegisterProperty({"Common", "int32", "Health", "Mutable", "Persistent", "NoSync"})};

    CHECK(position->IsPersistent());
    CHECK_FALSE(position->IsDataBaseStored());
    CHECK_FALSE(position->IsTemporary());
    CHECK(health->IsDataBaseStored());

    Properties props {&registrar};
    props.SetValue<int32_t>(position, 17);
    props.SetValue<int32_t>(health, 5);

    // The database document skips the property, while the text form that maps and the mapper use still carries it
    auto doc {PropertiesSerializer::SaveToDocument(&props, nullptr, hashes, resolver)};
    CHECK_FALSE(doc.Contains("Position"));
    CHECK(doc.Contains("Health"));

    auto text_data {props.SaveToText(nullptr)};
    CHECK(text_data.contains("Position"));

    Properties from_text {&registrar};
    REQUIRE_NOTHROW(from_text.ApplyFromText(text_data));
    CHECK(from_text.GetValue<int32_t>(position) == 17);

    // A value left in an old document does not override the current state
    auto stale {PropertiesSerializer::SaveToDocument(&props, nullptr, hashes, resolver)};
    stale.Emplace("Position", AnyData::Value {int64_t {99}});
    Properties loaded {&registrar};
    REQUIRE(PropertiesSerializer::LoadFromDocument(&loaded, stale, hashes, resolver));
    CHECK(loaded.GetValue<int32_t>(position) == 0);
    CHECK(loaded.GetValue<int32_t>(health) == 5);

    CHECK_THROWS_AS(registrar.RegisterProperty({"Common", "int32", "Orphan", "Mutable", "NoSync", "NoDataBase"}), VerificationException);
}

TEST_CASE("PropertiesSnapshotNeverTransmitsUnsyncedProperties")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"ItemSnapshotEntity", EngineSideKind::ServerSide, &hashes, &resolver};
    auto roof {registrar.RegisterProperty({"Common", "bool", "Roof", "Persistent", "CoreProperty"})};
    auto picture {registrar.RegisterProperty({"Common", "string", "Picture", "Persistent", "CoreProperty"})};
    auto local {registrar.RegisterProperty({"Common", "int32", "Local", "Mutable", "Persistent", "NoSync"})};
    auto count {registrar.RegisterProperty({"Common", "int32", "Count", "Mutable", "Persistent", "PublicSync"})};
    auto pic_map {registrar.RegisterProperty({"Common", "string", "PicMap", "Mutable", "Persistent", "PublicSync"})};
    auto owned {registrar.RegisterProperty({"Common", "int32", "Owned", "Mutable", "Persistent", "OwnerSync"})};
    auto secret {registrar.RegisterProperty({"Server", "string", "Secret", "Mutable", "Persistent"})};

    Properties base {&registrar};
    base.SetValue<string>(picture, "static-base");
    base.SetValue<int32_t>(local, 5);
    base.SetValue<int32_t>(count, 3);
    base.SetValue<string>(pic_map, "base-pic.png");
    base.SetValue<int32_t>(owned, 7);
    base.SetValue<string>(secret, "server-secret");

    Properties source {&registrar, &base};
    source.SetValue<bool>(roof, true);
    source.SetValue<string>(picture, "server-picture.png");
    source.SetValue<int32_t>(local, 99);
    source.SetValue<int32_t>(count, 7);
    source.SetValue<string>(pic_map, "changed-pic.png");
    source.SetValue<int32_t>(owned, 42);
    source.SetValue<string>(secret, "changed-secret");

    // Expected literals are written independently of the StoreData flags, so a snapshot that carries any
    // unsynced override fails the restore instead of blessing the current flag behavior
    auto check_snapshot {[&](const Properties& data_source, bool with_protected) {
        auto snapshot_chunks {MakeOwnedStoreData(data_source.StoreData(with_protected))};

        Properties target {&registrar, &base};
        target.RestoreData(snapshot_chunks);

        CHECK_FALSE(target.GetValue<bool>(roof));
        CHECK(target.GetValue<string>(picture) == "static-base");
        CHECK(target.GetValue<int32_t>(local) == 5);
        CHECK(target.GetValue<int32_t>(count) == 7);
        CHECK(target.GetValue<string>(pic_map) == "changed-pic.png");
        CHECK(target.GetValue<int32_t>(owned) == (with_protected ? 42 : 7));
        CHECK(target.GetValue<string>(secret) == "server-secret");
    }};

    Properties full_source {&registrar};
    full_source.CopyFrom(source);
    CHECK_FALSE(full_source.HasBaseProperties());

    // Alternate public and owner visibility through both cache slots per representation
    for (bool with_protected : {false, true, false}) {
        check_snapshot(source, with_protected);
        check_snapshot(full_source, with_protected);
    }

    // The prototype keeps its own literals after every snapshot above
    CHECK_FALSE(base.GetValue<bool>(roof));
    CHECK(base.GetValue<string>(picture) == "static-base");
    CHECK(base.GetValue<int32_t>(local) == 5);
    CHECK(base.GetValue<int32_t>(count) == 3);
    CHECK(base.GetValue<string>(pic_map) == "base-pic.png");
    CHECK(base.GetValue<int32_t>(owned) == 7);
    CHECK(base.GetValue<string>(secret) == "server-secret");

    // The server source still holds the unsynced overrides it changed
    CHECK(source.GetValue<bool>(roof));
    CHECK(source.GetValue<string>(picture) == "server-picture.png");

    // A synchronized string mutated after its snapshot was cached must appear in the next snapshot
    auto cached_chunks {MakeOwnedStoreData(source.StoreData(false))};
    Properties cached_target {&registrar, &base};
    cached_target.RestoreData(cached_chunks);
    CHECK(cached_target.GetValue<string>(pic_map) == "changed-pic.png");

    source.SetValue<string>(pic_map, "revised-pic.png");

    auto revised_chunks {MakeOwnedStoreData(source.StoreData(false))};
    Properties revised_target {&registrar, &base};
    revised_target.RestoreData(revised_chunks);
    CHECK(revised_target.GetValue<string>(pic_map) == "revised-pic.png");
}

TEST_CASE("PropertiesFullRestoreAndStoreDataEdges")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"FullRestoreEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto value_prop {registrar.RegisterProperty({"Common", "int32", "Value", "Mutable", "Persistent", "PublicSync"})};
    auto name_prop {registrar.RegisterProperty({"Common", "string", "Name", "Mutable", "Persistent", "PublicSync"})};

    Properties empty_complex {&registrar};

    auto empty_complex_data {empty_complex.StoreData(false)};
    CHECK(empty_complex_data.Data->size() == 2);
    CHECK(empty_complex_data.Sizes->size() == 2);

    Properties base {&registrar};
    base.SetValue<int32_t>(value_prop, 10);
    base.SetValue<string>(name_prop, "base");

    Properties full_source {&registrar};
    full_source.SetValue<int32_t>(value_prop, 77);
    full_source.SetValue<string>(name_prop, "full");

    auto full_data {full_source.StoreData(false)};

    Properties derived {&registrar, &base};
    derived.SetValue<int32_t>(value_prop, 25);
    CHECK(derived.GetValue<int32_t>(value_prop) == 25);
    CHECK(derived.GetValue<string>(name_prop) == "base");

    derived.RestoreData(*full_data.Data, *full_data.Sizes);
    CHECK(derived.GetValue<int32_t>(value_prop) == 77);
    CHECK(derived.GetValue<string>(name_prop) == "full");
}

TEST_CASE("PropertiesTextRoundTrip")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"TextEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto tags_prop {registrar.RegisterProperty({"Common", "string[]", "Tags", "Mutable", "Persistent", "PublicSync"})};
    auto values_prop {registrar.RegisterProperty({"Common", "int32[]", "Values", "Mutable", "Persistent", "PublicSync"})};

    Properties props {&registrar};
    props.SetValue(tags_prop, vector<string> {"alpha", "beta", ""});
    props.SetValue(values_prop, vector<int32_t> {10, 20, 30});

    auto text_data {props.SaveToText(nullptr)};
    REQUIRE(text_data.contains("Tags"));
    REQUIRE(text_data.contains("Values"));

    Properties restored {&registrar};
    restored.ApplyFromText(text_data);

    CHECK(restored.GetValue<vector<string>>(tags_prop) == vector<string> {"alpha", "beta", ""});
    CHECK(restored.GetValue<vector<int32_t>>(values_prop) == vector<int32_t> {10, 20, 30});
}

TEST_CASE("PropertiesVectorPostSettersRunNewestFirst")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"VectorPostSetterEntity", EngineSideKind::ServerSide, &hashes, &resolver};
    auto prop {registrar.RegisterProperty({"Common", "int32[]", "Values", "Mutable", "Persistent", "PublicSync"})};
    Properties props {&registrar};
    props.SetEntity(reinterpret_cast<Entity*>(size_t {1}));
    vector<int32_t> calls {};
    prop->AddPostSetter([&](nptr<Entity>, ptr<const Property>) { calls.push_back(1); });
    prop->AddPostSetter([&](nptr<Entity>, ptr<const Property>) { calls.push_back(2); });

    props.SetValue(prop, vector<int32_t> {1});
    CHECK(calls == vector<int32_t> {2, 1});

    calls.clear();
    CHECK(props.SetValueIfUnchanged(prop, vector<int32_t> {2}));
    CHECK(calls == vector<int32_t> {2, 1});
}

TEST_CASE("PropertiesConditionalVectorRunsDurabilityBeforeOtherPostSetters")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"ConditionalPostSetterEntity", EngineSideKind::ServerSide, &hashes, &resolver};
    auto prop {registrar.RegisterProperty({"Common", "int32[]", "Values", "Mutable", "Persistent", "PublicSync"})};
    Properties props {&registrar};
    props.SetEntity(reinterpret_cast<Entity*>(size_t {1}));
    vector<int32_t> calls {};
    prop->AddPostSetter([&](nptr<Entity>, ptr<const Property>) { calls.push_back(1); });
    prop->AddConditionalFirstPostSetter([&](nptr<Entity>, ptr<const Property>) { calls.push_back(2); });
    prop->AddPostSetter([&](nptr<Entity>, ptr<const Property>) { calls.push_back(3); });

    props.SetValue(prop, vector<int32_t> {1});
    CHECK(calls == vector<int32_t> {3, 2, 1});

    calls.clear();
    CHECK(props.SetValueIfUnchanged(prop, vector<int32_t> {2}));
    CHECK(calls == vector<int32_t> {2, 3, 1});
    CHECK_THROWS_WITH(prop->AddConditionalFirstPostSetter([](nptr<Entity>, ptr<const Property>) { }), Catch::Matchers::ContainsSubstring("already registered"));
}

TEST_CASE("PropertiesConditionalVectorReportsCompletedFirstPostSetter")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"ConditionalFirstCompletionEntity", EngineSideKind::ServerSide, &hashes, &resolver};
    auto prop {registrar.RegisterProperty({"Common", "int32[]", "Values", "Mutable", "Persistent", "PublicSync"})};
    Properties props {&registrar};
    props.SetEntity(reinterpret_cast<Entity*>(size_t {1}));
    bool fail_first {true};
    bool first_completed {true};
    prop->AddFirstPostSetter([&](nptr<Entity>, ptr<const Property>) {
        if (fail_first) {
            throw std::runtime_error("First persistence callback failed");
        }
    });
    prop->AddPostSetter([](nptr<Entity>, ptr<const Property>) { throw std::runtime_error("Later notification failed"); });

    CHECK_THROWS_WITH(props.SetValueIfUnchanged(prop, vector<int32_t> {1}, {}, &first_completed), "First persistence callback failed");
    CHECK_FALSE(first_completed);

    fail_first = false;
    CHECK_THROWS_WITH(props.SetValueIfUnchanged(prop, vector<int32_t> {2}, {}, &first_completed), "Later notification failed");
    CHECK(first_completed);
}

TEST_CASE("PropertiesVectorCanRunDurabilityBeforeOtherPostSetters")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"DurableVectorEntity", EngineSideKind::ServerSide, &hashes, &resolver};
    auto prop {registrar.RegisterProperty({"Common", "int32[]", "Values", "Mutable", "Persistent", "PublicSync"})};
    Properties props {&registrar};
    props.SetEntity(reinterpret_cast<Entity*>(size_t {1}));
    vector<int32_t> calls {};
    prop->AddPostSetter([&](nptr<Entity>, ptr<const Property>) { calls.push_back(1); });
    prop->AddFirstPostSetter([&](nptr<Entity>, ptr<const Property>) { calls.push_back(2); });
    prop->AddPostSetter([&](nptr<Entity>, ptr<const Property>) { calls.push_back(3); });

    props.SetValue(prop, vector<int32_t> {1});
    CHECK(calls == vector<int32_t> {2, 3, 1});

    calls.clear();
    CHECK(props.SetValueIfUnchanged(prop, vector<int32_t> {2}));
    CHECK(calls == vector<int32_t> {2, 3, 1});

    vector<int32_t> raw_values {3};
    PropertyRawData raw {};
    raw.Set(raw_values.data(), raw_values.size() * sizeof(int32_t));
    calls.clear();
    props.SetValue(prop, raw);
    CHECK(calls == vector<int32_t> {2, 3, 1});

    raw_values = {4};
    raw.Set(raw_values.data(), raw_values.size() * sizeof(int32_t));
    calls.clear();
    props.SetValueFromData(prop, raw);
    CHECK(calls == vector<int32_t> {2, 3, 1});
}

TEST_CASE("PropertiesRestoreCoreIdListRejectsOtherProperties")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"InvalidRecoveryEntity", EngineSideKind::ServerSide, &hashes, &resolver};
    auto prop {registrar.RegisterProperty({"Common", "int32[]", "Values", "Mutable", "Persistent", "PublicSync"})};
    Properties props {&registrar};
    props.SetEntity(reinterpret_cast<Entity*>(size_t {1}));
    props.SetValue(prop, vector<int32_t> {7});

    CHECK_THROWS_WITH(props.RestoreCoreIdListAfterCallbackFailure(prop, vector<ident_t> {ident_t {1}}), Catch::Matchers::ContainsSubstring("server-only persistent core property"));
    CHECK(props.GetValue<vector<int32_t>>(prop) == vector<int32_t> {7});
}

TEST_CASE("PropertiesFirstPostSetterRejectsNonStoredArrays")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"InvalidFirstPostSetterEntity", EngineSideKind::ServerSide, &hashes, &resolver};
    auto scalar {registrar.RegisterProperty({"Common", "int32", "Scalar", "Mutable", "Persistent", "PublicSync"})};
    auto virtual_array {registrar.RegisterProperty({"Common", "int32[]", "VirtualArray", "Virtual"})};

    CHECK_THROWS_WITH(scalar->AddFirstPostSetter([](nptr<Entity>, ptr<const Property>) { }), Catch::Matchers::ContainsSubstring("stored array property"));
    CHECK_THROWS_WITH(virtual_array->AddFirstPostSetter([](nptr<Entity>, ptr<const Property>) { }), Catch::Matchers::ContainsSubstring("stored array property"));
}

TEST_CASE("PropertiesConditionalVectorRejectsTransformedProposal")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"ConditionalVectorTransformEntity", EngineSideKind::ServerSide, &hashes, &resolver};
    auto prop {registrar.RegisterProperty({"Common", "int32[]", "Values", "Mutable", "Persistent", "PublicSync"})};
    Properties props {&registrar};
    props.SetEntity(reinterpret_cast<Entity*>(size_t {1}));
    props.SetValue(prop, vector<int32_t> {1, 2});
    bool setter_called {};
    bool post_called {};
    prop->AddSetter([&](nptr<Entity>, ptr<const Property>, PropertyRawData& proposal) {
        setter_called = true;
        proposal.Set(nullptr, 0);
    });
    prop->AddPostSetter([&](nptr<Entity>, ptr<const Property>) { post_called = true; });
    function<bool(PropertyRawData&, bool)> validator {[](PropertyRawData& proposal, bool changed) -> bool { return !changed && proposal.GetSize() != 0; }};

    CHECK_FALSE(props.SetValueIfUnchanged(prop, vector<int32_t> {2}, validator));
    CHECK(setter_called);
    CHECK_FALSE(post_called);
    CHECK(props.GetValue<vector<int32_t>>(prop) == vector<int32_t> {1, 2});
}

TEST_CASE("PropertiesConditionalVectorRetainsValidatorMutation")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"ConditionalVectorEntity", EngineSideKind::ServerSide, &hashes, &resolver};
    auto prop {registrar.RegisterProperty({"Common", "int32[]", "Values", "Mutable", "Persistent", "PublicSync"})};
    Properties props {&registrar};
    props.SetValue(prop, vector<int32_t> {1});

    bool saw_change {true};
    function<bool(PropertyRawData&, bool)> validator {[&](PropertyRawData&, bool changed) -> bool {
        saw_change = changed;
        props.SetValue(prop, vector<int32_t> {2});
        return true;
    }};

    bool updated {props.SetValueIfUnchanged(prop, vector<int32_t> {3}, validator)};
    CHECK_FALSE(saw_change);
    CHECK_FALSE(updated);
    CHECK(props.GetValue<vector<int32_t>>(prop) == vector<int32_t> {2});
}

TEST_CASE("PropertiesApplyFromTextErrorsAndSkips")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"ApplyTextEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto value_prop {registrar.RegisterProperty({"Common", "int32", "Value", "Mutable", "Persistent", "PublicSync"})};
    auto client_only_prop {registrar.RegisterProperty({"Client", "int32", "ClientOnlyValue", "Mutable"})};
    (void)client_only_prop;
    auto virtual_prop {registrar.RegisterProperty({"Common", "int32", "VirtualValue", "Mutable", "Virtual"})};
    auto temp_prop {registrar.RegisterProperty({"Common", "int32", "TempValue", "Mutable", "NoSync"})};

    Properties props {&registrar};

    CHECK_NOTHROW(props.ApplyFromText(map<string, string> {{"$meta", "ignored"}, {"_technical", "ignored"}, {"Value", "42"}}));
    CHECK(props.GetValue<int32_t>(value_prop) == 42);

    CHECK_NOTHROW(props.ApplyFromText(map<string, string> {{"ClientOnlyValue", "17"}}));
    CHECK_THROWS(props.ApplyFromText(map<string, string> {{"MissingValue", "1"}}));
    CHECK_THROWS(props.ApplyFromText(map<string, string> {{string(virtual_prop->GetName()), "1"}}));
    CHECK_THROWS(props.ApplyFromText(map<string, string> {{string(temp_prop->GetName()), "1"}}));
    CHECK_THROWS(props.ApplyFromText(map<string, string> {{"Value", "not-an-int"}}));
}

TEST_CASE("PropertiesHashAndEnumConversions")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"TypedEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto hash_prop {registrar.RegisterProperty({"Common", "hstring", "HashValue", "Mutable", "Persistent", "PublicSync"})};
    auto enum_prop {registrar.RegisterProperty({"Common", "Mode", "ModeValue", "Mutable", "Persistent", "PublicSync"})};

    Properties props {&registrar};
    props.SetValue<hstring>(hash_prop, hashes.to_hashed_string("alpha"));
    props.SetValueAsInt(enum_prop->GetRegIndex(), 2);

    CHECK(props.GetValue<hstring>(hash_prop) == hashes.to_hashed_string("alpha"));
    CHECK(props.GetValueAsInt(enum_prop->GetRegIndex()) == 2);

    auto text_data {props.SaveToText(nullptr)};
    REQUIRE(text_data.contains("HashValue"));
    REQUIRE(text_data.contains("ModeValue"));
    CHECK(text_data["HashValue"] == "alpha");
    CHECK(text_data["ModeValue"] == "ModeB");

    Properties restored {&registrar};
    restored.ApplyFromText(text_data);
    CHECK(restored.GetValue<hstring>(hash_prop) == hashes.to_hashed_string("alpha"));
    CHECK(restored.GetValueAsInt(enum_prop->GetRegIndex()) == 2);

    Properties from_any {&registrar};
    from_any.SetValueAsAnyProps(hash_prop->GetRegIndex(), any_t {string {"beta"}});
    from_any.SetValueAsAnyProps(enum_prop->GetRegIndex(), any_t {string {"ModeA"}});
    CHECK(from_any.GetValue<hstring>(hash_prop) == hashes.to_hashed_string("beta"));
    CHECK(from_any.GetValueAsInt(enum_prop->GetRegIndex()) == 1);
}

TEST_CASE("PropertiesRejectNonFiniteFloatValues")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"FiniteFloatEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto float32_prop {registrar.RegisterProperty({"Common", "float32", "FloatValue", "Mutable", "Persistent", "PublicSync"})};
    auto float64_prop {registrar.RegisterProperty({"Common", "float64", "DoubleValue", "Mutable", "Persistent", "PublicSync"})};
    auto float_arr_prop {registrar.RegisterProperty({"Common", "float32[]", "FloatValues", "Mutable", "Persistent", "PublicSync"})};
    auto waypoint_prop {registrar.RegisterProperty({"Common", "Waypoint", "Position", "Mutable", "Persistent", "PublicSync"})};
    auto float_dict_key_prop {registrar.RegisterProperty({"Common", "float32=>int32", "FloatKeys", "Mutable", "Persistent", "PublicSync"})};
    auto float_dict_value_prop {registrar.RegisterProperty({"Common", "int32=>float32", "FloatValuesById", "Mutable", "Persistent", "PublicSync"})};

    Properties props {&registrar};

    CHECK_THROWS(props.SetValue<float32_t>(float32_prop, std::numeric_limits<float32_t>::quiet_NaN()));
    CHECK_THROWS(props.SetValue<float64_t>(float64_prop, std::numeric_limits<float64_t>::infinity()));
    CHECK_THROWS(props.SetValue(float_arr_prop, vector<float32_t> {1.0f, std::numeric_limits<float32_t>::infinity()}));

    PropertyRawData raw_float_data {};
    float32_t raw_float {std::numeric_limits<float32_t>::quiet_NaN()};
    raw_float_data.SetAs<float32_t>(raw_float);
    CHECK_THROWS(props.SetValue(float32_prop, raw_float_data));

    array<uint8_t, sizeof(int32_t) + sizeof(float32_t) + sizeof(bool)> raw_waypoint {};
    float32_t raw_distance {std::numeric_limits<float32_t>::infinity()};
    memory::copy(raw_waypoint.data() + sizeof(int32_t), &raw_distance, sizeof(raw_distance));

    PropertyRawData raw_waypoint_data {};
    raw_waypoint_data.Set(raw_waypoint.data(), raw_waypoint.size());
    CHECK_THROWS(props.SetValue(waypoint_prop, raw_waypoint_data));

    array<uint8_t, sizeof(float32_t) + sizeof(int32_t)> raw_float_key_dict {};
    memory::copy(raw_float_key_dict.data(), &raw_distance, sizeof(raw_distance));

    PropertyRawData raw_float_key_dict_data {};
    raw_float_key_dict_data.Set(raw_float_key_dict.data(), raw_float_key_dict.size());
    CHECK_THROWS(props.SetValue(float_dict_key_prop, raw_float_key_dict_data));

    array<uint8_t, sizeof(int32_t) + sizeof(float32_t)> raw_float_value_dict {};
    memory::copy(raw_float_value_dict.data() + sizeof(int32_t), &raw_distance, sizeof(raw_distance));

    PropertyRawData raw_float_value_dict_data {};
    raw_float_value_dict_data.Set(raw_float_value_dict.data(), raw_float_value_dict.size());
    CHECK_THROWS(props.SetValue(float_dict_value_prop, raw_float_value_dict_data));
}

TEST_CASE("PropertiesEnumValueMigration")
{
    hash_storage hashes {};
    TestNameResolver resolver {};

    // A removed/renamed enum value "ModeLegacy" should migrate to "ModeA" on load instead of failing resolution
    resolver.AddMigrationRule(hashes.to_hashed_string("Enum"), hashes.to_hashed_string("Mode"), hashes.to_hashed_string("ModeLegacy"), hashes.to_hashed_string("ModeA"));

    PropertyRegistrar registrar {"EnumMigrationEntity", EngineSideKind::ServerSide, &hashes, &resolver};
    auto enum_prop {registrar.RegisterProperty({"Common", "Mode", "ModeValue", "Mutable", "Persistent", "PublicSync"})};

    Properties props {&registrar};

    // Removed value name resolves through the migration rule
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromValue(&props, enum_prop, AnyData::Value {string {"ModeLegacy"}}, hashes, resolver));
    CHECK(props.GetValueAsInt(enum_prop->GetRegIndex()) == 1);

    // Current value name still loads directly
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromValue(&props, enum_prop, AnyData::Value {string {"ModeB"}}, hashes, resolver));
    CHECK(props.GetValueAsInt(enum_prop->GetRegIndex()) == 2);

    // Unknown value without a migration rule still throws
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, enum_prop, AnyData::Value {string {"ModeNonexistent"}}, hashes, resolver));
}

TEST_CASE("PropertiesNameMigrationAppliesOnlyToStoredNames")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    resolver.AddMigrationRule(hashes.to_hashed_string("Property"), hashes.to_hashed_string("PropMigrationEntity"), hashes.to_hashed_string("OldFlag"), hashes.to_hashed_string("Flag"));

    PropertyRegistrar registrar {"PropMigrationEntity", EngineSideKind::ServerSide, &hashes, &resolver};
    auto flag_prop {registrar.RegisterProperty({"Common", "int32", "Flag", "Mutable", "Persistent", "PublicSync"})};

    // Live access resolves only the names registered now, never through the rule
    CHECK(registrar.FindProperty("Flag") == flag_prop);
    CHECK_FALSE(static_cast<bool>(registrar.FindProperty("OldFlag")));

    // Load access rewrites the retired stored name onto its replacement
    CHECK(registrar.FindPersistedProperty("OldFlag") == flag_prop);
    CHECK(registrar.FindPersistedProperty("Flag") == flag_prop);

    // Neither lookup invents a property that was never registered
    CHECK_FALSE(static_cast<bool>(registrar.FindProperty("MissingFlag")));
    CHECK_FALSE(static_cast<bool>(registrar.FindPersistedProperty("MissingFlag")));

    SECTION("A document carrying only the retired name loads into the replacement")
    {
        AnyData::Document doc {};
        doc.Emplace("OldFlag", int64_t {7});
        Properties props {&registrar};
        CHECK(PropertiesSerializer::LoadFromDocument(&props, doc, hashes, resolver));
        CHECK(props.GetValue<int32_t>(flag_prop) == 7);
    }

    SECTION("A stale retired key kept beside the current key loses to the current value")
    {
        AnyData::Document doc {};
        doc.Emplace("OldFlag", int64_t {7});
        doc.Emplace("Flag", int64_t {9});
        Properties props {&registrar};
        CHECK(PropertiesSerializer::LoadFromDocument(&props, doc, hashes, resolver));
        CHECK(props.GetValue<int32_t>(flag_prop) == 9);
    }

    SECTION("Two retired names of one property without the current name are ambiguous")
    {
        resolver.AddMigrationRule(hashes.to_hashed_string("Property"), hashes.to_hashed_string("PropMigrationEntity"), hashes.to_hashed_string("OlderFlag"), hashes.to_hashed_string("Flag"));
        AnyData::Document doc {};
        doc.Emplace("OlderFlag", int64_t {5});
        doc.Emplace("OldFlag", int64_t {7});
        Properties props {&registrar};
        CHECK_FALSE(PropertiesSerializer::LoadFromDocument(&props, doc, hashes, resolver));
    }

    SECTION("Property text migrates the retired name and rejects naming one property twice")
    {
        Properties props {&registrar};
        CHECK_NOTHROW(props.ApplyFromText(map<string, string> {{"OldFlag", "9"}}));
        CHECK(props.GetValue<int32_t>(flag_prop) == 9);
        CHECK_THROWS(props.ApplyFromText(map<string, string> {{"OldFlag", "9"}, {"Flag", "10"}}));
    }
}

TEST_CASE("PropertyRemoveSkipsRetiredValuesWithoutChangingOtherProperties")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    resolver.AddMigrationRule(hashes.to_hashed_string("Property"), hashes.to_hashed_string("RemovedPropertyEntity"), hashes.to_hashed_string("Retired"), hstring {});
    PropertyRegistrar registrar {"RemovedPropertyEntity", EngineSideKind::ServerSide, &hashes, &resolver};
    auto current {registrar.RegisterProperty({"Server", "int32", "Current", "Mutable", "Persistent"})};
    Properties props {&registrar};
    AnyData::Document document {};
    document.Emplace("Retired", string {"not an integer"});
    document.Emplace("Current", int64_t {17});

    CHECK_FALSE(registrar.FindPersistedProperty("Retired"));
    CHECK(PropertiesSerializer::LoadFromDocument(&props, document, hashes, resolver));
    CHECK(props.GetValue<int32_t>(current) == 17);
    CHECK_NOTHROW(props.ApplyFromText(map<string, string> {{"Retired", "not an integer"}, {"Current", "23"}}));
    CHECK(props.GetValue<int32_t>(current) == 23);
    CHECK_THROWS(props.ApplyFromText(map<string, string> {{"Unknown", "ignored only with an explicit rule"}}));

    PropertyRegistrar other {"OtherOwner", EngineSideKind::ServerSide, &hashes, &resolver};
    auto same_name {other.RegisterProperty({"Server", "int32", "Retired", "Mutable", "Persistent"})};
    Properties other_props {&other};

    CHECK_NOTHROW(other_props.ApplyFromText(map<string, string> {{"Retired", "31"}}));
    CHECK(other_props.GetValue<int32_t>(same_name) == 31);
}

TEST_CASE("DocumentMigratorsUseOriginalContextAndCommitTogether")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"MigratedDocument", EngineSideKind::ServerSide, &hashes, &resolver};
    auto first {registrar.RegisterProperty({"Server", "hstring", "First", "Mutable", "Persistent"})};
    auto second {registrar.RegisterProperty({"Server", "hstring", "Second", "Mutable", "Persistent"})};
    first->SetMigratorName("FirstFunc");
    second->SetMigratorName("SecondFunc");
    first->SetMigrator([](const AnyData::Value& value, const AnyData::Document& original) -> optional<AnyData::Value> {
        CHECK(value.AsString() == "old-first");
        CHECK(original["_Proto"].AsString() == "LegacyProto");
        CHECK(original[original.Contains("Second") ? "Second" : "OldSecond"].AsString() == "old-second");

        return AnyData::Value {string {"new-first"}};
    });

    AnyData::Document document {};
    document.Emplace("First", string {"old-first"});
    document.Emplace("Second", string {"old-second"});
    document.Emplace("_Opaque", string {"preserved"});
    document.Emplace("_Proto", string {"LegacyProto"});

    SECTION("SuccessfulStaging")
    {
        second->SetMigrator([](const AnyData::Value&, const AnyData::Document& original) -> optional<AnyData::Value> {
            CHECK(original["First"].AsString() == "old-first");

            return AnyData::Value {string {"new-second"}};
        });

        AnyData::Document updates {};

        CHECK(PropertiesSerializer::MigrateDocument(&registrar, document, &updates, AnyData::Value {string {"CurrentProto"}}));
        CHECK(updates.Size() == 3);
        CHECK(updates["_Proto"].AsString() == "CurrentProto");
        CHECK(document["_Proto"].AsString() == "CurrentProto");
        CHECK(!updates.Contains("_Opaque"));
        CHECK(document["First"].AsString() == "new-first");
        CHECK(document["Second"].AsString() == "new-second");
        CHECK(document["_Opaque"].AsString() == "preserved");
    }

    SECTION("ExceptionPreservesWholeDocument")
    {
        second->SetMigrator([](const AnyData::Value&, const AnyData::Document&) -> optional<AnyData::Value> { throw GenericException("Rejected fixture"); });
        AnyData::Document updates {};

        CHECK_THROWS_AS(PropertiesSerializer::MigrateDocument(&registrar, document, &updates, AnyData::Value {string {"CurrentProto"}}), GenericException);
        CHECK(document["_Proto"].AsString() == "LegacyProto");
        CHECK(updates.Empty());
        CHECK(document["First"].AsString() == "old-first");
        CHECK(document["Second"].AsString() == "old-second");
    }

    SECTION("UnboundMigratorRejectsDocument")
    {
        CHECK_THROWS_AS(PropertiesSerializer::MigrateDocument(&registrar, document), VerificationException);
        CHECK(document["First"].AsString() == "old-first");
    }

    SECTION("UnchangedValueKeepsSerializedRepresentation")
    {
        second->SetMigrator([](const AnyData::Value&, const AnyData::Document&) -> optional<AnyData::Value> { return std::nullopt; });

        CHECK(PropertiesSerializer::MigrateDocument(&registrar, document));
        CHECK(document["Second"].AsString() == "old-second");
    }

    SECTION("RenameRunsTheDestinationMigrator")
    {
        resolver.AddMigrationRule(hashes.to_hashed_string("Property"), hashes.to_hashed_string("MigratedDocument"), hashes.to_hashed_string("OldSecond"), hashes.to_hashed_string("Second"));
        document.Erase("Second");
        document.Emplace("OldSecond", string {"old-second"});
        second->SetMigrator([](const AnyData::Value& value, const AnyData::Document& original) -> optional<AnyData::Value> {
            CHECK(value.AsString() == "old-second");
            CHECK(original["First"].AsString() == "old-first");
            CHECK(original.Contains("OldSecond"));

            return AnyData::Value {string {"new-second"}};
        });

        CHECK(PropertiesSerializer::MigrateDocument(&registrar, document));
        CHECK(!document.Contains("OldSecond"));
        CHECK(document["Second"].AsString() == "new-second");
    }
}

TEST_CASE("PropertiesRetypedPropertyLoadsValuesStoredUnderItsFormerType")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"RetypedEntity", EngineSideKind::ServerSide, &hashes, &resolver};
    auto flag_prop {registrar.RegisterProperty({"Common", "bool", "Flag", "Mutable", "Persistent", "PublicSync"})};
    auto step_prop {registrar.RegisterProperty({"Common", "int16", "Step", "Mutable", "Persistent", "PublicSync"})};

    // A property keeps its name when its type changes, so a value saved under the former integer type loads in place
    AnyData::Document doc {};
    doc.Emplace("Flag", int64_t {7});
    doc.Emplace("Step", int64_t {12});
    Properties props {&registrar};
    REQUIRE(PropertiesSerializer::LoadFromDocument(&props, doc, hashes, resolver));
    CHECK(props.GetValue<bool>(flag_prop));
    CHECK(props.GetValue<int16_t>(step_prop) == 12);

    // A stored value the narrower type cannot hold fails the load instead of being truncated
    AnyData::Document out_of_range {};
    out_of_range.Emplace("Step", int64_t {100000});
    Properties rejected {&registrar};
    CHECK_FALSE(PropertiesSerializer::LoadFromDocument(&rejected, out_of_range, hashes, resolver));
}

TEST_CASE("PropertiesNumericWidthConversions")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"NumericWidthsEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto int8_prop {registrar.RegisterProperty({"Common", "int8", "Int8Value", "Mutable", "Persistent", "PublicSync"})};
    auto int16_prop {registrar.RegisterProperty({"Common", "int16", "Int16Value", "Mutable", "Persistent", "PublicSync"})};
    auto int32_prop {registrar.RegisterProperty({"Common", "int32", "Int32Value", "Mutable", "Persistent", "PublicSync"})};
    auto int64_prop {registrar.RegisterProperty({"Common", "int64", "Int64Value", "Mutable", "Persistent", "PublicSync"})};
    auto uint8_prop {registrar.RegisterProperty({"Common", "uint8", "UInt8Value", "Mutable", "Persistent", "PublicSync"})};
    auto uint16_prop {registrar.RegisterProperty({"Common", "uint16", "UInt16Value", "Mutable", "Persistent", "PublicSync"})};
    auto uint32_prop {registrar.RegisterProperty({"Common", "uint32", "UInt32Value", "Mutable", "Persistent", "PublicSync"})};
    auto bool_prop {registrar.RegisterProperty({"Common", "bool", "BoolValue", "Mutable", "Persistent", "PublicSync"})};
    auto float32_prop {registrar.RegisterProperty({"Common", "float32", "Float32Value", "Mutable", "Persistent", "PublicSync"})};
    auto float64_prop {registrar.RegisterProperty({"Common", "float64", "Float64Value", "Mutable", "Persistent", "PublicSync"})};
    auto string_prop {registrar.RegisterProperty({"Common", "string", "StringValue", "Mutable", "Persistent", "PublicSync"})};

    Properties props {&registrar};

    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromValue(&props, int8_prop, AnyData::Value {string {"-12"}}, hashes, resolver));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromValue(&props, int16_prop, AnyData::Value {float64_t {345.0}}, hashes, resolver));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromValue(&props, int32_prop, AnyData::Value {string {"True"}}, hashes, resolver));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromValue(&props, int64_prop, AnyData::Value {true}, hashes, resolver));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromValue(&props, uint8_prop, AnyData::Value {string {"7"}}, hashes, resolver));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromValue(&props, uint16_prop, AnyData::Value {float64_t {1024.0}}, hashes, resolver));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromValue(&props, uint32_prop, AnyData::Value {string {"false"}}, hashes, resolver));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromValue(&props, bool_prop, AnyData::Value {int64_t {2}}, hashes, resolver));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromValue(&props, bool_prop, AnyData::Value {float64_t {0.0}}, hashes, resolver));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromValue(&props, bool_prop, AnyData::Value {string {"True"}}, hashes, resolver));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromValue(&props, float32_prop, AnyData::Value {string {"1.25"}}, hashes, resolver));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromValue(&props, float64_prop, AnyData::Value {string {"False"}}, hashes, resolver));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromValue(&props, string_prop, AnyData::Value {true}, hashes, resolver));

    CHECK(props.GetValue<int8_t>(int8_prop) == -12);
    CHECK(props.GetValue<int16_t>(int16_prop) == 345);
    CHECK(props.GetValue<int32_t>(int32_prop) == 1);
    CHECK(props.GetValue<int64_t>(int64_prop) == 1);
    CHECK(props.GetValue<uint8_t>(uint8_prop) == 7);
    CHECK(props.GetValue<uint16_t>(uint16_prop) == 1024);
    CHECK(props.GetValue<uint32_t>(uint32_prop) == 0);
    CHECK(props.GetValue<bool>(bool_prop));
    CHECK(props.GetValue<float32_t>(float32_prop) == Catch::Approx(1.25f));
    CHECK(props.GetValue<float64_t>(float64_prop) == Catch::Approx(0.0));
    CHECK(props.GetValue<string>(string_prop) == "true");
    CHECK(PropertiesSerializer::SavePropertyToText(&props, string_prop, hashes, resolver) == "true");
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, string_prop, hashes, resolver) == AnyData::Value {string {"true"}});
}

TEST_CASE("PropertiesPlainDataValueAccessors")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"PlainAccessorsEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto int8_prop {registrar.RegisterProperty({"Common", "int8", "Int8Value", "Mutable", "Persistent", "PublicSync"})};
    auto int16_prop {registrar.RegisterProperty({"Common", "int16", "Int16Value", "Mutable", "Persistent", "PublicSync"})};
    auto int32_prop {registrar.RegisterProperty({"Common", "int32", "Int32Value", "Mutable", "Persistent", "PublicSync"})};
    auto int64_prop {registrar.RegisterProperty({"Common", "int64", "Int64Value", "Mutable", "Persistent", "PublicSync"})};
    auto uint8_prop {registrar.RegisterProperty({"Common", "uint8", "UInt8Value", "Mutable", "Persistent", "PublicSync"})};
    auto uint16_prop {registrar.RegisterProperty({"Common", "uint16", "UInt16Value", "Mutable", "Persistent", "PublicSync"})};
    auto uint32_prop {registrar.RegisterProperty({"Common", "uint32", "UInt32Value", "Mutable", "Persistent", "PublicSync"})};
    auto enum_prop {registrar.RegisterProperty({"Common", "Mode", "ModeValue", "Mutable", "Persistent", "PublicSync"})};
    auto bool_prop {registrar.RegisterProperty({"Common", "bool", "BoolValue", "Mutable", "Persistent", "PublicSync"})};
    auto float32_prop {registrar.RegisterProperty({"Common", "float32", "Float32Value", "Mutable", "Persistent", "PublicSync"})};
    auto float64_prop {registrar.RegisterProperty({"Common", "float64", "Float64Value", "Mutable", "Persistent", "PublicSync"})};
    auto fixed_hash_prop {registrar.RegisterProperty({"Common", "FixedHash", "FixedHashValue", "Mutable", "Persistent", "PublicSync"})};
    auto string_prop {registrar.RegisterProperty({"Common", "string", "StringValue", "Mutable", "Persistent", "PublicSync"})};
    auto disabled_prop {registrar.RegisterProperty({"Client", "int32", "ClientOnlyValue", "Mutable"})};
    auto readonly_prop {registrar.RegisterProperty({"Common", "int32", "ReadOnlyValue"})};
    auto virtual_prop {registrar.RegisterProperty({"Common", "int32", "VirtualValue", "Mutable", "Virtual"})};

    Properties props {&registrar};

    props.SetValueAsInt(int8_prop->GetRegIndex(), 12);
    props.SetValueAsInt(int16_prop->GetRegIndex(), -32000);
    props.SetValueAsInt(int32_prop->GetRegIndex(), -123456);
    props.SetValueAsInt(int64_prop->GetRegIndex(), -77);
    props.SetValueAsInt(uint8_prop->GetRegIndex(), 201);
    props.SetValueAsInt(uint16_prop->GetRegIndex(), 65000);
    props.SetValueAsInt(uint32_prop->GetRegIndex(), 123456);
    props.SetValueAsInt(enum_prop->GetRegIndex(), 2);
    props.SetValueAsInt(bool_prop->GetRegIndex(), 1);
    props.SetValueAsInt(float32_prop->GetRegIndex(), 13);
    props.SetValueAsInt(float64_prop->GetRegIndex(), -42);

    CHECK(props.GetValueAsInt(int8_prop->GetRegIndex()) == 12);
    CHECK(props.GetValueAsInt(int16_prop->GetRegIndex()) == -32000);
    CHECK(props.GetValueAsInt(int32_prop->GetRegIndex()) == -123456);
    CHECK(props.GetValueAsInt(int64_prop->GetRegIndex()) == -77);
    CHECK(props.GetValueAsInt(uint8_prop->GetRegIndex()) == 201);
    CHECK(props.GetValueAsInt(uint16_prop->GetRegIndex()) == 65000);
    CHECK(props.GetValueAsInt(uint32_prop->GetRegIndex()) == 123456);
    CHECK(props.GetValueAsInt(enum_prop->GetRegIndex()) == 2);
    CHECK(props.GetValueAsInt(bool_prop->GetRegIndex()) == 1);
    CHECK(props.GetValueAsInt(float32_prop->GetRegIndex()) == 13);
    CHECK(props.GetValueAsInt(float64_prop->GetRegIndex()) == -42);

    props.SetValueAsAny(int8_prop->GetRegIndex(), any_t {string {"11"}});
    props.SetValueAsAny(int16_prop->GetRegIndex(), any_t {string {"-1234"}});
    props.SetValueAsAny(int32_prop->GetRegIndex(), any_t {string {"56789"}});
    props.SetValueAsAny(int64_prop->GetRegIndex(), any_t {string {"-88"}});
    props.SetValueAsAny(uint8_prop->GetRegIndex(), any_t {string {"200"}});
    props.SetValueAsAny(uint16_prop->GetRegIndex(), any_t {string {"64000"}});
    props.SetValueAsAny(uint32_prop->GetRegIndex(), any_t {string {"12345"}});
    props.SetValueAsAny(enum_prop->GetRegIndex(), any_t {string {"1"}});
    props.SetValueAsAny(bool_prop->GetRegIndex(), any_t {string {"true"}});
    props.SetValueAsAny(float32_prop->GetRegIndex(), any_t {string {"13.5"}});
    props.SetValueAsAny(float64_prop->GetRegIndex(), any_t {string {"-42.25"}});
    props.SetValueAsAny(fixed_hash_prop->GetRegIndex(), any_t {string {"knife"}});

    CHECK(props.GetValueAsInt(int8_prop->GetRegIndex()) == 11);
    CHECK(props.GetValueAsInt(int16_prop->GetRegIndex()) == -1234);
    CHECK(props.GetValueAsInt(int32_prop->GetRegIndex()) == 56789);
    CHECK(props.GetValueAsInt(int64_prop->GetRegIndex()) == -88);
    CHECK(props.GetValueAsInt(uint8_prop->GetRegIndex()) == 200);
    CHECK(props.GetValueAsInt(uint16_prop->GetRegIndex()) == 64000);
    CHECK(props.GetValueAsInt(uint32_prop->GetRegIndex()) == 12345);
    CHECK(props.GetValueAsInt(enum_prop->GetRegIndex()) == 1);
    CHECK(props.GetValueAsInt(bool_prop->GetRegIndex()) == 1);
    CHECK(props.GetValue<float32_t>(float32_prop) == Catch::Approx(13.5f));
    CHECK(props.GetValue<float64_t>(float64_prop) == Catch::Approx(-42.25));
    CHECK(props.GetValue<hstring>(fixed_hash_prop) == hashes.to_hashed_string("knife"));

    CHECK(!props.GetValueAsAny(int8_prop->GetRegIndex()).empty());
    CHECK(props.GetValueAsAny(int16_prop->GetRegIndex()) == any_t {string {"-1234"}});
    CHECK(props.GetValueAsAny(int32_prop->GetRegIndex()) == any_t {string {"56789"}});
    CHECK(props.GetValueAsAny(int64_prop->GetRegIndex()) == any_t {string {"-88"}});
    CHECK(!props.GetValueAsAny(uint8_prop->GetRegIndex()).empty());
    CHECK(props.GetValueAsAny(uint16_prop->GetRegIndex()) == any_t {string {"64000"}});
    CHECK(props.GetValueAsAny(uint32_prop->GetRegIndex()) == any_t {string {"12345"}});
    CHECK(props.GetValueAsAny(enum_prop->GetRegIndex()) == any_t {string {"1"}});
    CHECK(props.GetValueAsAny(bool_prop->GetRegIndex()) == any_t {string {"true"}});
    CHECK(strvex(props.GetValueAsAny(float32_prop->GetRegIndex())).to_float32() == Catch::Approx(13.5f));
    CHECK(strvex(props.GetValueAsAny(float64_prop->GetRegIndex())).to_float64() == Catch::Approx(-42.25));
    CHECK(props.GetValueAsAny(fixed_hash_prop->GetRegIndex()) == any_t {string {"knife"}});

    props.SetValueAsIntProps(int8_prop->GetRegIndex(), -8);
    props.SetValueAsIntProps(int16_prop->GetRegIndex(), -1600);
    props.SetValueAsIntProps(int32_prop->GetRegIndex(), 32000);
    props.SetValueAsIntProps(int64_prop->GetRegIndex(), -64000);
    props.SetValueAsIntProps(uint8_prop->GetRegIndex(), 8);
    props.SetValueAsIntProps(uint16_prop->GetRegIndex(), 1600);
    props.SetValueAsIntProps(uint32_prop->GetRegIndex(), 32000);
    props.SetValueAsIntProps(enum_prop->GetRegIndex(), 2);
    props.SetValueAsIntProps(bool_prop->GetRegIndex(), 0);
    props.SetValueAsIntProps(float32_prop->GetRegIndex(), 15);
    props.SetValueAsIntProps(float64_prop->GetRegIndex(), -17);

    CHECK(props.GetValue<int8_t>(int8_prop) == -8);
    CHECK(props.GetValue<int16_t>(int16_prop) == -1600);
    CHECK(props.GetValue<int32_t>(int32_prop) == 32000);
    CHECK(props.GetValue<int64_t>(int64_prop) == -64000);
    CHECK(props.GetValue<uint8_t>(uint8_prop) == 8);
    CHECK(props.GetValue<uint16_t>(uint16_prop) == 1600);
    CHECK(props.GetValue<uint32_t>(uint32_prop) == 32000);
    CHECK(props.GetValueAsInt(enum_prop->GetRegIndex()) == 2);
    CHECK_FALSE(props.GetValue<bool>(bool_prop));
    CHECK(props.GetValue<float32_t>(float32_prop) == Catch::Approx(15.0f));
    CHECK(props.GetValue<float64_t>(float64_prop) == Catch::Approx(-17.0));

    hash_storage small_hashes {[](const_span<uint8_t> data) -> uint64_t {
        string_view text {reinterpret_cast<const char*>(data.data()), data.size()};
        return text == "SmallHash" ? uint64_t {7} : hash_storage::default_hash(data);
    }};
    TestNameResolver small_resolver {};
    PropertyRegistrar small_registrar {"PlainAccessorsHashEntity", EngineSideKind::ServerSide, &small_hashes, &small_resolver};
    auto hash_prop {small_registrar.RegisterProperty({"Common", "hstring", "HashValue", "Mutable", "Persistent", "PublicSync"})};
    hstring small_hash {small_hashes.to_hashed_string("SmallHash")};
    Properties small_props {&small_registrar};

    small_props.SetValueAsIntProps(hash_prop->GetRegIndex(), 7);
    CHECK(small_props.GetValue<hstring>(hash_prop) == small_hash);

    int32_t missing_property_index {std::numeric_limits<int32_t>::max()};

    CHECK_THROWS(props.GetValueAsInt(missing_property_index));
    CHECK_THROWS(props.GetValueAsAny(missing_property_index));
    CHECK_THROWS(props.SetValueAsInt(missing_property_index, 1));
    CHECK_THROWS(props.SetValueAsAny(missing_property_index, any_t {string {"1"}}));
    CHECK_THROWS(props.SetValueAsIntProps(missing_property_index, 1));

    CHECK_THROWS(props.GetValueAsInt(string_prop->GetRegIndex()));
    CHECK_THROWS(props.GetValueAsAny(string_prop->GetRegIndex()));
    CHECK_THROWS(props.SetValueAsInt(string_prop->GetRegIndex(), 1));
    CHECK_THROWS(props.SetValueAsAny(string_prop->GetRegIndex(), any_t {string {"text"}}));
    CHECK_THROWS(props.SetValueAsIntProps(string_prop->GetRegIndex(), 1));

    CHECK_THROWS(props.GetValueAsInt(disabled_prop->GetRegIndex()));
    CHECK_THROWS(props.GetValueAsAny(disabled_prop->GetRegIndex()));
    CHECK_THROWS(props.SetValueAsInt(disabled_prop->GetRegIndex(), 1));
    CHECK_THROWS(props.SetValueAsAny(disabled_prop->GetRegIndex(), any_t {string {"1"}}));
    CHECK_THROWS(props.SetValueAsIntProps(disabled_prop->GetRegIndex(), 1));

    CHECK_THROWS(props.SetValueAsIntProps(virtual_prop->GetRegIndex(), 1));
    CHECK_THROWS(props.SetValueAsIntProps(readonly_prop->GetRegIndex(), 1));

    CHECK_THROWS(props.GetValueAsInt(fixed_hash_prop->GetRegIndex()));
}

TEST_CASE("PropertiesNumericRangeValidation")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"NumericRangeEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto int8_prop {registrar.RegisterProperty({"Common", "int8", "Int8Value", "Mutable", "Persistent", "PublicSync"})};
    auto int64_prop {registrar.RegisterProperty({"Common", "int64", "Int64Value", "Mutable", "Persistent", "PublicSync"})};
    auto uint8_prop {registrar.RegisterProperty({"Common", "uint8", "UInt8Value", "Mutable", "Persistent", "PublicSync"})};
    auto float32_prop {registrar.RegisterProperty({"Common", "float32", "Float32Value", "Mutable", "Persistent", "PublicSync"})};
    auto float64_prop {registrar.RegisterProperty({"Common", "float64", "Float64Value", "Mutable", "Persistent", "PublicSync"})};

    Properties props {&registrar};

    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, int8_prop, AnyData::Value {int64_t {128}}, hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, int8_prop, AnyData::Value {float64_t {127.6}}, hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, uint8_prop, AnyData::Value {int64_t {-1}}, hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, uint8_prop, AnyData::Value {float64_t {-0.6}}, hashes, resolver));

    float64_t float32_overflow {static_cast<float64_t>(std::numeric_limits<float32_t>::max()) * 2.0};
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, float32_prop, AnyData::Value {float32_overflow}, hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, float32_prop, AnyData::Value {std::numeric_limits<float64_t>::infinity()}, hashes, resolver));

    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, int8_prop, "128", hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, uint8_prop, "-1", hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, int64_prop, "9223372036854775808", hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, int64_prop, "9223372036854775808.0", hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, int64_prop, "-9223372036854775809", hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, float32_prop, "3.5e38", hashes, resolver));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromText(&props, int8_prop, "127.4", hashes, resolver));
    CHECK(props.GetValue<int8_t>(int8_prop) == 127);

    string long_float_text {string {"1."} + string(1200, '0')};
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromText(&props, float32_prop, long_float_text, hashes, resolver));
    CHECK(props.GetValue<float32_t>(float32_prop) == Catch::Approx(1.0f));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromValue(&props, float32_prop, AnyData::Value {long_float_text}, hashes, resolver));
    CHECK(props.GetValue<float32_t>(float32_prop) == Catch::Approx(1.0f));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromValue(&props, float64_prop, AnyData::Value {long_float_text}, hashes, resolver));
    CHECK(props.GetValue<float64_t>(float64_prop) == Catch::Approx(1.0));
}

TEST_CASE("PropertiesValueRangeClamping")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"ValueRangeEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto health_prop {registrar.RegisterProperty({"Common", "int32", "Health", "Mutable", "Persistent", "PublicSync", "Min", "=", "0", "Max", "=", "100"})};
    auto offset_prop {registrar.RegisterProperty({"Common", "int8", "Offset", "Mutable", "Persistent", "PublicSync", "Min", "=", "-", "5", "Max", "=", "5"})};
    auto level_prop {registrar.RegisterProperty({"Common", "uint8", "Level", "Mutable", "Persistent", "PublicSync", "Max", "=", "10"})};
    auto ratio_prop {registrar.RegisterProperty({"Common", "float32", "Ratio", "Mutable", "Persistent", "PublicSync", "Min", "=", "0", ".", "5", "Max", "=", "1", ".", "5"})};
    auto scores_prop {registrar.RegisterProperty({"Common", "int32[]", "Scores", "Mutable", "Persistent", "PublicSync", "Min", "=", "0", "Max", "=", "9"})};
    auto free_prop {registrar.RegisterProperty({"Common", "int32", "Free", "Mutable", "Persistent", "PublicSync"})};

    CHECK(health_prop->HasValueRange());
    CHECK(health_prop->IsMinValueChecked());
    CHECK(health_prop->IsMaxValueChecked());
    CHECK(health_prop->GetMinValueAsInt() == 0);
    CHECK(health_prop->GetMaxValueAsInt() == 100);
    CHECK(offset_prop->GetMinValueAsInt() == -5);
    CHECK(!level_prop->IsMinValueChecked());
    CHECK(level_prop->IsMaxValueChecked());
    CHECK(ratio_prop->GetMinValueAsFloat() == Catch::Approx(0.5));
    CHECK(ratio_prop->GetMaxValueAsFloat() == Catch::Approx(1.5));
    CHECK(!free_prop->HasValueRange());

    Properties props {&registrar};

    props.SetValue<int32_t>(health_prop, 150);
    CHECK(props.GetValue<int32_t>(health_prop) == 100);
    props.SetValue<int32_t>(health_prop, -20);
    CHECK(props.GetValue<int32_t>(health_prop) == 0);
    props.SetValue<int32_t>(health_prop, 55);
    CHECK(props.GetValue<int32_t>(health_prop) == 55);

    props.SetValue<int8_t>(offset_prop, -100);
    CHECK(props.GetValue<int8_t>(offset_prop) == -5);
    props.SetValue<int8_t>(offset_prop, 100);
    CHECK(props.GetValue<int8_t>(offset_prop) == 5);

    props.SetValue<uint8_t>(level_prop, 200);
    CHECK(props.GetValue<uint8_t>(level_prop) == 10);

    props.SetValue<float32_t>(ratio_prop, 5.0f);
    CHECK(props.GetValue<float32_t>(ratio_prop) == Catch::Approx(1.5f));
    props.SetValue<float32_t>(ratio_prop, 0.0f);
    CHECK(props.GetValue<float32_t>(ratio_prop) == Catch::Approx(0.5f));

    // Every element of an array property is clamped, not just the payload as a whole
    props.SetValue(scores_prop, vector<int32_t> {-3, 4, 20});
    CHECK(props.GetValue<vector<int32_t>>(scores_prop) == vector<int32_t> {0, 4, 9});

    // The int/any script-facing accessors funnel into the same typed setter
    props.SetValueAsInt(health_prop->GetRegIndex(), 999);
    CHECK(props.GetValueAsInt(health_prop->GetRegIndex()) == 100);
    props.SetValueAsAny(health_prop->GetRegIndex(), any_t {string {"-7"}});
    CHECK(props.GetValueAsInt(health_prop->GetRegIndex()) == 0);

    // Raw property data assignment (network property messages) clamps as well
    PropertyRawData raw_data {};
    raw_data.SetAs<int32_t>(4242);
    props.SetValueFromData(health_prop, raw_data);
    CHECK(props.GetValue<int32_t>(health_prop) == 100);

    // Authored text and baked value deserialization clamp before the value reaches storage
    PropertiesSerializer::LoadPropertyFromText(&props, health_prop, "500", hashes, resolver);
    CHECK(props.GetValue<int32_t>(health_prop) == 100);
    PropertiesSerializer::LoadPropertyFromValue(&props, health_prop, AnyData::Value {int64_t {-9}}, hashes, resolver);
    CHECK(props.GetValue<int32_t>(health_prop) == 0);
    PropertiesSerializer::LoadPropertyFromText(&props, scores_prop, "-3 4 20", hashes, resolver);
    CHECK(props.GetValue<vector<int32_t>>(scores_prop) == vector<int32_t> {0, 4, 9});
}

TEST_CASE("PropertiesValueRangeClampingWithCallbacks")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"ValueRangeCallbackEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto health_prop {registrar.RegisterProperty({"Common", "int32", "Health", "Mutable", "Persistent", "PublicSync", "Min", "=", "0", "Max", "=", "100"})};

    Properties props {&registrar};
    props.SetEntity(reinterpret_cast<Entity*>(size_t {1}));

    int32_t setter_calls {0};
    int32_t post_setter_calls {0};
    int32_t last_setter_value {0};

    health_prop->AddSetter([&](nptr<Entity>, ptr<const Property>, PropertyRawData& prop_data) {
        setter_calls++;
        last_setter_value = prop_data.GetAs<int32_t>();
        prop_data.SetAs<int32_t>(last_setter_value + 50);
    });

    health_prop->AddPostSetter([&](nptr<Entity>, ptr<const Property>) { post_setter_calls++; });

    // Setters see the already clamped value, and their own result is clamped again before storage
    props.SetValue<int32_t>(health_prop, 400);
    CHECK(last_setter_value == 100);
    CHECK(props.GetValue<int32_t>(health_prop) == 100);
    CHECK(setter_calls == 1);
    CHECK(post_setter_calls == 1);

    // A write that the range swallows entirely is not a change, so no callback runs
    props.SetValue<int32_t>(health_prop, 500);
    CHECK(props.GetValue<int32_t>(health_prop) == 100);
    CHECK(setter_calls == 1);
    CHECK(post_setter_calls == 1);
}

TEST_CASE("PropertiesValueRangeRegistrationRejectsInvalidTags")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"ValueRangeRejectEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    // Only real int/float base types carry a range
    CHECK_THROWS(registrar.RegisterProperty({"Common", "bool", "BoolValue", "Mutable", "PublicSync", "Min", "=", "0"}));
    CHECK_THROWS(registrar.RegisterProperty({"Common", "Mode", "ModeValue", "Mutable", "PublicSync", "Max", "=", "1"}));
    CHECK_THROWS(registrar.RegisterProperty({"Common", "string", "StringValue", "Mutable", "PublicSync", "Min", "=", "1"}));
    CHECK_THROWS(registrar.RegisterProperty({"Common", "string=>int32", "DictValue", "Mutable", "PublicSync", "Max", "=", "5"}));

    // The bound has to fit the stored width and stay a valid literal
    CHECK_THROWS(registrar.RegisterProperty({"Common", "int8", "TooBigValue", "Mutable", "PublicSync", "Max", "=", "1000"}));
    CHECK_THROWS(registrar.RegisterProperty({"Common", "uint8", "NegativeValue", "Mutable", "PublicSync", "Min", "=", "-", "1"}));
    CHECK_THROWS(registrar.RegisterProperty({"Common", "int32", "FractionalValue", "Mutable", "PublicSync", "Min", "=", "0", ".", "5"}));
    CHECK_THROWS(registrar.RegisterProperty({"Common", "int32", "NotANumberValue", "Mutable", "PublicSync", "Min", "=", "abc"}));
    CHECK_THROWS(registrar.RegisterProperty({"Common", "int32", "MissingValue", "Mutable", "PublicSync", "Min"}));
    CHECK_THROWS(registrar.RegisterProperty({"Common", "int32", "MissingAssignValue", "Mutable", "PublicSync", "Min", "0", "1"}));

    // Contradictory or repeated declarations
    CHECK_THROWS(registrar.RegisterProperty({"Common", "int32", "InvertedValue", "Mutable", "PublicSync", "Min", "=", "10", "Max", "=", "5"}));
    CHECK_THROWS(registrar.RegisterProperty({"Common", "int32", "DuplicateValue", "Mutable", "PublicSync", "Min", "=", "1", "Min", "=", "2"}));

    // A valid declaration still registers after the rejected ones
    auto valid_prop {registrar.RegisterProperty({"Common", "int32", "ValidValue", "Mutable", "PublicSync", "Min", "=", "-", "10", "Max", "=", "10"})};
    CHECK(valid_prop->GetMinValueAsInt() == -10);
    CHECK(valid_prop->GetMaxValueAsInt() == 10);
}

TEST_CASE("PropertiesTextScalarWidthConversions")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"NumericTextWidthsEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto int8_prop {registrar.RegisterProperty({"Common", "int8", "Int8Value", "Mutable", "Persistent", "PublicSync"})};
    auto int16_prop {registrar.RegisterProperty({"Common", "int16", "Int16Value", "Mutable", "Persistent", "PublicSync"})};
    auto int64_prop {registrar.RegisterProperty({"Common", "int64", "Int64Value", "Mutable", "Persistent", "PublicSync"})};
    auto uint8_prop {registrar.RegisterProperty({"Common", "uint8", "UInt8Value", "Mutable", "Persistent", "PublicSync"})};
    auto uint16_prop {registrar.RegisterProperty({"Common", "uint16", "UInt16Value", "Mutable", "Persistent", "PublicSync"})};
    auto uint32_prop {registrar.RegisterProperty({"Common", "uint32", "UInt32Value", "Mutable", "Persistent", "PublicSync"})};
    auto float32_prop {registrar.RegisterProperty({"Common", "float32", "Float32Value", "Mutable", "Persistent", "PublicSync"})};
    auto float64_prop {registrar.RegisterProperty({"Common", "float64", "Float64Value", "Mutable", "Persistent", "PublicSync"})};
    auto bool_prop {registrar.RegisterProperty({"Common", "bool", "BoolValue", "Mutable", "Persistent", "PublicSync"})};

    Properties props {&registrar};

    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromText(&props, int8_prop, "-12", hashes, resolver));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromText(&props, int16_prop, "345", hashes, resolver));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromText(&props, int64_prop, "9876543210", hashes, resolver));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromText(&props, uint8_prop, "7", hashes, resolver));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromText(&props, uint16_prop, "1024", hashes, resolver));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromText(&props, uint32_prop, "65536", hashes, resolver));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromText(&props, float32_prop, "1.25", hashes, resolver));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromText(&props, float64_prop, "2.5", hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, int8_prop, "not-number", hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, float32_prop, "bad-float", hashes, resolver));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromText(&props, bool_prop, "True", hashes, resolver));
    CHECK(props.GetValue<bool>(bool_prop));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromText(&props, bool_prop, "0", hashes, resolver));
    CHECK_FALSE(props.GetValue<bool>(bool_prop));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromText(&props, bool_prop, "1", hashes, resolver));
    CHECK(props.GetValue<bool>(bool_prop));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromText(&props, bool_prop, "false", hashes, resolver));
    CHECK_FALSE(props.GetValue<bool>(bool_prop));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, bool_prop, "not-bool", hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, bool_prop, "Enabled", hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, bool_prop, "2", hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, bool_prop, "-1", hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, bool_prop, "0.5", hashes, resolver));

    CHECK(props.GetValue<int8_t>(int8_prop) == -12);
    CHECK(props.GetValue<int16_t>(int16_prop) == 345);
    CHECK(props.GetValue<int64_t>(int64_prop) == 9876543210);
    CHECK(props.GetValue<uint8_t>(uint8_prop) == 7);
    CHECK(props.GetValue<uint16_t>(uint16_prop) == 1024);
    CHECK(props.GetValue<uint32_t>(uint32_prop) == 65536);
    CHECK(props.GetValue<float32_t>(float32_prop) == Catch::Approx(1.25f));
    CHECK(props.GetValue<float64_t>(float64_prop) == Catch::Approx(2.5));
    CHECK_FALSE(props.GetValue<bool>(bool_prop));

    CHECK(PropertiesSerializer::SavePropertyToText(&props, int8_prop, hashes, resolver) == "-12");
    CHECK(PropertiesSerializer::SavePropertyToText(&props, int16_prop, hashes, resolver) == "345");
    CHECK(PropertiesSerializer::SavePropertyToText(&props, int64_prop, hashes, resolver) == "9876543210");
    CHECK(PropertiesSerializer::SavePropertyToText(&props, uint8_prop, hashes, resolver) == "7");
    CHECK(PropertiesSerializer::SavePropertyToText(&props, uint16_prop, hashes, resolver) == "1024");
    CHECK(PropertiesSerializer::SavePropertyToText(&props, uint32_prop, hashes, resolver) == "65536");
    CHECK(PropertiesSerializer::SavePropertyToText(&props, float32_prop, hashes, resolver) == "1.25");
    CHECK(PropertiesSerializer::SavePropertyToText(&props, float64_prop, hashes, resolver) == "2.5");
    CHECK(PropertiesSerializer::SavePropertyToText(&props, bool_prop, hashes, resolver) == "False");
}

TEST_CASE("PropertiesPrimitiveDictKeyTextConversions")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"PrimitiveDictKeyEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto labels_prop {registrar.RegisterProperty({"Common", "int8=>string", "Labels", "Mutable", "Persistent", "PublicSync"})};
    auto flags_prop {registrar.RegisterProperty({"Common", "uint16=>bool", "Flags", "Mutable", "Persistent", "PublicSync"})};
    auto samples_prop {registrar.RegisterProperty({"Common", "float64=>int8[]", "Samples", "Mutable", "Persistent", "PublicSync"})};

    auto labels_value {[]() {
        AnyData::Dict labels {};
        labels.Emplace("-7", string {"low"});
        labels.Emplace("12", string {"ridge line"});
        return AnyData::Value {std::move(labels)};
    }()};

    auto flags_value {[]() {
        AnyData::Dict flags {};
        flags.Emplace("7", true);
        flags.Emplace("1024", false);
        return AnyData::Value {std::move(flags)};
    }()};

    auto samples_value {[]() {
        AnyData::Array low_samples {};
        low_samples.EmplaceBack(int64_t {-3});
        low_samples.EmplaceBack(int64_t {0});

        AnyData::Array high_samples {};
        high_samples.EmplaceBack(int64_t {4});
        high_samples.EmplaceBack(int64_t {9});

        AnyData::Dict samples {};
        samples.Emplace("-0.5", AnyData::Value {std::move(low_samples)});
        samples.Emplace("1.25", AnyData::Value {std::move(high_samples)});
        return AnyData::Value {std::move(samples)};
    }()};

    Properties props {&registrar};
    props.SetValueAsAnyProps(labels_prop->GetRegIndex(), any_t {AnyData::ValueToString(labels_value)});
    props.SetValueAsAnyProps(flags_prop->GetRegIndex(), any_t {AnyData::ValueToString(flags_value)});
    props.SetValueAsAnyProps(samples_prop->GetRegIndex(), any_t {AnyData::ValueToString(samples_value)});

    CHECK(PropertiesSerializer::SavePropertyToValue(&props, labels_prop, hashes, resolver) == labels_value);
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, flags_prop, hashes, resolver) == flags_value);
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, samples_prop, hashes, resolver) == samples_value);

    auto text_data {props.SaveToText(nullptr)};
    REQUIRE(text_data.contains("Labels"));
    REQUIRE(text_data.contains("Flags"));
    REQUIRE(text_data.contains("Samples"));
    CHECK(text_data.at("Labels").find("-7") != string::npos);
    CHECK(text_data.at("Labels").find("ridge line") != string::npos);
    CHECK(text_data.at("Flags").find("1024") != string::npos);
    CHECK(text_data.at("Flags").find("False") != string::npos);
    CHECK(text_data.at("Samples").find("-0.5") != string::npos);
    CHECK(text_data.at("Samples").find("\"-3 0\"") != string::npos);
    CHECK(text_data.at("Samples").find("\"4 9\"") != string::npos);

    Properties restored {&registrar};
    restored.ApplyFromText(text_data);

    CHECK(PropertiesSerializer::SavePropertyToValue(&restored, labels_prop, hashes, resolver) == labels_value);
    CHECK(PropertiesSerializer::SavePropertyToValue(&restored, flags_prop, hashes, resolver) == flags_value);
    CHECK(PropertiesSerializer::SavePropertyToValue(&restored, samples_prop, hashes, resolver) == samples_value);
    CHECK(restored.SaveToText(nullptr) == text_data);
}

TEST_CASE("PropertiesBuiltinProtoReferenceSupport")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"ProtoTypedEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto item_prop {registrar.RegisterProperty({"Common", "ProtoItem", "ItemProto", "Mutable", "Persistent", "PublicSync"})};
    auto map_prop {registrar.RegisterProperty({"Common", "ProtoMap", "SpawnMapProto", "Mutable", "Persistent", "PublicSync", "Nullable"})};
    auto loot_sets_prop {registrar.RegisterProperty({"Common", "string=>ProtoItem[]", "LootSets", "Mutable", "Persistent", "PublicSync"})};

    CHECK(item_prop->GetBaseType().IsEntity);
    CHECK(item_prop->IsBaseTypeEntityProto());
    CHECK(item_prop->IsBaseTypeProtoReference());
    CHECK(map_prop->IsNullable());
    CHECK(loot_sets_prop->IsDictOfArray());
    CHECK(loot_sets_prop->IsBaseTypeEntityProto());
    CHECK(loot_sets_prop->IsBaseTypeProtoReference());

    auto loot_sets_value {[]() {
        AnyData::Array default_loot {};
        default_loot.EmplaceBack(string {"knife"});
        default_loot.EmplaceBack(string {"pistol"});

        AnyData::Array backup_loot {};
        backup_loot.EmplaceBack(string {"pistol"});

        AnyData::Dict loot_sets {};
        loot_sets.Emplace("default", AnyData::Value {std::move(default_loot)});
        loot_sets.Emplace("backup set", AnyData::Value {std::move(backup_loot)});
        return AnyData::Value {std::move(loot_sets)};
    }()};

    Properties props {&registrar};
    props.SetValueAsAnyProps(item_prop->GetRegIndex(), any_t {string {"knife"}});
    props.SetValueAsAnyProps(loot_sets_prop->GetRegIndex(), any_t {AnyData::ValueToString(loot_sets_value)});

    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromText(&props, map_prop, "", hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, item_prop, "", hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, item_prop, "missing_proto", hashes, resolver));

    CHECK(PropertiesSerializer::SavePropertyToValue(&props, item_prop, hashes, resolver) == AnyData::Value {string {"knife"}});
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, loot_sets_prop, hashes, resolver) == loot_sets_value);

    auto text_data {props.SaveToText(nullptr)};
    REQUIRE(text_data.contains("ItemProto"));
    REQUIRE(text_data.contains("LootSets"));
    CHECK(text_data.at("ItemProto") == "knife");
    CHECK(text_data.at("LootSets").find("backup set") != string::npos);
    CHECK(text_data.at("LootSets").find("knife") != string::npos);
    CHECK(text_data.at("LootSets").find("pistol") != string::npos);

    Properties restored {&registrar};
    restored.ApplyFromText(text_data);

    CHECK(PropertiesSerializer::SavePropertyToValue(&restored, item_prop, hashes, resolver) == AnyData::Value {string {"knife"}});
    CHECK(PropertiesSerializer::SavePropertyToValue(&restored, loot_sets_prop, hashes, resolver) == loot_sets_value);

    vector<uint8_t> all_data {};
    set<hstring> str_hashes {};
    restored.StoreAllData(all_data, str_hashes);

    CHECK(str_hashes.contains(hashes.to_hashed_string("knife")));
    CHECK(str_hashes.contains(hashes.to_hashed_string("pistol")));
}

TEST_CASE("PropertiesNullableProtoReferenceAcceptsRemovedMigrationTarget")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"RemovedProtoReferenceEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto respawn_map_prop {registrar.RegisterProperty({"Common", "ProtoMap", "RespawnMap", "Mutable", "Persistent", "PublicSync", "Nullable"})};
    auto required_map_prop {registrar.RegisterProperty({"Common", "ProtoMap", "RequiredMap", "Mutable", "Persistent", "PublicSync"})};
    hstring proto_rule {hashes.to_hashed_string("Proto")};
    hstring map_type {hashes.to_hashed_string("Map")};
    hstring removed_map {hashes.to_hashed_string("removed_map")};
    resolver.AddMigrationRule(proto_rule, map_type, removed_map, hstring {});

    Properties props {&registrar};
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromText(&props, respawn_map_prop, "removed_map", hashes, resolver));
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, respawn_map_prop, hashes, resolver) == AnyData::Value {string {""}});
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromValue(&props, respawn_map_prop, AnyData::Value {string {"removed_map"}}, hashes, resolver));
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, respawn_map_prop, hashes, resolver) == AnyData::Value {string {""}});
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, required_map_prop, "removed_map", hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, required_map_prop, AnyData::Value {string {"removed_map"}}, hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, respawn_map_prop, "missing_map", hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, respawn_map_prop, AnyData::Value {string {"missing_map"}}, hashes, resolver));
}

TEST_CASE("PropertiesSerializerRejectsInvalidTypedInputs")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"InvalidTypedEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto hash_prop {registrar.RegisterProperty({"Common", "hstring", "HashValue", "Mutable", "Persistent", "PublicSync"})};
    auto enum_prop {registrar.RegisterProperty({"Common", "Mode", "ModeValue", "Mutable", "Persistent", "PublicSync"})};
    auto item_prop {registrar.RegisterProperty({"Common", "ProtoItem", "ItemProto", "Mutable", "Persistent", "PublicSync"})};
    auto map_prop {registrar.RegisterProperty({"Common", "ProtoMap", "SpawnMapProto", "Mutable", "Persistent", "PublicSync", "Nullable"})};
    auto values_prop {registrar.RegisterProperty({"Common", "int32[]", "Values", "Mutable", "Persistent", "PublicSync"})};
    auto tags_prop {registrar.RegisterProperty({"Common", "string[]", "Tags", "Mutable", "Persistent", "PublicSync"})};
    auto labels_prop {registrar.RegisterProperty({"Common", "string=>string", "Labels", "Mutable", "Persistent", "PublicSync"})};
    auto loot_sets_prop {registrar.RegisterProperty({"Common", "string=>ProtoItem[]", "LootSets", "Mutable", "Persistent", "PublicSync"})};
    auto leader_prop {registrar.RegisterProperty({"Common", "string=>Waypoint", "LeaderWaypoint", "Mutable", "Persistent", "PublicSync"})};
    auto bool_prop {registrar.RegisterProperty({"Common", "bool", "BoolValue", "Mutable", "Persistent", "PublicSync"})};
    auto string_prop {registrar.RegisterProperty({"Common", "string", "StringValue", "Mutable", "Persistent", "PublicSync"})};

    Properties props {&registrar};

    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, hash_prop, AnyData::Value {int64_t {42}}, hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, enum_prop, AnyData::Value {true}, hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, enum_prop, AnyData::Value {int64_t {99}}, hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, bool_prop, AnyData::Value {string {"not-bool"}}, hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, bool_prop, AnyData::Value {AnyData::Array {}}, hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, string_prop, AnyData::Value {AnyData::Array {}}, hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, values_prop, AnyData::Value {int64_t {10}}, hashes, resolver));

    AnyData::Array invalid_numeric_values {};
    invalid_numeric_values.EmplaceBack(string {"not-a-number"});
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, values_prop, AnyData::Value {std::move(invalid_numeric_values)}, hashes, resolver));

    AnyData::Array invalid_tags {};
    invalid_tags.EmplaceBack(AnyData::Value {AnyData::Dict {}});
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, tags_prop, AnyData::Value {std::move(invalid_tags)}, hashes, resolver));

    AnyData::Dict invalid_labels {};
    invalid_labels.Emplace("alpha", AnyData::Value {AnyData::Array {}});
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, labels_prop, AnyData::Value {std::move(invalid_labels)}, hashes, resolver));

    AnyData::Dict invalid_loot_sets {};
    invalid_loot_sets.Emplace("default", AnyData::Value {string {"knife"}});
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, loot_sets_prop, AnyData::Value {std::move(invalid_loot_sets)}, hashes, resolver));

    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, leader_prop, AnyData::Value {AnyData::Array {}}, hashes, resolver));

    AnyData::Dict invalid_leader_value_type {};
    invalid_leader_value_type.Emplace("north", AnyData::Value {true});
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, leader_prop, AnyData::Value {std::move(invalid_leader_value_type)}, hashes, resolver));

    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, item_prop, AnyData::Value {string {""}}, hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, item_prop, AnyData::Value {string {"missing_proto"}}, hashes, resolver));

    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromValue(&props, map_prop, AnyData::Value {string {""}}, hashes, resolver));
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, map_prop, hashes, resolver) == AnyData::Value {string {""}});

    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromValue(&props, enum_prop, AnyData::Value {int64_t {1}}, hashes, resolver));
    CHECK(props.GetValueAsInt(enum_prop->GetRegIndex()) == 1);
}

TEST_CASE("PropertiesStoreAllDataAccumulatesHashesAcrossObjects")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"AccumulatedHashesEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto hash_prop {registrar.RegisterProperty({"Common", "hstring", "HashValue", "Mutable", "Persistent", "PublicSync"})};
    auto hash_array_prop {registrar.RegisterProperty({"Common", "hstring[]", "HashValues", "Mutable", "Persistent", "PublicSync"})};
    auto hash_dict_prop {registrar.RegisterProperty({"Common", "hstring=>hstring", "HashLookup", "Mutable", "Persistent", "PublicSync"})};

    Properties first {&registrar};
    first.SetValue<hstring>(hash_prop, hashes.to_hashed_string("alpha"));

    Properties second {&registrar};
    second.SetValue<hstring>(hash_prop, hashes.to_hashed_string("beta"));

    vector<uint8_t> all_data {};
    set<hstring> str_hashes {};

    first.StoreAllData(all_data, str_hashes);
    CHECK(str_hashes.contains(hashes.to_hashed_string("alpha")));
    CHECK_FALSE(str_hashes.contains(hashes.to_hashed_string("beta")));

    AnyData::Array hash_values {};
    hash_values.EmplaceBack(string {"gamma"});
    hash_values.EmplaceBack(string {""});
    hash_values.EmplaceBack(string {"delta"});
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromValue(&first, hash_array_prop, AnyData::Value {std::move(hash_values)}, hashes, resolver));

    AnyData::Dict hash_lookup {};
    hash_lookup.Emplace("route_alpha", string {"marker_beta"});
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromValue(&first, hash_dict_prop, AnyData::Value {std::move(hash_lookup)}, hashes, resolver));

    first.StoreAllData(all_data, str_hashes);
    CHECK(str_hashes.contains(hashes.to_hashed_string("gamma")));
    CHECK(str_hashes.contains(hashes.to_hashed_string("delta")));
    CHECK(str_hashes.contains(hashes.to_hashed_string("route_alpha")));
    CHECK(str_hashes.contains(hashes.to_hashed_string("marker_beta")));

    second.StoreAllData(all_data, str_hashes);
    CHECK(str_hashes.contains(hashes.to_hashed_string("alpha")));
    CHECK(str_hashes.contains(hashes.to_hashed_string("beta")));
}

TEST_CASE("PropertyRegistrarMetadataBranches")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"MetadataEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto high_group_prop {registrar.RegisterProperty({"Common", "int32", "HighPriority", "Mutable", "Persistent", "PublicSync", "Group", "=", "Main", "^", "10"})};
    auto low_group_prop {registrar.RegisterProperty({"Common", "int32", "LowPriority", "Mutable", "Persistent", "PublicSync", "Group", "=", "Main", "^", "-5", "Max", "=", "100", "Min", "=", "-100", "Quest", "=", "QuestA"})};
    auto component_prop {registrar.RegisterProperty({"Common", "bool", "Marker", "Component"})};
    auto component_value_prop {registrar.RegisterProperty({"Common", "int32", "Marker.Step", "Mutable", "Persistent", "PublicSync"})};
    auto core_prop {registrar.RegisterProperty({"Common", "int32", "CoreValue", "CoreProperty", "Persistent", "SharedProperty"})};
    auto resource_prop {registrar.RegisterProperty({"Common", "hstring", "ResourceHash", "Mutable", "Persistent", "PublicSync", "ModifiableByClient", "ModifiableByAnyClient", "Historical", "Resource", "ScriptFuncType", "=", "ResourceCallback"})};
    auto virtual_proto_prop {registrar.RegisterProperty({"Common", "ProtoItem", "VirtualProto", "Mutable", "Virtual", "NullGetterForProto", "Nullable"})};

    auto groups {registrar.GetPropertyGroups()};
    REQUIRE(groups.contains("Main"));
    REQUIRE(groups.at("Main").size() == 2);
    CHECK(groups.at("Main")[0] == low_group_prop);
    CHECK(groups.at("Main")[1] == high_group_prop);

    CHECK(registrar.GetComponents().contains("Marker"));
    CHECK(registrar.GetComponents().at("Marker") == component_prop);

    CHECK(component_prop->IsComponentItself());
    CHECK(component_value_prop->IsInComponent());
    CHECK(component_value_prop->GetComponentName() == "Marker");
    CHECK(component_value_prop->GetNameWithoutComponent() == "Step");
    CHECK(core_prop->IsCoreProperty());
    CHECK(resource_prop->IsBaseTypeResource());
    CHECK(resource_prop->IsModifiableByClient());
    CHECK(resource_prop->IsModifiableByAnyClient());
    CHECK(resource_prop->IsHistorical());
    CHECK(resource_prop->GetBaseScriptFuncType() == "ResourceCallback");
    CHECK(virtual_proto_prop->IsVirtual());
    CHECK(virtual_proto_prop->IsNullGetterForProto());
    CHECK(virtual_proto_prop->IsNullable());
}

TEST_CASE("PropertiesDictConversions")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"DictEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto counters_prop {registrar.RegisterProperty({"Common", "string=>int32", "Counters", "Mutable", "Persistent", "PublicSync"})};
    auto tags_prop {registrar.RegisterProperty({"Common", "Mode=>string[]", "ModeTags", "Mutable", "Persistent", "PublicSync"})};
    auto routes_prop {registrar.RegisterProperty({"Common", "hstring=>Mode", "RouteModes", "Mutable", "Persistent", "PublicSync"})};

    auto counters_value {[]() {
        AnyData::Dict counters {};
        counters.Emplace("alpha", int64_t {10});
        counters.Emplace("beta", int64_t {-5});
        return AnyData::Value {std::move(counters)};
    }()};

    auto tags_value {[]() {
        AnyData::Array mode_a_tags {};
        mode_a_tags.EmplaceBack(string {"front"});
        mode_a_tags.EmplaceBack(string {"rear gate"});

        AnyData::Array mode_b_tags {};
        mode_b_tags.EmplaceBack(string {""});
        mode_b_tags.EmplaceBack(string {"solo"});

        AnyData::Dict tags {};
        tags.Emplace("ModeA", AnyData::Value {std::move(mode_a_tags)});
        tags.Emplace("ModeB", AnyData::Value {std::move(mode_b_tags)});
        return AnyData::Value {std::move(tags)};
    }()};

    auto routes_value {[]() {
        AnyData::Dict routes {};
        routes.Emplace("north_route", string {"ModeB"});
        routes.Emplace("south route", string {"ModeA"});
        return AnyData::Value {std::move(routes)};
    }()};

    Properties props {&registrar};
    props.SetValueAsAnyProps(counters_prop->GetRegIndex(), any_t {AnyData::ValueToString(counters_value)});
    props.SetValueAsAnyProps(tags_prop->GetRegIndex(), any_t {AnyData::ValueToString(tags_value)});
    props.SetValueAsAnyProps(routes_prop->GetRegIndex(), any_t {AnyData::ValueToString(routes_value)});

    CHECK(PropertiesSerializer::SavePropertyToValue(&props, counters_prop, hashes, resolver) == counters_value);
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, tags_prop, hashes, resolver) == tags_value);
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, routes_prop, hashes, resolver) == routes_value);

    auto text_data {props.SaveToText(nullptr)};
    REQUIRE(text_data.contains("Counters"));
    REQUIRE(text_data.contains("ModeTags"));
    REQUIRE(text_data.contains("RouteModes"));
    CHECK(text_data.at("Counters") == "alpha 10 beta -5");
    CHECK(text_data.at("ModeTags").find("ModeA") != string::npos);
    CHECK(text_data.at("ModeTags").find("rear gate") != string::npos);
    CHECK(text_data.at("RouteModes").find("north_route") != string::npos);
    CHECK(text_data.at("RouteModes").find("south route") != string::npos);

    Properties restored {&registrar};
    restored.ApplyFromText(text_data);

    CHECK(PropertiesSerializer::SavePropertyToValue(&restored, counters_prop, hashes, resolver) == counters_value);
    CHECK(PropertiesSerializer::SavePropertyToValue(&restored, tags_prop, hashes, resolver) == tags_value);
    CHECK(PropertiesSerializer::SavePropertyToValue(&restored, routes_prop, hashes, resolver) == routes_value);
    CHECK(restored.SaveToText(nullptr) == text_data);
}

TEST_CASE("PropertiesComplexDataInteriorAlignment")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"ComplexAlignedEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto wide_dict_prop {registrar.RegisterProperty({"Common", "uint8=>int64", "WideDict", "Mutable", "Persistent", "PublicSync"})};
    auto str_dict_prop {registrar.RegisterProperty({"Common", "int32=>string", "StrDict", "Mutable", "Persistent", "PublicSync"})};
    auto arr_dict_prop {registrar.RegisterProperty({"Common", "int32=>int32[]", "ArrDict", "Mutable", "Persistent", "PublicSync"})};
    auto str_arr_prop {registrar.RegisterProperty({"Common", "string[]", "StrArr", "Mutable", "Persistent", "PublicSync"})};
    auto str_key_dict_prop {registrar.RegisterProperty({"Common", "string=>int64", "StrKeyDict", "Mutable", "Persistent", "PublicSync"})};
    auto ref_prop {registrar.RegisterProperty({"Common", "RouteSnapshot", "Snapshot", "Mutable", "Persistent", "PublicSync"})};

    CHECK(wide_dict_prop->GetDataAlignment() == sizeof(int64_t));
    CHECK(str_dict_prop->GetDataAlignment() == sizeof(uint32_t));
    CHECK(arr_dict_prop->GetDataAlignment() == sizeof(uint32_t));
    CHECK(str_arr_prop->GetDataAlignment() == sizeof(uint32_t));
    CHECK(str_key_dict_prop->GetDataAlignment() == sizeof(int64_t));
    CHECK(ref_prop->GetDataAlignment() == MAX_SERIALIZED_ALIGNMENT);
    CHECK(registrar.RegisterProperty({"Common", "hstring=>Mode", "HashKeyDict", "Mutable", "Persistent", "PublicSync"})->GetDataAlignment() == sizeof(hstring::hash_t));
    CHECK(registrar.RegisterProperty({"Common", "Mode=>string", "EnumKeyDict", "Mutable", "Persistent", "PublicSync"})->GetDataAlignment() == sizeof(uint32_t));
    CHECK(registrar.RegisterProperty({"Common", "int32=>RouteSnapshot", "RefDict", "Mutable", "Persistent", "PublicSync"})->GetDataAlignment() == MAX_SERIALIZED_ALIGNMENT);

    Properties props {&registrar};

    // dict<uint8, int64>: per entry the key is byte-aligned and the value is 8-aligned
    auto wide_dict_value {[]() {
        AnyData::Dict dict {};
        dict.Emplace("1", int64_t {0x1111111111111111});
        dict.Emplace("2", int64_t {-0x2222222222222222});
        return AnyData::Value {std::move(dict)};
    }()};

    PropertiesSerializer::LoadPropertyFromValue(&props, wide_dict_prop, wide_dict_value, hashes, resolver);

    {
        auto raw_data {props.GetRawData(wide_dict_prop)};
        REQUIRE(raw_data.size() == 32);
        CHECK(raw_data[0] == 1);
        CHECK(*reinterpret_cast<const int64_t*>(raw_data.data() + 8) == 0x1111111111111111);
        CHECK(raw_data[16] == 2);
        CHECK(*reinterpret_cast<const int64_t*>(raw_data.data() + 24) == -0x2222222222222222);

        for (size_t pad_pos : {1, 2, 3, 4, 5, 6, 7, 17, 18, 19, 20, 21, 22, 23}) {
            CHECK(raw_data[pad_pos] == 0);
        }
    }

    CHECK(PropertiesSerializer::SavePropertyToValue(&props, wide_dict_prop, hashes, resolver) == wide_dict_value);

    // dict<int32, string>: the second entry key re-aligns to 4 after the odd-length string payload
    auto str_dict_value {[]() {
        AnyData::Dict dict {};
        dict.Emplace("7", string {"abc"});
        dict.Emplace("8", string {"x"});
        return AnyData::Value {std::move(dict)};
    }()};

    PropertiesSerializer::LoadPropertyFromValue(&props, str_dict_prop, str_dict_value, hashes, resolver);

    {
        auto raw_data {props.GetRawData(str_dict_prop)};
        REQUIRE(raw_data.size() == 21);
        CHECK(*reinterpret_cast<const int32_t*>(raw_data.data()) == 7);
        CHECK(*reinterpret_cast<const uint32_t*>(raw_data.data() + 4) == 3);
        CHECK(raw_data[8] == 'a');
        CHECK(*reinterpret_cast<const int32_t*>(raw_data.data() + 12) == 8);
        CHECK(*reinterpret_cast<const uint32_t*>(raw_data.data() + 16) == 1);
        CHECK(raw_data[20] == 'x');
        CHECK(raw_data[11] == 0);
    }

    CHECK(PropertiesSerializer::SavePropertyToValue(&props, str_dict_prop, hashes, resolver) == str_dict_value);

    // dict<int32, int32[]>: key, count prefix and the packed element run stay 4-aligned
    auto arr_dict_value {[]() {
        AnyData::Array arr {};
        arr.EmplaceBack(int64_t {10});
        arr.EmplaceBack(int64_t {20});
        arr.EmplaceBack(int64_t {30});

        AnyData::Dict dict {};
        dict.Emplace("5", AnyData::Value {std::move(arr)});
        return AnyData::Value {std::move(dict)};
    }()};

    PropertiesSerializer::LoadPropertyFromValue(&props, arr_dict_prop, arr_dict_value, hashes, resolver);

    {
        auto raw_data {props.GetRawData(arr_dict_prop)};
        REQUIRE(raw_data.size() == 20);
        CHECK(*reinterpret_cast<const int32_t*>(raw_data.data()) == 5);
        CHECK(*reinterpret_cast<const uint32_t*>(raw_data.data() + 4) == 3);
        CHECK(*reinterpret_cast<const int32_t*>(raw_data.data() + 8) == 10);
        CHECK(*reinterpret_cast<const int32_t*>(raw_data.data() + 12) == 20);
        CHECK(*reinterpret_cast<const int32_t*>(raw_data.data() + 16) == 30);
    }

    CHECK(PropertiesSerializer::SavePropertyToValue(&props, arr_dict_prop, hashes, resolver) == arr_dict_value);

    // string[]: every length prefix re-aligns to 4 after a variable string payload
    props.SetValue(str_arr_prop, vector<string> {"a", "bc"});

    {
        auto raw_data {props.GetRawData(str_arr_prop)};
        REQUIRE(raw_data.size() == 18);
        CHECK(*reinterpret_cast<const uint32_t*>(raw_data.data()) == 2);
        CHECK(*reinterpret_cast<const uint32_t*>(raw_data.data() + 4) == 1);
        CHECK(raw_data[8] == 'a');
        CHECK(*reinterpret_cast<const uint32_t*>(raw_data.data() + 12) == 2);
        CHECK(raw_data[16] == 'b');
        CHECK(raw_data[17] == 'c');
        CHECK(raw_data[9] == 0);
        CHECK(raw_data[10] == 0);
        CHECK(raw_data[11] == 0);
    }

    CHECK(props.GetValue<vector<string>>(str_arr_prop) == vector<string> {"a", "bc"});

    // dict<string, int64>: the wide value re-aligns to 8 after the variable-length key
    auto str_key_dict_value {[]() {
        AnyData::Dict dict {};
        dict.Emplace("ab", int64_t {0x3333333333333333});
        dict.Emplace("c", int64_t {0x4444444444444444});
        return AnyData::Value {std::move(dict)};
    }()};

    PropertiesSerializer::LoadPropertyFromValue(&props, str_key_dict_prop, str_key_dict_value, hashes, resolver);

    {
        auto raw_data {props.GetRawData(str_key_dict_prop)};
        REQUIRE(raw_data.size() == 32);
        CHECK(*reinterpret_cast<const uint32_t*>(raw_data.data()) == 2);
        CHECK(raw_data[4] == 'a');
        CHECK(raw_data[5] == 'b');
        CHECK(*reinterpret_cast<const int64_t*>(raw_data.data() + 8) == 0x3333333333333333);
        CHECK(*reinterpret_cast<const uint32_t*>(raw_data.data() + 16) == 1);
        CHECK(raw_data[20] == 'c');
        CHECK(*reinterpret_cast<const int64_t*>(raw_data.data() + 24) == 0x4444444444444444);
        CHECK(raw_data[6] == 0);
        CHECK(raw_data[7] == 0);
        CHECK(raw_data[21] == 0);
    }

    CHECK(PropertiesSerializer::SavePropertyToValue(&props, str_key_dict_prop, hashes, resolver) == str_key_dict_value);

    // Ref-type blob: field-size prefixes re-align to 4, non-empty field payloads to the field alignment
    auto note_only_snapshot {[]() {
        AnyData::Dict fields {};
        fields.Emplace("Note", string {"hi"});
        return AnyData::Value {std::move(fields)};
    }()};

    PropertiesSerializer::LoadPropertyFromValue(&props, ref_prop, note_only_snapshot, hashes, resolver);

    {
        // Fields: Values(int32[]) Tags(hstring[]) Anchor(Waypoint) Note(string) - three empty prefixes, then the note
        auto raw_data {props.GetRawData(ref_prop)};
        REQUIRE(raw_data.size() == 18);
        CHECK(*reinterpret_cast<const uint32_t*>(raw_data.data()) == 0);
        CHECK(*reinterpret_cast<const uint32_t*>(raw_data.data() + 4) == 0);
        CHECK(*reinterpret_cast<const uint32_t*>(raw_data.data() + 8) == 0);
        CHECK(*reinterpret_cast<const uint32_t*>(raw_data.data() + 12) == 2);
        CHECK(raw_data[16] == 'h');
        CHECK(raw_data[17] == 'i');
    }

    CHECK(PropertiesSerializer::SavePropertyToValue(&props, ref_prop, hashes, resolver) == note_only_snapshot);

    hstring tag_hash {hashes.to_hashed_string("tag-one")};
    auto tags_only_snapshot {[&tag_hash]() {
        AnyData::Array tags {};
        tags.EmplaceBack(string {tag_hash.as_str()});

        AnyData::Dict fields {};
        fields.Emplace("Tags", AnyData::Value {std::move(tags)});
        return AnyData::Value {std::move(fields)};
    }()};

    PropertiesSerializer::LoadPropertyFromValue(&props, ref_prop, tags_only_snapshot, hashes, resolver);

    {
        // The 8-aligned hstring[] payload of the second field lands at offset 8 after two u32 prefixes
        auto raw_data {props.GetRawData(ref_prop)};
        REQUIRE(raw_data.size() == 16);
        CHECK(*reinterpret_cast<const uint32_t*>(raw_data.data()) == 0);
        CHECK(*reinterpret_cast<const uint32_t*>(raw_data.data() + 4) == sizeof(hstring::hash_t));
        CHECK(*reinterpret_cast<const hstring::hash_t*>(raw_data.data() + 8) == tag_hash.as_hash());
    }

    CHECK(PropertiesSerializer::SavePropertyToValue(&props, ref_prop, hashes, resolver) == tags_only_snapshot);
}

TEST_CASE("PropertiesOverlayRepackHandlesUnevenComplexSizes")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"OverlayUnevenEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto wide_prop {registrar.RegisterProperty({"Common", "int64", "WideValue", "Mutable", "Persistent", "PublicSync"})};
    auto str_arr_prop {registrar.RegisterProperty({"Common", "string[]", "StrArr", "Mutable", "Persistent", "PublicSync"})};
    auto int_prop {registrar.RegisterProperty({"Common", "uint32", "IntValue", "Mutable", "Persistent", "PublicSync"})};

    Properties base {&registrar};
    Properties derived {&registrar, &base};

    auto is_aligned {[](const uint8_t* data, size_t alignment) -> bool { return reinterpret_cast<uintptr_t>(data) % alignment == 0; }};

    derived.SetValue<int64_t>(wide_prop, 0x2222222222222222);
    derived.SetValue<uint32_t>(int_prop, 0x33333333);

    // The string-array entry size (18, 41, ... bytes) is not a multiple of its 4-byte alignment,
    // so repacks must insert aligned gaps for the entries that follow it in the pack order
    for (size_t str_size : {1, 25, 2, 100, 3, 50}) {
        derived.SetValue(str_arr_prop, vector<string> {string(str_size, 'x'), "bc"});

        CHECK(derived.GetValue<vector<string>>(str_arr_prop) == vector<string> {string(str_size, 'x'), "bc"});
        CHECK(is_aligned(derived.GetRawData(str_arr_prop).data(), sizeof(uint32_t)));
        CHECK(is_aligned(derived.GetRawData(wide_prop).data(), sizeof(int64_t)));
        CHECK(is_aligned(derived.GetRawData(int_prop).data(), sizeof(uint32_t)));
        CHECK(derived.GetValue<int64_t>(wide_prop) == 0x2222222222222222);
        CHECK(derived.GetValue<uint32_t>(int_prop) == 0x33333333);
    }

    Properties cloned {derived.Copy()};
    CHECK(cloned.GetValue<vector<string>>(str_arr_prop) == vector<string> {string(50, 'x'), "bc"});
    CHECK(cloned.GetValue<int64_t>(wide_prop) == 0x2222222222222222);
}

TEST_CASE("PropertiesNumericDictConversions")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"NumericDictEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto flags_prop {registrar.RegisterProperty({"Common", "int32=>bool", "Flags", "Mutable", "Persistent", "PublicSync"})};
    auto checkpoints_prop {registrar.RegisterProperty({"Common", "bool=>int32[]", "Checkpoints", "Mutable", "Persistent", "PublicSync"})};

    auto flags_value {[]() {
        AnyData::Dict flags {};
        flags.Emplace("-7", true);
        flags.Emplace("42", false);
        return AnyData::Value {std::move(flags)};
    }()};

    auto checkpoints_value {[]() {
        AnyData::Array false_points {};
        false_points.EmplaceBack(int64_t {0});
        false_points.EmplaceBack(int64_t {5});

        AnyData::Array true_points {};
        true_points.EmplaceBack(int64_t {11});
        true_points.EmplaceBack(int64_t {22});
        true_points.EmplaceBack(int64_t {33});

        AnyData::Dict checkpoints {};
        checkpoints.Emplace("False", AnyData::Value {std::move(false_points)});
        checkpoints.Emplace("True", AnyData::Value {std::move(true_points)});
        return AnyData::Value {std::move(checkpoints)};
    }()};

    Properties props {&registrar};
    props.SetValueAsAnyProps(flags_prop->GetRegIndex(), any_t {AnyData::ValueToString(flags_value)});
    props.SetValueAsAnyProps(checkpoints_prop->GetRegIndex(), any_t {AnyData::ValueToString(checkpoints_value)});

    CHECK(PropertiesSerializer::SavePropertyToValue(&props, flags_prop, hashes, resolver) == flags_value);
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, checkpoints_prop, hashes, resolver) == checkpoints_value);

    auto text_data {props.SaveToText(nullptr)};
    REQUIRE(text_data.contains("Flags"));
    REQUIRE(text_data.contains("Checkpoints"));
    CHECK(text_data.at("Flags") == "-7 True 42 False");
    CHECK(text_data.at("Checkpoints").find("False") != string::npos);
    CHECK(text_data.at("Checkpoints").find("\"0 5\"") != string::npos);
    CHECK(text_data.at("Checkpoints").find("True") != string::npos);
    CHECK(text_data.at("Checkpoints").find("\"11 22 33\"") != string::npos);

    Properties restored {&registrar};
    restored.ApplyFromText(text_data);

    CHECK(PropertiesSerializer::SavePropertyToValue(&restored, flags_prop, hashes, resolver) == flags_value);
    CHECK(PropertiesSerializer::SavePropertyToValue(&restored, checkpoints_prop, hashes, resolver) == checkpoints_value);
    CHECK(restored.SaveToText(nullptr) == text_data);
}

TEST_CASE("PropertiesSpecialValueDictArrays")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"SpecialDictEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto mode_sets_prop {registrar.RegisterProperty({"Common", "string=>Mode[]", "ModeSets", "Mutable", "Persistent", "PublicSync"})};
    auto route_tags_prop {registrar.RegisterProperty({"Common", "int32=>hstring[]", "RouteTags", "Mutable", "Persistent", "PublicSync"})};

    auto mode_sets_value {[]() {
        AnyData::Array primary_modes {};
        primary_modes.EmplaceBack(string {"ModeA"});
        primary_modes.EmplaceBack(string {"ModeB"});

        AnyData::Array reserve_modes {};
        reserve_modes.EmplaceBack(string {"ModeB"});

        AnyData::Dict mode_sets {};
        mode_sets.Emplace("primary", AnyData::Value {std::move(primary_modes)});
        mode_sets.Emplace("reserve squad", AnyData::Value {std::move(reserve_modes)});
        return AnyData::Value {std::move(mode_sets)};
    }()};

    auto route_tags_value {[]() {
        AnyData::Array north_route_tags {};
        north_route_tags.EmplaceBack(string {"scout"});
        north_route_tags.EmplaceBack(string {"night shift"});

        AnyData::Array south_route_tags {};
        south_route_tags.EmplaceBack(string {"heavy"});

        AnyData::Dict route_tags {};
        route_tags.Emplace("7", AnyData::Value {std::move(north_route_tags)});
        route_tags.Emplace("11", AnyData::Value {std::move(south_route_tags)});
        return AnyData::Value {std::move(route_tags)};
    }()};

    Properties props {&registrar};
    props.SetValueAsAnyProps(mode_sets_prop->GetRegIndex(), any_t {AnyData::ValueToString(mode_sets_value)});
    props.SetValueAsAnyProps(route_tags_prop->GetRegIndex(), any_t {AnyData::ValueToString(route_tags_value)});

    CHECK(PropertiesSerializer::SavePropertyToValue(&props, mode_sets_prop, hashes, resolver) == mode_sets_value);
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, route_tags_prop, hashes, resolver) == route_tags_value);

    auto text_data {props.SaveToText(nullptr)};
    REQUIRE(text_data.contains("ModeSets"));
    REQUIRE(text_data.contains("RouteTags"));
    CHECK(text_data.at("ModeSets").find("reserve squad") != string::npos);
    CHECK(text_data.at("ModeSets").find("ModeA") != string::npos);
    CHECK(text_data.at("ModeSets").find("ModeB") != string::npos);
    CHECK(text_data.at("RouteTags").find("7") != string::npos);
    CHECK(text_data.at("RouteTags").find("night shift") != string::npos);
    CHECK(text_data.at("RouteTags").find("heavy") != string::npos);

    Properties restored {&registrar};
    restored.ApplyFromText(text_data);

    CHECK(PropertiesSerializer::SavePropertyToValue(&restored, mode_sets_prop, hashes, resolver) == mode_sets_value);
    CHECK(PropertiesSerializer::SavePropertyToValue(&restored, route_tags_prop, hashes, resolver) == route_tags_value);
    CHECK(restored.SaveToText(nullptr) == text_data);
}

TEST_CASE("PropertiesFloatDictConversions")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"FloatDictEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto labels_prop {registrar.RegisterProperty({"Common", "float32=>string", "Labels", "Mutable", "Persistent", "PublicSync"})};
    auto samples_prop {registrar.RegisterProperty({"Common", "float32=>float32[]", "Samples", "Mutable", "Persistent", "PublicSync"})};

    auto labels_value {[]() {
        AnyData::Dict labels {};
        labels.Emplace("-0.5", string {"low"});
        labels.Emplace("1.25", string {"high tide"});
        return AnyData::Value {std::move(labels)};
    }()};

    auto samples_value {[]() {
        AnyData::Array low_samples {};
        low_samples.EmplaceBack(float64_t {-2.5});
        low_samples.EmplaceBack(float64_t {0.125});

        AnyData::Array high_samples {};
        high_samples.EmplaceBack(float64_t {1.25});
        high_samples.EmplaceBack(float64_t {2.5});

        AnyData::Dict samples {};
        samples.Emplace("-0.5", AnyData::Value {std::move(low_samples)});
        samples.Emplace("1.25", AnyData::Value {std::move(high_samples)});
        return AnyData::Value {std::move(samples)};
    }()};

    Properties props {&registrar};
    props.SetValueAsAnyProps(labels_prop->GetRegIndex(), any_t {AnyData::ValueToString(labels_value)});
    props.SetValueAsAnyProps(samples_prop->GetRegIndex(), any_t {AnyData::ValueToString(samples_value)});

    CHECK(PropertiesSerializer::SavePropertyToValue(&props, labels_prop, hashes, resolver) == labels_value);
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, samples_prop, hashes, resolver) == samples_value);

    auto text_data {props.SaveToText(nullptr)};
    REQUIRE(text_data.contains("Labels"));
    REQUIRE(text_data.contains("Samples"));
    CHECK(text_data.at("Labels").find("-0.5") != string::npos);
    CHECK(text_data.at("Labels").find("high tide") != string::npos);
    CHECK(text_data.at("Samples").find("1.25") != string::npos);
    CHECK(text_data.at("Samples").find("\"-2.5 0.125\"") != string::npos);
    CHECK(text_data.at("Samples").find("\"1.25 2.5\"") != string::npos);

    Properties restored {&registrar};
    restored.ApplyFromText(text_data);

    CHECK(PropertiesSerializer::SavePropertyToValue(&restored, labels_prop, hashes, resolver) == labels_value);
    CHECK(PropertiesSerializer::SavePropertyToValue(&restored, samples_prop, hashes, resolver) == samples_value);
    CHECK(restored.SaveToText(nullptr) == text_data);
}

TEST_CASE("PropertiesStructDictConversions")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"StructDictEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto leader_prop {registrar.RegisterProperty({"Common", "string=>Waypoint", "LeaderWaypoint", "Mutable", "Persistent", "PublicSync"})};
    auto patrol_prop {registrar.RegisterProperty({"Common", "int32=>Waypoint[]", "PatrolWaypoints", "Mutable", "Persistent", "PublicSync"})};

    auto leader_value {[]() {
        AnyData::Dict leaders {};

        AnyData::Array north_waypoint {};
        north_waypoint.EmplaceBack(int64_t {10});
        north_waypoint.EmplaceBack(float64_t {1.5});
        north_waypoint.EmplaceBack(true);

        AnyData::Array south_waypoint {};
        south_waypoint.EmplaceBack(int64_t {20});
        south_waypoint.EmplaceBack(float64_t {3.25});
        south_waypoint.EmplaceBack(false);

        leaders.Emplace("north", AnyData::Value {std::move(north_waypoint)});
        leaders.Emplace("south gate", AnyData::Value {std::move(south_waypoint)});
        return AnyData::Value {std::move(leaders)};
    }()};

    auto patrol_value {[]() {
        AnyData::Array first_path {};

        AnyData::Array first_path_point_a {};
        first_path_point_a.EmplaceBack(int64_t {1});
        first_path_point_a.EmplaceBack(float64_t {0.5});
        first_path_point_a.EmplaceBack(true);
        first_path.EmplaceBack(AnyData::Value {std::move(first_path_point_a)});

        AnyData::Array first_path_point_b {};
        first_path_point_b.EmplaceBack(int64_t {2});
        first_path_point_b.EmplaceBack(float64_t {1.25});
        first_path_point_b.EmplaceBack(false);
        first_path.EmplaceBack(AnyData::Value {std::move(first_path_point_b)});

        AnyData::Array second_path {};

        AnyData::Array second_path_point_a {};
        second_path_point_a.EmplaceBack(int64_t {7});
        second_path_point_a.EmplaceBack(float64_t {4.75});
        second_path_point_a.EmplaceBack(true);
        second_path.EmplaceBack(AnyData::Value {std::move(second_path_point_a)});

        AnyData::Dict patrols {};
        patrols.Emplace("1", AnyData::Value {std::move(first_path)});
        patrols.Emplace("2", AnyData::Value {std::move(second_path)});
        return AnyData::Value {std::move(patrols)};
    }()};

    Properties props {&registrar};
    props.SetValueAsAnyProps(leader_prop->GetRegIndex(), any_t {AnyData::ValueToString(leader_value)});
    props.SetValueAsAnyProps(patrol_prop->GetRegIndex(), any_t {AnyData::ValueToString(patrol_value)});

    CHECK(PropertiesSerializer::SavePropertyToValue(&props, leader_prop, hashes, resolver) == leader_value);
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, patrol_prop, hashes, resolver) == patrol_value);

    auto text_data {props.SaveToText(nullptr)};
    REQUIRE(text_data.contains("LeaderWaypoint"));
    REQUIRE(text_data.contains("PatrolWaypoints"));
    CHECK(text_data.at("LeaderWaypoint").find("south gate") != string::npos);
    CHECK(text_data.at("LeaderWaypoint").find("\"10 1.5 True\"") != string::npos);
    CHECK(text_data.at("PatrolWaypoints").find("0.5") != string::npos);
    CHECK(text_data.at("PatrolWaypoints").find("1.25") != string::npos);
    CHECK(text_data.at("PatrolWaypoints").find("4.75") != string::npos);
    CHECK(text_data.at("PatrolWaypoints").find("True") != string::npos);
    CHECK(text_data.at("PatrolWaypoints").find("False") != string::npos);

    Properties restored {&registrar};
    restored.ApplyFromText(text_data);

    CHECK(PropertiesSerializer::SavePropertyToValue(&restored, leader_prop, hashes, resolver) == leader_value);
    CHECK(PropertiesSerializer::SavePropertyToValue(&restored, patrol_prop, hashes, resolver) == patrol_value);
    CHECK(restored.SaveToText(nullptr) == text_data);
}

TEST_CASE("PropertiesSerializerRejectsInvalidStructShapes")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"InvalidStructEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto leader_prop {registrar.RegisterProperty({"Common", "string=>Waypoint", "LeaderWaypoint", "Mutable", "Persistent", "PublicSync"})};
    auto patrol_prop {registrar.RegisterProperty({"Common", "int32=>Waypoint[]", "PatrolWaypoints", "Mutable", "Persistent", "PublicSync"})};

    Properties props {&registrar};

    AnyData::Dict invalid_leader_from_array {};
    AnyData::Array short_waypoint {};
    short_waypoint.EmplaceBack(int64_t {10});
    short_waypoint.EmplaceBack(float64_t {1.5});
    invalid_leader_from_array.Emplace("north", AnyData::Value {std::move(short_waypoint)});
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, leader_prop, AnyData::Value {std::move(invalid_leader_from_array)}, hashes, resolver));

    AnyData::Dict invalid_leader_from_string {};
    invalid_leader_from_string.Emplace("south", AnyData::Value {string {"20 2.5"}});
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, leader_prop, AnyData::Value {std::move(invalid_leader_from_string)}, hashes, resolver));

    AnyData::Dict invalid_patrol_type {};
    invalid_patrol_type.Emplace("1", AnyData::Value {string {"not-an-array"}});
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, patrol_prop, AnyData::Value {std::move(invalid_patrol_type)}, hashes, resolver));

    AnyData::Dict invalid_patrol_shape {};
    AnyData::Array malformed_path {};
    malformed_path.EmplaceBack(string {"10 1.0"});
    invalid_patrol_shape.Emplace("2", AnyData::Value {std::move(malformed_path)});
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, patrol_prop, AnyData::Value {std::move(invalid_patrol_shape)}, hashes, resolver));
}

TEST_CASE("PropertiesRefTypeConversions")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"RefTypeEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto snapshot_prop {registrar.RegisterProperty({"Common", "RouteSnapshot", "Snapshot", "Mutable", "Persistent", "PublicSync"})};

    auto snapshot_value {[]() {
        AnyData::Array values {};
        values.EmplaceBack(int64_t {1});
        values.EmplaceBack(int64_t {2});
        values.EmplaceBack(int64_t {3});

        AnyData::Array tags {};
        tags.EmplaceBack(string {"alpha"});
        tags.EmplaceBack(string {"beta"});

        AnyData::Array anchor {};
        anchor.EmplaceBack(int64_t {10});
        anchor.EmplaceBack(float64_t {1.5});
        anchor.EmplaceBack(true);

        AnyData::Dict snapshot {};
        snapshot.Emplace("Values", AnyData::Value {std::move(values)});
        snapshot.Emplace("Tags", AnyData::Value {std::move(tags)});
        snapshot.Emplace("Anchor", AnyData::Value {std::move(anchor)});
        snapshot.Emplace("Note", AnyData::Value {string {"smoke"}});
        return AnyData::Value {std::move(snapshot)};
    }()};

    Properties props {&registrar};
    PropertiesSerializer::LoadPropertyFromValue(&props, snapshot_prop, snapshot_value, hashes, resolver);

    CHECK(snapshot_prop->IsBaseTypeRefType());
    CHECK_FALSE(snapshot_prop->IsPlainData());
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, snapshot_prop, hashes, resolver) == snapshot_value);

    auto text_data {props.SaveToText(nullptr)};
    REQUIRE(text_data.contains("Snapshot"));
    CHECK(text_data.at("Snapshot").find("Values") != string::npos);
    CHECK(text_data.at("Snapshot").find("Tags") != string::npos);
    CHECK(text_data.at("Snapshot").find("Anchor") != string::npos);
    CHECK(text_data.at("Snapshot").find("Note") != string::npos);
    CHECK(text_data.at("Snapshot").find("alpha") != string::npos);
    CHECK(text_data.at("Snapshot").find("10 1.5 True") != string::npos);

    Properties restored {&registrar};
    restored.ApplyFromText(text_data);

    CHECK(PropertiesSerializer::SavePropertyToValue(&restored, snapshot_prop, hashes, resolver) == snapshot_value);
    CHECK(restored.SaveToText(nullptr) == text_data);
}

TEST_CASE("PropertiesNestedRefTypeConversions")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"NestedRefTypeEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto envelope_prop {registrar.RegisterProperty({"Common", "RouteEnvelope", "Envelope", "Mutable", "Persistent", "PublicSync"})};

    auto make_snapshot {[](int32_t start_value, string_view tag, string_view note, bool anchor_flag) {
        AnyData::Array values {};
        values.EmplaceBack(int64_t {start_value});
        values.EmplaceBack(int64_t {start_value + 1});

        AnyData::Array tags {};
        tags.EmplaceBack(string {tag});

        AnyData::Array anchor {};
        anchor.EmplaceBack(int64_t {start_value * 10});
        anchor.EmplaceBack(float64_t {static_cast<double>(start_value) + 0.5});
        anchor.EmplaceBack(anchor_flag);

        AnyData::Dict snapshot {};
        snapshot.Emplace("Values", AnyData::Value {std::move(values)});
        snapshot.Emplace("Tags", AnyData::Value {std::move(tags)});
        snapshot.Emplace("Anchor", AnyData::Value {std::move(anchor)});
        snapshot.Emplace("Note", AnyData::Value {string {note}});
        return AnyData::Value {std::move(snapshot)};
    }};

    auto envelope_value {[&]() {
        AnyData::Dict backup {};
        backup.Emplace("Note", AnyData::Value {string {"tail"}});

        AnyData::Dict envelope {};
        envelope.Emplace("Primary", make_snapshot(5, "alpha", "lead", true));
        envelope.Emplace("Backup", AnyData::Value {std::move(backup)});
        envelope.Emplace("Title", AnyData::Value {string {"nested"}});
        return AnyData::Value {std::move(envelope)};
    }()};

    Properties props {&registrar};
    PropertiesSerializer::LoadPropertyFromValue(&props, envelope_prop, envelope_value, hashes, resolver);

    CHECK(envelope_prop->IsBaseTypeRefType());
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, envelope_prop, hashes, resolver) == envelope_value);

    auto text_data {props.SaveToText(nullptr)};
    REQUIRE(text_data.contains("Envelope"));
    CHECK(text_data.at("Envelope").find("Primary") != string::npos);
    CHECK(text_data.at("Envelope").find("Backup") != string::npos);
    CHECK(text_data.at("Envelope").find("Title") != string::npos);

    Properties restored {&registrar};
    restored.ApplyFromText(text_data);

    CHECK(PropertiesSerializer::SavePropertyToValue(&restored, envelope_prop, hashes, resolver) == envelope_value);
    CHECK(restored.SaveToText(nullptr) == text_data);
}

TEST_CASE("PropertiesRefTypeCollectionConversions")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"RefTypeCollectionEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto snapshots_prop {registrar.RegisterProperty({"Common", "RouteSnapshot[]", "Snapshots", "Mutable", "Persistent", "PublicSync"})};
    auto snapshots_by_name_prop {registrar.RegisterProperty({"Common", "string=>RouteSnapshot", "SnapshotsByName", "Mutable", "Persistent", "PublicSync"})};
    auto snapshot_groups_prop {registrar.RegisterProperty({"Common", "int32=>RouteSnapshot[]", "SnapshotGroups", "Mutable", "Persistent", "PublicSync"})};

    auto make_snapshot {[](int32_t start_value, string_view tag, string_view note, bool anchor_flag) {
        AnyData::Array values {};
        values.EmplaceBack(int64_t {start_value});
        values.EmplaceBack(int64_t {start_value + 1});

        AnyData::Array tags {};
        tags.EmplaceBack(string {tag});

        AnyData::Array anchor {};
        anchor.EmplaceBack(int64_t {start_value * 10});
        anchor.EmplaceBack(float64_t {static_cast<double>(start_value) + 0.5});
        anchor.EmplaceBack(anchor_flag);

        AnyData::Dict snapshot {};
        snapshot.Emplace("Values", AnyData::Value {std::move(values)});
        snapshot.Emplace("Tags", AnyData::Value {std::move(tags)});
        snapshot.Emplace("Anchor", AnyData::Value {std::move(anchor)});
        snapshot.Emplace("Note", AnyData::Value {string {note}});
        return AnyData::Value {std::move(snapshot)};
    }};

    auto make_sparse_snapshot {[](string_view note) {
        AnyData::Dict snapshot {};
        snapshot.Emplace("Note", AnyData::Value {string {note}});
        return AnyData::Value {std::move(snapshot)};
    }};

    AnyData::Array snapshots {};
    snapshots.EmplaceBack(make_snapshot(1, "alpha", "first", true));
    snapshots.EmplaceBack(AnyData::Value {AnyData::Dict {}});
    snapshots.EmplaceBack(make_sparse_snapshot("tail"));
    auto snapshots_value {AnyData::Value {std::move(snapshots)}};

    AnyData::Dict snapshots_by_name {};
    snapshots_by_name.Emplace("lead", make_snapshot(2, "beta", "named", false));
    snapshots_by_name.Emplace("idle patrol", AnyData::Value {AnyData::Dict {}});
    auto snapshots_by_name_value {AnyData::Value {std::move(snapshots_by_name)}};

    AnyData::Array group_one {};
    group_one.EmplaceBack(make_snapshot(3, "gamma", "group-one", true));
    group_one.EmplaceBack(make_sparse_snapshot("backup"));

    AnyData::Array group_two {};
    group_two.EmplaceBack(AnyData::Value {AnyData::Dict {}});

    AnyData::Dict snapshot_groups {};
    snapshot_groups.Emplace("1", AnyData::Value {std::move(group_one)});
    snapshot_groups.Emplace("2", AnyData::Value {std::move(group_two)});
    auto snapshot_groups_value {AnyData::Value {std::move(snapshot_groups)}};

    Properties props {&registrar};
    PropertiesSerializer::LoadPropertyFromValue(&props, snapshots_prop, snapshots_value, hashes, resolver);
    PropertiesSerializer::LoadPropertyFromValue(&props, snapshots_by_name_prop, snapshots_by_name_value, hashes, resolver);
    PropertiesSerializer::LoadPropertyFromValue(&props, snapshot_groups_prop, snapshot_groups_value, hashes, resolver);

    CHECK(snapshots_prop->IsBaseTypeRefType());
    CHECK(snapshots_prop->IsArray());
    CHECK(snapshots_by_name_prop->IsDict());
    CHECK_FALSE(snapshots_by_name_prop->IsDictOfArray());
    CHECK(snapshot_groups_prop->IsDictOfArray());

    CHECK(PropertiesSerializer::SavePropertyToValue(&props, snapshots_prop, hashes, resolver) == snapshots_value);
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, snapshots_by_name_prop, hashes, resolver) == snapshots_by_name_value);
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, snapshot_groups_prop, hashes, resolver) == snapshot_groups_value);

    auto text_data {props.SaveToText(nullptr)};
    REQUIRE(text_data.contains("Snapshots"));
    REQUIRE(text_data.contains("SnapshotsByName"));
    REQUIRE(text_data.contains("SnapshotGroups"));
    CHECK(text_data.at("Snapshots").find("first") != string::npos);
    CHECK(text_data.at("SnapshotsByName").find("idle patrol") != string::npos);
    CHECK(text_data.at("SnapshotGroups").find("backup") != string::npos);

    Properties restored {&registrar};
    restored.ApplyFromText(text_data);

    CHECK(PropertiesSerializer::SavePropertyToValue(&restored, snapshots_prop, hashes, resolver) == snapshots_value);
    CHECK(PropertiesSerializer::SavePropertyToValue(&restored, snapshots_by_name_prop, hashes, resolver) == snapshots_by_name_value);
    CHECK(PropertiesSerializer::SavePropertyToValue(&restored, snapshot_groups_prop, hashes, resolver) == snapshot_groups_value);
    CHECK(restored.SaveToText(nullptr) == text_data);
}

TEST_CASE("PropertiesRefTypeSerializationSkipsDefaultFields")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"SparseRefTypeEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto snapshot_prop {registrar.RegisterProperty({"Common", "RouteSnapshot", "Snapshot", "Mutable", "Persistent", "PublicSync"})};

    AnyData::Dict snapshot {};
    snapshot.Emplace("Note", AnyData::Value {string {"smoke"}});

    Properties props {&registrar};
    PropertiesSerializer::LoadPropertyFromValue(&props, snapshot_prop, AnyData::Value {std::move(snapshot)}, hashes, resolver);

    auto saved_value {PropertiesSerializer::SavePropertyToValue(&props, snapshot_prop, hashes, resolver)};
    REQUIRE(saved_value.Type() == AnyData::ValueType::Dict);
    CHECK(saved_value.AsDict().Size() == 1);
    CHECK(saved_value.AsDict().Contains("Note"));

    string text {PropertiesSerializer::SavePropertyToText(&props, snapshot_prop, hashes, resolver)};
    CHECK(text.find("Note") != string::npos);
    CHECK(text.find("smoke") != string::npos);
    CHECK(text.find("Values") == string::npos);
    CHECK(text.find("Tags") == string::npos);
    CHECK(text.find("Anchor") == string::npos);
}

TEST_CASE("PropertiesSerializerRejectsInvalidRefTypeShapes")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"InvalidRefTypeEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto snapshot_prop {registrar.RegisterProperty({"Common", "RouteSnapshot", "Snapshot", "Mutable", "Persistent", "PublicSync"})};
    Properties props {&registrar};

    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, snapshot_prop, AnyData::Value {AnyData::Array {}}, hashes, resolver));

    // A stored value may carry a field deleted since it was saved, so the value path drops it instead of failing
    AnyData::Dict deleted_field {};
    deleted_field.Emplace("Unknown", AnyData::Value {int64_t {1}});
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromValue(&props, snapshot_prop, AnyData::Value {std::move(deleted_field)}, hashes, resolver));
    CHECK_FALSE(PropertiesSerializer::SavePropertyToValue(&props, snapshot_prop, hashes, resolver).AsDict().Contains("Unknown"));

    AnyData::Dict invalid_anchor {};
    AnyData::Array short_anchor {};
    short_anchor.EmplaceBack(int64_t {10});
    invalid_anchor.Emplace("Anchor", AnyData::Value {std::move(short_anchor)});
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, snapshot_prop, AnyData::Value {std::move(invalid_anchor)}, hashes, resolver));

    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, snapshot_prop, "Unknown 1", hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, snapshot_prop, "Note", hashes, resolver));

    resolver.AddMigrationRule(hashes.to_hashed_string("Property"), hashes.to_hashed_string("RouteSnapshotRefType"), hashes.to_hashed_string("Retired"), hstring {});
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromText(&props, snapshot_prop, "Retired \"old payload\" Note current", hashes, resolver));
    auto after_remove {PropertiesSerializer::SavePropertyToValue(&props, snapshot_prop, hashes, resolver)};
    CHECK(after_remove.AsDict().Size() == 1);
    CHECK(after_remove.AsDict()["Note"].AsString() == "current");
    CHECK_FALSE(after_remove.AsDict().Contains("Retired"));

    resolver.AddMigrationRule(hashes.to_hashed_string("Property"), hashes.to_hashed_string("RouteSnapshotRefType"), hashes.to_hashed_string("OldNote"), hashes.to_hashed_string("Note"));
    CHECK_NOTHROW(PropertiesSerializer::LoadPropertyFromText(&props, snapshot_prop, "OldNote old", hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, snapshot_prop, "OldNote old Note current", hashes, resolver));

    AnyData::Dict duplicate_alias {};
    duplicate_alias.Emplace("OldNote", AnyData::Value {string {"old"}});
    duplicate_alias.Emplace("Note", AnyData::Value {string {"current"}});
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, snapshot_prop, AnyData::Value {std::move(duplicate_alias)}, hashes, resolver));
}

TEST_CASE("PropertiesSerializerRejectsInvalidRefTypeCollectionShapes")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"InvalidRefTypeCollectionEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto snapshots_prop {registrar.RegisterProperty({"Common", "RouteSnapshot[]", "Snapshots", "Mutable", "Persistent", "PublicSync"})};
    auto snapshots_by_name_prop {registrar.RegisterProperty({"Common", "string=>RouteSnapshot", "SnapshotsByName", "Mutable", "Persistent", "PublicSync"})};
    auto snapshot_groups_prop {registrar.RegisterProperty({"Common", "int32=>RouteSnapshot[]", "SnapshotGroups", "Mutable", "Persistent", "PublicSync"})};
    Properties props {&registrar};

    AnyData::Array invalid_snapshots {};
    invalid_snapshots.EmplaceBack(int64_t {1});
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, snapshots_prop, AnyData::Value {std::move(invalid_snapshots)}, hashes, resolver));

    AnyData::Dict invalid_snapshots_by_name {};
    invalid_snapshots_by_name.Emplace("alpha", int64_t {1});
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, snapshots_by_name_prop, AnyData::Value {std::move(invalid_snapshots_by_name)}, hashes, resolver));

    AnyData::Array invalid_group_entries {};
    invalid_group_entries.EmplaceBack(int64_t {5});

    AnyData::Dict invalid_snapshot_groups {};
    invalid_snapshot_groups.Emplace("1", AnyData::Value {std::move(invalid_group_entries)});
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromValue(&props, snapshot_groups_prop, AnyData::Value {std::move(invalid_snapshot_groups)}, hashes, resolver));

    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, snapshots_prop, "1", hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, snapshots_by_name_prop, "alpha 1", hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, snapshot_groups_prop, "1 \"1\"", hashes, resolver));
}

TEST_CASE("PropertiesSerializerRejectsInvalidTextStructShapes")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"InvalidTextStructEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto waypoint_prop {registrar.RegisterProperty({"Common", "Waypoint", "WaypointValue", "Mutable", "Persistent", "PublicSync"})};
    auto leader_prop {registrar.RegisterProperty({"Common", "string=>Waypoint", "LeaderWaypoint", "Mutable", "Persistent", "PublicSync"})};

    Properties props {&registrar};

    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, waypoint_prop, "10 1.5", hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, waypoint_prop, "10 1.5 True extra", hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, leader_prop, "\"north\" \"10 1.5\"", hashes, resolver));
    CHECK_THROWS(PropertiesSerializer::LoadPropertyFromText(&props, leader_prop, "\"north\" \"10 1.5 True extra\"", hashes, resolver));
}

TEST_CASE("PropertiesSaveToDocumentSkipsDefaultAndBaseValues")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"DocumentEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto counter_prop {registrar.RegisterProperty({"Common", "int32", "Counter", "Mutable", "Persistent", "PublicSync"})};
    auto title_prop {registrar.RegisterProperty({"Common", "string", "Title", "Mutable", "Persistent", "PublicSync"})};
    auto enabled_prop {registrar.RegisterProperty({"Common", "bool", "Enabled", "Mutable", "Persistent", "PublicSync"})};

    Properties empty_props {&registrar};
    auto empty_doc {PropertiesSerializer::SaveToDocument(ptr<const Properties>(&empty_props), nullptr, hashes, resolver)};
    CHECK(empty_doc.Empty());

    Properties proto {&registrar};
    proto.SetValue<int32_t>(counter_prop, 7);
    proto.SetValue<string>(title_prop, "proto title");

    Properties props {&registrar, &proto};
    props.SetValue<string>(title_prop, "shift lead");
    props.SetValue<bool>(enabled_prop, true);

    auto doc {PropertiesSerializer::SaveToDocument(ptr<const Properties>(&props), nptr<const Properties>(&proto), hashes, resolver)};
    CHECK(doc.Size() == 2);
    CHECK_FALSE(doc.Contains("Counter"));
    REQUIRE(doc.Contains("Title"));
    REQUIRE(doc.Contains("Enabled"));
    CHECK(doc["Title"].AsString() == "shift lead");
    CHECK(doc["Enabled"].AsBool());
}

TEST_CASE("PropertiesLoadFromDocumentSkipsTechnicalAndUnknownFields")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"DocumentLoadEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto counter_prop {registrar.RegisterProperty({"Common", "int32", "Counter", "Mutable", "Persistent", "PublicSync"})};
    auto title_prop {registrar.RegisterProperty({"Common", "string", "Title", "Mutable", "Persistent", "PublicSync"})};

    AnyData::Document doc {};
    doc.Emplace("$version", int64_t {3});
    doc.Emplace("_meta", string {"ignored"});
    doc.Emplace("Counter", int64_t {15});
    doc.Emplace("Title", string {"  south gate  "});
    doc.Emplace("UnknownField", int64_t {99});

    Properties props {&registrar};
    CHECK(PropertiesSerializer::LoadFromDocument(ptr<Properties>(&props), doc, hashes, resolver));
    CHECK(props.GetValue<int32_t>(counter_prop) == 15);
    CHECK(props.GetValue<string>(title_prop) == "  south gate  ");
}

TEST_CASE("PropertiesLoadFromDocumentSkipsDeletedRefTypeFields")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"DocumentRefTypeEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto snapshots_prop {registrar.RegisterProperty({"Common", "RouteSnapshot[]", "Snapshots", "Mutable", "Persistent", "PublicSync"})};
    auto envelope_prop {registrar.RegisterProperty({"Common", "RouteEnvelope", "Envelope", "Mutable", "Persistent", "PublicSync"})};

    auto make_snapshot {[](string_view note, bool with_deleted_field) {
        AnyData::Array values {};
        values.EmplaceBack(int64_t {7});

        AnyData::Dict snapshot {};
        snapshot.Emplace("Values", AnyData::Value {std::move(values)});
        snapshot.Emplace("Note", AnyData::Value {string {note}});

        if (with_deleted_field) {
            snapshot.Emplace("FinishUnixTime", AnyData::Value {int64_t {1790000000}});
        }

        return AnyData::Value {std::move(snapshot)};
    }};

    auto make_snapshots {[&](bool with_deleted_field) {
        AnyData::Array snapshots {};
        snapshots.EmplaceBack(make_snapshot("first", with_deleted_field));
        snapshots.EmplaceBack(make_snapshot("second", with_deleted_field));
        return AnyData::Value {std::move(snapshots)};
    }};

    auto make_envelope {[&](bool with_deleted_field) {
        AnyData::Dict envelope {};
        envelope.Emplace("Primary", make_snapshot("nested", with_deleted_field));
        envelope.Emplace("Title", AnyData::Value {string {"route"}});

        if (with_deleted_field) {
            envelope.Emplace("RetiredTitle", AnyData::Value {string {"old route"}});
        }

        return AnyData::Value {std::move(envelope)};
    }};

    AnyData::Document doc {};
    doc.Emplace("Snapshots", make_snapshots(true));
    doc.Emplace("Envelope", make_envelope(true));

    Properties props {&registrar};
    CHECK(PropertiesSerializer::LoadFromDocument(ptr<Properties>(&props), doc, hashes, resolver));
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, snapshots_prop, hashes, resolver) == make_snapshots(false));
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, envelope_prop, hashes, resolver) == make_envelope(false));

    // Property text is authored rather than stored, so a field it names must exist
    auto text_data {props.SaveToText(nullptr)};
    REQUIRE(text_data.contains("Envelope"));
    text_data["Envelope"] += " RetiredTitle old";

    Properties from_text {&registrar};
    CHECK_THROWS(from_text.ApplyFromText(text_data));
}

TEST_CASE("PropertiesLoadFromDocumentReportsInvalidFieldButContinues")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"DocumentErrorEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto counter_prop {registrar.RegisterProperty({"Common", "int32", "Counter", "Mutable", "Persistent", "PublicSync"})};
    auto enabled_prop {registrar.RegisterProperty({"Common", "bool", "Enabled", "Mutable", "Persistent", "PublicSync"})};

    AnyData::Document doc {};
    doc.Emplace("Counter", string {"wrong-type"});
    doc.Emplace("Enabled", true);

    Properties props {&registrar};
    CHECK_FALSE(PropertiesSerializer::LoadFromDocument(ptr<Properties>(&props), doc, hashes, resolver));
    CHECK(props.GetValue<int32_t>(counter_prop) == 0);
    CHECK(props.GetValue<bool>(enabled_prop));
}

TEST_CASE("PropertiesLoadFromDocumentRejectsUnsupportedAnyDataValueTypes")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"DocumentTypeErrorEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto counter_prop {registrar.RegisterProperty({"Common", "int32", "Counter", "Mutable", "Persistent", "PublicSync"})};
    auto title_prop {registrar.RegisterProperty({"Common", "string", "Title", "Mutable", "Persistent", "PublicSync"})};
    auto enabled_prop {registrar.RegisterProperty({"Common", "bool", "Enabled", "Mutable", "Persistent", "PublicSync"})};

    AnyData::Document doc {};
    doc.Emplace("Counter", AnyData::Value {AnyData::Dict {}});
    doc.Emplace("Title", AnyData::Value {AnyData::Array {}});
    doc.Emplace("Enabled", true);

    Properties props {&registrar};
    CHECK_FALSE(PropertiesSerializer::LoadFromDocument(ptr<Properties>(&props), doc, hashes, resolver));
    CHECK(props.GetValue<int32_t>(counter_prop) == 0);
    CHECK(props.GetValue<string>(title_prop).empty());
    CHECK(props.GetValue<bool>(enabled_prop));
}

TEST_CASE("PropertiesLoadFromDocumentRejectsInvalidHashValueTypes")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"DocumentHashTypeErrorEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto hash_prop {registrar.RegisterProperty({"Common", "hstring", "HashValue", "Mutable", "Persistent", "PublicSync"})};
    auto item_prop {registrar.RegisterProperty({"Common", "ProtoItem", "ItemProto", "Mutable", "Persistent", "PublicSync", "Nullable"})};
    auto enabled_prop {registrar.RegisterProperty({"Common", "bool", "Enabled", "Mutable", "Persistent", "PublicSync"})};

    AnyData::Document doc {};
    doc.Emplace("HashValue", AnyData::Value {AnyData::Array {}});
    doc.Emplace("ItemProto", AnyData::Value {int64_t {7}});
    doc.Emplace("Enabled", true);

    Properties props {&registrar};
    CHECK_FALSE(PropertiesSerializer::LoadFromDocument(ptr<Properties>(&props), doc, hashes, resolver));
    CHECK(props.GetValue<hstring>(hash_prop) == hstring {});
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, item_prop, hashes, resolver) == AnyData::Value {string {""}});
    CHECK(props.GetValue<bool>(enabled_prop));
}

TEST_CASE("PropertiesLoadFromDocumentRejectsWrongCollectionValueTypes")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"DocumentCollectionTypeErrorEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto values_prop {registrar.RegisterProperty({"Common", "int32[]", "Values", "Mutable", "Persistent", "PublicSync"})};
    auto labels_prop {registrar.RegisterProperty({"Common", "string=>string", "Labels", "Mutable", "Persistent", "PublicSync"})};
    auto enabled_prop {registrar.RegisterProperty({"Common", "bool", "Enabled", "Mutable", "Persistent", "PublicSync"})};

    AnyData::Document doc {};
    doc.Emplace("Values", string {"not-an-array"});
    doc.Emplace("Labels", AnyData::Value {AnyData::Array {}});
    doc.Emplace("Enabled", true);

    Properties props {&registrar};
    CHECK_FALSE(PropertiesSerializer::LoadFromDocument(ptr<Properties>(&props), doc, hashes, resolver));
    CHECK(props.GetValue<vector<int32_t>>(values_prop).empty());
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, labels_prop, hashes, resolver) == AnyData::Value {AnyData::Dict {}});
    CHECK(props.GetValue<bool>(enabled_prop));
}

TEST_CASE("PropertiesLoadFromDocumentRejectsWrongDictArrayValueTypes")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"DocumentDictArrayTypeErrorEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto checkpoints_prop {registrar.RegisterProperty({"Common", "bool=>int32[]", "Checkpoints", "Mutable", "Persistent", "PublicSync"})};
    auto enabled_prop {registrar.RegisterProperty({"Common", "bool", "Enabled", "Mutable", "Persistent", "PublicSync"})};

    AnyData::Dict invalid_checkpoints {};
    invalid_checkpoints.Emplace("True", string {"not-an-array"});

    AnyData::Document doc {};
    doc.Emplace("Checkpoints", AnyData::Value {std::move(invalid_checkpoints)});
    doc.Emplace("Enabled", true);

    Properties props {&registrar};
    CHECK_FALSE(PropertiesSerializer::LoadFromDocument(ptr<Properties>(&props), doc, hashes, resolver));
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, checkpoints_prop, hashes, resolver) == AnyData::Value {AnyData::Dict {}});
    CHECK(props.GetValue<bool>(enabled_prop));
}

TEST_CASE("PropertiesLoadFromDocumentRejectsInvalidInnerStringCollectionValues")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"DocumentStringCollectionInnerTypeErrorEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto tags_prop {registrar.RegisterProperty({"Common", "string[]", "Tags", "Mutable", "Persistent", "PublicSync"})};
    auto labels_prop {registrar.RegisterProperty({"Common", "string=>string", "Labels", "Mutable", "Persistent", "PublicSync"})};
    auto enabled_prop {registrar.RegisterProperty({"Common", "bool", "Enabled", "Mutable", "Persistent", "PublicSync"})};

    AnyData::Array invalid_tags {};
    invalid_tags.EmplaceBack(AnyData::Value {AnyData::Dict {}});

    AnyData::Dict invalid_labels {};
    invalid_labels.Emplace("alpha", AnyData::Value {AnyData::Array {}});

    AnyData::Document doc {};
    doc.Emplace("Tags", AnyData::Value {std::move(invalid_tags)});
    doc.Emplace("Labels", AnyData::Value {std::move(invalid_labels)});
    doc.Emplace("Enabled", true);

    Properties props {&registrar};
    CHECK_FALSE(PropertiesSerializer::LoadFromDocument(ptr<Properties>(&props), doc, hashes, resolver));
    CHECK(props.GetValue<vector<string>>(tags_prop).empty());
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, labels_prop, hashes, resolver) == AnyData::Value {AnyData::Dict {}});
    CHECK(props.GetValue<bool>(enabled_prop));
}

TEST_CASE("PropertiesLoadFromDocumentRejectsInvalidInnerDictArrayStringValues")
{
    hash_storage hashes {};
    TestNameResolver resolver {};
    PropertyRegistrar registrar {"DocumentDictArrayStringInnerTypeErrorEntity", EngineSideKind::ServerSide, &hashes, &resolver};

    auto mode_tags_prop {registrar.RegisterProperty({"Common", "Mode=>string[]", "ModeTags", "Mutable", "Persistent", "PublicSync"})};
    auto enabled_prop {registrar.RegisterProperty({"Common", "bool", "Enabled", "Mutable", "Persistent", "PublicSync"})};

    AnyData::Array invalid_mode_tags_entries {};
    invalid_mode_tags_entries.EmplaceBack(AnyData::Value {AnyData::Dict {}});

    AnyData::Dict invalid_mode_tags {};
    invalid_mode_tags.Emplace("ModeA", AnyData::Value {std::move(invalid_mode_tags_entries)});

    AnyData::Document doc {};
    doc.Emplace("ModeTags", AnyData::Value {std::move(invalid_mode_tags)});
    doc.Emplace("Enabled", true);

    Properties props {&registrar};
    CHECK_FALSE(PropertiesSerializer::LoadFromDocument(ptr<Properties>(&props), doc, hashes, resolver));
    CHECK(PropertiesSerializer::SavePropertyToValue(&props, mode_tags_prop, hashes, resolver) == AnyData::Value {AnyData::Dict {}});
    CHECK(props.GetValue<bool>(enabled_prop));
}

TEST_CASE("PropertiesPerformance", "[!benchmark][properties]")
{
    PropertiesPerfFixture fixture {};
    PropertiesDictPerfFixture dict_fixture {};

    CHECK(!fixture.GetPublicIntProps().empty());
    CHECK(!fixture.GetPublicStringProps().empty());
    CHECK(!fixture.GetDerivedPublicChunks().empty());

    BENCHMARK("StoreData full cached public")
    {
        auto stored_data {fixture.GetFull().StoreData(false)};
        return stored_data.Sizes->size();
    };

    BENCHMARK_ADVANCED("StoreData full after plain mutation")(Catch::Benchmark::Chronometer meter)
    {
        uint32_t counter {0};

        meter.measure([&](int) {
            fixture.GetFull().SetValue<int32_t>(fixture.GetPublicIntProps().front(), numeric_cast<int32_t>(++counter));
            auto stored_data {fixture.GetFull().StoreData(false)};
            return stored_data.Sizes->at(0);
        });
    };

    BENCHMARK_ADVANCED("RestoreData derived public payload")(Catch::Benchmark::Chronometer meter)
    {
        meter.measure([&](int) {
            Properties target {fixture.GetRegistrar(), fixture.GetProto()};
            target.RestoreData(fixture.GetDerivedPublicChunks());
            return target.GetValueFast<int32_t>(fixture.GetPublicIntProps().front());
        });
    };

    BENCHMARK_ADVANCED("StoreAllData full snapshot")(Catch::Benchmark::Chronometer meter)
    {
        vector<uint8_t> all_data {};
        set<hstring> str_hashes {};

        meter.measure([&](int) {
            fixture.GetFull().StoreAllData(all_data, str_hashes);
            return all_data.size();
        });
    };

    BENCHMARK_ADVANCED("StoreAllData derived snapshot")(Catch::Benchmark::Chronometer meter)
    {
        vector<uint8_t> all_data {};
        set<hstring> str_hashes {};

        meter.measure([&](int) {
            fixture.GetDerivedSource().StoreAllData(all_data, str_hashes);
            return all_data.size();
        });
    };

    BENCHMARK_ADVANCED("RestoreAllData full snapshot")(Catch::Benchmark::Chronometer meter)
    {
        meter.measure([&](int) {
            Properties target {fixture.GetRegistrar()};
            target.RestoreAllData(fixture.GetFullAllData());
            return target.GetValueFast<int32_t>(fixture.GetPublicIntProps().front());
        });
    };

    BENCHMARK_ADVANCED("RestoreAllData derived snapshot")(Catch::Benchmark::Chronometer meter)
    {
        meter.measure([&](int) {
            Properties target {fixture.GetRegistrar(), fixture.GetProto()};
            target.RestoreAllData(fixture.GetDerivedAllData());
            return target.GetValueFast<int32_t>(fixture.GetPublicIntProps().front());
        });
    };

    BENCHMARK_ADVANCED("CopyFrom full to derived")(Catch::Benchmark::Chronometer meter)
    {
        meter.measure([&](int) {
            Properties target {fixture.GetRegistrar(), fixture.GetProto()};
            target.CopyFrom(fixture.GetFull());
            return target.GetValueFast<int32_t>(fixture.GetPublicIntProps().front());
        });
    };

    Properties left {fixture.GetRegistrar(), fixture.GetProto()};
    left.CopyFrom(fixture.GetDerivedSource());

    Properties right {fixture.GetRegistrar(), fixture.GetProto()};
    right.CopyFrom(fixture.GetDerivedSource());

    BENCHMARK("CompareData same-base derived fast path")
    {
        return left.CompareData(right, {}, false);
    };

    BENCHMARK_ADVANCED("SaveToText dict-rich payload")(Catch::Benchmark::Chronometer meter)
    {
        meter.measure([&](int) {
            auto text_data {dict_fixture.GetSource().SaveToText(nullptr)};
            return text_data.size();
        });
    };

    BENCHMARK_ADVANCED("ApplyFromText dict-rich payload")(Catch::Benchmark::Chronometer meter)
    {
        meter.measure([&](int) {
            Properties target {dict_fixture.GetRegistrar()};
            target.ApplyFromText(dict_fixture.GetTextData());
            return target.CompareData(dict_fixture.GetSource(), {}, false);
        });
    };

    auto dict_patrol_waypoints_prop {dict_fixture.GetPatrolWaypointsProp()};

    BENCHMARK_ADVANCED("SavePropertyToValue struct dict-of-array")(Catch::Benchmark::Chronometer meter)
    {
        meter.measure([&](int) {
            auto value {PropertiesSerializer::SavePropertyToValue(&dict_fixture.GetSource(), dict_patrol_waypoints_prop, dict_fixture.GetHashes(), dict_fixture.GetResolver())};
            return value.AsDict().Size();
        });
    };

    BENCHMARK_ADVANCED("LoadPropertyFromValue struct dict-of-array")(Catch::Benchmark::Chronometer meter)
    {
        meter.measure([&](int) {
            Properties target {dict_fixture.GetRegistrar()};
            PropertiesSerializer::LoadPropertyFromValue(&target, dict_patrol_waypoints_prop, dict_fixture.GetPatrolWaypointsValue()->Copy(), dict_fixture.GetHashes(), dict_fixture.GetResolver());
            return target.CompareData(dict_fixture.GetPatrolOnlySource(), {}, false);
        });
    };
}

TEST_CASE("PropertiesStorageStrategyPerformance", "[!benchmark][properties]")
{
    constexpr array scenarios {
        pair {50, 10},
        pair {50, 50},
        pair {500, 10},
        pair {500, 50},
    };

    for (const auto [prop_count, fill_percent] : scenarios) {
        DYNAMIC_SECTION("Props=" << prop_count << ", Fill=" << fill_percent << "%")
        {
            PropertiesStorageStrategyPerfFixture fixture {prop_count, fill_percent};

            CHECK(fixture.HasProbeIntProp());
            CHECK(fixture.HasProbeStringProp());
            CHECK(numeric_cast<int>(fixture.GetOverrideCount()) == std::max(1, prop_count * fill_percent / 100));
            auto probe_int_prop {fixture.GetProbeIntProp()};
            auto probe_string_prop {fixture.GetProbeStringProp()};

            BENCHMARK("Read simple int packed")
            {
                return fixture.GetPackedSource().GetValueFast<int32_t>(probe_int_prop);
            };

            BENCHMARK("Read simple int full")
            {
                return fixture.GetFullSource().GetValueFast<int32_t>(probe_int_prop);
            };

            BENCHMARK("Read simple string packed")
            {
                return fixture.GetPackedSource().GetValueFast<string>(probe_string_prop).size();
            };

            BENCHMARK("Read simple string full")
            {
                return fixture.GetFullSource().GetValueFast<string>(probe_string_prop).size();
            };

            BENCHMARK_ADVANCED("Modify simple int packed")(Catch::Benchmark::Chronometer meter)
            {
                Properties target {fixture.GetRegistrar(), fixture.GetProto()};
                int32_t counter {0};

                meter.measure([&](int) {
                    target.SetValue<int32_t>(probe_int_prop, numeric_cast<int32_t>(10000 + ++counter));
                    return target.GetValueFast<int32_t>(probe_int_prop);
                });
            };

            BENCHMARK_ADVANCED("Modify simple int full")(Catch::Benchmark::Chronometer meter)
            {
                Properties target {fixture.GetRegistrar()};
                target.CopyFrom(*fixture.GetProto());
                int32_t counter {0};

                meter.measure([&](int) {
                    target.SetValue<int32_t>(probe_int_prop, numeric_cast<int32_t>(10000 + ++counter));
                    return target.GetValueFast<int32_t>(probe_int_prop);
                });
            };

            BENCHMARK_ADVANCED("Modify simple string packed")(Catch::Benchmark::Chronometer meter)
            {
                Properties target {fixture.GetRegistrar(), fixture.GetProto()};
                uint32_t counter {0};

                meter.measure([&](int) {
                    target.SetValue<string>(probe_string_prop, strex("packed-{}", ++counter).str());
                    return target.GetValueFast<string>(probe_string_prop).size();
                });
            };

            BENCHMARK_ADVANCED("Modify simple string full")(Catch::Benchmark::Chronometer meter)
            {
                Properties target {fixture.GetRegistrar()};
                target.CopyFrom(*fixture.GetProto());
                uint32_t counter {0};

                meter.measure([&](int) {
                    target.SetValue<string>(probe_string_prop, strex("full-{}", ++counter).str());
                    return target.GetValueFast<string>(probe_string_prop).size();
                });
            };

            BENCHMARK_ADVANCED("Construct packed from proto and apply overrides")(Catch::Benchmark::Chronometer meter)
            {
                meter.measure([&](int) {
                    Properties target {fixture.GetRegistrar(), fixture.GetProto()};
                    fixture.ApplyOverrides(target);
                    return target.GetValueFast<int32_t>(probe_int_prop);
                });
            };

            BENCHMARK_ADVANCED("Construct full from proto and apply overrides")(Catch::Benchmark::Chronometer meter)
            {
                meter.measure([&](int) {
                    Properties target {fixture.GetRegistrar()};
                    target.CopyFrom(*fixture.GetProto());
                    fixture.ApplyOverrides(target);
                    return target.GetValueFast<int32_t>(probe_int_prop);
                });
            };

            BENCHMARK_ADVANCED("StoreData packed public payload")(Catch::Benchmark::Chronometer meter)
            {
                meter.measure([&](int) {
                    auto stored_data {fixture.GetPackedSource().StoreData(false)};
                    return stored_data.Sizes->size();
                });
            };

            BENCHMARK_ADVANCED("StoreData full public payload")(Catch::Benchmark::Chronometer meter)
            {
                meter.measure([&](int) {
                    auto stored_data {fixture.GetFullSource().StoreData(false)};
                    return stored_data.Sizes->size();
                });
            };

            BENCHMARK_ADVANCED("RestoreData packed public payload into fresh object")(Catch::Benchmark::Chronometer meter)
            {
                meter.measure([&](int) {
                    Properties target {fixture.GetRegistrar(), fixture.GetProto()};
                    target.RestoreData(fixture.GetPackedPublicChunks());
                    return target.GetValueFast<int32_t>(probe_int_prop);
                });
            };

            BENCHMARK_ADVANCED("RestoreData full public payload into fresh object")(Catch::Benchmark::Chronometer meter)
            {
                meter.measure([&](int) {
                    Properties target {fixture.GetRegistrar()};
                    target.CopyFrom(*fixture.GetProto());
                    target.RestoreData(fixture.GetFullPublicChunks());
                    return target.GetValueFast<int32_t>(probe_int_prop);
                });
            };

            BENCHMARK_ADVANCED("StoreAllData packed snapshot")(Catch::Benchmark::Chronometer meter)
            {
                vector<uint8_t> all_data {};
                set<hstring> str_hashes {};

                meter.measure([&](int) {
                    fixture.GetPackedSource().StoreAllData(all_data, str_hashes);
                    return all_data.size();
                });
            };

            BENCHMARK_ADVANCED("StoreAllData full snapshot")(Catch::Benchmark::Chronometer meter)
            {
                vector<uint8_t> all_data {};
                set<hstring> str_hashes {};

                meter.measure([&](int) {
                    fixture.GetFullSource().StoreAllData(all_data, str_hashes);
                    return all_data.size();
                });
            };

            BENCHMARK_ADVANCED("RestoreAllData packed snapshot into fresh object")(Catch::Benchmark::Chronometer meter)
            {
                meter.measure([&](int) {
                    Properties target {fixture.GetRegistrar(), fixture.GetProto()};
                    target.RestoreAllData(fixture.GetPackedAllData());
                    return target.GetValueFast<int32_t>(probe_int_prop);
                });
            };

            BENCHMARK_ADVANCED("RestoreAllData full snapshot into fresh object")(Catch::Benchmark::Chronometer meter)
            {
                meter.measure([&](int) {
                    Properties target {fixture.GetRegistrar()};
                    target.RestoreAllData(fixture.GetFullAllData());
                    return target.GetValueFast<int32_t>(probe_int_prop);
                });
            };
        }
    }
}

TEST_CASE("PropertiesComplexStrategyPerformance", "[!benchmark][properties]")
{
    PropertiesComplexStrategyPerfFixture fixture {};

    auto patrol_waypoints_prop {fixture.GetPatrolWaypointsProp()};
    auto mode_sets_prop {fixture.GetModeSetsProp()};

    BENCHMARK_ADVANCED("Access complex patrol packed as structured value")(Catch::Benchmark::Chronometer meter)
    {
        meter.measure([&](int) {
            auto value {PropertiesSerializer::SavePropertyToValue(&fixture.GetPackedSource(), patrol_waypoints_prop, fixture.GetHashes(), fixture.GetResolver())};
            return value.AsDict().Size();
        });
    };

    BENCHMARK_ADVANCED("Access complex patrol full as structured value")(Catch::Benchmark::Chronometer meter)
    {
        meter.measure([&](int) {
            auto value {PropertiesSerializer::SavePropertyToValue(&fixture.GetFullSource(), patrol_waypoints_prop, fixture.GetHashes(), fixture.GetResolver())};
            return value.AsDict().Size();
        });
    };

    BENCHMARK_ADVANCED("Access complex mode sets packed as structured value")(Catch::Benchmark::Chronometer meter)
    {
        meter.measure([&](int) {
            auto value {PropertiesSerializer::SavePropertyToValue(&fixture.GetPackedSource(), mode_sets_prop, fixture.GetHashes(), fixture.GetResolver())};
            return value.AsDict().Size();
        });
    };

    BENCHMARK_ADVANCED("Access complex mode sets full as structured value")(Catch::Benchmark::Chronometer meter)
    {
        meter.measure([&](int) {
            auto value {PropertiesSerializer::SavePropertyToValue(&fixture.GetFullSource(), mode_sets_prop, fixture.GetHashes(), fixture.GetResolver())};
            return value.AsDict().Size();
        });
    };

    BENCHMARK_ADVANCED("Modify complex patrol packed via any props")(Catch::Benchmark::Chronometer meter)
    {
        Properties target {fixture.GetRegistrar(), fixture.GetProto()};
        uint32_t counter {0};

        meter.measure([&](int) {
            const string& text {(++counter % 2 == 0) ? fixture.GetPatrolOverrideTextA() : fixture.GetPatrolOverrideTextB()};
            target.SetValueAsAnyProps(patrol_waypoints_prop->GetRegIndex(), any_t {text});
            return target.GetRawData(patrol_waypoints_prop).size();
        });
    };

    BENCHMARK_ADVANCED("Modify complex patrol full via any props")(Catch::Benchmark::Chronometer meter)
    {
        Properties target {fixture.GetRegistrar()};
        target.CopyFrom(*fixture.GetProto());
        uint32_t counter {0};

        meter.measure([&](int) {
            const string& text {(++counter % 2 == 0) ? fixture.GetPatrolOverrideTextA() : fixture.GetPatrolOverrideTextB()};
            target.SetValueAsAnyProps(patrol_waypoints_prop->GetRegIndex(), any_t {text});
            return target.GetRawData(patrol_waypoints_prop).size();
        });
    };

    BENCHMARK_ADVANCED("Modify complex mode sets packed via any props")(Catch::Benchmark::Chronometer meter)
    {
        Properties target {fixture.GetRegistrar(), fixture.GetProto()};
        uint32_t counter {0};

        meter.measure([&](int) {
            const string& text {(++counter % 2 == 0) ? fixture.GetModeOverrideTextA() : fixture.GetModeOverrideTextB()};
            target.SetValueAsAnyProps(mode_sets_prop->GetRegIndex(), any_t {text});
            return target.GetRawData(mode_sets_prop).size();
        });
    };

    BENCHMARK_ADVANCED("Modify complex mode sets full via any props")(Catch::Benchmark::Chronometer meter)
    {
        Properties target {fixture.GetRegistrar()};
        target.CopyFrom(*fixture.GetProto());
        uint32_t counter {0};

        meter.measure([&](int) {
            const string& text {(++counter % 2 == 0) ? fixture.GetModeOverrideTextA() : fixture.GetModeOverrideTextB()};
            target.SetValueAsAnyProps(mode_sets_prop->GetRegIndex(), any_t {text});
            return target.GetRawData(mode_sets_prop).size();
        });
    };
}

TEST_CASE("PropertiesStorageStrategyMetrics", "[properties]")
{
    constexpr array scenarios {
        pair {50, 10},
        pair {50, 50},
        pair {500, 10},
        pair {500, 50},
    };

    for (const auto [prop_count, fill_percent] : scenarios) {
        PropertiesStorageStrategyPerfFixture fixture {prop_count, fill_percent};

        map<string, string> packed_text_data {};
        map<string, string> full_text_data {};
        size_t packed_text_chars {0};
        size_t full_text_chars {0};
        string packed_text_error {};
        string full_text_error {};

        bool packed_text_ok {fixture.TryBuildTextData(fixture.GetPackedSource(), packed_text_data, packed_text_chars, packed_text_error)};
        bool full_text_ok {fixture.TryBuildTextData(fixture.GetFullSource(), full_text_data, full_text_chars, full_text_error)};
        string packed_failing_prop {packed_text_ok ? string {} : fixture.DiagnoseTextSerializationFailure(fixture.GetPackedSource())};
        string full_failing_prop {full_text_ok ? string {} : fixture.DiagnoseTextSerializationFailure(fixture.GetFullSource())};

        std::cout << strex("StorageMetrics Props={} Fill={} Overrides={} PackedPublicChunks={} PackedPublicBytes={} FullPublicChunks={} FullPublicBytes={} PackedAllDataBytes={} FullAllDataBytes={} PackedTextOk={} PackedTextEntries={} PackedTextChars={} PackedTextError={} PackedTextFailingProp={} FullTextOk={} FullTextEntries={} FullTextChars={} FullTextError={} FullTextFailingProp={}\n", prop_count, fill_percent, fixture.GetOverrideCount(), fixture.GetPackedPublicChunks().size(), fixture.GetPackedPublicBytes(), fixture.GetFullPublicChunks().size(), fixture.GetFullPublicBytes(), fixture.GetPackedAllData().size(), fixture.GetFullAllData().size(), packed_text_ok, packed_text_data.size(), packed_text_chars, packed_text_error, packed_failing_prop, full_text_ok, full_text_data.size(), full_text_chars, full_text_error, full_failing_prop).str();

        CHECK(fixture.HasProbeIntProp());
        CHECK(fixture.HasProbeStringProp());
    }
}

TEST_CASE("PropertiesStructDictArrayLoadFromValue")
{
    PropertiesDictTwoFieldFixture fixture {};
    Properties target {fixture.GetRegistrar()};
    auto prop {fixture.GetPatrolWaypointsProp()};

    PropertiesSerializer::LoadPropertyFromValue(&target, prop, fixture.GetExpectedPatrolWaypointsValue()->Copy(), fixture.GetHashes(), fixture.GetResolver());

    CHECK(target.CompareData(fixture.GetPatrolOnlySource(), {}, false));
    CHECK(PropertiesSerializer::SavePropertyToValue(&target, prop, fixture.GetHashes(), fixture.GetResolver()) == *fixture.GetExpectedPatrolWaypointsValue());
}

FO_END_NAMESPACE
