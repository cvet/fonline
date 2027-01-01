// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "AnyData.h"
#include "ConfigFile.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(PropertiesException);

class Entity;
class Property;
class PropertyRegistrar;
class Properties;

class PropertyRawData
{
public:
    static constexpr size_t LOCAL_BUF_SIZE {256};

    PropertyRawData() = default;
    PropertyRawData(const PropertyRawData&) = delete;
    PropertyRawData(PropertyRawData&&) noexcept = default;
    auto operator=(const PropertyRawData&) = delete;
    auto operator=(PropertyRawData&& other) noexcept -> PropertyRawData& = default;
    ~PropertyRawData() = default;

    [[nodiscard]] auto GetPtr() noexcept -> ptr<void>;
    [[nodiscard]] auto GetSize() const noexcept -> size_t { return _dataSize; }

    template<typename T>
    [[nodiscard]] auto GetPtrAs() noexcept -> ptr<T>
    {
        return GetPtr().reinterpret_as<T>();
    }

    template<typename T>
    [[nodiscard]] auto GetAs() noexcept -> T
    {
        FO_STRONG_ASSERT(sizeof(T) == _dataSize, "Property raw data size mismatch", sizeof(T), _dataSize);
        FO_STRONG_ASSERT(reinterpret_cast<uintptr_t>(GetPtr().get()) % alignof(T) == 0, "Property raw data is not aligned", sizeof(T), alignof(T));
        return *GetPtr().reinterpret_as<T>();
    }

    auto Alloc(size_t size) -> ptr<uint8_t>;
    void Set(nptr<const void> value, size_t size)
    {
        auto data {Alloc(size)};

        if (size != 0) {
            FO_VERIFY_AND_THROW(value, "Source value pointer is null");
            memory::copy(data, value, size);
        }
    }

    template<typename T>
    void SetAs(T value)
    {
        auto target {Alloc(sizeof(T))};
        memory::copy(target, &value, sizeof(T));
    }

    void Pass(span<const uint8_t> value);
    void Pass(nptr<const void> value, size_t size);
    void StoreIfPassed();

private:
    // Keep the over-aligned local buffer first so offset zero satisfies alignas without padding.
    // This preserves natural pointer alignment and avoids MSVC C4324
    alignas(std::max_align_t) uint8_t _localBuf[LOCAL_BUF_SIZE] {};
    size_t _dataSize {};
    bool _useDynamic {};
    unique_arr_ptr<uint8_t> _dynamicBuf {};
    nptr<void> _passedPtr {};
};

using PropertyGetCallback = function<PropertyRawData(nptr<Entity>, ptr<const Property>)>;
using PropertySetCallback = function<void(nptr<Entity>, ptr<const Property>, PropertyRawData&)>;
using PropertyPostSetCallback = function<void(nptr<Entity>, ptr<const Property>)>;
using PropertyMigratorCallback = function<optional<AnyData::Value>(const AnyData::Value&, const AnyData::Document&)>;

struct QuietPropertyPostSetter
{
    FO_LTA_NO_SCRIPTS PropertyPostSetCallback Callback {};
};

// Callbacks that threads run without a lock while another one adds more. The newest comes first, and a callback stays
// in place as long as the list itself
template<typename T>
class PropertyCallbackList final
{
    struct Link
    {
        T Callback {};
        unique_nptr<Link> Next {};
    };

public:
    class Iterator final
    {
    public:
        explicit Iterator(nptr<const Link> link) noexcept :
            _link {link}
        {
        }

        [[nodiscard]] auto operator*() const noexcept -> const T& { return _link->Callback; }
        [[nodiscard]] auto operator==(const Iterator& other) const noexcept -> bool { return _link == other._link; }

        auto operator++() noexcept -> Iterator&
        {
            _link = _link->Next.get();
            return *this;
        }

    private:
        nptr<const Link> _link;
    };

    PropertyCallbackList() = default;
    PropertyCallbackList(const PropertyCallbackList&) = delete;
    PropertyCallbackList(PropertyCallbackList&&) noexcept = delete;
    auto operator=(const PropertyCallbackList&) = delete;
    auto operator=(PropertyCallbackList&&) noexcept = delete;
    ~PropertyCallbackList() = default;

    [[nodiscard]] auto begin() const noexcept -> Iterator { return Iterator {_newest.load(std::memory_order_acquire)}; }
    [[nodiscard]] auto end() const noexcept -> Iterator { return Iterator {nullptr}; }
    [[nodiscard]] auto empty() const noexcept -> bool { return _newest.load(std::memory_order_acquire) == nullptr; }
    [[nodiscard]] auto size() const noexcept -> size_t
    {
        size_t count {0};

        for (auto it {begin()}; it != end(); ++it) {
            count++;
        }

        return count;
    }

    [[nodiscard]] auto GetNewest() const noexcept -> const T&
    {
        nptr<const Link> link {_newest.load(std::memory_order_acquire)};

        if (!link) {
            return _none;
        }

        return link->Callback;
    }

    void Add(T callback) FO_TSA_EXCLUDES(_locker)
    {
        auto link {safe_alloc::make_unique<Link>()};
        link->Callback = std::move(callback);

        scoped_lock locker {_locker};

        link->Next = std::move(_links);
        _links = std::move(link);
        _newest.store(_links.get(), std::memory_order_release);
    }

private:
    static inline const T _none {};

    mutex _locker {};
    unique_nptr<Link> _links FO_TSA_GUARDED_BY(_locker) {};
    std::atomic<const Link*> _newest {};
};

class Property final
{
    friend class PropertyRegistrar;
    friend class Properties;
    friend class safe_alloc;

public:
    Property(const Property&) = delete;
    Property(Property&&) noexcept = delete;
    auto operator=(const Property&) -> Property& = delete;
    auto operator=(Property&&) noexcept -> Property& = delete;
    ~Property() = default;

    [[nodiscard]] auto GetRegistrar() const noexcept -> ptr<const PropertyRegistrar> { return _registrar; }
    [[nodiscard]] auto GetName() const noexcept -> string_view { return _propName; }
    [[nodiscard]] auto GetNameWithoutComponent() const noexcept -> string_view { return _propNameWithoutComponent; }
    [[nodiscard]] auto GetComponentName() const noexcept -> string_view { return _componentName; }
    [[nodiscard]] auto GetRegIndex() const noexcept -> uint16_t { return _regIndex; }
    [[nodiscard]] auto GetBaseScriptFuncType() const noexcept -> string_view { return _scriptFuncType; }
    [[nodiscard]] auto GetMigratorName() const noexcept -> string_view { return _migratorName; }
    [[nodiscard]] auto GetMigrator() const noexcept -> const PropertyMigratorCallback& { return _migrators.GetNewest(); }

