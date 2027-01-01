// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ScriptSystem.h"

#include "Application.h"
#include "EngineBase.h"
#include "Entity.h"
#include "FileSystem.h"
#include "Geometry.h"
#include "Properties.h"
#include "PropertiesSerializer.h"

FO_BEGIN_NAMESPACE

void ThrowScriptEntityTypeMismatch(ptr<Entity> entity)
{
    throw ScriptException("Script entity is not usable as this entity type", entity->GetTypeName(), entity->GetName());
}

DynamicRefTypeInstance::DynamicRefTypeInstance(ptr<const PropertyRegistrar> registrar) noexcept :
    _registrar {registrar},
    _props {std::in_place, _registrar}
{
}

DynamicRefTypeInstance::~DynamicRefTypeInstance() noexcept = default;

auto DynamicRefTypeInstance::GetProps() noexcept -> ptr<Properties>
{
    FO_STRONG_ASSERT(_props.has_value(), "Dynamic ref-type instance has no properties");
    return &*_props;
}

auto DynamicRefTypeInstance::GetProps() const noexcept -> ptr<const Properties>
{
    FO_STRONG_ASSERT(_props.has_value(), "Dynamic ref-type instance has no properties");
    return &*_props;
}

void DynamicRefTypeInstance::LoadFromRawData(const BaseTypeDesc& base_type, span<const uint8_t> raw_data)
{
    FO_VERIFY_AND_THROW(base_type.IsRefType, "Base type is not a reference type");
    FO_VERIFY_AND_THROW(base_type.RefType, "Reference type descriptor is null");
    FO_VERIFY_AND_THROW(base_type.RefType->FieldsRegistrar, "Reference type has no fields registrar");
    auto fields_registrar {base_type.RefType->FieldsRegistrar};
    FO_VERIFY_AND_THROW(fields_registrar == _registrar, "Dynamic ref-type raw data belongs to a different fields registrar", fields_registrar->GetTypeName(), _registrar->GetTypeName());

    _cachedRawDataDirty = true;
    _props.emplace(_registrar);
    auto props {GetProps()};

    size_t data_pos {0};

    for (size_t i {1}; i < fields_registrar->GetPropertiesCount(); i++) {
        auto field_prop {fields_registrar->GetPropertyByIndex(numeric_cast<int32_t>(i))};
        FO_VERIFY_AND_THROW(field_prop, "Field property is null");
        span<const uint8_t> field_raw_data {};

        if (data_pos < raw_data.size()) {
            data_pos = align_up(data_pos, sizeof(uint32_t));

            if (data_pos > raw_data.size() || raw_data.size() - data_pos < sizeof(uint32_t)) {
                throw PropertySerializationException("Corrupted ref type property data", base_type.Name, field_prop->GetName());
            }

            uint32_t field_size {span_read_object<uint32_t>(raw_data, data_pos)};

            if (field_prop->IsPlainData() && field_size != 0 && field_size != field_prop->GetBaseSize()) {
                throw PropertySerializationException("Wrong ref field raw size", base_type.Name, field_prop->GetName());
            }

            size_t field_data_size {field_size};

            if (field_data_size != 0) {
                data_pos = align_up(data_pos, field_prop->GetDataAlignment());
            }

            if (data_pos > raw_data.size() || raw_data.size() - data_pos < field_data_size) {
                throw PropertySerializationException("Corrupted ref type property data", base_type.Name, field_prop->GetName());
            }

            field_raw_data = span_read_bytes(raw_data, data_pos, field_data_size);
        }

        if (!field_raw_data.empty()) {
            props->SetRawData(field_prop, field_raw_data);
        }
    }

    if (data_pos != raw_data.size()) {
        throw PropertySerializationException("Corrupted ref type property data", base_type.Name);
    }

    _cachedRawData.assign(raw_data.begin(), raw_data.end());
    _cachedRawDataDirty = false;
}