    [[nodiscard]] auto GetBaseType() const noexcept -> const BaseTypeDesc& { return _baseType; }
    [[nodiscard]] auto GetBaseTypeName() const noexcept -> string_view { return _baseType.Name; }
    [[nodiscard]] auto GetBaseSize() const noexcept -> size_t { return _baseType.Size; }
    [[nodiscard]] auto GetDataAlignment() const noexcept -> size_t { return _dataAlignment; }
    [[nodiscard]] auto IsBaseTypeSimpleStruct() const noexcept -> bool { return _baseType.IsSimpleStruct; }
    [[nodiscard]] auto IsBaseTypeComplexStruct() const noexcept -> bool { return _baseType.IsComplexStruct; }
    [[nodiscard]] auto IsBaseTypeStruct() const noexcept -> bool { return _baseType.IsSimpleStruct || _baseType.IsComplexStruct; }
    [[nodiscard]] auto GetBaseTypeLayout() const noexcept -> const StructLayoutDesc& { return *_baseType.StructLayout; }
    [[nodiscard]] auto GetStructFirstType() const noexcept -> const BaseTypeDesc& { return _baseType.StructLayout->Fields.front().Type; }
    [[nodiscard]] auto IsBaseTypePrimitive() const noexcept -> bool { return _baseType.IsPrimitive; }
    [[nodiscard]] auto IsBaseTypeInt() const noexcept -> bool { return _baseType.IsInt; }
    [[nodiscard]] auto IsBaseTypeSignedInt() const noexcept -> bool { return _baseType.IsSignedInt; }
    [[nodiscard]] auto IsBaseTypeInt8() const noexcept -> bool { return _baseType.IsInt8; }
    [[nodiscard]] auto IsBaseTypeInt16() const noexcept -> bool { return _baseType.IsInt16; }
    [[nodiscard]] auto IsBaseTypeInt32() const noexcept -> bool { return _baseType.IsInt32; }
    [[nodiscard]] auto IsBaseTypeInt64() const noexcept -> bool { return _baseType.IsInt64; }
    [[nodiscard]] auto IsBaseTypeUInt8() const noexcept -> bool { return _baseType.IsUInt8; }
    [[nodiscard]] auto IsBaseTypeUInt16() const noexcept -> bool { return _baseType.IsUInt16; }
    [[nodiscard]] auto IsBaseTypeUInt32() const noexcept -> bool { return _baseType.IsUInt32; }
    [[nodiscard]] auto IsBaseTypeUInt64() const noexcept -> bool { return _baseType.IsUInt64; }
    [[nodiscard]] auto IsBaseTypeFloat() const noexcept -> bool { return _baseType.IsFloat; }
    [[nodiscard]] auto IsBaseTypeSingleFloat() const noexcept -> bool { return _baseType.IsSingleFloat; }
    [[nodiscard]] auto IsBaseTypeDoubleFloat() const noexcept -> bool { return _baseType.IsDoubleFloat; }
    [[nodiscard]] auto IsBaseTypeBool() const noexcept -> bool { return _baseType.IsBool; }
    [[nodiscard]] auto IsBaseTypeHash() const noexcept -> bool { return _baseType.IsHashedString; }
    [[nodiscard]] auto IsBaseTypeFixedType() const noexcept -> bool { return _baseType.IsFixedType; }
    [[nodiscard]] auto IsBaseTypeEntityProto() const noexcept -> bool { return _baseType.IsEntityProto; }
    [[nodiscard]] auto IsBaseTypeProtoReference() const noexcept -> bool { return _baseType.IsFixedType || _baseType.IsEntityProto; }
    [[nodiscard]] auto IsBaseTypeRefType() const noexcept -> bool { return _baseType.IsRefType; }
    [[nodiscard]] auto IsBaseTypeEnum() const noexcept -> bool { return _baseType.IsEnum; }
    [[nodiscard]] auto IsBaseTypeResource() const noexcept -> bool { return _isResourceHash; }
    [[nodiscard]] auto IsBaseTypeString() const noexcept -> bool { return _baseType.IsString; }
    [[nodiscard]] auto IsPlainData() const noexcept -> bool { return _isPlainData; }
    [[nodiscard]] auto IsString() const noexcept -> bool { return _isString; }
    [[nodiscard]] auto IsArray() const noexcept -> bool { return _isArray; }
    [[nodiscard]] auto IsArrayOfString() const noexcept -> bool { return _isArrayOfString; }
    [[nodiscard]] auto IsDict() const noexcept -> bool { return _isDict; }
    [[nodiscard]] auto IsDictOfString() const noexcept -> bool { return _isDictOfString; }
    [[nodiscard]] auto IsDictOfArray() const noexcept -> bool { return _isDictOfArray; }
    [[nodiscard]] auto IsDictOfArrayOfString() const noexcept -> bool { return _isDictOfArrayOfString; }
    [[nodiscard]] auto IsDictKeyHash() const noexcept -> bool { return _isDictKeyHash; }
    [[nodiscard]] auto IsDictKeyEnum() const noexcept -> bool { return _isDictKeyEnum; }
    [[nodiscard]] auto IsDictKeyString() const noexcept -> bool { return _isDictKeyString; }
    [[nodiscard]] auto GetDictKeyType() const noexcept -> const BaseTypeDesc& { return _dictKeyType; }
    [[nodiscard]] auto GetDictKeyTypeSize() const noexcept -> size_t { return _dictKeyType.Size; }
    [[nodiscard]] auto GetDictKeyTypeName() const noexcept -> string_view { return _dictKeyType.Name; }
    [[nodiscard]] auto GetViewTypeName() const noexcept -> string_view { return _viewTypeName; }

    [[nodiscard]] auto IsDisabled() const noexcept -> bool { return _isDisabled; }
    [[nodiscard]] auto IsComponentItself() const noexcept -> bool { return _isComponentItself; }
    [[nodiscard]] auto IsInComponent() const noexcept -> bool { return !_componentName.empty(); }
    [[nodiscard]] auto IsCoreProperty() const noexcept -> bool { return _isCoreProperty; }
    [[nodiscard]] auto IsCommon() const noexcept -> bool { return _isCommon; }
    [[nodiscard]] auto IsServerOnly() const noexcept -> bool { return _isServerOnly; }
    [[nodiscard]] auto IsClientOnly() const noexcept -> bool { return _isClientOnly; }
    [[nodiscard]] auto IsSynced() const noexcept -> bool { return _isSynced; }
    [[nodiscard]] auto IsOwnerSync() const noexcept -> bool { return _isOwnerSync; }
    [[nodiscard]] auto IsPublicSync() const noexcept -> bool { return _isPublicSync; }
    [[nodiscard]] auto IsModifiableByClient() const noexcept -> bool { return _isModifiableByClient; }
    [[nodiscard]] auto IsModifiableByAnyClient() const noexcept -> bool { return _isModifiableByAnyClient; }
    [[nodiscard]] auto IsVirtual() const noexcept -> bool { return _isVirtual; }
    [[nodiscard]] auto IsMutable() const noexcept -> bool { return _isMutable; }
    [[nodiscard]] auto IsPersistent() const noexcept -> bool { return _isPersistent; }
    [[nodiscard]] auto IsDataBaseStored() const noexcept -> bool { return _isPersistent && !_isNoDataBase; }
    [[nodiscard]] auto IsHistorical() const noexcept -> bool { return _isHistorical; }
    [[nodiscard]] auto IsNullGetterForProto() const noexcept -> bool { return _isNullGetterForProto; }
    [[nodiscard]] auto IsNullable() const noexcept -> bool { return _isNullable; }
    [[nodiscard]] auto IsTemporary() const noexcept -> bool { return (_isMutable || _isCoreProperty) && !_isPersistent; }

    [[nodiscard]] auto HasValueRange() const noexcept -> bool { return _checkMinValue || _checkMaxValue; }
    [[nodiscard]] auto IsMinValueChecked() const noexcept -> bool { return _checkMinValue; }
    [[nodiscard]] auto IsMaxValueChecked() const noexcept -> bool { return _checkMaxValue; }
    [[nodiscard]] auto GetMinValueAsInt() const noexcept -> int64_t { return _minValueInt; }
    [[nodiscard]] auto GetMaxValueAsInt() const noexcept -> int64_t { return _maxValueInt; }
    [[nodiscard]] auto GetMinValueAsFloat() const noexcept -> float64_t { return _minValueFloat; }
    [[nodiscard]] auto GetMaxValueAsFloat() const noexcept -> float64_t { return _maxValueFloat; }

    [[nodiscard]] auto GetGetter() const noexcept -> ptr<const PropertyGetCallback> { return &_getters.GetNewest(); }
    [[nodiscard]] auto GetSetters() const noexcept -> ptr<const PropertyCallbackList<PropertySetCallback>> { return &_setters; }
    [[nodiscard]] auto GetPostSetters() const noexcept -> ptr<const PropertyCallbackList<PropertyPostSetCallback>> { return &_postSetters; }

    void ClampRawDataToValueRange(span<uint8_t> raw_data) const noexcept;

    // Runs the getter under a destruction ban, so reading a virtual property leaves every entity alive
    auto CallGetter(nptr<Entity> entity) const -> PropertyRawData;
    void SetGetter(PropertyGetCallback getter) const;
    void AddSetter(PropertySetCallback setter) const;
    void AddPostSetter(PropertyPostSetCallback setter, bool ignore_restriction = false) const;
    // An engine reaction that runs no scripts, so it goes ahead of every reaction that may run them
    void AddQuietPostSetter(FO_LTA_NO_SCRIPTS PropertyPostSetCallback setter) const;
    void SetMigratorName(string_view name) const;
    void SetMigrator(PropertyMigratorCallback migrator) const;

private:
    explicit Property(ptr<const PropertyRegistrar> registrar);

    ptr<const PropertyRegistrar> _registrar;

    // Every engine thread uses the same property, and scripts may add a callback at any time
    mutable PropertyCallbackList<PropertyGetCallback> _getters {};
    mutable PropertyCallbackList<PropertySetCallback> _setters {};
    mutable PropertyCallbackList<PropertyPostSetCallback> _postSetters {};
    mutable PropertyCallbackList<QuietPropertyPostSetter> _quietPostSetters {};
    mutable PropertyCallbackList<PropertyMigratorCallback> _migrators {};
    mutable string _migratorName {};

    string _propName {};
    string _propNameWithoutComponent {};
    string _componentName {};
    string _scriptFuncType {};

    BaseTypeDesc _baseType {};

    bool _isPlainData {};
    bool _isResourceHash {};

    bool _isString {};

    bool _isArray {};
    bool _isArrayOfString {};

    bool _isDict {};
    bool _isDictOfString {};
    bool _isDictOfArray {};
    bool _isDictOfArrayOfString {};
    bool _isDictKeyHash {};
    bool _isDictKeyEnum {};
    bool _isDictKeyString {};
    BaseTypeDesc _dictKeyType {};

    string _viewTypeName {};

    bool _isDisabled {};
    bool _isComponentItself {};
    bool _isCoreProperty {};
    bool _isCommon {};
    bool _isServerOnly {};
    bool _isClientOnly {};
    bool _isVirtual {};
    bool _isMutable {};
    bool _isPersistent {};
    bool _isNoDataBase {};
    bool _isNoPostSetter {};
    bool _isSynced {};
    bool _isOwnerSync {};
    bool _isPublicSync {};
    bool _isNoSync {};
    bool _isModifiableByClient {};
    bool _isModifiableByAnyClient {};
    bool _isHistorical {};
    bool _isNullGetterForProto {};
    bool _isNullable {};
    bool _containsFloat {};
    bool _checkMinValue {};
    bool _checkMaxValue {};
    uint16_t _regIndex {};
    size_t _dataAlignment {1};
    optional<size_t> _podDataOffset {};
    optional<size_t> _complexDataIndex {};
    int64_t _minValueInt {};
    int64_t _maxValueInt {};
    float64_t _minValueFloat {};
    float64_t _maxValueFloat {};
};

class FO_LTA_ENTITY_STORAGE Properties final
{
    friend class PropertyRegistrar;
    friend class Property;

public:
    struct StoreDataCache
    {
        vector<uint32_t> Sizes {};
        vector<uint16_t> PropertyIndices {};
        uint32_t Revision {};
    };

    // Leads into the properties it was taken from, so it has to be used up before anything may change them
    struct StoredData
    {
        vector<nptr<const uint8_t>> Data {};
        ptr<const vector<uint32_t>> Sizes;
    };

    struct OverlayEntry
    {
        uint16_t PropRegIndex {};
        uint16_t Padding {};
        uint32_t DataOffset {};
        uint32_t DataSize {};
    };

    Properties() = delete;
    explicit Properties(ptr<const PropertyRegistrar> registrar, nptr<const Properties> base = nullptr) noexcept;
    Properties(const Properties& other) = delete;
    Properties(Properties&&) noexcept = default;
    auto operator=(const Properties& other) noexcept = delete;
    auto operator=(Properties&&) noexcept = delete;
    ~Properties() = default;

    [[nodiscard]] auto GetRegistrar() const noexcept -> ptr<const PropertyRegistrar> { return _registrar; }
    [[nodiscard]] auto GetEntity() const noexcept -> nptr<Entity> { return _entity; }
    [[nodiscard]] auto HasBaseProperties() const noexcept -> bool { return !!_baseProps; }
    [[nodiscard]] auto GetBaseProperties() const noexcept -> nptr<const Properties> { return _baseProps; }
    [[nodiscard]] auto GetRawData(ptr<const Property> prop) const noexcept -> span<const uint8_t>;
    [[nodiscard]] auto GetRawDataSize(ptr<const Property> prop) const noexcept -> size_t;
    [[nodiscard]] auto GetPlainDataValueAsInt(ptr<const Property> prop) const -> int32_t;
    [[nodiscard]] auto GetPlainDataValueAsAny(ptr<const Property> prop) const -> any_t;
    [[nodiscard]] auto GetValueAsInt(int32_t property_index) const -> int32_t;
    [[nodiscard]] auto GetValueAsAny(int32_t property_index) const -> any_t;
    [[nodiscard]] auto SavePropertyToText(ptr<const Property> prop) const -> string;
    [[nodiscard]] auto SaveToText(nptr<const Properties> base) const -> map<string, string>;
    [[nodiscard]] auto CompareData(const Properties& other, const_span<ptr<const Property>> ignore_props, bool ignore_temporary) const -> bool;

    template<typename T>
        requires(std::is_arithmetic_v<T> || std::is_enum_v<T> || some_property_plain_type<T> || some_strong_type<T>)
    [[nodiscard]] auto GetValue(ptr<const Property> prop) const -> T;
    template<typename T>
        requires(std::same_as<T, hstring>)
    [[nodiscard]] auto GetValue(ptr<const Property> prop) const -> T;
    template<typename T>
        requires(std::same_as<T, string> || std::same_as<T, any_t>)
    [[nodiscard]] auto GetValue(ptr<const Property> prop) const -> T;
    template<typename T>
        requires(vector_collection<T>)
    [[nodiscard]] auto GetValue(ptr<const Property> prop) const -> T;
    template<typename T>
        requires(map_collection<T>)
    [[nodiscard]] auto GetValue(ptr<const Property> prop) const -> T = delete;
    template<typename T>
        requires(std::is_arithmetic_v<T> || std::is_enum_v<T> || some_property_plain_type<T> || some_strong_type<T>)
    [[nodiscard]] auto GetValueFast(ptr<const Property> prop) const noexcept -> T;
    template<typename T>
        requires(std::same_as<T, hstring>)
    [[nodiscard]] auto GetValueFast(ptr<const Property> prop) const noexcept -> T;
    template<typename T>
        requires(std::same_as<T, string> || std::same_as<T, any_t>)
    [[nodiscard]] auto GetValueFast(ptr<const Property> prop) const noexcept -> string_view;
    template<typename T>
        requires(vector_collection<T>)
    [[nodiscard]] auto GetValueFast(ptr<const Property> prop) const noexcept -> T;
    template<typename T>
        requires(map_collection<T>)
    [[nodiscard]] auto GetValueFast(ptr<const Property> prop) const -> T = delete;