auto DynamicRefTypeInstance::GetRawData(ptr<const Property> prop) const -> span<const uint8_t>
{
    FO_VERIFY_AND_THROW(prop->GetRegistrar() == _registrar, "Dynamic ref-type property belongs to a different registrar", prop->GetName(), prop->GetRegistrar()->GetTypeName(), _registrar->GetTypeName());
    FO_VERIFY_AND_THROW(_props, "Missing required properties");
    return _props->GetRawData(prop);
}

void DynamicRefTypeInstance::SetValue(ptr<const Property> prop, PropertyRawData& prop_data)
{
    FO_VERIFY_AND_THROW(prop->GetRegistrar() == _registrar, "Dynamic ref-type property belongs to a different registrar", prop->GetName(), prop->GetRegistrar()->GetTypeName(), _registrar->GetTypeName());
    FO_VERIFY_AND_THROW(_props, "Missing required properties");

    // The fields belong to no entity, so nothing may be destroyed in between
    WorldChangeBan change_ban {};

    GetProps()->SetValue(prop, prop_data);
    _cachedRawDataDirty = true;
}

auto DynamicRefTypeInstance::GetSerializedRawData(const BaseTypeDesc& base_type) -> const_span<uint8_t>
{
    FO_VERIFY_AND_THROW(base_type.IsRefType, "Base type is not a reference type");
    FO_VERIFY_AND_THROW(base_type.RefType, "Reference type descriptor is null");
    FO_VERIFY_AND_THROW(base_type.RefType->FieldsRegistrar, "Reference type has no fields registrar");
    auto fields_registrar {base_type.RefType->FieldsRegistrar};
    FO_VERIFY_AND_THROW(fields_registrar == _registrar, "Dynamic ref-type serialization requested a different fields registrar", fields_registrar->GetTypeName(), _registrar->GetTypeName());
    FO_VERIFY_AND_THROW(_props, "Missing required properties");

    if (_cachedRawDataDirty) {
        vector<span<const uint8_t>> field_raw_entries {vector<span<const uint8_t>>(fields_registrar->GetPropertiesCount())};
        vector<bool> field_is_default {vector<bool>(fields_registrar->GetPropertiesCount(), true)};
        size_t last_non_default_field {0};

        for (size_t i {1}; i < fields_registrar->GetPropertiesCount(); i++) {
            auto field_prop {fields_registrar->GetPropertyByIndex(numeric_cast<int32_t>(i))};
            auto field_raw_data {GetProps()->GetRawData(field_prop)};

            bool is_default {field_raw_data.empty()};

            if (!is_default && field_prop->IsPlainData()) {
                is_default = true;

                for (auto byte : field_raw_data) {
                    if (byte != 0) {
                        is_default = false;
                        break;
                    }
                }
            }

            field_raw_entries[i] = field_raw_data;
            field_is_default[i] = is_default;

            if (!is_default) {
                last_non_default_field = i;
            }
        }

        if (last_non_default_field == 0) {
            _cachedRawData.clear();
        }
        else {
            size_t data_size {0};

            for (size_t i {1}; i <= last_non_default_field; i++) {
                data_size = align_up(data_size, sizeof(uint32_t));
                data_size += sizeof(uint32_t);

                if (!field_is_default[i]) {
                    auto field_prop {fields_registrar->GetPropertyByIndexUnsafe(i)};
                    data_size = align_up(data_size, field_prop->GetDataAlignment());
                    data_size += field_raw_entries[i].size();
                }
            }

            _cachedRawData.assign(data_size, 0);
            auto raw_buffer {make_span(_cachedRawData)};
            size_t data_pos {0};

            for (size_t i {1}; i <= last_non_default_field; i++) {
                uint32_t field_size {!field_is_default[i] ? numeric_cast<uint32_t>(field_raw_entries[i].size()) : 0};
                data_pos = align_up(data_pos, sizeof(uint32_t));
                span_write_object(raw_buffer, data_pos, field_size);

                if (field_size != 0) {
                    auto field_prop {fields_registrar->GetPropertyByIndexUnsafe(i)};
                    data_pos = align_up(data_pos, field_prop->GetDataAlignment());
                    span_write_bytes(raw_buffer, data_pos, field_raw_entries[i]);
                }
            }

            FO_VERIFY_AND_THROW(data_pos == data_size, "Dynamic ref-type cached raw buffer size does not match bytes written", _registrar->GetTypeName(), data_pos, data_size);
        }

        _cachedRawDataDirty = false;
    }

    return _cachedRawData;
}