    auto Copy() const noexcept -> Properties;
    void AllocData() noexcept;
    void SetEntity(ptr<Entity> entity) const noexcept { _entity = entity; }
    void CopyFrom(const Properties& other) noexcept;
    void ValidateForRawData(ptr<const Property> prop) const noexcept(false);
    void ApplyFromText(const map<string, string>& key_values);
    void ApplyFromText(const map<string_view, string_view>& key_values);
    void ApplyPropertyFromText(ptr<const Property> prop, string_view text);
    void StoreAllData(vector<uint8_t>& all_data, set<hstring>& str_hashes) const;
    void RestoreAllData(const vector<uint8_t>& all_data);
    auto StoreData(bool with_protected) const -> StoredData;
    void RestoreData(const vector<nptr<const uint8_t>>& all_data, const vector<uint32_t>& all_data_sizes);
    void RestoreData(const vector<vector<uint8_t>>& all_data);
    void CopyRawData(ptr<const Property> prop, PropertyRawData& prop_data) const noexcept;
    void VerifyRestoredPropertyData(ptr<const Property> prop, size_t data_size) const;
    void SetRawData(ptr<const Property> prop, span<const uint8_t> raw_data) noexcept;
    FO_LTA_RUNS_SCRIPTS void SetValueFromData(ptr<const Property> prop, PropertyRawData& prop_data, bool report_callback_errors = false);
    FO_LTA_RUNS_SCRIPTS void SetPlainDataValueAsInt(ptr<const Property> prop, int32_t value);
    FO_LTA_RUNS_SCRIPTS void SetPlainDataValueAsAny(ptr<const Property> prop, const any_t& value);
    FO_LTA_RUNS_SCRIPTS void SetValueAsInt(int32_t property_index, int32_t value);
    FO_LTA_RUNS_SCRIPTS void SetValueAsAny(int32_t property_index, const any_t& value);
    void SetValueAsIntProps(int32_t property_index, int32_t value);
    void SetValueAsAnyProps(int32_t property_index, const any_t& value);
    auto ResolveHash(hstring::hash_t h) const -> hstring;
    auto ResolveHash(hstring::hash_t h, nptr<bool> failed) const noexcept -> hstring;

    auto FindOverlayEntry(ptr<const Property> prop) const noexcept -> nptr<const OverlayEntry>;
    auto FindOverlayEntry(ptr<const Property> prop) noexcept -> nptr<OverlayEntry>;
    void EnsureOverlayEntryIndex() noexcept;
    void RebuildOverlayEntryIndex() noexcept;
    auto IsOverlayPropertyIncluded(ptr<const Property> prop, bool with_protected) const noexcept -> bool;
    void CloneOwnDataFrom(const Properties& other) noexcept;
    void RebuildOverlayFromFullData(const Properties& other) noexcept;
    auto RepackOverlayData(size_t min_capacity) noexcept -> void;
    auto AllocOverlayData(size_t data_size, size_t data_alignment) noexcept -> uint32_t;
    void ResetComplexData() noexcept;
    void RemoveSyncedOverlayEntries() noexcept;
    void RemoveOverlayEntry(ptr<const Property> prop) noexcept;
    void ResetOverlayData() noexcept;

    // With `report_callback_errors` a reaction that fails is reported and the writer goes on, as the handler of an event does
    template<typename T>
        requires(std::is_arithmetic_v<T> || std::is_enum_v<T> || some_property_plain_type<T> || some_strong_type<T>)
    FO_LTA_RUNS_SCRIPTS void SetValue(ptr<const Property> prop, T new_value, bool report_callback_errors = false);
    template<typename T>
        requires(std::same_as<T, hstring>)
    FO_LTA_RUNS_SCRIPTS void SetValue(ptr<const Property> prop, T new_value, bool report_callback_errors = false);
    template<typename T>
        requires(std::same_as<T, string> || std::same_as<T, any_t>)
    FO_LTA_RUNS_SCRIPTS void SetValue(ptr<const Property> prop, const T& new_value, bool report_callback_errors = false);
    template<typename T>
    FO_LTA_RUNS_SCRIPTS void SetValue(ptr<const Property> prop, const vector<T>& new_value, bool report_callback_errors = false);
    template<typename T, typename U>
    void SetValue(ptr<const Property> prop, const map<T, U>& new_value) = delete;

    FO_LTA_RUNS_SCRIPTS void SetValue(ptr<const Property> prop, PropertyRawData& prop_data);

private:
    auto ShouldUseOverlayEntryIndex(size_t entry_count) const noexcept -> bool;
    void ReleaseOverlayEntryIndex() noexcept;
    void RefreshStoreDataCache(StoreDataCache& cache, bool with_protected) const;
    // Returns only with an entity that still has a place for the value
    FO_LTA_RUNS_SCRIPTS void RunSetters(ptr<const Property> prop, PropertyRawData& prop_data, bool report_errors = false);
    FO_LTA_RUNS_SCRIPTS void RunVirtualSetters(ptr<const Property> prop, PropertyRawData& prop_data, bool report_errors = false);
    FO_LTA_RUNS_SCRIPTS void RunPostSetters(ptr<const Property> prop, bool report_errors = false);
    FO_LTA_RUNS_SCRIPTS static void CallSetter(const PropertySetCallback& setter, ptr<Entity> entity, ptr<const Property> prop, PropertyRawData& prop_data, bool report_errors);
    auto MakeOverlayPackOrder() const noexcept -> vector<size_t>;
    auto IsRawDataEqual(ptr<const Property> prop, span<const uint8_t> raw_data) const noexcept -> bool;
    static void ValidateFiniteRawData(ptr<const Property> prop, span<const uint8_t> raw_data);
    static void ValidateAndClampRawData(ptr<const Property> prop, span<uint8_t> raw_data);

    const ptr<const PropertyRegistrar> _registrar;
    const nptr<const Properties> _baseProps {};

    unique_arr_ptr<uint8_t> _podData {};
    unique_arr_ptr<pair<unique_arr_ptr<uint8_t>, size_t>> _complexData {};

    small_vector<OverlayEntry, 16> _overlayEntries {};
    vector<int32_t> _overlayEntryIndex {};
    unique_arr_ptr<uint8_t> _overlayData {};
    size_t _overlayDataSize {};
    size_t _overlayDataCapacity {};
    size_t _overlayGarbageSize {};

    uint32_t _storeDataRevision {1};
    mutable optional<StoreDataCache> _storeDataCaches[2] {};
    FO_LTA_ANY_THREAD FO_LTA_PROVIDES_COVER mutable nptr<Entity> _entity {};
};

class PropertyRegistrar final
{
    friend class Properties;
    friend class Property;

public:
    PropertyRegistrar() = delete;
    PropertyRegistrar(string_view type_name, EngineSideKind side, ptr<hash_resolver> hashes, ptr<NameResolver> name_resolver);
    PropertyRegistrar(const PropertyRegistrar&) = delete;
    PropertyRegistrar(PropertyRegistrar&&) noexcept = default;
    auto operator=(const PropertyRegistrar&) = delete;
    auto operator=(PropertyRegistrar&&) noexcept = delete;
    ~PropertyRegistrar();