auto MakeScriptTypeSignature(const ComplexTypeDesc& type) -> string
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

            result += MakeScriptTypeSignature((*type.CallbackArgs)[i]);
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

auto MakeScriptArgsSignature(const_span<ArgDesc> args) -> string
{
    string result {"("};

    for (size_t i {0}; i < args.size(); i++) {
        if (i != 0) {
            result += ",";
        }

        result += MakeScriptTypeSignature(args[i].Type);

        if (args[i].Nullable) {
            result += "?";
        }
    }

    result += ")";
    return result;
}

void ScriptSystem::MapScriptTypes(ptr<EngineMetadata> meta)
{
    MapEngineType<bool>(meta->GetBaseType("bool"));
    MapEngineType<int8_t>(meta->GetBaseType("int8"));
    MapEngineType<int16_t>(meta->GetBaseType("int16"));
    MapEngineType<int32_t>(meta->GetBaseType("int32"));
    MapEngineType<int64_t>(meta->GetBaseType("int64"));
    MapEngineType<uint8_t>(meta->GetBaseType("uint8"));
    MapEngineType<uint16_t>(meta->GetBaseType("uint16"));
    MapEngineType<uint32_t>(meta->GetBaseType("uint32"));
    MapEngineType<uint64_t>(meta->GetBaseType("uint64"));
    MapEngineType<float32_t>(meta->GetBaseType("float32"));
    MapEngineType<float64_t>(meta->GetBaseType("float64"));
    MapEngineType<ident_t>(meta->GetBaseType("ident"));
    MapEngineType<timespan>(meta->GetBaseType("timespan"));
    MapEngineType<nanotime>(meta->GetBaseType("nanotime"));
    MapEngineType<synctime>(meta->GetBaseType("synctime"));
    MapEngineType<ucolor>(meta->GetBaseType("ucolor"));
    MapEngineType<isize32>(meta->GetBaseType("isize"));
    MapEngineType<ipos32>(meta->GetBaseType("ipos"));
    MapEngineType<irect32>(meta->GetBaseType("irect"));
    MapEngineType<ipos16>(meta->GetBaseType("ipos16"));
    MapEngineType<ipos8>(meta->GetBaseType("ipos8"));
    MapEngineType<fsize32>(meta->GetBaseType("fsize"));
    MapEngineType<fpos32>(meta->GetBaseType("fpos"));
    MapEngineType<frect32>(meta->GetBaseType("frect"));
    MapEngineType<mpos>(meta->GetBaseType("mpos"));
    MapEngineType<msize>(meta->GetBaseType("msize"));
    MapEngineType<mdir>(meta->GetBaseType("mdir"));
    MapEngineType<hdir>(meta->GetBaseType("hdir"));
    MapEngineType<string>(meta->GetBaseType("string"));
    MapEngineType<hstring>(meta->GetBaseType("hstring"));
    MapEngineType<any_t>(meta->GetBaseType("any"));
    MapEngineType<GameProperty>(meta->GetBaseType("GameProperty"));
    MapEngineType<PlayerProperty>(meta->GetBaseType("PlayerProperty"));
    MapEngineType<ItemProperty>(meta->GetBaseType("ItemProperty"));
    MapEngineType<CritterProperty>(meta->GetBaseType("CritterProperty"));
    MapEngineType<MapProperty>(meta->GetBaseType("MapProperty"));
    MapEngineType<LocationProperty>(meta->GetBaseType("LocationProperty"));
    MapEngineType<Entity>(meta->GetBaseType("Entity"));

    MapEngineDictType<int32_t, int32_t>(meta->GetBaseType("int32"), meta->GetBaseType("int32"));
    MapEngineDictType<string, string>(meta->GetBaseType("string"), meta->GetBaseType("string"));
    MapEngineDictType<ItemProperty, int32_t>(meta->GetBaseType("ItemProperty"), meta->GetBaseType("int32"));
    MapEngineDictType<CritterProperty, int32_t>(meta->GetBaseType("CritterProperty"), meta->GetBaseType("int32"));
    MapEngineDictType<CritterProperty, any_t>(meta->GetBaseType("CritterProperty"), meta->GetBaseType("any"));
    MapEngineDictType<LocationProperty, any_t>(meta->GetBaseType("LocationProperty"), meta->GetBaseType("any"));
}