    [[nodiscard]] auto GetTypeName() const noexcept -> hstring { return _typeName; }
    [[nodiscard]] auto GetTypeNamePlural() const noexcept -> hstring { return _typeNamePlural; }
    [[nodiscard]] auto GetSide() const noexcept -> EngineSideKind { return _side; }
    [[nodiscard]] auto GetPropertiesCount() const noexcept -> size_t { return _registeredProperties.size(); }
    // Resolves a live property by the name it is registered under, with no migration rewrite.
    // This is the lookup for every runtime access: script/native property bridges, editors, tooling
    [[nodiscard]] auto FindProperty(string_view property_name) const -> nptr<const Property>;
    // Resolves a name that was read out of stored data (saved entities, baked protos and maps, authored property
    // text), applying the `MigrationRule Property` rewrite so an obsolete stored name lands on its replacement
    [[nodiscard]] auto FindPersistedProperty(string_view property_name) const -> nptr<const Property>;
    [[nodiscard]] auto GetPropertyByIndex(int32_t property_index) const noexcept -> nptr<const Property>;
    [[nodiscard]] auto GetPropertyByIndexUnsafe(size_t property_index) const noexcept -> ptr<const Property>;
    [[nodiscard]] auto GetWholeDataSize() const noexcept -> size_t { return _wholePodDataSize; }
    [[nodiscard]] auto GetPropertyGroups() const noexcept -> map<string, vector<ptr<const Property>>>;
    [[nodiscard]] auto GetComponents() const noexcept -> const unordered_map<string, ptr<const Property>>& { return _registeredComponents; }
    [[nodiscard]] auto GetHashResolver() const noexcept -> ptr<hash_resolver> { return _hashResolver; }
    [[nodiscard]] auto GetNameResolver() const noexcept -> ptr<NameResolver> { return _nameResolver; }

    auto RegisterProperty(const initializer_list<string_view>& tokens) -> ptr<const Property> { return RegisterProperty({tokens.begin(), tokens.end()}); }
    auto RegisterProperty(const span<const string_view>& tokens) -> ptr<const Property>;

private:
    struct DataPropertyEntry
    {
        nptr<Property> Prop {};
        uint32_t DataIndex {};
        uint16_t DataSize {};
        bool IsPlain {};
    };

    const hstring _typeName;
    const hstring _typeNamePlural;
    const EngineSideKind _side;
    const hstring _propMigrationRuleName;
    mutable ptr<hash_resolver> _hashResolver;
    mutable ptr<NameResolver> _nameResolver;
    vector<unique_nptr<Property>> _registeredProperties {};
    vector<DataPropertyEntry> _dataProperties {};
    vector<ptr<Property>> _textProperties {};
    vector<ptr<Property>> _hashProperties {};
    unordered_map<string, ptr<const Property>> _registeredPropertiesLookup {};
    unordered_map<string, ptr<const Property>> _registeredComponents {};
    map<string, vector<pair<ptr<const Property>, int32_t>>> _propertyGroups {};

    // PlainData info
    size_t _wholePodDataSize {};
    vector<bool> _publicPodDataSpace {};
    vector<bool> _protectedPodDataSpace {};
    vector<bool> _privatePodDataSpace {};

    // Complex types info
    vector<ptr<Property>> _complexProperties {};
    vector<uint16_t> _publicComplexDataProps {};
    unordered_set<uint16_t> _publicComplexDataPropsLookup {};
    vector<uint16_t> _protectedComplexDataProps {};
    vector<uint16_t> _publicProtectedComplexDataProps {};
    unordered_set<uint16_t> _publicProtectedComplexDataPropsLookup {};
};

template<typename T>
    requires(std::is_arithmetic_v<T> || std::is_enum_v<T> || some_property_plain_type<T> || some_strong_type<T>)
auto Properties::GetValue(ptr<const Property> prop) const -> T
{
    static_assert(alignof(T) <= MAX_SERIALIZED_ALIGNMENT, "Property value type is over-aligned for the MAX_SERIALIZED_ALIGNMENT raw-data layout contract");

    FO_VERIFY_AND_THROW(!prop->IsDisabled(), "Property is disabled");
    FO_VERIFY_AND_THROW(prop->GetBaseSize() == sizeof(T), "Property base size does not match requested value type", prop->GetName(), prop->GetBaseSize(), sizeof(T));
    FO_VERIFY_AND_THROW(prop->IsPlainData(), "Property is not plain data");

    if (prop->IsVirtual()) {
        FO_VERIFY_AND_THROW(_entity, "Missing entity instance");

        if (!prop->_getters.empty()) {
            PropertyRawData prop_data {prop->CallGetter(_entity)};
            return prop_data.GetAs<T>();
        }
        else {
            return {};
        }
    }

    auto raw_data {GetRawData(prop)};
    FO_VERIFY_AND_THROW(raw_data.size() == sizeof(T), "Property raw data size does not match requested value type", prop->GetName(), raw_data.size(), sizeof(T));
    auto raw_data_ptr {make_ptr(raw_data.data())};
    return *raw_data_ptr.reinterpret_as<T>();
}

template<typename T>
    requires(std::same_as<T, hstring>)
auto Properties::GetValue(ptr<const Property> prop) const -> T
{
    FO_VERIFY_AND_THROW(!prop->IsDisabled(), "Property is disabled");
    FO_VERIFY_AND_THROW(prop->GetBaseSize() == sizeof(hstring::hash_t), "Hash property base size does not match hash storage size", prop->GetName(), prop->GetBaseSize(), sizeof(hstring::hash_t));
    FO_VERIFY_AND_THROW(prop->IsPlainData(), "Property is not plain data");
    FO_VERIFY_AND_THROW(prop->IsBaseTypeHash(), "Property base type is not hash");

    if (prop->IsVirtual()) {
        FO_VERIFY_AND_THROW(_entity, "Missing entity instance");

        if (!prop->_getters.empty()) {
            PropertyRawData prop_data {prop->CallGetter(_entity)};
            auto hash {prop_data.GetAs<hstring::hash_t>()};
            return ResolveHash(hash);
        }
        else {
            return {};
        }
    }

    auto raw_data {GetRawData(prop)};
    FO_VERIFY_AND_THROW(raw_data.size() == sizeof(hstring::hash_t), "Hash property raw data size does not match hash storage size", prop->GetName(), raw_data.size(), sizeof(hstring::hash_t));
    auto raw_data_ptr {make_ptr(raw_data.data())};
    return ResolveHash(*raw_data_ptr.reinterpret_as<hstring::hash_t>());
}

template<typename T>
    requires(std::same_as<T, string> || std::same_as<T, any_t>)
auto Properties::GetValue(ptr<const Property> prop) const -> T
{
    FO_VERIFY_AND_THROW(!prop->IsDisabled(), "Property is disabled");
    FO_VERIFY_AND_THROW(prop->IsString(), "Property base type is not string");

    if (prop->IsVirtual()) {
        FO_VERIFY_AND_THROW(_entity, "Missing entity instance");

        if (!prop->_getters.empty()) {
            PropertyRawData prop_data {prop->CallGetter(_entity)};
            return string(prop_data.GetPtrAs<char>().get(), prop_data.GetSize());
        }
        else {
            return {};
        }
    }

    auto raw_data {GetRawData(prop)};

    if (raw_data.empty()) {
        return {};
    }

    return string(span_to_string(raw_data));
}

template<typename T>
    requires(vector_collection<T>)
auto Properties::GetValue(ptr<const Property> prop) const -> T
{
    FO_VERIFY_AND_THROW(!prop->IsDisabled(), "Property is disabled");
    FO_VERIFY_AND_THROW(prop->IsArray(), "Property is not an array");

    PropertyRawData prop_data {};

    if (prop->IsVirtual()) {
        FO_VERIFY_AND_THROW(_entity, "Missing entity instance");

        if (!prop->_getters.empty()) {
            prop_data = prop->CallGetter(_entity);
        }
    }
    else {
        prop_data.Pass(GetRawData(prop));
    }

    span<const uint8_t> data {prop_data.GetPtrAs<uint8_t>().get(), prop_data.GetSize()};

    T result {};

    if (!data.empty()) {
        if constexpr (std::same_as<T, vector<string>> || std::same_as<T, vector<any_t>>) {
            FO_VERIFY_AND_THROW(prop->IsArrayOfString(), "Property is not an array of strings");

            size_t data_pos {0};
            FO_VERIFY_AND_THROW(data_pos + sizeof(uint32_t) <= data.size(), "Array length prefix exceeds available data");
            auto arr_size_data {make_ptr(data.data())};
            uint32_t arr_size {*arr_size_data.reinterpret_as<uint32_t>()};
            data_pos += sizeof(arr_size);
            result.reserve(arr_size != 0 ? arr_size + 8 : 0);

            for (uint32_t i {0}; i < arr_size; i++) {
                data_pos = align_up(data_pos, sizeof(uint32_t));
                FO_VERIFY_AND_THROW(data_pos + sizeof(uint32_t) <= data.size(), "String length prefix exceeds available data");
                auto str_size_data {make_ptr(data.data() + data_pos)};
                uint32_t str_size {*str_size_data.reinterpret_as<uint32_t>()};
                data_pos += sizeof(str_size);
                FO_VERIFY_AND_THROW(data_pos + str_size <= data.size(), "String payload exceeds available data");
                result.emplace_back(string(span_to_string(data.subspan(data_pos, str_size))));
                data_pos += str_size;
            }
        }
        else if constexpr (std::same_as<T, vector<hstring>>) {
            FO_VERIFY_AND_THROW(prop->IsBaseTypeHash(), "Property base type is not hash");
            FO_VERIFY_AND_THROW(prop->GetBaseSize() == sizeof(hstring::hash_t), "Hash array property base size does not match hash storage size", prop->GetName(), prop->GetBaseSize(), sizeof(hstring::hash_t));

            FO_VERIFY_AND_THROW(data.size() % sizeof(hstring::hash_t) == 0, "Hash array data size is not aligned to hash storage size");
            auto arr_size {data.size() / sizeof(hstring::hash_t)};
            result.reserve(arr_size != 0 ? arr_size + 8 : 0);

            for (size_t i {0}; i < arr_size; i++) {
                auto hash_data {make_ptr(data.data() + numeric_cast<size_t>(i) * sizeof(hstring::hash_t))};
                hstring::hash_t hash {*hash_data.reinterpret_as<hstring::hash_t>()};
                hstring hvalue {ResolveHash(hash)};
                result.emplace_back(hvalue);
            }
        }
        else {
            FO_VERIFY_AND_THROW(prop->GetBaseSize() == sizeof(typename T::value_type), "Array property base size does not match requested element type", prop->GetName(), prop->GetBaseSize(), sizeof(typename T::value_type));
            FO_VERIFY_AND_THROW(data.size() % prop->GetBaseSize() == 0, "Array property raw data size is not aligned to the property base size", prop->GetName(), data.size(), prop->GetBaseSize());
            size_t arr_size {data.size() / prop->GetBaseSize()};
            result.reserve(arr_size != 0 ? arr_size + 8 : 0);
            result.resize(arr_size);
            memory::copy(result.data(), data.data(), data.size());
        }
    }

    return result;
}

template<typename T>
    requires(std::is_arithmetic_v<T> || std::is_enum_v<T> || some_property_plain_type<T> || some_strong_type<T>)
auto Properties::GetValueFast(ptr<const Property> prop) const noexcept -> T
{
    static_assert(alignof(T) <= MAX_SERIALIZED_ALIGNMENT, "Property value type is over-aligned for the MAX_SERIALIZED_ALIGNMENT raw-data layout contract");

    FO_STRONG_ASSERT(!prop->IsDisabled(), "Disabled property used in fast value getter", prop->GetName());
    FO_STRONG_ASSERT(prop->GetBaseSize() == sizeof(T), "Property base size mismatch in fast value getter", prop->GetName(), sizeof(T), prop->GetBaseSize());
    FO_STRONG_ASSERT(prop->IsPlainData(), "Property is not plain data in fast value getter", prop->GetName());
    FO_STRONG_ASSERT(!prop->IsVirtual(), "Virtual property used in fast value getter", prop->GetName());

    auto raw_data {GetRawData(prop)};
    FO_STRONG_ASSERT(raw_data.size() == sizeof(T), "Property raw data size mismatch in fast value getter", prop->GetName(), sizeof(T), raw_data.size());
    auto raw_data_ptr {make_ptr(raw_data.data())};
    return *raw_data_ptr.reinterpret_as<T>();
}

template<typename T>
    requires(std::same_as<T, hstring>)
auto Properties::GetValueFast(ptr<const Property> prop) const noexcept -> T
{
    FO_STRONG_ASSERT(!prop->IsDisabled(), "Disabled property used in hstring fast value getter", prop->GetName());
    FO_STRONG_ASSERT(prop->GetBaseSize() == sizeof(hstring::hash_t), "Property hash base size mismatch in hstring fast value getter", prop->GetName(), sizeof(hstring::hash_t), prop->GetBaseSize());
    FO_STRONG_ASSERT(prop->IsPlainData(), "Property is not plain data in hstring fast value getter", prop->GetName());
    FO_STRONG_ASSERT(prop->IsBaseTypeHash(), "Property is not hash data in hstring fast value getter", prop->GetName());
    FO_STRONG_ASSERT(!prop->IsVirtual(), "Virtual property used in hstring fast value getter", prop->GetName());

    auto raw_data {GetRawData(prop)};
    FO_STRONG_ASSERT(raw_data.size() == sizeof(hstring::hash_t), "Property raw hash data size mismatch in hstring fast value getter", prop->GetName(), sizeof(hstring::hash_t), raw_data.size());
    auto raw_data_ptr {make_ptr(raw_data.data())};
    return ResolveHash(*raw_data_ptr.reinterpret_as<hstring::hash_t>(), nullptr);
}

template<typename T>
    requires(std::same_as<T, string> || std::same_as<T, any_t>)
auto Properties::GetValueFast(ptr<const Property> prop) const noexcept -> string_view
{
    FO_STRONG_ASSERT(!prop->IsDisabled(), "Disabled property used in string fast value getter", prop->GetName());
    FO_STRONG_ASSERT(prop->IsString(), "Property is not string data in fast value getter", prop->GetName());
    FO_STRONG_ASSERT(!prop->IsVirtual(), "Virtual property used in string fast value getter", prop->GetName());

    auto raw_data {GetRawData(prop)};

    if (raw_data.empty()) {
        return {};
    }

    return span_to_string(raw_data);
}

template<typename T>
    requires(vector_collection<T>)