void ScriptSystem::RegisterBackend(size_t index, unique_ptr<ScriptSystemBackend> backend)
{
    const auto [it, inserted] {_backends.emplace(index, std::move(backend))};
    ignore_unused(it);
    FO_VERIFY_AND_THROW(inserted, "Backends[index] is already set");
}

void ScriptSystem::ShutdownBackends()
{
    FO_TRACE_ZONE(Script);

    _engineTypes.clear();
    _globalFuncMap.clear();
    _initFunc.clear();
    _backends.clear();
}

void ScriptSystem::ProcessBackends()
{
    FO_TRACE_ZONE(Script);

    for (auto& [index, backend] : _backends) {
        ignore_unused(index);
        backend->Process();
    }
}

void ScriptSystem::AddInitFunc(ScriptFunc<void> func, int32_t priority)
{
    _initFunc.emplace_back(std::move(func), priority);
    std::ranges::stable_sort(_initFunc, [](auto&& a, auto&& b) { return a.second < b.second; });
}

auto ScriptSystem::ValidateArgs(ptr<const ScriptFuncDesc> func, const_span<size_t> arg_types, size_t ret_type) const noexcept -> bool
{
    if (!func->Call) {
        return false;
    }

    if (func->Args.size() != arg_types.size()) {
        return false;
    }
    if ((func->Ret.Kind != ComplexTypeKind::None) != (ret_type != ArgMapTypeIndex<void>())) {
        return false;
    }

    auto check_type {[this](const ComplexTypeDesc& left, size_t right) -> bool {
        auto it {_engineTypes.find(right)};
        FO_VERIFY_AND_RETURN_VALUE(it != _engineTypes.end(), false, "Script engine type index is not registered while validating arguments", right);
        return left == it->second;
    }};

    if (func->Ret.Kind != ComplexTypeKind::None && !check_type(func->Ret, ret_type)) {
        return false;
    }

    for (size_t i {0}; i < arg_types.size(); i++) {
        if (!check_type(func->Args[i].Type, arg_types[i])) {
            return false;
        }
    }

    return true;
}

auto ScriptSystem::FindFunc(hstring func_name, const_span<size_t> arg_types) noexcept -> nptr<const ScriptFuncDesc>
{
    auto range {_globalFuncMap.equal_range(func_name)};

    for (auto it {range.first}; it != range.second; ++it) {
        if (ValidateArgs(it->second, arg_types, ArgMapTypeIndex<void>())) {
            return it->second;
        }
    }

    return nullptr;
}

auto ScriptSystem::FindFunc(hstring func_name, span<const ComplexTypeDesc> arg_types) noexcept -> nptr<const ScriptFuncDesc>
{
    auto range {_globalFuncMap.equal_range(func_name)};

    for (auto it {range.first}; it != range.second; ++it) {
        auto func {it->second};

        if (!func->Call || func->Ret.Kind != ComplexTypeKind::None || func->Args.size() != arg_types.size()) {
            continue;
        }

        bool args_match {true};

        for (size_t i {0}; i < arg_types.size(); i++) {
            if (!AreComplexScriptTypesCompatible(func->Args[i].Type, arg_types[i])) {
                args_match = false;
                break;
            }
        }

        if (args_match) {
            return func;
        }
    }

    return nullptr;
}