auto Properties::GetValueFast(ptr<const Property> prop) const noexcept -> T
{
    FO_STRONG_ASSERT(!prop->IsDisabled(), "Disabled property used in array fast value getter", prop->GetName());
    FO_STRONG_ASSERT(prop->IsArray(), "Property is not array data in fast value getter", prop->GetName());
    FO_STRONG_ASSERT(!prop->IsVirtual(), "Virtual property used in array fast value getter", prop->GetName());

    PropertyRawData prop_data {};

    prop_data.Pass(GetRawData(prop));

    if (prop_data.GetSize() == 0) {
        return {};
    }

    span<const uint8_t> data {prop_data.GetPtrAs<uint8_t>().get(), prop_data.GetSize()};

    T result {};

    if (!data.empty()) {
        if constexpr (std::same_as<T, vector<string>> || std::same_as<T, vector<any_t>>) {
            FO_STRONG_ASSERT(prop->IsArrayOfString(), "Property is not string array data in fast value getter", prop->GetName());

            size_t data_pos {0};
            FO_VERIFY_AND_THROW(data_pos + sizeof(uint32_t) <= data.size(), "Array length prefix exceeds available data");
            auto arr_size_data {make_ptr(data.data())};
            uint32_t arr_size {*arr_size_data.reinterpret_as<uint32_t>()};
            data_pos += sizeof(arr_size);
            result.reserve(arr_size != 0 ? arr_size + 8 : 0);

            for (uint32_t i {0}; i < arr_size; i++) {
                data_pos = align_up(data_pos, sizeof(uint32_t));
                FO_VERIFY_AND_THROW(data_pos + sizeof(uint32_t) <= data.size(), "String length prefix exceeds available data");
                auto str_size_data {make_ptr(data.data() + data_pos)};
                uint32_t str_size {*str_size_data.reinterpret_as<uint32_t>()};
                data_pos += sizeof(str_size);
                FO_VERIFY_AND_THROW(data_pos + str_size <= data.size(), "String payload exceeds available data");
                result.emplace_back(string(span_to_string(data.subspan(data_pos, str_size))));
                data_pos += str_size;
            }
        }
        else if constexpr (std::same_as<T, vector<hstring>>) {
            FO_STRONG_ASSERT(prop->IsBaseTypeHash(), "Property is not hash array data in fast value getter", prop->GetName());
            FO_STRONG_ASSERT(prop->GetBaseSize() == sizeof(hstring::hash_t), "Property hash array base size mismatch in fast value getter", prop->GetName(), sizeof(hstring::hash_t), prop->GetBaseSize());

            FO_VERIFY_AND_THROW(data.size() % sizeof(hstring::hash_t) == 0, "Hash array data size is not aligned to hash storage size");
            auto arr_size {data.size() / sizeof(hstring::hash_t)};
            result.reserve(arr_size != 0 ? arr_size + 8 : 0);

            for (size_t i {0}; i < arr_size; i++) {
                auto hash_data {make_ptr(data.data() + numeric_cast<size_t>(i) * sizeof(hstring::hash_t))};
                hstring::hash_t hash {*hash_data.reinterpret_as<hstring::hash_t>()};
                hstring hvalue {ResolveHash(hash, nullptr)};
                result.emplace_back(hvalue);
            }
        }
        else {
            FO_STRONG_ASSERT(prop->GetBaseSize() == sizeof(typename T::value_type), "Property array base size mismatch in fast value getter", prop->GetName(), prop->GetBaseSize(), sizeof(typename T::value_type));
            FO_STRONG_ASSERT(data.size() % prop->GetBaseSize() == 0, "Property array raw data size is not aligned to base size", prop->GetName(), data.size(), prop->GetBaseSize());
            size_t arr_size {data.size() / prop->GetBaseSize()};
            result.reserve(arr_size != 0 ? arr_size + 8 : 0);
            result.resize(arr_size);
            memory::copy(result.data(), data.data(), data.size());
        }
    }

    return result;
}

template<typename T>
    requires(std::is_arithmetic_v<T> || std::is_enum_v<T> || some_property_plain_type<T> || some_strong_type<T>)
void Properties::SetValue(ptr<const Property> prop, T new_value, bool report_callback_errors)
{
    static_assert(alignof(T) <= MAX_SERIALIZED_ALIGNMENT, "Property value type is over-aligned for the MAX_SERIALIZED_ALIGNMENT raw-data layout contract");

    FO_VERIFY_AND_THROW(!prop->IsDisabled(), "Property is disabled");
    FO_VERIFY_AND_THROW(prop->GetBaseSize() == sizeof(T), "Property base size does not match assigned value type", prop->GetName(), prop->GetBaseSize(), sizeof(T));
    FO_VERIFY_AND_THROW(prop->IsPlainData(), "Property is not plain data");
    FO_VERIFY_AND_THROW(prop->IsMutable() || prop->IsCoreProperty(), "Property must be mutable or core before raw data update");

    auto new_value_ptr {make_ptr(&new_value)};
    ValidateAndClampRawData(prop, {new_value_ptr.template reinterpret_as<uint8_t>().get(), sizeof(T)});

    if (prop->IsVirtual()) {
        FO_VERIFY_AND_THROW(_entity, "Missing entity instance");
        FO_VERIFY_AND_THROW(!prop->_setters.empty(), "Virtual property has no setter while assigning a plain value", prop->GetName(), sizeof(T));

        PropertyRawData prop_data {};
        prop_data.SetAs<T>(new_value);

        RunVirtualSetters(prop, prop_data, report_callback_errors);
    }
    else {
        auto raw_data {GetRawData(prop)};
        FO_VERIFY_AND_THROW(raw_data.size() == sizeof(T), "Property raw data size does not match assigned value type", prop->GetName(), raw_data.size(), sizeof(T));
        auto raw_data_ptr {make_ptr(raw_data.data())};
        // The comparison finishes before setters can replace the borrowed property storage
        const T& cur_value {*raw_data_ptr.reinterpret_as<T>()};
        bool equal {};

        if constexpr (std::floating_point<T>) {
            equal = is_float_equal(new_value, cur_value);
        }
        else {
            equal = new_value == cur_value;
        }

        if (!equal) {
            if (!prop->_setters.empty() && _entity) {
                PropertyRawData prop_data {};
                prop_data.SetAs<T>(new_value);

                RunSetters(prop, prop_data, report_callback_errors);

                ValidateAndClampRawData(prop, {prop_data.GetPtrAs<uint8_t>().get(), prop_data.GetSize()});
                SetRawData(prop, {prop_data.GetPtrAs<uint8_t>().get(), prop_data.GetSize()});
            }
            else {
                SetRawData(prop, {new_value_ptr.template reinterpret_as<uint8_t>().get(), sizeof(T)});
            }

            if (_entity) {
                RunPostSetters(prop, report_callback_errors);
            }
        }
    }
}

template<typename T>
    requires(std::same_as<T, hstring>)
void Properties::SetValue(ptr<const Property> prop, T new_value, bool report_callback_errors)
{
    FO_VERIFY_AND_THROW(!prop->IsDisabled(), "Property is disabled");
    FO_VERIFY_AND_THROW(prop->GetBaseSize() == sizeof(hstring::hash_t), "Hash property base size does not match assigned hash storage size", prop->GetName(), prop->GetBaseSize(), sizeof(hstring::hash_t));
    FO_VERIFY_AND_THROW(prop->IsPlainData(), "Property is not plain data");
    FO_VERIFY_AND_THROW(prop->IsBaseTypeHash(), "Property base type is not hash");
    FO_VERIFY_AND_THROW(prop->IsMutable() || prop->IsCoreProperty(), "Property must be mutable or core before raw data update");

    if (prop->IsVirtual()) {
        FO_VERIFY_AND_THROW(_entity, "Missing entity instance");
        FO_VERIFY_AND_THROW(!prop->_setters.empty(), "Virtual hash property has no setter while assigning a hashed value", prop->GetName(), sizeof(hstring::hash_t));

        PropertyRawData prop_data {};
        prop_data.SetAs<hstring::hash_t>(new_value.as_hash());

        RunVirtualSetters(prop, prop_data, report_callback_errors);
    }
    else {
        auto new_value_hash {new_value.as_hash()};
        auto raw_data {GetRawData(prop)};
        FO_VERIFY_AND_THROW(raw_data.size() == sizeof(hstring::hash_t), "Hash property raw data size does not match assigned hash storage size", prop->GetName(), raw_data.size(), sizeof(hstring::hash_t));
        auto raw_data_ptr {make_ptr(raw_data.data())};
        hstring::hash_t cur_value_hash {*raw_data_ptr.reinterpret_as<hstring::hash_t>()};

        if (new_value_hash != cur_value_hash) {
            if (!prop->_setters.empty() && _entity) {
                PropertyRawData prop_data {};
                prop_data.SetAs<hstring::hash_t>(new_value_hash);

                RunSetters(prop, prop_data, report_callback_errors);

                SetRawData(prop, {prop_data.GetPtrAs<uint8_t>().get(), prop_data.GetSize()});
            }
            else {
                auto new_value_hash_ptr {make_ptr(&new_value_hash)};
                SetRawData(prop, {new_value_hash_ptr.template reinterpret_as<uint8_t>().get(), sizeof(hstring::hash_t)});
            }

            if (_entity) {
                RunPostSetters(prop, report_callback_errors);
            }
        }
    }
}

template<typename T>
    requires(std::same_as<T, string> || std::same_as<T, any_t>)
void Properties::SetValue(ptr<const Property> prop, const T& new_value, bool report_callback_errors)
{
    FO_VERIFY_AND_THROW(!prop->IsDisabled(), "Property is disabled");
    FO_VERIFY_AND_THROW(prop->IsString(), "Property base type is not string");
    FO_VERIFY_AND_THROW(prop->IsMutable() || prop->IsCoreProperty(), "Property must be mutable or core before raw data update");

    if (prop->IsVirtual()) {
        FO_VERIFY_AND_THROW(_entity, "Missing entity instance");
        FO_VERIFY_AND_THROW(!prop->_setters.empty(), "Virtual string property has no setter while assigning a string value", prop->GetName(), new_value.length());

        PropertyRawData prop_data {};
        prop_data.Pass(new_value.c_str(), new_value.length());

        RunVirtualSetters(prop, prop_data, report_callback_errors);
    }
    else {
        FO_VERIFY_AND_THROW(prop->_complexDataIndex.has_value(), "Complex property has no complex data index");

        if (!prop->_setters.empty() && _entity) {
            PropertyRawData prop_data {};
            prop_data.Pass(new_value.c_str(), new_value.length());

            RunSetters(prop, prop_data, report_callback_errors);

            SetRawData(prop, {prop_data.GetPtrAs<uint8_t>().get(), prop_data.GetSize()});
        }
        else {
            SetRawData(prop, make_const_span(new_value));
        }

        if (_entity) {
            RunPostSetters(prop, report_callback_errors);
        }
    }
}

template<typename T>
void Properties::SetValue(ptr<const Property> prop, const vector<T>& new_value, bool report_callback_errors)
{
    FO_VERIFY_AND_THROW(!prop->IsDisabled(), "Property is disabled");
    FO_VERIFY_AND_THROW(prop->IsArray(), "Property is not an array");
    FO_VERIFY_AND_THROW(prop->IsMutable() || prop->IsCoreProperty(), "Property must be mutable or core before raw data update");

    PropertyRawData prop_data {};

    if constexpr (std::same_as<T, string> || std::same_as<T, any_t>) {
        if (!new_value.empty()) {
            size_t data_size {sizeof(uint32_t)};

            for (const auto& str : new_value) {
                data_size = align_up(data_size, sizeof(uint32_t));
                data_size += sizeof(uint32_t) + static_cast<uint32_t>(str.length());
            }

            auto buf {prop_data.Alloc(data_size)};
            memory::fill(buf, 0, data_size);
            size_t data_pos {0};

            uint32_t arr_size {static_cast<uint32_t>(new_value.size())};
            *buf.offset(data_pos).reinterpret_as<uint32_t>() = arr_size;
            data_pos += sizeof(arr_size);

            for (const auto& str : new_value) {
                data_pos = align_up(data_pos, sizeof(uint32_t));
                uint32_t str_size {static_cast<uint32_t>(str.length())};
                *buf.offset(data_pos).reinterpret_as<uint32_t>() = str_size;
                data_pos += sizeof(str_size);

                if (str_size != 0) {
                    memory::copy(buf.offset(data_pos), str.data(), str_size);
                    data_pos += str_size;
                }
            }

            FO_VERIFY_AND_THROW(data_pos == data_size, "Written byte count does not match allocated size");
        }
    }
    else if constexpr (std::same_as<T, hstring>) {
        FO_VERIFY_AND_THROW(prop->GetBaseSize() == sizeof(hstring::hash_t), "Hash vector property base size does not match hash storage size", prop->GetName(), prop->GetBaseSize(), sizeof(hstring::hash_t));

        if (!new_value.empty()) {
            size_t data_size {new_value.size() * sizeof(hstring::hash_t)};
            auto buf {prop_data.Alloc(data_size)};
            size_t data_pos {0};

            for (const auto& hstr : new_value) {
                *buf.offset(data_pos).reinterpret_as<hstring::hash_t>() = hstr.as_hash();
                data_pos += sizeof(hstring::hash_t);
            }

            FO_VERIFY_AND_THROW(data_pos == data_size, "Written byte count does not match allocated size");
        }
    }
    else {
        FO_VERIFY_AND_THROW(prop->GetBaseSize() == sizeof(T), "Vector property base size does not match element storage size", prop->GetName(), prop->GetBaseSize(), sizeof(T));

        if (!new_value.empty()) {
            prop_data.Pass(new_value.data(), new_value.size() * sizeof(T));
        }
    }

    ValidateAndClampRawData(prop, {prop_data.GetPtrAs<uint8_t>().get(), prop_data.GetSize()});

    if (prop->IsVirtual()) {
        FO_VERIFY_AND_THROW(_entity, "Missing entity instance");
        FO_VERIFY_AND_THROW(!prop->_setters.empty(), "Virtual array property has no setter while assigning an array value", prop->GetName(), new_value.size());

        RunVirtualSetters(prop, prop_data, report_callback_errors);
    }
    else {
        FO_VERIFY_AND_THROW(prop->_complexDataIndex.has_value(), "Complex property has no complex data index");

        if (!prop->_setters.empty() && _entity) {
            RunSetters(prop, prop_data, report_callback_errors);

            // Setters can rewrite the raw payload, so the mutated data must be validated and clamped again
            ValidateAndClampRawData(prop, {prop_data.GetPtrAs<uint8_t>().get(), prop_data.GetSize()});
        }

        SetRawData(prop, {prop_data.GetPtrAs<uint8_t>().get(), prop_data.GetSize()});

        if (_entity) {
            RunPostSetters(prop, report_callback_errors);
        }
    }
}

FO_END_NAMESPACE