auto ScriptSystem::FindFunc(hstring func_name, span<const ComplexTypeDesc> arg_types, const ComplexTypeDesc& ret_type) noexcept -> nptr<const ScriptFuncDesc>
{
    auto range {_globalFuncMap.equal_range(func_name)};

    for (auto it {range.first}; it != range.second; ++it) {
        ptr<const ScriptFuncDesc> func {it->second};

        if (!func->Call || func->Ret.Kind == ComplexTypeKind::None || !AreComplexScriptTypesCompatible(func->Ret, ret_type) || func->Args.size() != arg_types.size()) {
            continue;
        }

        bool args_match {true};

        for (size_t i {0}; i < arg_types.size(); i++) {
            if (!AreComplexScriptTypesCompatible(func->Args[i].Type, arg_types[i])) {
                args_match = false;
                break;
            }
        }

        if (args_match) {
            return func;
        }
    }

    return nullptr;
}

auto ScriptSystem::FindFuncCandidates(hstring func_name) noexcept -> vector<ptr<const ScriptFuncDesc>>
{
    vector<ptr<const ScriptFuncDesc>> result {};
    auto range {_globalFuncMap.equal_range(func_name)};

    for (auto it {range.first}; it != range.second; ++it) {
        result.emplace_back(it->second);
    }

    return result;
}

auto ScriptSystem::CheckFunc(hstring func_name, const ComplexTypeDesc& callback_type) const -> bool
{
    FO_VERIFY_AND_THROW(callback_type.Kind == ComplexTypeKind::Callback, "Script function type is not a callback", func_name, callback_type.Kind);
    FO_VERIFY_AND_THROW(callback_type.CallbackArgs && !callback_type.CallbackArgs->empty(), "Callback type has no signature", func_name);

    // The first entry is the result type
    const auto& signature {*callback_type.CallbackArgs};
    auto range {_globalFuncMap.equal_range(func_name)};

    for (auto it {range.first}; it != range.second; ++it) {
        ptr<const ScriptFuncDesc> func {it->second};

        if (!func->Call || func->Ret != signature.front() || func->Args.size() + 1 != signature.size()) {
            continue;
        }

        bool args_match {true};

        for (size_t i {0}; i < func->Args.size(); i++) {
            if (func->Args[i].Type != signature[i + 1]) {
                args_match = false;
                break;
            }
        }

        if (args_match) {
            return true;
        }
    }

    return false;
}

void ScriptSystem::AddGlobalScriptFunc(ptr<const ScriptFuncDesc> func)
{
    FO_VERIFY_AND_THROW(func->Name, "Script function descriptor has no name");

    _globalFuncMap.emplace(func->Name, func);
}

void ScriptSystem::InitModules()
{
    FO_TRACE_ZONE(Script);

    UnfreezeGlobalVars();

    for (auto& func : _initFunc | std::views::keys) {
        if (!func.Call()) {
            throw ScriptSystemException("Module initialization failed");
        }
    }

    FreezeGlobalVars();
}

auto ScriptSystem::AreComplexScriptTypesCompatible(const ComplexTypeDesc& func_type, const ComplexTypeDesc& caller_type) noexcept -> bool
{
    if (func_type.Kind != caller_type.Kind) {
        return false;
    }
    if (func_type.BaseType != caller_type.BaseType) {
        return false;
    }
    if (func_type.KeyType != caller_type.KeyType) {
        return false;
    }

    // Not comparing IsMutable
    return true;
}

auto ScriptHelpers::GetIntConvertibleEntityProperty(ptr<const BaseEngine> engine, string_view type_name, int32_t prop_index) -> ptr<const Property>
{
    auto prop_reg {engine->GetPropertyRegistrar(type_name)};
    FO_VERIFY_AND_THROW(prop_reg, "Missing required property registrar");
    auto prop {prop_reg->GetPropertyByIndex(prop_index)};

    if (!prop) {
        throw ScriptException("Invalid property index", type_name, prop_index);
    }

    if (prop->IsDisabled()) {
        throw ScriptException("Property is disabled", type_name, prop_index);
    }
    if (!prop->IsPlainData()) {
        throw ScriptException("Property is not plain data", type_name, prop_index);
    }

    return prop;
}

FO_END_NAMESPACE
