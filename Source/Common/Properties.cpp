// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Properties.h"

#include "PropertiesSerializer.h"

FO_BEGIN_NAMESPACE

static constexpr size_t OVERLAY_START_CAPACITY {16};
static constexpr size_t OVERLAY_INDEX_MIN_ENTRY_COUNT {16};
static constexpr uint8_t FULL_DATA_STORE_TYPE {0};
static constexpr uint8_t SEPARATE_PROPS_STORE_TYPE {1};

static auto RawDataEqual(const_span<uint8_t> left, const_span<uint8_t> right) noexcept -> bool
{
    return left.size() == right.size() && memory::compare(left.data(), right.data(), left.size());
}

static auto BaseTypeContainsFloat(const BaseTypeDesc& base_type) noexcept -> bool
{
    if (base_type.IsFloat) {
        return true;
    }
    if (base_type.IsEnum) {
        return false;
    }
    if (base_type.IsStruct) {
        return std::ranges::any_of(base_type.StructLayout->Fields, [](const FieldDesc& field) noexcept { return BaseTypeContainsFloat(field.Type); });
    }

    return false;
}

// Script values write an enum into `any` as `EnumType::Member` and property data reads back as the number, so both are accepted
static auto ResolveAnyEnumValue(string_view value, const BaseTypeDesc& enum_type, const NameResolver& name_resolver) -> int64_t
{
    if (strvex(value).is_number()) {
        return strvex(value).to_int64();
    }

    string_view member_name {strvex(value).trim().strv()};

    if (size_t separator {member_name.find("::")}; separator != string_view::npos) {
        FO_VERIFY_AND_THROW(member_name.substr(0, separator) == enum_type.Name, "Any value holds another enum type", enum_type.Name, value);
        member_name = member_name.substr(separator + 2);
    }

    bool failed {false};
    int32_t enum_value {name_resolver.ResolveEnumValue(enum_type.Name, member_name, &failed)};
    FO_VERIFY_AND_THROW(!failed, "Any value is not a member of the enum", enum_type.Name, value);
    return enum_value;
}

static auto GetBaseTypeIntRange(const BaseTypeDesc& base_type) -> pair<int64_t, int64_t>
{
    if (base_type.IsInt8) {
        return {std::numeric_limits<int8_t>::lowest(), std::numeric_limits<int8_t>::max()};
    }
    if (base_type.IsInt16) {
        return {std::numeric_limits<int16_t>::lowest(), std::numeric_limits<int16_t>::max()};
    }
    if (base_type.IsInt32) {
        return {std::numeric_limits<int32_t>::lowest(), std::numeric_limits<int32_t>::max()};
    }
    if (base_type.IsInt64) {
        return {std::numeric_limits<int64_t>::lowest(), std::numeric_limits<int64_t>::max()};
    }
    if (base_type.IsUInt8) {
        return {0, std::numeric_limits<uint8_t>::max()};
    }
    if (base_type.IsUInt16) {
        return {0, std::numeric_limits<uint16_t>::max()};
    }
    if (base_type.IsUInt32) {
        return {0, std::numeric_limits<uint32_t>::max()};
    }
    if (base_type.IsUInt64) {
        // Range tag literals are read as signed, so a uint64 bound stops at the signed ceiling
        return {0, std::numeric_limits<int64_t>::max()};
    }

    FO_UNREACHABLE_PLACE();
}

// The tag tokenizer splits '-' and '.' into their own tokens, so a numeric tag value is reassembled from up to four of them
static auto ReadNumericTagValue(const span<const string_view>& tokens, size_t& token_index) -> string
{
    string value {};

    if (token_index < tokens.size() && (tokens[token_index] == "-" || tokens[token_index] == "+")) {
        value += tokens[token_index];
        token_index++;
    }

    FO_VERIFY_AND_THROW(token_index < tokens.size(), "Numeric tag value is missing", tokens.size(), token_index);
    value += tokens[token_index];
    token_index++;

    if (token_index + 1 < tokens.size() && tokens[token_index] == ".") {
        value += tokens[token_index];
        token_index++;
        value += tokens[token_index];
        token_index++;
    }

    FO_VERIFY_AND_THROW(strvex(value).is_number(), "Numeric tag value is not a number", value);
    return value;
}

static void ValidateFiniteRawBaseTypeValue(string_view prop_name, const BaseTypeDesc& base_type, span<const uint8_t> raw_data)
{
    FO_VERIFY_AND_THROW(raw_data.size() == base_type.Size, "Property raw data size does not match base type", prop_name, base_type.Name, raw_data.size(), base_type.Size);

    if (base_type.IsSingleFloat) {
        ptr<const uint8_t> raw_data_ptr {raw_data.data()};
        float32_t value {*raw_data_ptr.reinterpret_as<float32_t>()};

        FO_VERIFY_AND_THROW(std::isfinite(value), "Property float32 value must be finite", prop_name, value);
    }
    else if (base_type.IsDoubleFloat) {
        ptr<const uint8_t> raw_data_ptr {raw_data.data()};
        float64_t value {*raw_data_ptr.reinterpret_as<float64_t>()};

        FO_VERIFY_AND_THROW(std::isfinite(value), "Property float64 value must be finite", prop_name, value);
    }
    else if (base_type.IsStruct) {
        for (const FieldDesc& field : base_type.StructLayout->Fields) {
            ValidateFiniteRawBaseTypeValue(prop_name, field.Type, raw_data.subspan(field.Offset, field.Type.Size));
        }
    }
}

template<typename T>
static void ClampRawValueAs(span<uint8_t> raw_data, bool check_min, T min_value, bool check_max, T max_value) noexcept
{
    ptr<uint8_t> raw_data_ptr {raw_data.data()};
    T value {*raw_data_ptr.reinterpret_as<T>()};

    if (check_min && value < min_value) {
        *raw_data_ptr.reinterpret_as<T>() = min_value;
    }
    else if (check_max && value > max_value) {
        *raw_data_ptr.reinterpret_as<T>() = max_value;
    }
}

// Registration already proved that the declared bounds fit the base type, so narrowing them back
// to the stored width here is exact and can not trip a checked conversion on this noexcept path
static void ClampRawBaseTypeValue(const Property& prop, span<uint8_t> raw_data) noexcept
{
    const BaseTypeDesc& base_type {prop.GetBaseType()};
    bool check_min {prop.IsMinValueChecked()};
    bool check_max {prop.IsMaxValueChecked()};

    if (base_type.IsInt) {
        int64_t min_value {prop.GetMinValueAsInt()};
        int64_t max_value {prop.GetMaxValueAsInt()};

        if (base_type.IsInt8) {
            ClampRawValueAs<int8_t>(raw_data, check_min, static_cast<int8_t>(min_value), check_max, static_cast<int8_t>(max_value));
        }
        else if (base_type.IsInt16) {
            ClampRawValueAs<int16_t>(raw_data, check_min, static_cast<int16_t>(min_value), check_max, static_cast<int16_t>(max_value));
        }
        else if (base_type.IsInt32) {
            ClampRawValueAs<int32_t>(raw_data, check_min, static_cast<int32_t>(min_value), check_max, static_cast<int32_t>(max_value));
        }
        else if (base_type.IsInt64) {
            ClampRawValueAs<int64_t>(raw_data, check_min, min_value, check_max, max_value);
        }
        else if (base_type.IsUInt8) {
            ClampRawValueAs<uint8_t>(raw_data, check_min, static_cast<uint8_t>(min_value), check_max, static_cast<uint8_t>(max_value));
        }
        else if (base_type.IsUInt16) {
            ClampRawValueAs<uint16_t>(raw_data, check_min, static_cast<uint16_t>(min_value), check_max, static_cast<uint16_t>(max_value));
        }
        else if (base_type.IsUInt32) {
            ClampRawValueAs<uint32_t>(raw_data, check_min, static_cast<uint32_t>(min_value), check_max, static_cast<uint32_t>(max_value));
        }
        else if (base_type.IsUInt64) {
            ClampRawValueAs<uint64_t>(raw_data, check_min, static_cast<uint64_t>(min_value), check_max, static_cast<uint64_t>(max_value));
        }
        else {
            FO_STRONG_ASSERT(false, "Ranged integer property has an unsupported base type width", prop.GetName(), base_type.Name, base_type.Size);
        }
    }
    else {
        float64_t min_value {prop.GetMinValueAsFloat()};
        float64_t max_value {prop.GetMaxValueAsFloat()};

        if (base_type.IsSingleFloat) {
            ClampRawValueAs<float32_t>(raw_data, check_min, static_cast<float32_t>(min_value), check_max, static_cast<float32_t>(max_value));
        }
        else if (base_type.IsDoubleFloat) {
            ClampRawValueAs<float64_t>(raw_data, check_min, min_value, check_max, max_value);
        }
        else {
            FO_STRONG_ASSERT(false, "Ranged float property has an unsupported base type width", prop.GetName(), base_type.Name, base_type.Size);
        }
    }
}

auto PropertyRawData::GetPtr() noexcept -> ptr<void>
{
    if (_passedPtr) {
        return _passedPtr;
    }

    return _useDynamic ? make_ptr(_dynamicBuf.get()) : make_ptr(_localBuf);
}

auto PropertyRawData::Alloc(size_t size) -> ptr<uint8_t>
{
    _dataSize = size;
    _passedPtr = nullptr;

    if (size > LOCAL_BUF_SIZE) {
        _useDynamic = true;
        _dynamicBuf = safe_alloc::make_unique_arr<uint8_t>(size);
    }
    else {
        _useDynamic = false;
    }

    return GetPtr().reinterpret_as<uint8_t>();
}

void PropertyRawData::Pass(span<const uint8_t> value)
{
    Pass(value.data(), value.size());
}

void PropertyRawData::Pass(nptr<const void> value, size_t size)
{
    FO_VERIFY_AND_THROW(value || size == 0, "Source value pointer is null for non-zero size");

    _passedPtr = value.reinterpret_as<uint8_t>().void_cast();
    _dataSize = size;
    _useDynamic = false;
}

void PropertyRawData::StoreIfPassed()
{
    if (_passedPtr) {
        PropertyRawData tmp_data {};
        tmp_data.Set(_passedPtr.get(), _dataSize);
        *this = std::move(tmp_data);
    }
}

Property::Property(ptr<const PropertyRegistrar> registrar) :
    _registrar {registrar}
{
}

void Property::ClampRawDataToValueRange(span<uint8_t> raw_data) const noexcept
{
    if (!_checkMinValue && !_checkMaxValue) {
        return;
    }
    if (raw_data.empty()) {
        return;
    }

    FO_STRONG_ASSERT(_baseType.Size != 0, "Ranged property has a zero-sized base type", GetName(), _baseType.Name);
    FO_STRONG_ASSERT(raw_data.size() % _baseType.Size == 0, "Ranged property raw data size is not aligned to base type", GetName(), raw_data.size(), _baseType.Size);

    // A ranged property is either plain data or a plain array, so the payload is a packed run of base type values
    for (size_t data_pos {0}; data_pos < raw_data.size(); data_pos += _baseType.Size) {
        ClampRawBaseTypeValue(*this, raw_data.subspan(data_pos, _baseType.Size));
    }
}

void Property::SetGetter(PropertyGetCallback getter) const
{
    _getter = std::move(getter);
}

void Property::SetMigratorName(string_view name) const
{
    FO_VERIFY_AND_THROW(IsPersistent(), "Property migrator requires a Persistent property", _registrar->GetTypeName(), GetName());
    FO_VERIFY_AND_THROW(_migratorName.empty() && !name.empty(), "Property migrator is empty or already registered", GetName(), name);

    _migratorName = name;
}

void Property::SetMigrator(PropertyMigratorCallback migrator) const
{
    FO_VERIFY_AND_THROW(!_migratorName.empty() && !_migrator && migrator, "Property migrator binding is missing or duplicated", GetName());

    _migrator = std::move(migrator);
}

void Property::AddSetter(PropertySetCallback setter) const
{
    // The engine commits its own properties together with derived state, so scripts react after the store
    FO_VERIFY_AND_THROW(!_isCoreProperty, "Engine property accepts post-setters only", GetName());

    _setters.emplace(_setters.begin(), std::move(setter));
}

void Property::AddPostSetter(PropertyPostSetCallback setter, bool ignore_restriction) const
{
    // The engine writes such a property in the middle of its own change, where an outside reaction could not run safely
    FO_VERIFY_AND_THROW(!_isNoPostSetter || ignore_restriction, "Property does not accept post-setters", GetName());

    _postSetters.emplace(_postSetters.begin(), std::move(setter));
}

Properties::Properties(ptr<const PropertyRegistrar> registrar, nptr<const Properties> base) noexcept :
    _registrar {registrar},
    _baseProps {base}
{
    FO_STRONG_ASSERT(!_baseProps || _registrar == _baseProps->GetRegistrar(), "Base properties registrar mismatch", _registrar->GetTypeName(), _baseProps ? _baseProps->GetRegistrar()->GetTypeName() : hstring {});

    if (_registrar->_registeredProperties.size() > 1) {
        AllocData();
    }
}

void Properties::AllocData() noexcept
{
    FO_STRONG_ASSERT(!_podData && !_complexData, "Property data is already allocated", _registrar->GetTypeName());
    FO_STRONG_ASSERT(_registrar->_registeredProperties.size() > 1, "Properties registrar has no data properties", _registrar->GetTypeName());

    if (!_baseProps) {
        _podData = safe_alloc::make_unique_arr<uint8_t>(_registrar->_wholePodDataSize);
        memory::fill(_podData, 0, _registrar->_wholePodDataSize);
        _complexData = safe_alloc::make_unique_arr<pair<unique_arr_ptr<uint8_t>, size_t>>(_registrar->_complexProperties.size());
    }
}

auto Properties::ShouldUseOverlayEntryIndex(size_t entry_count) const noexcept -> bool
{
    return entry_count >= OVERLAY_INDEX_MIN_ENTRY_COUNT;
}

void Properties::ReleaseOverlayEntryIndex() noexcept
{
    vector<int32_t> empty_entry_index {};
    _overlayEntryIndex.swap(empty_entry_index);
}

void Properties::EnsureOverlayEntryIndex() noexcept
{
    if (_overlayEntryIndex.empty()) {
        _overlayEntryIndex.assign(_registrar->_registeredProperties.size(), -1);
    }
}

void Properties::RebuildOverlayEntryIndex() noexcept
{
    if (!ShouldUseOverlayEntryIndex(_overlayEntries.size())) {
        ReleaseOverlayEntryIndex();
        return;
    }

    EnsureOverlayEntryIndex();
    std::fill(_overlayEntryIndex.begin(), _overlayEntryIndex.end(), int32_t {-1});

    for (size_t i {0}; i < _overlayEntries.size(); i++) {
        _overlayEntryIndex[_overlayEntries[i].PropRegIndex] = numeric_cast<int32_t>(i);
    }
}

auto Properties::FindOverlayEntry(ptr<const Property> prop) const noexcept -> nptr<const OverlayEntry>
{
    if (_overlayEntryIndex.empty()) {
        uint16_t reg_index {prop->GetRegIndex()};

        for (const OverlayEntry& entry : _overlayEntries) {
            if (entry.PropRegIndex == reg_index) {
                return &entry;
            }
        }

        return nullptr;
    }

    uint16_t reg_index {prop->GetRegIndex()};
    int32_t entries_index {_overlayEntryIndex[reg_index]};
    return entries_index >= 0 ? &_overlayEntries[numeric_cast<size_t>(entries_index)] : nullptr;
}

auto Properties::FindOverlayEntry(ptr<const Property> prop) noexcept -> nptr<OverlayEntry>
{
    if (_overlayEntryIndex.empty()) {
        uint16_t reg_index {prop->GetRegIndex()};

        for (OverlayEntry& entry : _overlayEntries) {
            if (entry.PropRegIndex == reg_index) {
                return &entry;
            }
        }

        return nullptr;
    }

    uint16_t reg_index {prop->GetRegIndex()};
    int32_t entries_index {_overlayEntryIndex[reg_index]};
    return entries_index >= 0 ? &_overlayEntries[numeric_cast<size_t>(entries_index)] : nullptr;
}

auto Properties::IsOverlayPropertyIncluded(ptr<const Property> prop, bool with_protected) const noexcept -> bool
{
    if (!prop->IsSynced()) {
        return false;
    }

    if (prop->IsPlainData()) {
        FO_STRONG_ASSERT(prop->_podDataOffset.has_value(), "Plain synced property has no pod data offset", prop->GetName());
        auto limit {_registrar->_publicPodDataSpace.size() + (with_protected ? _registrar->_protectedPodDataSpace.size() : 0)};
        return *prop->_podDataOffset + prop->GetBaseSize() <= limit;
    }

    const auto& allowed_props {with_protected ? _registrar->_publicProtectedComplexDataPropsLookup : _registrar->_publicComplexDataPropsLookup};
    return allowed_props.contains(prop->GetRegIndex());
}

auto Properties::AllocOverlayData(size_t data_size, size_t data_alignment) noexcept -> uint32_t
{
    if (data_size == 0) {
        return 0;
    }

    FO_STRONG_ASSERT(data_alignment != 0 && (data_alignment & (data_alignment - 1)) == 0, "Overlay data alignment is not a power of two", _registrar->GetTypeName(), data_alignment);

    auto align_offset {[data_alignment](size_t offset) noexcept -> size_t { return align_up(offset, data_alignment); }};

    // Search freed holes and alignment padding for the best fit.
    // A smaller garbage total cannot contain a fitting hole
    if (_overlayGarbageSize >= data_size) {
        vector<pair<size_t, size_t>> used_ranges {};
        used_ranges.reserve(_overlayEntries.size());

        for (const auto& entry : _overlayEntries) {
            if (entry.DataSize != 0) {
                used_ranges.emplace_back(entry.DataOffset, entry.DataSize);
            }
        }

        std::ranges::sort(used_ranges);

        optional<size_t> best_offset {};
        size_t best_leftover {std::numeric_limits<size_t>::max()};
        size_t gap_begin {0};

        auto consider_gap {[&](size_t gap_end) noexcept {
            size_t aligned_offset {align_offset(gap_begin)};

            if (aligned_offset + data_size <= gap_end) {
                size_t leftover {gap_end - gap_begin - data_size};

                if (leftover < best_leftover) {
                    best_offset = aligned_offset;
                    best_leftover = leftover;
                }
            }
        }};

        for (const auto& [used_offset, used_size] : used_ranges) {
            if (used_offset > gap_begin) {
                consider_gap(used_offset);
            }

            gap_begin = std::max(gap_begin, used_offset + used_size);
        }

        if (_overlayDataSize > gap_begin) {
            consider_gap(_overlayDataSize);
        }

        if (best_offset.has_value()) {
            _overlayGarbageSize -= data_size;
            return static_cast<uint32_t>(*best_offset);
        }
    }

    // No suitable hole, extend the overlay tail. Repacking can increase the aligned tail size
    // when variable-size entries move, so re-evaluate the required capacity after every repack
    size_t aligned_offset {align_offset(_overlayDataSize)};

    while (aligned_offset + data_size > _overlayDataCapacity) {
        size_t needed_size {aligned_offset + data_size};
        size_t new_capacity {_overlayDataCapacity != 0 ? _overlayDataCapacity : OVERLAY_START_CAPACITY};

        while (new_capacity < needed_size) {
            new_capacity *= 2;
        }

        RepackOverlayData(new_capacity);
        aligned_offset = align_offset(_overlayDataSize);
    }

    FO_STRONG_ASSERT(aligned_offset + data_size <= _overlayDataCapacity, "Overlay data allocation exceeds capacity", _registrar->GetTypeName(), aligned_offset, data_size, _overlayDataCapacity);

    _overlayGarbageSize += aligned_offset - _overlayDataSize;
    _overlayDataSize = aligned_offset + data_size;
    return static_cast<uint32_t>(aligned_offset);
}

auto Properties::MakeOverlayPackOrder() const noexcept -> vector<size_t>
{
    // Stable alignment-descending order packs fixed-size entries without padding.
    // Only variable-size complex payloads may leave aligned gaps
    vector<size_t> pack_order {vector<size_t>(_overlayEntries.size())};
    std::iota(pack_order.begin(), pack_order.end(), size_t {0});

    std::ranges::stable_sort(pack_order, [this](size_t left, size_t right) noexcept -> bool {
        size_t left_alignment {_registrar->GetPropertyByIndexUnsafe(_overlayEntries[left].PropRegIndex)->GetDataAlignment()};
        size_t right_alignment {_registrar->GetPropertyByIndexUnsafe(_overlayEntries[right].PropRegIndex)->GetDataAlignment()};
        return left_alignment > right_alignment;
    });

    return pack_order;
}

auto Properties::RepackOverlayData(size_t min_capacity) noexcept -> void
{
    vector<size_t> pack_order {MakeOverlayPackOrder()};

    size_t used_size {0};
    size_t packed_size {0};

    for (size_t entry_index : pack_order) {
        const auto& entry {_overlayEntries[entry_index]};

        if (entry.DataSize != 0) {
            packed_size = align_up(packed_size, _registrar->GetPropertyByIndexUnsafe(entry.PropRegIndex)->GetDataAlignment());
            packed_size += entry.DataSize;
            used_size += entry.DataSize;
        }
    }

    size_t new_capacity {std::max(min_capacity, OVERLAY_START_CAPACITY)};

    while (new_capacity < packed_size) {
        new_capacity *= 2;
    }

    unique_arr_ptr<uint8_t> new_data {new_capacity != 0 ? safe_alloc::make_unique_arr<uint8_t>(new_capacity) : nullptr};
    size_t new_size {0};

    for (size_t entry_index : pack_order) {
        auto& entry {_overlayEntries[entry_index]};

        if (entry.DataSize != 0) {
            auto prop {_registrar->GetPropertyByIndexUnsafe(entry.PropRegIndex)};
            new_size = align_up(new_size, prop->GetDataAlignment());

            if (_overlayData) {
                nptr<uint8_t> new_data_bytes {new_data.get()};
                nptr<const uint8_t> overlay_data_bytes {_overlayData.get()};
                FO_STRONG_ASSERT(new_data_bytes, "New overlay data buffer is null");
                FO_STRONG_ASSERT(overlay_data_bytes, "Existing overlay data buffer is null");

                auto target {new_data_bytes.offset(new_size)};
                auto source {overlay_data_bytes.offset(entry.DataOffset)};
                memory::copy(target, source, entry.DataSize);
            }

            entry.DataOffset = numeric_cast<uint32_t>(new_size);
            new_size += entry.DataSize;
        }
        else {
            entry.DataOffset = 0;
        }
    }

    FO_STRONG_ASSERT(new_size == packed_size, "Repacked overlay size mismatch", _registrar->GetTypeName(), packed_size, new_size);

    _overlayData = std::move(new_data);
    _overlayDataCapacity = new_capacity;
    _overlayDataSize = new_size;
    _overlayGarbageSize = new_size - used_size;

    _storeDataRevision++;
}

void Properties::RemoveOverlayEntry(ptr<const Property> prop) noexcept
{
    auto entry {FindOverlayEntry(prop)};

    if (entry) {
        _overlayGarbageSize += entry->DataSize;

        auto index {numeric_cast<size_t>(entry.get() - _overlayEntries.data())};
        uint16_t removed_reg_index {_overlayEntries[index].PropRegIndex};
        _overlayEntries.erase(_overlayEntries.begin() + numeric_cast<ptrdiff_t>(index));

        if (!_overlayEntryIndex.empty()) {
            if (!ShouldUseOverlayEntryIndex(_overlayEntries.size())) {
                ReleaseOverlayEntryIndex();
            }
            else {
                _overlayEntryIndex[removed_reg_index] = -1;

                for (size_t i {index}; i < _overlayEntries.size(); i++) {
                    _overlayEntryIndex[_overlayEntries[i].PropRegIndex] = numeric_cast<int32_t>(i);
                }
            }
        }

        if (_overlayEntries.empty()) {
            ResetOverlayData();
        }
        else if (_overlayGarbageSize > (_overlayDataCapacity / 2)) {
            RepackOverlayData(_overlayDataCapacity);
        }

        _storeDataRevision++;
    }
}

void Properties::ResetOverlayData() noexcept
{
    _overlayEntries.clear();

    if (!_overlayEntryIndex.empty()) {
        ReleaseOverlayEntryIndex();
    }

    _overlayData.reset();
    _overlayDataSize = 0;
    _overlayDataCapacity = 0;
    _overlayGarbageSize = 0;

    _storeDataRevision++;
}

void Properties::ResetComplexData() noexcept
{
    if (!_complexData) {
        return;
    }

    for (size_t i {0}; i < _registrar->_complexProperties.size(); i++) {
        _complexData[i].first.reset();
        _complexData[i].second = 0;
    }

    _storeDataRevision++;
}

void Properties::RemoveSyncedOverlayEntries() noexcept
{
    if (_overlayEntries.empty()) {
        return;
    }

    size_t write_pos {0};
    size_t removed_data_size {0};
    bool removed_any {false};

    for (size_t read_pos {0}; read_pos < _overlayEntries.size(); read_pos++) {
        const auto& entry {_overlayEntries[read_pos]};
        auto prop {_registrar->GetPropertyByIndexUnsafe(entry.PropRegIndex)};

        if (prop->IsSynced()) {
            removed_data_size += entry.DataSize;
            removed_any = true;
            continue;
        }

        if (write_pos != read_pos) {
            _overlayEntries[write_pos] = entry;
        }

        write_pos++;
    }

    if (!removed_any) {
        return;
    }

    _overlayEntries.erase(_overlayEntries.begin() + numeric_cast<ptrdiff_t>(write_pos), _overlayEntries.end());
    _overlayGarbageSize += removed_data_size;

    RebuildOverlayEntryIndex();

    if (_overlayEntries.empty()) {
        ResetOverlayData();
    }
    else if (_overlayGarbageSize > (_overlayDataCapacity / 2)) {
        RepackOverlayData(_overlayDataCapacity);
    }

    _storeDataRevision++;
}

void Properties::CloneOwnDataFrom(const Properties& other) noexcept
{
    FO_STRONG_ASSERT(_registrar == other._registrar, "Properties registrar mismatch in clone", _registrar->GetTypeName(), other._registrar->GetTypeName());
    FO_STRONG_ASSERT((!_baseProps && !other._baseProps) || (_baseProps && _baseProps == other._baseProps), "Base properties mismatch in clone", _registrar->GetTypeName());

    if (_baseProps) {
        _overlayEntries = other._overlayEntries;
        _overlayDataSize = other._overlayDataSize;
        _overlayDataCapacity = other._overlayDataSize;
        _overlayGarbageSize = other._overlayGarbageSize;

        RebuildOverlayEntryIndex();

        if (_overlayDataSize != 0) {
            _overlayData = safe_alloc::make_unique_arr<uint8_t>(_overlayDataSize);

            nptr<uint8_t> overlay_data {_overlayData.get()};
            nptr<const uint8_t> other_overlay_data {other._overlayData.get()};
            FO_STRONG_ASSERT(overlay_data, "Target overlay data buffer is null");
            FO_STRONG_ASSERT(other_overlay_data, "Source overlay data buffer is null");

            memory::copy(overlay_data, other_overlay_data, _overlayDataSize);
        }
        else {
            _overlayData.reset();
        }
    }
    else {
        if (_registrar->_wholePodDataSize != 0) {
            nptr<uint8_t> pod_data {_podData.get()};
            nptr<const uint8_t> other_pod_data {other._podData.get()};
            FO_STRONG_ASSERT(pod_data, "Target POD data buffer is null");
            FO_STRONG_ASSERT(other_pod_data, "Source POD data buffer is null");

            memory::copy(pod_data, other_pod_data, _registrar->_wholePodDataSize);
        }

        for (size_t i {0}; i < _registrar->_complexProperties.size(); i++) {
            if (other._complexData[i].first) {
                size_t complex_data_size {other._complexData[i].second};
                _complexData[i].first = safe_alloc::make_unique_arr<uint8_t>(complex_data_size);
                _complexData[i].second = complex_data_size;

                if (complex_data_size != 0) {
                    nptr<uint8_t> complex_data {_complexData[i].first.get()};
                    nptr<const uint8_t> other_complex_data {other._complexData[i].first.get()};
                    FO_STRONG_ASSERT(complex_data, "Target complex data buffer is null");
                    FO_STRONG_ASSERT(other_complex_data, "Source complex data buffer is null");

                    memory::copy(complex_data, other_complex_data, complex_data_size);
                }
            }
            else {
                _complexData[i].first.reset();
                _complexData[i].second = 0;
            }
        }
    }

    _storeDataRevision++;
}

void Properties::RebuildOverlayFromFullData(const Properties& other) noexcept
{
    FO_STRONG_ASSERT(_registrar == other._registrar, "Properties registrar mismatch in overlay rebuild", _registrar->GetTypeName(), other._registrar->GetTypeName());
    FO_STRONG_ASSERT(_baseProps, "Overlay rebuild target has no base properties", _registrar->GetTypeName());
    FO_STRONG_ASSERT(!other._baseProps, "Overlay rebuild source already has base properties", _registrar->GetTypeName());

    ResetOverlayData();

    auto get_full_raw_data {[](const Properties& props, const PropertyRegistrar::DataPropertyEntry& data_prop) noexcept -> span<const uint8_t> {
        if (data_prop.IsPlain) {
            if (data_prop.DataSize == 0) {
                return {};
            }

            nptr<const uint8_t> pod_data {props._podData.get()};
            FO_STRONG_ASSERT(pod_data, "POD data buffer is null");

            auto data {pod_data.offset(data_prop.DataIndex)};
            return {data.get(), data_prop.DataSize};
        }

        const auto& complex_data {props._complexData[data_prop.DataIndex]};
        if (complex_data.second == 0) {
            return {};
        }

        nptr<const uint8_t> complex_data_bytes {complex_data.first.get()};
        FO_STRONG_ASSERT(complex_data_bytes, "Complex data buffer is null");

        return {complex_data_bytes.get(), complex_data.second};
    }};

    size_t total_overlay_data_size {0};
    vector<span<const uint8_t>> entries_raw_data {};

    for (const auto& data_prop : _registrar->_dataProperties) {
        auto prop {data_prop.Prop};
        FO_STRONG_ASSERT(prop, "Data property entry is null");
        auto other_raw_data {get_full_raw_data(other, data_prop)};

        if (!RawDataEqual(_baseProps->GetRawData(prop), other_raw_data)) {
            _overlayEntries.emplace_back(OverlayEntry {.PropRegIndex = prop->GetRegIndex(), .DataOffset = 0, .DataSize = numeric_cast<uint32_t>(other_raw_data.size())});
            entries_raw_data.emplace_back(other_raw_data);
            total_overlay_data_size += other_raw_data.size();
        }
    }

    if (!_overlayEntries.empty()) {
        vector<size_t> pack_order {MakeOverlayPackOrder()};

        size_t packed_size {0};

        for (size_t entry_index : pack_order) {
            const auto& entry {_overlayEntries[entry_index]};

            if (entry.DataSize != 0) {
                auto prop {_registrar->GetPropertyByIndexUnsafe(entry.PropRegIndex)};
                packed_size = align_up(packed_size, prop->GetDataAlignment());
                packed_size += entry.DataSize;
            }
        }

        if (packed_size != 0) {
            _overlayData = safe_alloc::make_unique_arr<uint8_t>(packed_size);
        }

        _overlayDataSize = packed_size;
        _overlayDataCapacity = packed_size;
        _overlayGarbageSize = packed_size - total_overlay_data_size;

        size_t data_offset {0};

        for (size_t entry_index : pack_order) {
            auto& entry {_overlayEntries[entry_index]};

            if (entry.DataSize != 0) {
                auto prop {_registrar->GetPropertyByIndexUnsafe(entry.PropRegIndex)};
                data_offset = align_up(data_offset, prop->GetDataAlignment());

                nptr<uint8_t> overlay_data {_overlayData.get()};
                FO_STRONG_ASSERT(overlay_data, "Overlay data buffer is null");

                auto target {overlay_data.offset(data_offset)};
                memory::copy(target, entries_raw_data[entry_index].data(), entry.DataSize);
                entry.DataOffset = numeric_cast<uint32_t>(data_offset);
                data_offset += entry.DataSize;
            }
        }

        FO_STRONG_ASSERT(data_offset == packed_size, "Overlay rebuild data size mismatch", _registrar->GetTypeName(), packed_size, data_offset);
    }

    RebuildOverlayEntryIndex();

    _storeDataRevision++;
}

auto Properties::Copy() const noexcept -> Properties
{
    Properties props {_registrar, _baseProps};
    props.CloneOwnDataFrom(*this);
    return props;
}

void Properties::CopyFrom(const Properties& other) noexcept
{
    FO_STRONG_ASSERT(_registrar == other._registrar, "Properties registrar mismatch in copy", _registrar->GetTypeName(), other._registrar->GetTypeName());

    if ((!_baseProps && !other._baseProps) || (_baseProps && _baseProps == other._baseProps)) {
        CloneOwnDataFrom(other);
    }
    else if (_baseProps && !other._baseProps) {
        RebuildOverlayFromFullData(other);
    }
    else if (other._baseProps) {
        CopyFrom(*other._baseProps);

        for (const auto& entry : other._overlayEntries) {
            auto prop {_registrar->GetPropertyByIndexUnsafe(entry.PropRegIndex)};

            span<const uint8_t> other_raw_data {};

            if (entry.DataSize != 0) {
                nptr<const uint8_t> other_overlay_data {other._overlayData.get()};
                FO_STRONG_ASSERT(other_overlay_data, "Source overlay data buffer is null");

                auto other_overlay_entry_data {other_overlay_data.offset(entry.DataOffset)};
                other_raw_data = {other_overlay_entry_data.get(), entry.DataSize};
            }

            if (!RawDataEqual(GetRawData(prop), other_raw_data)) {
                SetRawData(prop, other_raw_data);
            }
        }
    }
    else {
        FO_STRONG_ASSERT(false, "Unsupported properties copy path", _registrar->GetTypeName(), !!_baseProps, !!other._baseProps);
    }
}

void Properties::StoreAllData(vector<uint8_t>& all_data, set<hstring>& str_hashes) const
{
    FO_TRACE_ZONE(Entity);

    all_data.clear();

    data_writer writer {data_writer(all_data)};
    writer.write<uint32_t>(numeric_cast<uint32_t>(_registrar->_wholePodDataSize));
    writer.write<bool>(!!_baseProps);

    if (_baseProps) {
        writer.write<uint32_t>(numeric_cast<uint32_t>(_overlayEntries.size()));

        for (const auto& entry : _overlayEntries) {
            writer.write<uint16_t>(entry.PropRegIndex);
            writer.write<uint32_t>(entry.DataSize);

            if (entry.DataSize != 0) {
                FO_STRONG_ASSERT(_overlayData, "Overlay data is missing while storing a property", entry.PropRegIndex, _registrar->GetTypeName(), entry.DataSize);
                writer.write_bytes({_overlayData.get() + entry.DataOffset, entry.DataSize});
            }
        }
    }
    else {
        auto get_pod_data {[this]() noexcept -> const_span<uint8_t> {
            nptr<const uint8_t> pod_data {_podData.get()};
            FO_STRONG_ASSERT(pod_data, "POD data buffer is null");
            return {pod_data.get(), _registrar->_wholePodDataSize};
        }};

        int32_t start_pos {-1};
        constexpr int32_t seek_step {3};

        for (size_t i {0}; i < _registrar->_wholePodDataSize; i++) {
            if (_podData[i] != 0) {
                if (start_pos == -1) {
                    start_pos = numeric_cast<int32_t>(i);
                }

                i += seek_step;
            }
            else {
                if (start_pos != -1) {
                    size_t len {i - numeric_cast<size_t>(start_pos)};
                    writer.write<uint32_t>(numeric_cast<uint32_t>(start_pos));
                    writer.write<uint32_t>(numeric_cast<uint32_t>(len));
                    const_span<uint8_t> pod_data {get_pod_data()};
                    writer.write_bytes(pod_data.subspan(numeric_cast<size_t>(start_pos), len));

                    start_pos = -1;
                }
            }
        }

        if (start_pos != -1) {
            size_t len {_registrar->_wholePodDataSize - numeric_cast<size_t>(start_pos)};
            writer.write<uint32_t>(numeric_cast<uint32_t>(start_pos));
            writer.write<uint32_t>(numeric_cast<uint32_t>(len));
            const_span<uint8_t> pod_data {get_pod_data()};
            writer.write_bytes(pod_data.subspan(numeric_cast<size_t>(start_pos), len));
        }

        writer.write<uint32_t>(const_numeric_cast<uint32_t>(0));
        writer.write<uint32_t>(const_numeric_cast<uint32_t>(0));

        // Store complex properties
        writer.write<uint32_t>(numeric_cast<uint32_t>(_registrar->_complexProperties.size()));

        for (const auto& prop : _registrar->_complexProperties) {
            FO_VERIFY_AND_THROW(prop->_complexDataIndex.has_value(), "Complex property has no complex data index");
            writer.write<uint32_t>(numeric_cast<uint32_t>(_complexData[*prop->_complexDataIndex].second));
            writer.write_bytes({_complexData[*prop->_complexDataIndex].first.get(), _complexData[*prop->_complexDataIndex].second});
        }
    }

    // Store hashes
    auto add_hash {[&str_hashes, this](string_view str) {
        if (!str.empty()) {
            hstring hstr {_registrar->_hashResolver->to_hashed_string(str)};
            str_hashes.emplace(hstr);
        }
    }};

    for (const auto& prop : _registrar->_hashProperties) {
        auto value {PropertiesSerializer::SavePropertyToValue(this, prop, *_registrar->_hashResolver, *_registrar->_nameResolver)};

        if (value.Type() == AnyData::ValueType::String) {
            add_hash(value.AsString());
        }
        else if (value.Type() == AnyData::ValueType::Array) {
            const auto& arr {value.AsArray()};

            for (const auto& arr_entry : arr) {
                add_hash(arr_entry.AsString());
            }
        }
        else if (value.Type() == AnyData::ValueType::Dict) {
            const auto& dict {value.AsDict()};

            if (prop->IsDictKeyHash()) {
                for (const auto& key : dict | std::views::keys) {
                    add_hash(key);
                }
            }

            if (prop->IsBaseTypeHash() || prop->IsBaseTypeProtoReference()) {
                for (const auto& dict_value : dict | std::views::values) {
                    if (dict_value.Type() == AnyData::ValueType::Array) {
                        const auto& dict_arr {dict_value.AsArray()};

                        for (const auto& dict_arr_entry : dict_arr) {
                            add_hash(dict_arr_entry.AsString());
                        }
                    }
                    else {
                        add_hash(dict_value.AsString());
                    }
                }
            }
        }
        else {
            FO_UNREACHABLE_PLACE();
        }
    }
}

void Properties::RestoreAllData(const vector<uint8_t>& all_data)
{
    FO_TRACE_ZONE(Entity);

    data_reader reader {data_reader(all_data)};
    auto whole_pod_data_size {reader.read<uint32_t>()};
    FO_VERIFY_AND_THROW(whole_pod_data_size == _registrar->_wholePodDataSize, "Serialized POD property block was baked for a different property layout", _registrar->GetTypeName(), whole_pod_data_size, _registrar->_wholePodDataSize);
    bool has_overlay_data {reader.read<bool>()};
    FO_VERIFY_AND_THROW(!!_baseProps == has_overlay_data, "Serialized property storage mode does not match the target property container", _registrar->GetTypeName(), has_overlay_data, !!_baseProps);

    if (_baseProps) {
        ResetOverlayData();

        auto overlay_entries_count {reader.read<uint32_t>()};

        for (uint32_t i {0}; i < overlay_entries_count; i++) {
            auto prop_index {reader.read<uint16_t>()};
            FO_VERIFY_AND_THROW(prop_index > 0 && prop_index < _registrar->_registeredProperties.size(), "Serialized overlay property index is outside registrar bounds", _registrar->GetTypeName(), prop_index, _registrar->_registeredProperties.size(), overlay_entries_count);
            auto prop {_registrar->_registeredProperties[prop_index].as_nptr()};
            FO_VERIFY_AND_THROW(prop, "Serialized overlay property index does not resolve to a registered property", _registrar->GetTypeName(), prop_index, _registrar->_registeredProperties.size());
            auto data_size {reader.read<uint32_t>()};
            const_span<uint8_t> data {reader.read_bytes(data_size)};
            VerifyRestoredPropertyData(prop, data_size);
            SetRawData(prop, data);
        }
    }
    else {
        memory::fill(_podData, 0, _registrar->_wholePodDataSize);
        ResetComplexData();

        while (true) {
            auto start_pos {reader.read<uint32_t>()};
            auto len {reader.read<uint32_t>()};

            if (start_pos == 0 && len == 0) {
                break;
            }

            FO_VERIFY_AND_THROW(start_pos <= _registrar->_wholePodDataSize && len <= _registrar->_wholePodDataSize - start_pos, "Serialized POD data section is outside the property layout bounds", _registrar->GetTypeName(), start_pos, len, _registrar->_wholePodDataSize);
            memory::copy(_podData.get() + start_pos, reader.read_bytes(len).data(), len);
        }

        // Read complex properties
        auto complex_props_count {reader.read<uint32_t>()};
        FO_VERIFY_AND_THROW(complex_props_count == _registrar->_complexProperties.size(), "Serialized complex property count does not match the registrar layout", _registrar->GetTypeName(), complex_props_count, _registrar->_complexProperties.size());

        for (const auto& prop : _registrar->_complexProperties) {
            FO_VERIFY_AND_THROW(prop->_complexDataIndex.has_value(), "Registered complex property has no complex-data slot while restoring data", _registrar->GetTypeName(), prop->GetName(), prop->GetRegIndex());
            auto data_size {reader.read<uint32_t>()};
            const_span<uint8_t> data {reader.read_bytes(data_size)};
            VerifyRestoredPropertyData(prop, data_size);
            SetRawData(prop, data);
        }
    }

    reader.verify_end();

    _storeDataRevision++;
}

auto Properties::StoreInventoryData() const -> vector<uint8_t>
{
    vector<uint8_t> data {};
    data.reserve(_registrar->GetInventoryDataSize());

    for (auto prop : _registrar->GetInventoryProperties()) {
        auto bytes {GetRawData(prop)};
        data.insert(data.end(), bytes.begin(), bytes.end());
    }

    return data;
}

void Properties::RestoreInventoryData(const vector<uint8_t>& data)
{
    FO_VERIFY_AND_THROW(data.size() == _registrar->GetInventoryDataSize(), "Inventory data size mismatch", data.size(), _registrar->GetInventoryDataSize());

    size_t offset {};

    for (auto prop : _registrar->GetInventoryProperties()) {
        auto bytes {const_span<uint8_t> {data}.subspan(offset, prop->GetBaseSize())};
        offset += bytes.size();

        if (prop->IsBaseTypeBool()) {
            FO_VERIFY_AND_THROW(bytes.front() <= 1, "Invalid boolean inventory value", prop->GetName());
        }

        if (IsRawDataEqual(prop, bytes)) {
            continue;
        }

        PropertyRawData value {};
        value.Set(bytes.data(), bytes.size());

        // The server owns the values, so a failed callback is not a fault of the message
        SetValueFromData(prop, value, true);
    }
}

void Properties::ResetInventoryData()
{
    for (auto prop : _registrar->GetInventoryProperties()) {
        PropertyRawData zero {};
        memory::fill(zero.Alloc(prop->GetBaseSize()), 0, prop->GetBaseSize());
        SetValue(prop, zero);
    }
}

auto Properties::StoreData(bool with_protected) const -> StoredData
{
    FO_TRACE_ZONE(Entity);

    auto& cache_ptr {_storeDataCaches[with_protected ? 1 : 0]};

    if (!cache_ptr.has_value()) {
        cache_ptr = StoreDataCache {};
    }

    ptr<std::remove_reference_t<decltype(*cache_ptr)>> cache {&*cache_ptr};

    if (cache->Revision == _storeDataRevision) {
        return {.Data = &cache->Data, .Sizes = &cache->Sizes};
    }

    cache->Data.clear();
    cache->Sizes.clear();
    cache->PropertyIndices.clear();

    cache->Data.push_back(_baseProps ? &SEPARATE_PROPS_STORE_TYPE : &FULL_DATA_STORE_TYPE);
    cache->Sizes.push_back(sizeof(uint8_t));

    if (_baseProps) {
        for (const auto& entry : _overlayEntries) {
            auto prop {_registrar->GetPropertyByIndexUnsafe(entry.PropRegIndex)};

            if (!IsOverlayPropertyIncluded(prop, with_protected)) {
                continue;
            }

            auto raw_data {GetRawData(prop)};

            cache->PropertyIndices.push_back(entry.PropRegIndex);
            cache->Data.push_back(raw_data.data());
            cache->Sizes.push_back(numeric_cast<uint32_t>(raw_data.size()));
        }

        if (!cache->PropertyIndices.empty()) {
            auto property_indices {make_ptr(cache->PropertyIndices.data())};
            cache->Data.insert(cache->Data.begin() + 1, property_indices.reinterpret_as<uint8_t>().get());
            cache->Sizes.insert(cache->Sizes.begin() + 1, numeric_cast<uint32_t>(cache->PropertyIndices.size() * sizeof(uint16_t)));
        }
    }
    else {
        cache->PropertyIndices = with_protected ? _registrar->_publicProtectedComplexDataProps : _registrar->_publicComplexDataProps;

        auto preserve_size {2u + (!cache->PropertyIndices.empty() ? 1u + cache->PropertyIndices.size() : 0)};
        cache->Data.reserve(preserve_size);
        cache->Sizes.reserve(preserve_size);

        // Store plain properties data
        cache->Data.push_back(_podData.get());
        cache->Sizes.push_back(numeric_cast<uint32_t>(_registrar->_publicPodDataSpace.size()) + (with_protected ? numeric_cast<uint32_t>(_registrar->_protectedPodDataSpace.size()) : 0));

        // Filter complex data to send
        for (size_t i {0}; i < cache->PropertyIndices.size();) {
            auto prop {_registrar->GetPropertyByIndexUnsafe(cache->PropertyIndices[i])};
            FO_VERIFY_AND_THROW(prop->_complexDataIndex.has_value(), "Registered complex property has no complex-data slot while preparing stored data", _registrar->GetTypeName(), prop->GetName(), prop->GetRegIndex());

            if (!_complexData[*prop->_complexDataIndex].first) {
                cache->PropertyIndices.erase(cache->PropertyIndices.begin() + numeric_cast<int32_t>(i));
            }
            else {
                i++;
            }
        }

        // Store complex properties data
        if (!cache->PropertyIndices.empty()) {
            auto property_indices {make_ptr(cache->PropertyIndices.data())};
            cache->Data.push_back(property_indices.reinterpret_as<uint8_t>().get());
            cache->Sizes.push_back(numeric_cast<uint32_t>(cache->PropertyIndices.size() * sizeof(uint16_t)));

            for (auto index : cache->PropertyIndices) {
                auto prop {_registrar->GetPropertyByIndexUnsafe(index)};
                cache->Data.push_back(_complexData[*prop->_complexDataIndex].first.get());
                cache->Sizes.push_back(numeric_cast<uint32_t>(_complexData[*prop->_complexDataIndex].second));
            }
        }
    }

    cache->Revision = _storeDataRevision;
    return {.Data = &cache->Data, .Sizes = &cache->Sizes};
}

void Properties::VerifyRestoredPropertyData(ptr<const Property> prop, size_t data_size) const
{
    // Serialized payloads are foreign data - a peer or a resource pack baked from another revision resolves an
    // index to the wrong property, and reaching the raw data write would take the process down on a strong assert
    FO_VERIFY_AND_THROW(!prop->IsDisabled(), "Serialized property data targets a property disabled on this side, metadata is out of sync", _registrar->GetTypeName(), prop->GetName(), prop->GetRegIndex());
    FO_VERIFY_AND_THROW(!prop->IsVirtual(), "Serialized property data targets a virtual property, metadata is out of sync", _registrar->GetTypeName(), prop->GetName(), prop->GetRegIndex());
    FO_VERIFY_AND_THROW(!prop->IsPlainData() || prop->GetBaseSize() == data_size, "Serialized plain property data size does not match the property, metadata is out of sync", _registrar->GetTypeName(), prop->GetName(), prop->GetRegIndex(), prop->GetBaseSize(), data_size);
}

void Properties::RestoreData(const vector<nptr<const uint8_t>>& all_data, const vector<uint32_t>& all_data_sizes)
{
    FO_TRACE_ZONE(Entity);

    FO_VERIFY_AND_THROW(all_data.size() == all_data_sizes.size(), "Serialized property payload pointer list and size list have different lengths", _registrar->GetTypeName(), all_data.size(), all_data_sizes.size());

    auto read_raw_data_span {[](nptr<const uint8_t> data, size_t size) noexcept -> span<const uint8_t> {
        if (size == 0) {
            return {};
        }

        FO_STRONG_ASSERT(data, "Raw data pointer is null for non-zero size");
        return {data.get(), size};
    }};

    auto apply_separate_props_data {[this, &read_raw_data_span](const vector<nptr<const uint8_t>>& separate_data, const vector<uint32_t>& separate_sizes) {
        if (separate_data.empty()) {
            return;
        }

        uint32_t property_data_count {numeric_cast<uint32_t>(separate_sizes[0] / sizeof(uint16_t))};
        FO_VERIFY_AND_THROW(separate_sizes[0] == property_data_count * sizeof(uint16_t), "Serialized property index table size is not aligned to uint16 entries", _registrar->GetTypeName(), separate_sizes[0], sizeof(uint16_t));
        FO_VERIFY_AND_THROW(separate_data.size() == 1 + property_data_count, "Serialized separate property payload count does not match index table count", _registrar->GetTypeName(), separate_data.size(), property_data_count);
        FO_VERIFY_AND_THROW(separate_data[0], "Property index table payload is null");

        for (uint32_t i {0}; i < property_data_count; i++) {
            uint16_t prop_index {};
            auto prop_index_target {make_ptr(&prop_index).reinterpret_as<uint8_t>()};
            auto prop_index_source {separate_data[0].offset(i * sizeof(uint16_t))};
            memory::copy(prop_index_target, prop_index_source, sizeof(uint16_t));

            FO_VERIFY_AND_THROW(prop_index > 0, "Serialized separate property payload references the reserved zero property index", _registrar->GetTypeName(), i, property_data_count);
            FO_VERIFY_AND_THROW(prop_index < _registrar->_registeredProperties.size(), "Serialized separate property index is outside the registrar property table", _registrar->GetTypeName(), prop_index, _registrar->_registeredProperties.size(), i, property_data_count);
            auto prop {_registrar->_registeredProperties[prop_index].as_nptr()};
            FO_VERIFY_AND_THROW(prop, "Serialized separate property index does not resolve to a registered property", _registrar->GetTypeName(), prop_index, i, property_data_count);
            auto data_size {separate_sizes[1 + i]};
            auto data {separate_data[1 + i]};
            VerifyRestoredPropertyData(prop, data_size);
            SetRawData(prop, read_raw_data_span(data, data_size));
        }
    }};

    auto apply_full_data {[this, &read_raw_data_span](Properties& target, const vector<nptr<const uint8_t>>& full_data, const vector<uint32_t>& full_sizes) {
        FO_VERIFY_AND_THROW(!full_sizes.empty(), "Serialized full property payload is missing the POD size entry", _registrar->GetTypeName(), full_data.size());

        auto public_size {numeric_cast<uint32_t>(_registrar->_publicPodDataSpace.size())};
        auto protected_size {numeric_cast<uint32_t>(_registrar->_protectedPodDataSpace.size())};
        auto private_size {numeric_cast<uint32_t>(_registrar->_privatePodDataSpace.size())};
        FO_VERIFY_AND_THROW(full_sizes[0] == public_size || full_sizes[0] == public_size + protected_size || full_sizes[0] == public_size + protected_size + private_size, "Serialized POD property payload size does not match public/protected/private section boundaries", _registrar->GetTypeName(), full_sizes[0], public_size, protected_size, private_size);

        if (full_sizes[0] != 0) {
            FO_VERIFY_AND_THROW(full_data[0], "POD data payload is null");
            memory::copy(target._podData, full_data[0], full_sizes[0]);
        }

        if (full_data.size() > 1) {
            uint32_t complex_data_count {numeric_cast<uint32_t>(full_sizes[1] / sizeof(uint16_t))};
            FO_VERIFY_AND_THROW(complex_data_count > 0, "Serialized full property payload contains a complex index table with no entries", _registrar->GetTypeName(), full_sizes[1]);

            // Validated before the table is sized and copied into: a length that is not a whole number of entries
            // would copy past the vector, and a short payload list would index past it in the loop below
            FO_VERIFY_AND_THROW(full_sizes[1] == complex_data_count * sizeof(uint16_t), "Serialized complex property index table size is not aligned to uint16 entries", _registrar->GetTypeName(), full_sizes[1], sizeof(uint16_t));
            FO_VERIFY_AND_THROW(full_data.size() == 2 + complex_data_count, "Serialized complex property payload count does not match the index table count", _registrar->GetTypeName(), full_data.size(), complex_data_count);

            vector<uint16_t> complex_indicies {vector<uint16_t>(complex_data_count)};
            FO_VERIFY_AND_THROW(full_data[1], "Complex index table payload is null");
            memory::copy(complex_indicies.data(), full_data[1], full_sizes[1]);

            for (size_t i {0}; i < complex_indicies.size(); i++) {
                FO_VERIFY_AND_THROW(complex_indicies[i] > 0, "Serialized complex property index table references the reserved zero property index", _registrar->GetTypeName(), i, complex_indicies.size());
                FO_VERIFY_AND_THROW(complex_indicies[i] < _registrar->_registeredProperties.size(), "Serialized complex property index is outside the registrar property table", _registrar->GetTypeName(), complex_indicies[i], _registrar->_registeredProperties.size(), i, complex_indicies.size());
                auto prop {_registrar->GetPropertyByIndexUnsafe(complex_indicies[i])};
                FO_VERIFY_AND_THROW(prop->_complexDataIndex.has_value(), "Serialized complex property index resolved to a property without complex-data slot", _registrar->GetTypeName(), prop->GetName(), complex_indicies[i]);
                auto data_size {full_sizes[2 + i]};
                auto data {full_data[2 + i]};
                VerifyRestoredPropertyData(prop, data_size);
                target.SetRawData(prop, read_raw_data_span(data, data_size));
            }
        }
    }};

    if (all_data.empty()) {
        if (_baseProps) {
            RemoveSyncedOverlayEntries();
        }

        return;
    }

    FO_VERIFY_AND_THROW(all_data_sizes[0] == sizeof(uint8_t), "Serialized empty property set marker size does not match store-type byte size", _registrar->GetTypeName(), all_data_sizes[0], sizeof(uint8_t));

    uint8_t store_type {0};
    FO_VERIFY_AND_THROW(all_data[0], "Store-type marker payload is null");
    auto store_type_target {make_ptr(&store_type)};
    memory::copy(store_type_target, all_data[0], sizeof(store_type));

    vector<nptr<const uint8_t>> payload_data {vector<nptr<const uint8_t>>(all_data.begin() + 1, all_data.end())};
    vector<uint32_t> payload_sizes {vector<uint32_t>(all_data_sizes.begin() + 1, all_data_sizes.end())};

    if (store_type == SEPARATE_PROPS_STORE_TYPE) {
        if (_baseProps) {
            RemoveSyncedOverlayEntries();
        }

        apply_separate_props_data(payload_data, payload_sizes);
    }
    else {
        FO_VERIFY_AND_THROW(store_type == FULL_DATA_STORE_TYPE, "Serialized property store type is not full data");

        if (_baseProps) {
            RemoveSyncedOverlayEntries();

            Properties full_props {_registrar};
            full_props.CopyFrom(*_baseProps);
            apply_full_data(full_props, payload_data, payload_sizes);
            RebuildOverlayFromFullData(full_props);
        }
        else {
            apply_full_data(*this, payload_data, payload_sizes);
        }
    }

    _storeDataRevision++;
}

void Properties::RestoreData(const vector<vector<uint8_t>>& all_data)
{
    vector<nptr<const uint8_t>> all_data_ext {vector<nptr<const uint8_t>>(all_data.size())};
    vector<uint32_t> all_data_sizes {vector<uint32_t>(all_data.size())};

    for (size_t i {0}; i < all_data.size(); i++) {
        all_data_ext[i] = !all_data[i].empty() ? all_data[i].data() : nullptr;
        all_data_sizes[i] = numeric_cast<uint32_t>(all_data[i].size());
    }

    RestoreData(all_data_ext, all_data_sizes);
}

void Properties::ApplyFromText(const map<string, string>& key_values)
{
    map<string_view, string_view> key_values_view {};

    for (const auto& [key, value] : key_values) {
        key_values_view.emplace(key, value);
    }

    ApplyFromText(key_values_view);
}

void Properties::ApplyFromText(const map<string_view, string_view>& key_values)
{
    FO_TRACE_ZONE(Entity);

    size_t errors {0};
    auto registrar {GetRegistrar()};
    unordered_set<ptr<const Property>> seen_properties {};

    for (const auto& [key, value] : key_values) {
        if (key.empty() || key[0] == '$' || key[0] == '_') {
            continue;
        }

        // Keys come from stored text (baked proto/map sections, authored property text), so an obsolete name migrates
        auto prop {registrar->FindPersistedProperty(key)};

        if (!prop) {
            auto migration {registrar->_nameResolver->CheckMigrationRule(registrar->_propMigrationRuleName, registrar->_typeName, registrar->_hashResolver->to_hashed_string(key))};

            if (migration.has_value() && !*migration) {
                continue;
            }

            logging::write("Failed to load unknown property {}", key);
            errors++;
            continue;
        }

        if (prop->IsDisabled()) {
            if (registrar->GetSide() == EngineSideKind::ServerSide && prop->IsClientOnly()) {
                continue;
            }
            if (registrar->GetSide() == EngineSideKind::ClientSide && prop->IsServerOnly()) {
                continue;
            }

            logging::write("Failed to load disabled property {}", prop->GetName());
            errors++;
            continue;
        }

        if (prop->IsVirtual()) {
            logging::write("Failed to load virtual property {}", prop->GetName());
            errors++;
            continue;
        }

        if (prop->IsTemporary()) {
            logging::write("Failed to load temporary property {}", prop->GetName());
            errors++;
            continue;
        }

        try {
            bool first_seen {seen_properties.emplace(prop).second};
            FO_VERIFY_AND_THROW(first_seen, "Duplicate persisted property", key);
            ApplyPropertyFromText(prop, value);
        }
        catch (const std::exception& ex) {
            logging::write("Error parsing property {}", key);
            exceptions::report_and_continue(ex);
            errors++;
        }
    }

    if (errors != 0) {
        throw PropertiesException("Failed to parse properties");
    }
}

auto Properties::SaveToText(nptr<const Properties> base) const -> map<string, string>
{
    FO_TRACE_ZONE(Entity);

    FO_VERIFY_AND_THROW(!base || _registrar == base->_registrar, "Base properties use a different registrar");

    map<string, string> key_values {};

    for (const auto& prop : _registrar->_textProperties) {
        // Skip same as in base or zero values
        if (base) {
            auto raw_data {GetRawData(prop)};
            auto base_raw_data {base->GetRawData(prop)};

            if (raw_data.size() == base_raw_data.size() && memory::compare(raw_data.data(), base_raw_data.data(), raw_data.size())) {
                continue;
            }
        }
        else {
            auto raw_data {GetRawData(prop)};

            if (prop->_podDataOffset.has_value()) {
                if (std::ranges::all_of(raw_data, [](uint8_t value) noexcept { return value == 0; })) {
                    continue;
                }
            }
            else {
                if (raw_data.empty()) {
                    continue;
                }
            }
        }

        // Serialize to text and store in map
        key_values.emplace(prop->_propName, SavePropertyToText(prop));
    }

    return key_values;
}

auto Properties::CompareData(const Properties& other, const_span<ptr<const Property>> ignore_props, bool ignore_temporary) const -> bool
{
    FO_VERIFY_AND_THROW(_registrar == other._registrar, "Property containers use different registrars");

    if (this == &other) {
        return true;
    }

    if (ignore_props.empty() && !ignore_temporary) {
        if (!_baseProps && !other._baseProps) {
            if (!memory::compare(_podData, other._podData, _registrar->_wholePodDataSize)) {
                return false;
            }

            for (const auto& prop : _registrar->_complexProperties) {
                FO_STRONG_ASSERT(prop->_complexDataIndex.has_value(), "Complex property has no complex data index while comparing properties", prop->GetName(), _registrar->GetTypeName());
                auto index {*prop->_complexDataIndex};
                const auto& complex_data {_complexData[index]};
                const auto& other_complex_data {other._complexData[index]};

                if (complex_data.second != other_complex_data.second) {
                    return false;
                }
                if (complex_data.second != 0 && !memory::compare(complex_data.first, other_complex_data.first, complex_data.second)) {
                    return false;
                }
            }

            return true;
        }

        if (_baseProps && _baseProps == other._baseProps) {
            if (_overlayEntries.size() != other._overlayEntries.size()) {
                return false;
            }

            for (size_t i {0}; i < _overlayEntries.size(); i++) {
                const auto& entry {_overlayEntries[i]};
                const auto& other_entry {other._overlayEntries[i]};

                if (entry.PropRegIndex != other_entry.PropRegIndex || entry.DataSize != other_entry.DataSize) {
                    return false;
                }
                if (entry.DataSize != 0) {
                    nptr<const uint8_t> overlay_data {_overlayData.get()};
                    nptr<const uint8_t> other_overlay_data {other._overlayData.get()};
                    FO_VERIFY_AND_THROW(overlay_data, "Overlay data buffer is null");
                    FO_VERIFY_AND_THROW(other_overlay_data, "Other overlay data buffer is null");

                    auto entry_data {overlay_data.offset(entry.DataOffset)};
                    auto other_entry_data {other_overlay_data.offset(other_entry.DataOffset)};

                    if (!memory::compare(entry_data, other_entry_data, entry.DataSize)) {
                        return false;
                    }
                }
            }

            return true;
        }
    }

    auto get_data_prop_raw_data {[](const Properties& props, const PropertyRegistrar::DataPropertyEntry& data_prop, ptr<const Property> prop) noexcept -> span<const uint8_t> {
        if (props._baseProps) {
            return props.GetRawData(prop);
        }

        if (data_prop.IsPlain) {
            if (data_prop.DataSize == 0) {
                return {};
            }

            nptr<const uint8_t> pod_data {props._podData.get()};
            FO_STRONG_ASSERT(pod_data, "POD data buffer is null");

            auto data {pod_data.offset(data_prop.DataIndex)};
            return {data.get(), data_prop.DataSize};
        }

        const auto& complex_data {props._complexData[data_prop.DataIndex]};
        if (complex_data.second == 0) {
            return {};
        }

        nptr<const uint8_t> complex_data_bytes {complex_data.first.get()};
        FO_STRONG_ASSERT(complex_data_bytes, "Complex data buffer is null");

        return {complex_data_bytes.get(), complex_data.second};
    }};

    for (const auto& data_prop : _registrar->_dataProperties) {
        auto prop {data_prop.Prop};
        FO_VERIFY_AND_THROW(prop, "Property is null");

        if (vec_exists(ignore_props, prop)) {
            continue;
        }
        if (ignore_temporary && prop->IsTemporary()) {
            continue;
        }

        auto raw_data {get_data_prop_raw_data(*this, data_prop, prop)};
        auto other_raw_data {get_data_prop_raw_data(other, data_prop, prop)};

        if (raw_data.size() != other_raw_data.size() || !memory::compare(raw_data.data(), other_raw_data.data(), raw_data.size())) {
            return false;
        }
    }

    return true;
}

void Properties::ApplyPropertyFromText(ptr<const Property> prop, string_view text)
{
    FO_VERIFY_AND_THROW(_registrar == prop->_registrar, "Property belongs to a different registrar");
    FO_VERIFY_AND_THROW(prop->_podDataOffset.has_value() || prop->_complexDataIndex.has_value(), "Property has neither POD offset nor complex data index");

    PropertiesSerializer::LoadPropertyFromText(this, prop, text, *_registrar->_hashResolver, *_registrar->_nameResolver);
}

auto Properties::SavePropertyToText(ptr<const Property> prop) const -> string
{
    FO_VERIFY_AND_THROW(_registrar == prop->_registrar, "Property belongs to a different registrar");
    FO_VERIFY_AND_THROW(prop->_podDataOffset.has_value() || prop->_complexDataIndex.has_value(), "Property has neither POD offset nor complex data index");

    return PropertiesSerializer::SavePropertyToText(this, prop, *_registrar->_hashResolver, *_registrar->_nameResolver);
}

void Properties::ValidateForRawData(ptr<const Property> prop) const noexcept(false)
{
    FO_VERIFY_AND_THROW(prop.get(), "Property pointer is null");

    if (_registrar != prop->_registrar) {
        throw PropertiesException("Invalid property for raw data", prop->GetName(), _registrar->GetTypeName(), prop->_registrar->GetTypeName());
    }

    if (prop->IsPlainData()) {
        if (!prop->_podDataOffset.has_value()) {
            throw PropertiesException("Invalid pod data offset for raw data", prop->GetName(), _registrar->GetTypeName());
        }
    }
    else {
        if (!prop->_complexDataIndex.has_value()) {
            throw PropertiesException("Invalid complex index for raw data", prop->GetName(), _registrar->GetTypeName());
        }
    }
}

auto Properties::GetRawData(ptr<const Property> prop) const noexcept -> span<const uint8_t>
{
    FO_STRONG_ASSERT(_registrar == prop->_registrar, "Invalid property for raw data", _registrar->GetTypeName(), string_view {prop->GetName()}, prop->_registrar->GetTypeName());

    if (_baseProps) {
        if (auto entry {FindOverlayEntry(prop)}) {
            if (entry->DataSize == 0) {
                return {};
            }

            nptr<const uint8_t> overlay_data {_overlayData.get()};
            FO_STRONG_ASSERT(overlay_data, "Overlay data buffer is null");

            auto entry_data {overlay_data.offset(entry->DataOffset)};
            return {entry_data.get(), entry->DataSize};
        }

        return _baseProps->GetRawData(prop);
    }

    if (prop->IsPlainData()) {
        FO_STRONG_ASSERT(prop->_podDataOffset.has_value(), "Plain property has no pod data offset while reading raw data", prop->GetName(), _registrar->GetTypeName());
        return {&_podData[*prop->_podDataOffset], prop->_baseType.Size};
    }
    else {
        FO_STRONG_ASSERT(prop->_complexDataIndex.has_value(), "Complex property has no complex data index while reading raw data", prop->GetName(), _registrar->GetTypeName());

        const auto& complex_data {_complexData[*prop->_complexDataIndex]};
        return {complex_data.first.get(), complex_data.second};
    }
}

auto Properties::GetRawDataSize(ptr<const Property> prop) const noexcept -> size_t
{
    FO_STRONG_ASSERT(_registrar == prop->_registrar, "Invalid property for raw data size", _registrar->GetTypeName(), string_view {prop->GetName()}, prop->_registrar->GetTypeName());

    if (_baseProps) {
        if (auto entry {FindOverlayEntry(prop)}) {
            return entry->DataSize;
        }

        return _baseProps->GetRawDataSize(prop);
    }
    else {
        if (prop->IsPlainData()) {
            FO_STRONG_ASSERT(prop->_podDataOffset.has_value(), "Plain property has no pod data offset while reading raw data size", prop->GetName(), _registrar->GetTypeName());
            return prop->_baseType.Size;
        }
        else {
            FO_STRONG_ASSERT(prop->_complexDataIndex.has_value(), "Complex property has no complex data index while reading raw data size", prop->GetName(), _registrar->GetTypeName());

            const auto& complex_data {_complexData[*prop->_complexDataIndex]};
            return complex_data.second;
        }
    }
}

void Properties::CopyRawData(ptr<const Property> prop, PropertyRawData& prop_data) const noexcept
{
    if (_baseProps) {
        if (auto entry {FindOverlayEntry(prop)}) {
            auto raw_data {span<const uint8_t>(entry->DataSize != 0 ? _overlayData.get() + entry->DataOffset : nullptr, entry->DataSize)};
            prop_data.Set(raw_data.data(), raw_data.size());
            return;
        }

        _baseProps->CopyRawData(prop, prop_data);
        return;
    }

    auto raw_data {GetRawData(prop)};
    prop_data.Set(raw_data.data(), raw_data.size());
}

auto Properties::IsRawDataEqual(ptr<const Property> prop, span<const uint8_t> raw_data) const noexcept -> bool
{
    if (_baseProps) {
        if (auto entry {FindOverlayEntry(prop)}) {
            auto current_overlay_data {span<const uint8_t>(entry->DataSize != 0 ? _overlayData.get() + entry->DataOffset : nullptr, entry->DataSize)};
            return RawDataEqual(raw_data, current_overlay_data);
        }

        return _baseProps->IsRawDataEqual(prop, raw_data);
    }

    return RawDataEqual(raw_data, GetRawData(prop));
}

void Properties::SetRawData(ptr<const Property> prop, span<const uint8_t> raw_data) noexcept
{
    FO_STRONG_ASSERT(_registrar == prop->_registrar, "Invalid property for raw data write", _registrar->GetTypeName(), string_view {prop->GetName()}, prop->_registrar->GetTypeName());
    FO_STRONG_ASSERT(!prop->IsPlainData() || prop->GetBaseSize() == raw_data.size(), "Plain property raw data write size mismatch", prop->GetName(), _registrar->GetTypeName(), prop->GetBaseSize(), raw_data.size());

    if (_baseProps) {
        PropertyRawData base_prop_data {};
        _baseProps->CopyRawData(prop, base_prop_data);
        auto base_raw_data {span<const uint8_t>(base_prop_data.GetPtrAs<uint8_t>().get(), base_prop_data.GetSize())};

        if (RawDataEqual(raw_data, base_raw_data)) {
            RemoveOverlayEntry(prop);
            return;
        }

        auto get_overlay_raw_data {[this](const OverlayEntry& entry) noexcept -> span<const uint8_t> {
            if (entry.DataSize == 0) {
                return {};
            }

            nptr<const uint8_t> overlay_data {_overlayData.get()};
            FO_STRONG_ASSERT(overlay_data, "Overlay data buffer is null");

            auto entry_data {overlay_data.offset(entry.DataOffset)};
            return {entry_data.get(), entry.DataSize};
        }};

        auto set_overlay_raw_data {[this](size_t data_offset, span<const uint8_t> data) noexcept {
            if (data.empty()) {
                return;
            }

            nptr<uint8_t> overlay_data {_overlayData.get()};
            FO_STRONG_ASSERT(overlay_data, "Overlay data buffer is null");

            auto target {overlay_data.offset(data_offset)};
            memory::copy(target, data.data(), data.size());
        }};

        if (auto entry {FindOverlayEntry(prop)}) {
            auto current_overlay_data {get_overlay_raw_data(*entry)};

            if (RawDataEqual(raw_data, current_overlay_data)) {
                return;
            }

            if (entry->DataSize == raw_data.size()) {
                set_overlay_raw_data(entry->DataOffset, raw_data);
            }
            else {
                // Release the old block before allocating so the allocator can reuse its bytes
                _overlayGarbageSize += entry->DataSize;
                entry->DataSize = 0;
                entry->DataOffset = AllocOverlayData(raw_data.size(), prop->GetDataAlignment());
                entry->DataSize = static_cast<uint32_t>(raw_data.size());

                set_overlay_raw_data(entry->DataOffset, raw_data);
            }
        }
        else {
            OverlayEntry new_entry {};
            new_entry.PropRegIndex = prop->GetRegIndex();
            new_entry.DataOffset = AllocOverlayData(raw_data.size(), prop->GetDataAlignment());
            new_entry.DataSize = static_cast<uint32_t>(raw_data.size());

            set_overlay_raw_data(new_entry.DataOffset, raw_data);

            auto it {std::ranges::lower_bound(_overlayEntries, new_entry.PropRegIndex, std::ranges::less {}, &OverlayEntry::PropRegIndex)};
            auto insert_pos {numeric_cast<size_t>(std::distance(_overlayEntries.begin(), it))};
            _overlayEntries.emplace(it, new_entry);

            if (ShouldUseOverlayEntryIndex(_overlayEntries.size())) {
                if (_overlayEntryIndex.empty()) {
                    RebuildOverlayEntryIndex();
                }
                else {
                    _overlayEntryIndex[new_entry.PropRegIndex] = numeric_cast<int32_t>(insert_pos);

                    for (size_t i {insert_pos + 1}; i < _overlayEntries.size(); i++) {
                        _overlayEntryIndex[_overlayEntries[i].PropRegIndex] = numeric_cast<int32_t>(i);
                    }
                }
            }
        }

        if (_overlayGarbageSize > (_overlayDataCapacity / 2)) {
            RepackOverlayData(_overlayDataCapacity);
        }

        _storeDataRevision++;
    }
    else {
        if (prop->IsPlainData()) {
            FO_STRONG_ASSERT(prop->_podDataOffset.has_value(), "Plain property has no pod data offset while writing raw data", prop->GetName(), _registrar->GetTypeName());

            if (!raw_data.empty()) {
                nptr<uint8_t> pod_data {_podData.get()};
                FO_STRONG_ASSERT(pod_data, "POD data buffer is null");

                auto target {pod_data.offset(*prop->_podDataOffset)};
                memory::copy(target, raw_data.data(), raw_data.size());
            }
        }
        else {
            FO_STRONG_ASSERT(prop->_complexDataIndex.has_value(), "Complex property has no complex data index while writing raw data", prop->GetName(), _registrar->GetTypeName());

            auto& complex_data {_complexData[*prop->_complexDataIndex]};

            if (raw_data.size() != complex_data.second) {
                if (!raw_data.empty()) {
                    complex_data.first = safe_alloc::make_unique_arr<uint8_t>(raw_data.size());
                    complex_data.second = raw_data.size();
                }
                else {
                    complex_data.first.reset();
                    complex_data.second = 0;
                }
            }

            if (!raw_data.empty()) {
                nptr<uint8_t> complex_data_bytes {complex_data.first.get()};
                FO_STRONG_ASSERT(complex_data_bytes, "Complex data buffer is null");

                memory::copy(complex_data_bytes, raw_data.data(), raw_data.size());
            }
        }

        _storeDataRevision++;
    }
}

void Properties::SetValueFromData(ptr<const Property> prop, PropertyRawData& prop_data, bool report_callback_errors)
{
    auto run_callback {[report_callback_errors](auto&& callback) {
        if (!report_callback_errors) {
            callback();
            return;
        }

        try {
            callback();
        }
        catch (const std::exception& ex) {
            exceptions::report_and_continue(ex);
        }
    }};

    FO_VERIFY_AND_THROW(!prop->IsDisabled(), "Property is disabled");
    ValidateAndClampRawData(prop, {prop_data.GetPtrAs<uint8_t>().get(), prop_data.GetSize()});

    if (prop->IsVirtual()) {
        FO_VERIFY_AND_THROW(_entity, "Missing entity instance");
        FO_VERIFY_AND_THROW(!prop->_setters.empty(), "Virtual property has no setter while applying raw property data", prop->GetName(), prop_data.GetSize());

        for (const auto& setter : prop->_setters) {
            run_callback([&] { setter(_entity, prop, prop_data); });
        }
    }
    else {
        if (!prop->_setters.empty() && _entity) {
            for (const auto& setter : prop->_setters) {
                run_callback([&] { setter(_entity, prop, prop_data); });
            }

            // Setters can rewrite the raw payload, so the mutated data must be validated and clamped again
            ValidateAndClampRawData(prop, {prop_data.GetPtrAs<uint8_t>().get(), prop_data.GetSize()});
        }

        SetRawData(prop, {prop_data.GetPtrAs<uint8_t>().get(), prop_data.GetSize()});

        if (_entity) {
            for (const auto& setter : prop->_postSetters) {
                run_callback([&] { setter(_entity, prop); });
            }
        }
    }
}

auto Properties::GetPlainDataValueAsInt(ptr<const Property> prop) const -> int32_t
{
    FO_VERIFY_AND_THROW(prop->IsPlainData(), "Property is not plain data");

    const auto& base_type {prop->IsBaseTypeSimpleStruct() ? prop->GetStructFirstType() : prop->GetBaseType()};

    if (base_type.IsEnum) {
        if (base_type.Size == 1) {
            if (base_type.EnumUnderlyingType->IsSignedInt) {
                return numeric_cast<int32_t>(GetValue<int8_t>(prop));
            }
            else {
                return numeric_cast<int32_t>(GetValue<uint8_t>(prop));
            }
        }
        if (base_type.Size == 2) {
            if (base_type.EnumUnderlyingType->IsSignedInt) {
                return numeric_cast<int32_t>(GetValue<int16_t>(prop));
            }
            else {
                return numeric_cast<int32_t>(GetValue<uint16_t>(prop));
            }
        }
        if (base_type.Size == 4) {
            if (base_type.EnumUnderlyingType->IsSignedInt) {
                return numeric_cast<int32_t>(GetValue<int32_t>(prop));
            }
            else {
                return numeric_cast<int32_t>(GetValue<uint32_t>(prop));
            }
        }
    }
    else if (base_type.IsBool) {
        return GetValue<bool>(prop) ? 1 : 0;
    }
    else if (base_type.IsFloat) {
        if (base_type.IsSingleFloat) {
            return iround<int32_t>(GetValue<float32_t>(prop));
        }
        if (base_type.IsDoubleFloat) {
            return iround<int32_t>(GetValue<float64_t>(prop));
        }
    }
    else if (base_type.IsInt && base_type.IsSignedInt) {
        if (base_type.Size == 1) {
            return numeric_cast<int32_t>(GetValue<int8_t>(prop));
        }
        if (base_type.Size == 2) {
            return numeric_cast<int32_t>(GetValue<int16_t>(prop));
        }
        if (base_type.Size == 4) {
            return numeric_cast<int32_t>(GetValue<int32_t>(prop));
        }
        if (base_type.Size == 8) {
            return numeric_cast<int32_t>(GetValue<int64_t>(prop));
        }
    }
    else if (base_type.IsInt && !base_type.IsSignedInt) {
        if (base_type.Size == 1) {
            return numeric_cast<int32_t>(GetValue<uint8_t>(prop));
        }
        if (base_type.Size == 2) {
            return numeric_cast<int32_t>(GetValue<uint16_t>(prop));
        }
        if (base_type.Size == 4) {
            return numeric_cast<int32_t>(GetValue<uint32_t>(prop));
        }
    }

    throw PropertiesException("Invalid property for get as int", prop->GetName());
}

auto Properties::GetPlainDataValueAsAny(ptr<const Property> prop) const -> any_t
{
    FO_VERIFY_AND_THROW(prop->IsPlainData(), "Property is not plain data");

    const auto& base_type {prop->IsBaseTypeSimpleStruct() ? prop->GetStructFirstType() : prop->GetBaseType()};

    if (base_type.IsFixedType || base_type.IsEntityProto) {
        return any_t {string(GetValue<hstring>(prop).as_str())};
    }
    else if (base_type.IsEnum) {
        if (base_type.Size == 1) {
            if (base_type.EnumUnderlyingType->IsSignedInt) {
                return any_t {strex("{}", GetValue<int8_t>(prop))};
            }
            else {
                return any_t {strex("{}", GetValue<uint8_t>(prop))};
            }
        }
        if (base_type.Size == 2) {
            if (base_type.EnumUnderlyingType->IsSignedInt) {
                return any_t {strex("{}", GetValue<int16_t>(prop))};
            }
            else {
                return any_t {strex("{}", GetValue<uint16_t>(prop))};
            }
        }
        if (base_type.Size == 4) {
            if (base_type.EnumUnderlyingType->IsSignedInt) {
                return any_t {strex("{}", GetValue<int32_t>(prop))};
            }
            else {
                return any_t {strex("{}", GetValue<uint32_t>(prop))};
            }
        }
    }
    else if (base_type.IsBool) {
        return any_t {strex("{}", GetValue<bool>(prop))};
    }
    else if (base_type.IsFloat) {
        if (base_type.IsSingleFloat) {
            return any_t {strex("{}", GetValue<float32_t>(prop))};
        }
        if (base_type.IsDoubleFloat) {
            return any_t {strex("{}", GetValue<float64_t>(prop))};
        }
    }
    else if (base_type.IsInt && base_type.IsSignedInt) {
        if (base_type.Size == 1) {
            return any_t {strex("{}", GetValue<int8_t>(prop))};
        }
        if (base_type.Size == 2) {
            return any_t {strex("{}", GetValue<int16_t>(prop))};
        }
        if (base_type.Size == 4) {
            return any_t {strex("{}", GetValue<int32_t>(prop))};
        }
        if (base_type.Size == 8) {
            return any_t {strex("{}", GetValue<int64_t>(prop))};
        }
    }
    else if (base_type.IsInt && !base_type.IsSignedInt) {
        if (base_type.Size == 1) {
            return any_t {strex("{}", GetValue<uint8_t>(prop))};
        }
        if (base_type.Size == 2) {
            return any_t {strex("{}", GetValue<uint16_t>(prop))};
        }
        if (base_type.Size == 4) {
            return any_t {strex("{}", GetValue<uint32_t>(prop))};
        }
    }

    throw PropertiesException("Invalid property for get as any", prop->GetName());
}

void Properties::SetPlainDataValueAsInt(ptr<const Property> prop, int32_t value)
{
    FO_VERIFY_AND_THROW(prop->IsPlainData(), "Property is not plain data");

    const auto& base_type {prop->IsBaseTypeSimpleStruct() ? prop->GetStructFirstType() : prop->GetBaseType()};

    if (base_type.IsEnum) {
        if (base_type.Size == 1) {
            if (base_type.EnumUnderlyingType->IsSignedInt) {
                SetValue<int8_t>(prop, numeric_cast<int8_t>(value));
            }
            else {
                SetValue<uint8_t>(prop, numeric_cast<uint8_t>(value));
            }
        }
        else if (base_type.Size == 2) {
            if (base_type.EnumUnderlyingType->IsSignedInt) {
                SetValue<int16_t>(prop, numeric_cast<int16_t>(value));
            }
            else {
                SetValue<uint16_t>(prop, numeric_cast<uint16_t>(value));
            }
        }
        else if (base_type.Size == 4) {
            if (base_type.EnumUnderlyingType->IsSignedInt) {
                SetValue<int32_t>(prop, value);
            }
            else {
                SetValue<uint32_t>(prop, numeric_cast<uint32_t>(value));
            }
        }
    }
    else if (base_type.IsBool) {
        SetValue<bool>(prop, value != 0);
    }
    else if (base_type.IsFloat) {
        if (base_type.IsSingleFloat) {
            SetValue<float32_t>(prop, numeric_cast<float32_t>(value));
        }
        else if (base_type.IsDoubleFloat) {
            SetValue<float64_t>(prop, numeric_cast<float64_t>(value));
        }
    }
    else if (base_type.IsInt && base_type.IsSignedInt) {
        if (base_type.Size == 1) {
            SetValue<int8_t>(prop, numeric_cast<int8_t>(value));
        }
        else if (base_type.Size == 2) {
            SetValue<int16_t>(prop, numeric_cast<int16_t>(value));
        }
        else if (base_type.Size == 4) {
            SetValue<int32_t>(prop, value);
        }
        else if (base_type.Size == 8) {
            SetValue<int64_t>(prop, numeric_cast<int64_t>(value));
        }
    }
    else if (base_type.IsInt && !base_type.IsSignedInt) {
        if (base_type.Size == 1) {
            SetValue<uint8_t>(prop, numeric_cast<uint8_t>(value));
        }
        else if (base_type.Size == 2) {
            SetValue<uint16_t>(prop, numeric_cast<uint16_t>(value));
        }
        else if (base_type.Size == 4) {
            SetValue<uint32_t>(prop, numeric_cast<uint32_t>(value));
        }
    }
    else {
        throw PropertiesException("Invalid property for set as int", prop->GetName());
    }
}

void Properties::SetPlainDataValueAsAny(ptr<const Property> prop, const any_t& value)
{
    FO_VERIFY_AND_THROW(prop->IsPlainData(), "Property is not plain data");

    const auto& base_type {prop->IsBaseTypeSimpleStruct() ? prop->GetStructFirstType() : prop->GetBaseType()};

    if (base_type.IsFixedType || base_type.IsEntityProto) {
        SetValue<hstring>(prop, _registrar->GetHashResolver()->to_hashed_string(value));
    }
    else if (base_type.IsEnum) {
        int64_t enum_value {ResolveAnyEnumValue(value, base_type, *_registrar->GetNameResolver())};

        if (base_type.Size == 1) {
            if (base_type.EnumUnderlyingType->IsSignedInt) {
                SetValue<int8_t>(prop, numeric_cast<int8_t>(enum_value));
            }
            else {
                SetValue<uint8_t>(prop, numeric_cast<uint8_t>(enum_value));
            }
        }
        else if (base_type.Size == 2) {
            if (base_type.EnumUnderlyingType->IsSignedInt) {
                SetValue<int16_t>(prop, numeric_cast<int16_t>(enum_value));
            }
            else {
                SetValue<uint16_t>(prop, numeric_cast<uint16_t>(enum_value));
            }
        }
        else if (base_type.Size == 4) {
            if (base_type.EnumUnderlyingType->IsSignedInt) {
                SetValue<int32_t>(prop, numeric_cast<int32_t>(enum_value));
            }
            else {
                SetValue<uint32_t>(prop, numeric_cast<uint32_t>(enum_value));
            }
        }
    }
    else if (base_type.IsBool) {
        SetValue<bool>(prop, strvex(value).to_bool());
    }
    else if (base_type.IsFloat) {
        strvex str_value {strvex(value)};

        FO_VERIFY_AND_THROW(str_value.is_number(), "Invalid float property value", prop->GetName(), value);

        if (base_type.IsSingleFloat) {
            SetValue<float32_t>(prop, str_value.to_float32());
        }
        else if (base_type.IsDoubleFloat) {
            SetValue<float64_t>(prop, str_value.to_float64());
        }
    }
    else if (base_type.IsInt && base_type.IsSignedInt) {
        if (base_type.Size == 1) {
            SetValue<int8_t>(prop, numeric_cast<int8_t>(strex(value).to_int32()));
        }
        else if (base_type.Size == 2) {
            SetValue<int16_t>(prop, numeric_cast<int16_t>(strex(value).to_int32()));
        }
        else if (base_type.Size == 4) {
            SetValue<int32_t>(prop, numeric_cast<int32_t>(strex(value).to_int32()));
        }
        else if (base_type.Size == 8) {
            SetValue<int64_t>(prop, numeric_cast<int64_t>(strex(value).to_int64()));
        }
    }
    else if (base_type.IsInt && !base_type.IsSignedInt) {
        if (base_type.Size == 1) {
            SetValue<uint8_t>(prop, numeric_cast<uint8_t>(strex(value).to_int32()));
        }
        else if (base_type.Size == 2) {
            SetValue<uint16_t>(prop, numeric_cast<uint16_t>(strex(value).to_int32()));
        }
        else if (base_type.Size == 4) {
            SetValue<uint32_t>(prop, numeric_cast<uint32_t>(strex(value).to_int32()));
        }
    }
    else {
        throw PropertiesException("Invalid property for set as any", prop->GetName());
    }
}

auto Properties::GetValueAsInt(int32_t property_index) const -> int32_t
{
    auto prop {_registrar->GetPropertyByIndex(property_index)};

    if (!prop) {
        throw PropertiesException("Property not found", property_index);
    }

    if (!prop->IsPlainData()) {
        throw PropertiesException("Can't retreive integer value from non plain data property", prop->GetName());
    }
    if (prop->IsDisabled()) {
        throw PropertiesException("Can't retreive integer value from disabled property", prop->GetName());
    }

    return GetPlainDataValueAsInt(prop);
}

auto Properties::GetValueAsAny(int32_t property_index) const -> any_t
{
    auto prop {_registrar->GetPropertyByIndex(property_index)};

    if (!prop) {
        throw PropertiesException("Property not found", property_index);
    }

    if (!prop->IsPlainData()) {
        throw PropertiesException("Can't retreive integer value from non plain data property", prop->GetName());
    }
    if (prop->IsDisabled()) {
        throw PropertiesException("Can't retreive integer value from disabled property", prop->GetName());
    }

    return GetPlainDataValueAsAny(prop);
}

void Properties::SetValueAsInt(int32_t property_index, int32_t value)
{
    auto prop {_registrar->GetPropertyByIndex(property_index)};

    if (!prop) {
        throw PropertiesException("Property not found", property_index);
    }

    if (!prop->IsPlainData()) {
        throw PropertiesException("Can't set integer value to non plain data property", prop->GetName());
    }
    if (prop->IsDisabled()) {
        throw PropertiesException("Can't set integer value to disabled property", prop->GetName());
    }

    SetPlainDataValueAsInt(prop, value);
}

void Properties::SetValueAsAny(int32_t property_index, const any_t& value)
{
    auto prop {_registrar->GetPropertyByIndex(property_index)};

    if (!prop) {
        throw PropertiesException("Property not found", property_index);
    }

    if (!prop->IsPlainData()) {
        throw PropertiesException("Can't set any value to non plain data property", prop->GetName());
    }
    if (prop->IsDisabled()) {
        throw PropertiesException("Can't set any value to disabled property", prop->GetName());
    }

    SetPlainDataValueAsAny(prop, value);
}

void Properties::SetValueAsIntProps(int32_t property_index, int32_t value)
{
    auto prop {_registrar->GetPropertyByIndex(property_index)};

    if (!prop) {
        throw PropertiesException("Property not found", property_index);
    }

    if (!prop->IsPlainData()) {
        throw PropertiesException("Can't set integer value to non plain data property", prop->GetName());
    }
    if (prop->IsDisabled()) {
        throw PropertiesException("Can't set integer value to disabled property", prop->GetName());
    }
    if (prop->IsVirtual()) {
        throw PropertiesException("Can't set integer value to virtual property", prop->GetName());
    }
    if (!prop->IsMutable()) {
        throw PropertiesException("Can't set integer value to non mutable property", prop->GetName());
    }

    const auto& base_type {prop->IsBaseTypeSimpleStruct() ? prop->GetStructFirstType() : prop->GetBaseType()};

    if (base_type.IsHashedString) {
        SetValue<hstring>(prop, ResolveHash(std::bit_cast<hstring::hash_t>(numeric_cast<int64_t>(value))));
    }
    else if (base_type.IsEnum) {
        if (base_type.Size == 1) {
            if (base_type.EnumUnderlyingType->IsSignedInt) {
                SetValue<int8_t>(prop, numeric_cast<int8_t>(value));
            }
            else {
                SetValue<uint8_t>(prop, numeric_cast<uint8_t>(value));
            }
        }
        else if (base_type.Size == 2) {
            if (base_type.EnumUnderlyingType->IsSignedInt) {
                SetValue<int16_t>(prop, numeric_cast<int16_t>(value));
            }
            else {
                SetValue<uint16_t>(prop, numeric_cast<uint16_t>(value));
            }
        }
        else if (base_type.Size == 4) {
            if (base_type.EnumUnderlyingType->IsSignedInt) {
                SetValue<int32_t>(prop, numeric_cast<int32_t>(value));
            }
            else {
                SetValue<uint32_t>(prop, numeric_cast<uint32_t>(value));
            }
        }
    }
    else if (base_type.IsBool) {
        SetValue<bool>(prop, value != 0);
    }
    else if (base_type.IsFloat) {
        if (base_type.IsSingleFloat) {
            SetValue<float32_t>(prop, numeric_cast<float32_t>(value));
        }
        else if (base_type.IsDoubleFloat) {
            SetValue<float64_t>(prop, numeric_cast<float64_t>(value));
        }
    }
    else if (base_type.IsInt && base_type.IsSignedInt) {
        if (base_type.Size == 1) {
            SetValue<int8_t>(prop, numeric_cast<int8_t>(value));
        }
        else if (base_type.Size == 2) {
            SetValue<int16_t>(prop, numeric_cast<int16_t>(value));
        }
        else if (base_type.Size == 4) {
            SetValue<int32_t>(prop, value);
        }
        else if (base_type.Size == 8) {
            SetValue<int64_t>(prop, numeric_cast<int64_t>(value));
        }
    }
    else if (base_type.IsInt && !base_type.IsSignedInt) {
        if (base_type.Size == 1) {
            SetValue<uint8_t>(prop, numeric_cast<uint8_t>(value));
        }
        else if (base_type.Size == 2) {
            SetValue<uint16_t>(prop, numeric_cast<uint16_t>(value));
        }
        else if (base_type.Size == 4) {
            SetValue<uint32_t>(prop, numeric_cast<uint32_t>(value));
        }
    }
    else {
        throw PropertiesException("Invalid property for set as int32 props", prop->GetName());
    }
}

void Properties::SetValueAsAnyProps(int32_t property_index, const any_t& value)
{
    auto prop {_registrar->GetPropertyByIndex(property_index)};

    if (!prop) {
        throw PropertiesException("Property not found", property_index);
    }
    if (prop->IsDisabled()) {
        throw PropertiesException("Can't set value to disabled property", prop->GetName());
    }
    if (prop->IsVirtual()) {
        throw PropertiesException("Can't set value to virtual property", prop->GetName());
    }
    if (!prop->IsMutable()) {
        throw PropertiesException("Can't set value to non mutable property", prop->GetName());
    }

    ApplyPropertyFromText(prop, value);
}

auto Properties::ResolveHash(hstring::hash_t h) const -> hstring
{
    return _registrar->_hashResolver->resolve_hash(h);
}

auto Properties::ResolveHash(hstring::hash_t h, nptr<bool> failed) const noexcept -> hstring
{
    return _registrar->_hashResolver->resolve_hash(h, failed);
}

void Properties::SetValue(ptr<const Property> prop, PropertyRawData& prop_data)
{
    FO_VERIFY_AND_THROW(prop.get(), "Property pointer is null");
    FO_VERIFY_AND_THROW(!prop->IsDisabled(), "Property is disabled");
    ValidateAndClampRawData(prop, {prop_data.GetPtrAs<uint8_t>().get(), prop_data.GetSize()});

    if (prop->IsVirtual() && prop->_setters.empty()) {
        throw PropertiesException("Setter not set");
    }

    if (!prop->IsVirtual()) {
        if (IsRawDataEqual(prop, {prop_data.GetPtrAs<uint8_t>().get(), prop_data.GetSize()})) {
            return;
        }
    }

    if (!prop->_setters.empty()) {
        for (auto& setter : prop->_setters) {
            setter(_entity, prop, prop_data);
        }
    }

    if (!prop->IsVirtual()) {
        if (!prop->_setters.empty()) {
            // Setters can rewrite the raw payload, so the mutated data must be validated and clamped again
            ValidateAndClampRawData(prop, {prop_data.GetPtrAs<uint8_t>().get(), prop_data.GetSize()});
        }

        SetRawData(prop, {prop_data.GetPtrAs<uint8_t>().get(), prop_data.GetSize()});

        if (!prop->_postSetters.empty()) {
            for (auto& setter : prop->_postSetters) {
                setter(_entity, prop);
            }
        }
    }
}

void Properties::ValidateAndClampRawData(ptr<const Property> prop, span<uint8_t> raw_data)
{
    ValidateFiniteRawData(prop, raw_data);

    // Clamping runs before the incoming value is compared with the stored one, so a write that the
    // declared range swallows entirely does not look like a change to setters and post-setters
    prop->ClampRawDataToValueRange(raw_data);
}

void Properties::ValidateFiniteRawData(ptr<const Property> prop, span<const uint8_t> raw_data)
{
    if (raw_data.empty()) {
        return;
    }
    if (!prop->_containsFloat) {
        return;
    }

    const BaseTypeDesc& base_type {prop->GetBaseType()};

    if (prop->IsPlainData()) {
        ValidateFiniteRawBaseTypeValue(prop->GetName(), base_type, raw_data);
    }
    else if (prop->IsArray() && !prop->IsArrayOfString() && !base_type.IsRefType) {
        FO_VERIFY_AND_THROW(base_type.Size != 0, "Float array property has zero-sized base type", prop->GetName(), base_type.Name);
        FO_VERIFY_AND_THROW(raw_data.size() % base_type.Size == 0, "Float array property raw data size is not aligned to base type", prop->GetName(), raw_data.size(), base_type.Size);

        for (size_t data_pos {0}; data_pos < raw_data.size(); data_pos += base_type.Size) {
            ValidateFiniteRawBaseTypeValue(prop->GetName(), base_type, raw_data.subspan(data_pos, base_type.Size));
        }
    }
    else if (prop->IsDict() && !prop->IsVirtual()) {
        auto registrar {prop->GetRegistrar()};
        (void)PropertiesSerializer::SavePropertyToValue(prop, raw_data, *registrar->GetHashResolver(), *registrar->GetNameResolver());
    }
}

PropertyRegistrar::PropertyRegistrar(string_view type_name, EngineSideKind side, ptr<hash_resolver> hashes, ptr<NameResolver> name_resolver) :
    _typeName {hashes->to_hashed_string(type_name)},
    _typeNamePlural {hashes->to_hashed_string(strex("{}s", type_name))},
    _side {side},
    _propMigrationRuleName {hashes->to_hashed_string("Property")},
    _hashResolver {hashes},
    _nameResolver {name_resolver}
{
    // Add None entry
    _registeredProperties.emplace_back();
}

PropertyRegistrar::~PropertyRegistrar()
{
}

auto PropertyRegistrar::GetPropertyByIndexUnsafe(size_t property_index) const noexcept -> ptr<const Property>
{
    auto prop {_registeredProperties[property_index].as_nptr()};
    FO_STRONG_ASSERT(prop, "Property at index is null");
    return prop;
}

auto PropertyRegistrar::GetPropertyByIndex(int32_t property_index) const noexcept -> nptr<const Property>
{
    // Skip None entry
    if (property_index >= 1 && static_cast<size_t>(property_index) < _registeredProperties.size()) {
        auto prop {_registeredProperties[numeric_cast<size_t>(property_index)].as_nptr()};
        FO_STRONG_ASSERT(prop, "Property at index is null");
        return prop;
    }

    return nullptr;
}

auto PropertyRegistrar::FindProperty(string_view property_name) const -> nptr<const Property>
{
    if (auto it {_registeredPropertiesLookup.find(property_name)}; it != _registeredPropertiesLookup.end()) {
        return it->second;
    }

    return nullptr;
}

auto PropertyRegistrar::FindPersistedProperty(string_view property_name) const -> nptr<const Property>
{
    hstring hkey {_hashResolver->to_hashed_string(property_name)};

    if (auto rule {_nameResolver->CheckMigrationRule(_propMigrationRuleName, _typeName, hkey)}; rule.has_value()) {
        return FindProperty(rule.value().as_str());
    }

    return FindProperty(property_name);
}

auto PropertyRegistrar::GetPropertyGroups() const noexcept -> map<string, vector<ptr<const Property>>>
{
    map<string, vector<ptr<const Property>>> result {};

    for (const auto& [group_name, properties] : _propertyGroups) {
        vector<ptr<const Property>> group_properties {};
        group_properties.reserve(properties.size());

        for (const auto& prop : properties | std::views::keys) {
            group_properties.emplace_back(prop);
        }

        result.emplace(group_name, std::move(group_properties));
    }

    return result;
}

auto PropertyRegistrar::RegisterProperty(const span<const string_view>& tokens) -> ptr<const Property>
{
    FO_VERIFY_AND_THROW(tokens.size() >= 3, "Property declaration is missing scope, type or name tokens", _typeName, tokens.size());

    auto prop {safe_alloc::make_unique<Property>(this)};

    prop->_isCommon = tokens[0] == "Common";
    prop->_isServerOnly = tokens[0] == "Server";
    prop->_isClientOnly = tokens[0] == "Client";
    FO_VERIFY_AND_THROW(static_cast<int32_t>(prop->_isCommon) + static_cast<int32_t>(prop->_isServerOnly) + static_cast<int32_t>(prop->_isClientOnly) == 1, "Property declaration has an invalid scope token", _typeName, tokens[2], tokens[0]);

    auto type {_nameResolver->ResolveComplexType(tokens[1])};
    FO_VERIFY_AND_THROW(!type.IsMutable, "Property declaration uses a mutable type wrapper where property mutability must be declared by a tag", _typeName, tokens[2], tokens[1]);
    FO_VERIFY_AND_THROW(!type.BaseType.IsEntity || type.BaseType.IsFixedType || type.BaseType.IsEntityProto, "Property declaration uses an unsupported entity base type", _typeName, tokens[2], tokens[1], type.BaseType.Name);
    FO_VERIFY_AND_THROW(type.Kind != ComplexTypeKind::Callback, "Property type cannot be a callback", prop->GetName(), tokens[1], type.Kind);

    if (type.Kind == ComplexTypeKind::Dict || type.Kind == ComplexTypeKind::DictOfArray) {
        FO_VERIFY_AND_THROW(type.KeyType.has_value(), "Dictionary property declaration has no key type", _typeName, tokens[2], tokens[1]);
        FO_VERIFY_AND_THROW(!type.KeyType->IsEntity, "Dictionary property declaration uses an entity type as a key", _typeName, tokens[2], tokens[1], type.KeyType->Name);

        prop->_isDict = true;
        prop->_dictKeyType = type.KeyType.value();
        prop->_isDictKeyHash = type.KeyType->IsHashedString;
        prop->_isDictKeyEnum = type.KeyType->IsEnum;
        prop->_isDictKeyString = type.KeyType->IsString;

        if (type.Kind == ComplexTypeKind::DictOfArray) {
            prop->_baseType = type.BaseType;
            prop->_isDictOfArray = true;
            prop->_isDictOfArrayOfString = type.BaseType.IsString;
            prop->_viewTypeName = type.KeyType->Name + "=>" + type.BaseType.Name + "[]";
        }
        else {
            prop->_baseType = type.BaseType;
            prop->_isDictOfString = type.BaseType.IsString;
            prop->_viewTypeName = type.KeyType->Name + "=>" + type.BaseType.Name;
        }
    }
    else if (type.Kind == ComplexTypeKind::Array) {
        prop->_isArray = true;
        prop->_baseType = type.BaseType;
        prop->_isArrayOfString = type.BaseType.IsString;
        prop->_viewTypeName = type.BaseType.Name + "[]";
    }
    else {
        prop->_baseType = type.BaseType;
        prop->_viewTypeName = type.BaseType.Name;

        if (type.BaseType.IsString) {
            prop->_isString = true;
        }
        else if (!type.BaseType.IsRefType) {
            prop->_isPlainData = true;
        }
    }

    // Cached once so per-write finite validation does not re-walk the type tree
    prop->_containsFloat = BaseTypeContainsFloat(prop->_baseType) || (prop->_isDict && BaseTypeContainsFloat(prop->_dictKeyType));

    // Raw data alignment (see the layout contract in Properties.h): the strictest alignment used
    // inside the property raw data, so an aligned blob start keeps every interior item aligned
    if (prop->_isPlainData) {
        FO_VERIFY_AND_THROW(prop->_baseType.Size != 0, "Property base type has no size", _typeName, prop->GetName(), prop->_viewTypeName);
        prop->_dataAlignment = alignment_for_size(prop->_baseType.Size);
    }
    else if (prop->_isArray) {
        if (prop->_isArrayOfString) {
            prop->_dataAlignment = sizeof(uint32_t);
        }
        else if (prop->_baseType.IsRefType) {
            prop->_dataAlignment = MAX_SERIALIZED_ALIGNMENT;
        }
        else {
            FO_VERIFY_AND_THROW(prop->_baseType.Size != 0, "Property base type has no size", _typeName, prop->GetName(), prop->_viewTypeName);
            prop->_dataAlignment = alignment_for_size(prop->_baseType.Size);
        }
    }
    else if (prop->_isDict) {
        size_t key_alignment {prop->_isDictKeyString ? sizeof(uint32_t) : alignment_for_size(prop->_dictKeyType.Size)};
        FO_VERIFY_AND_THROW(prop->_isDictKeyString || prop->_dictKeyType.Size != 0, "Dictionary property key type has no size", _typeName, prop->GetName(), prop->_viewTypeName);

        size_t value_alignment {};

        if (prop->_baseType.IsRefType) {
            value_alignment = MAX_SERIALIZED_ALIGNMENT;
        }
        else if (prop->_baseType.IsString) {
            value_alignment = sizeof(uint32_t);
        }
        else {
            FO_VERIFY_AND_THROW(prop->_baseType.Size != 0, "Dictionary property value type has no size", _typeName, prop->GetName(), prop->_viewTypeName);
            value_alignment = alignment_for_size(prop->_baseType.Size);
        }

        if (prop->_isDictOfArray) {
            value_alignment = std::max(value_alignment, sizeof(uint32_t));
        }

        prop->_dataAlignment = std::max(key_alignment, value_alignment);
    }
    else if (prop->_baseType.IsRefType) {
        prop->_dataAlignment = MAX_SERIALIZED_ALIGNMENT;
    }

    prop->_propName = tokens[2];
    hstring h {_hashResolver->to_hashed_string(prop->_propName)};
    ignore_unused(h);

    if (auto dot_pos {prop->_propName.find('.')}; dot_pos != string::npos) {
        prop->_componentName = prop->_propName.substr(0, dot_pos);
        prop->_propNameWithoutComponent = prop->_propName.substr(dot_pos + 1);
        FO_VERIFY_AND_THROW(!prop->_componentName.empty(), "Property component-qualified name has an empty component part", _typeName, prop->_propName);
        FO_VERIFY_AND_THROW(!prop->_propNameWithoutComponent.empty(), "Property component-qualified name has an empty property part", _typeName, prop->_propName);
    }
    else {
        prop->_propNameWithoutComponent = prop->_propName;
    }

    bool is_component_marker {false};
    vector<pair<string_view, int32_t>> pending_groups {};

    auto apply_value_limit {[&prop, this](string_view tag_name, string_view value_text, bool is_min) {
        FO_VERIFY_AND_THROW(!prop->IsBaseTypeEnum(), "Property range tag can not be applied to an enum property", _typeName, prop->GetName(), prop->_viewTypeName, tag_name);
        FO_VERIFY_AND_THROW(prop->IsBaseTypeInt() || prop->IsBaseTypeFloat(), "Property range tag can only be applied to numeric properties", _typeName, prop->GetName(), prop->_viewTypeName, tag_name);
        FO_VERIFY_AND_THROW(prop->_isPlainData || prop->_isArray, "Property range tag can only be applied to plain or array properties", _typeName, prop->GetName(), prop->_viewTypeName, tag_name);

        if (prop->IsBaseTypeInt()) {
            FO_VERIFY_AND_THROW(value_text.find('.') == string_view::npos, "Property range tag on an integer property must use an integer literal", _typeName, prop->GetName(), prop->_viewTypeName, tag_name, value_text);

            int64_t value {strvex(value_text).to_int64()};
            auto [type_min_value, type_max_value] {GetBaseTypeIntRange(prop->_baseType)};
            FO_VERIFY_AND_THROW(value >= type_min_value && value <= type_max_value, "Property range tag value does not fit the property base type", _typeName, prop->GetName(), prop->_viewTypeName, tag_name, value, type_min_value, type_max_value);

            if (is_min) {
                prop->_minValueInt = value;
            }
            else {
                prop->_maxValueInt = value;
            }
        }
        else {
            float64_t value {strvex(value_text).to_float64()};
            float64_t type_limit_value {prop->_baseType.IsSingleFloat ? static_cast<float64_t>(std::numeric_limits<float32_t>::max()) : std::numeric_limits<float64_t>::max()};
            FO_VERIFY_AND_THROW(std::isfinite(value), "Property range tag value must be finite", _typeName, prop->GetName(), prop->_viewTypeName, tag_name, value_text);
            FO_VERIFY_AND_THROW(value >= -type_limit_value && value <= type_limit_value, "Property range tag value does not fit the property base type", _typeName, prop->GetName(), prop->_viewTypeName, tag_name, value, type_limit_value);

            if (is_min) {
                prop->_minValueFloat = value;
            }
            else {
                prop->_maxValueFloat = value;
            }
        }

        if (is_min) {
            prop->_checkMinValue = true;
        }
        else {
            prop->_checkMaxValue = true;
        }
    }};

    for (size_t i {3}; i < tokens.size(); i++) {
        if (tokens[i] == "Group") {
            FO_VERIFY_AND_THROW(i + 2 < tokens.size() && tokens[i + 1] == "=", "Property Group tag must be followed by '=' and a group name", prop->GetName(), i, tokens.size(), i + 1 < tokens.size() ? tokens[i + 1] : string_view {});

            auto group {tokens[i + 2]};
            int32_t priority {0};

            if (i + 4 < tokens.size() && tokens[i + 3] == "^") {
                priority = strex(tokens[i + 4]).to_int32();
                i += 2;
            }

            pending_groups.emplace_back(group, priority);

            i += 2;
        }
        else if (tokens[i] == "Mutable") {
            FO_VERIFY_AND_THROW(!prop->_isMutable, "Property declaration contains duplicate Mutable tag", _typeName, prop->GetName(), i);
            prop->_isMutable = true;
        }
        else if (tokens[i] == "CoreProperty") {
            FO_VERIFY_AND_THROW(!prop->_isCoreProperty, "Property declaration contains duplicate CoreProperty tag", _typeName, prop->GetName(), i);
            prop->_isCoreProperty = true;
        }
        else if (tokens[i] == "Component") {
            FO_VERIFY_AND_THROW(!prop->_isComponentItself, "Property declaration contains duplicate Component tag", _typeName, prop->GetName(), i);
            prop->_isComponentItself = true;
            is_component_marker = true;
        }
        else if (tokens[i] == "Persistent") {
            FO_VERIFY_AND_THROW(!prop->_isPersistent, "Property declaration contains duplicate Persistent tag", _typeName, prop->GetName(), i);
            prop->_isPersistent = true;
        }
        else if (tokens[i] == "NoDataBase") {
            FO_VERIFY_AND_THROW(!prop->_isNoDataBase, "Property declaration contains duplicate NoDataBase tag", _typeName, prop->GetName(), i);
            prop->_isNoDataBase = true;
        }
        else if (tokens[i] == "NoPostSetter") {
            FO_VERIFY_AND_THROW(!prop->_isNoPostSetter, "Property declaration contains duplicate NoPostSetter tag", _typeName, prop->GetName(), i);
            prop->_isNoPostSetter = true;
        }
        else if (tokens[i] == "Virtual") {
            FO_VERIFY_AND_THROW(!prop->_isVirtual, "Property declaration contains duplicate Virtual tag", _typeName, prop->GetName(), i);
            prop->_isVirtual = true;
        }
        else if (tokens[i] == "OwnerSync") {
            FO_VERIFY_AND_THROW(!prop->_isOwnerSync, "Property declaration contains duplicate OwnerSync tag", _typeName, prop->GetName(), i);
            prop->_isOwnerSync = true;
        }
        else if (tokens[i] == "PublicSync") {
            FO_VERIFY_AND_THROW(!prop->_isPublicSync, "Property declaration contains duplicate PublicSync tag", _typeName, prop->GetName(), i);
            prop->_isPublicSync = true;
        }
        else if (tokens[i] == "InventoryData") {
            FO_VERIFY_AND_THROW(!prop->_isInventoryData, "Property declaration contains duplicate InventoryData tag", _typeName, prop->GetName(), i);
            prop->_isInventoryData = true;
        }
        else if (tokens[i] == "NoSync") {
            FO_VERIFY_AND_THROW(!prop->_isNoSync, "Property declaration contains duplicate NoSync tag", _typeName, prop->GetName(), i);
            prop->_isNoSync = true;
        }
        else if (tokens[i] == "ModifiableByClient") {
            FO_VERIFY_AND_THROW(!prop->_isModifiableByClient, "Property declaration contains duplicate ModifiableByClient tag", _typeName, prop->GetName(), i);
            prop->_isModifiableByClient = true;
        }
        else if (tokens[i] == "ModifiableByAnyClient") {
            FO_VERIFY_AND_THROW(!prop->_isModifiableByAnyClient, "Property declaration contains duplicate ModifiableByAnyClient tag", _typeName, prop->GetName(), i);
            prop->_isModifiableByAnyClient = true;
        }
        else if (tokens[i] == "Historical") {
            FO_VERIFY_AND_THROW(!prop->_isHistorical, "Property declaration contains duplicate Historical tag", _typeName, prop->GetName(), i);
            prop->_isHistorical = true;
        }
        else if (tokens[i] == "Resource") {
            FO_VERIFY_AND_THROW(prop->IsBaseTypeHash(), "Property Resource tag can only be applied to hash-backed properties", _typeName, prop->GetName(), prop->_viewTypeName);
            FO_VERIFY_AND_THROW(!prop->_isResourceHash, "Property declaration contains duplicate Resource tag", _typeName, prop->GetName(), i);
            prop->_isResourceHash = true;
        }
        else if (tokens[i] == "ScriptFuncType") {
            FO_VERIFY_AND_THROW(i + 2 < tokens.size() && tokens[i + 1] == "=", "Property ScriptFuncType tag must be followed by '=' and a function type", prop->GetName(), i, tokens.size(), i + 1 < tokens.size() ? tokens[i + 1] : string_view {});
            FO_VERIFY_AND_THROW(prop->IsBaseTypeHash(), "Property ScriptFuncType tag can only be applied to hash-backed properties", _typeName, prop->GetName(), prop->_viewTypeName);
            prop->_scriptFuncType = tokens[i + 2];
            i += 2;
        }
        else if (tokens[i] == "Max") {
            FO_VERIFY_AND_THROW(i + 2 < tokens.size() && tokens[i + 1] == "=", "Property Max tag must be followed by '=' and a value", prop->GetName(), i, tokens.size(), i + 1 < tokens.size() ? tokens[i + 1] : string_view {});
            FO_VERIFY_AND_THROW(!prop->_checkMaxValue, "Property declaration contains duplicate Max tag", _typeName, prop->GetName(), i);

            size_t value_index {i + 2};
            apply_value_limit(tokens[i], ReadNumericTagValue(tokens, value_index), false);
            i = value_index - 1;
        }
        else if (tokens[i] == "Min") {
            FO_VERIFY_AND_THROW(i + 2 < tokens.size() && tokens[i + 1] == "=", "Property Min tag must be followed by '=' and a value", prop->GetName(), i, tokens.size(), i + 1 < tokens.size() ? tokens[i + 1] : string_view {});
            FO_VERIFY_AND_THROW(!prop->_checkMinValue, "Property declaration contains duplicate Min tag", _typeName, prop->GetName(), i);

            size_t value_index {i + 2};
            apply_value_limit(tokens[i], ReadNumericTagValue(tokens, value_index), true);
            i = value_index - 1;
        }
        else if (tokens[i] == "Quest") {
            FO_VERIFY_AND_THROW(i + 2 < tokens.size() && tokens[i + 1] == "=", "Property Quest tag must be followed by '=' and a quest identifier", prop->GetName(), i, tokens.size(), i + 1 < tokens.size() ? tokens[i + 1] : string_view {});
            i += 2;
        }
        else if (tokens[i] == "NullGetterForProto") {
            FO_VERIFY_AND_THROW(!prop->_isNullGetterForProto, "Property declaration contains duplicate NullGetterForProto tag", _typeName, prop->GetName(), i);
            prop->_isNullGetterForProto = true;
        }
        else if (tokens[i] == "Nullable") {
            FO_VERIFY_AND_THROW(!prop->_isNullable, "Property declaration contains duplicate Nullable tag", _typeName, prop->GetName(), i);
            prop->_isNullable = true;
        }
        else if (tokens[i] == "SharedProperty") {
            // For internal use, skip
        }
    }

    // An engine property may synchronize without Mutable: the engine writes it natively and scripts only read it
    prop->_isSynced = prop->_isCommon && (prop->_isMutable || prop->_isCoreProperty) && (prop->_isOwnerSync || prop->_isPublicSync);

    if (is_component_marker) {
        FO_VERIFY_AND_THROW(prop->_componentName.empty(), "Component marker property must not itself be component-qualified", _typeName, prop->GetName(), prop->_componentName);
        FO_VERIFY_AND_THROW(prop->IsBaseTypeBool(), "Component marker property must be backed by bool", _typeName, prop->GetName(), prop->_viewTypeName);
        FO_VERIFY_AND_THROW(prop->IsPlainData(), "Component marker property must be plain data", _typeName, prop->GetName(), prop->_viewTypeName);
    }

    FO_VERIFY_AND_THROW(!(prop->_isOwnerSync || prop->_isPublicSync || prop->_isNoSync) || prop->_isCommon, "Synchronized property is not marked as common");
    FO_VERIFY_AND_THROW(!(prop->_isOwnerSync || prop->_isPublicSync || prop->_isNoSync) || (prop->_isMutable || prop->_isCoreProperty), "Synchronized property must be mutable or core");
    FO_VERIFY_AND_THROW(!(prop->_isOwnerSync || prop->_isPublicSync || prop->_isNoSync) || !prop->_isVirtual, "Virtual property cannot be synchronized directly");
    FO_VERIFY_AND_THROW(!prop->_isNoSync || !(prop->_isOwnerSync || prop->_isPublicSync), "NoSync property also has network sync flags");
    FO_VERIFY_AND_THROW(!prop->_isOwnerSync || !(prop->_isNoSync || prop->_isPublicSync), "OwnerSync property has conflicting sync flags");
    FO_VERIFY_AND_THROW(!prop->_isPublicSync || !(prop->_isNoSync || prop->_isOwnerSync), "PublicSync property has conflicting sync flags");
    FO_VERIFY_AND_THROW(!prop->_isInventoryData || !(prop->_isNoSync || prop->_isOwnerSync || prop->_isPublicSync), "InventoryData property has conflicting sync flags", _typeName, prop->GetName());
    FO_VERIFY_AND_THROW(!(prop->_isMutable && prop->_isCommon && !prop->_isVirtual) || (prop->_isOwnerSync || prop->_isPublicSync || prop->_isNoSync || prop->_isInventoryData), "Mutable common property has no explicit sync mode");
    FO_VERIFY_AND_THROW(!prop->_isModifiableByClient || prop->_isSynced, "Client-modifiable property is not synchronized");
    FO_VERIFY_AND_THROW(!prop->_isModifiableByAnyClient || prop->_isPublicSync, "Any-client-modifiable property is not public synchronized");
    FO_VERIFY_AND_THROW(!(prop->_isModifiableByClient || prop->_isModifiableByAnyClient) || prop->_isMutable, "Client-modifiable property is not mutable");
    FO_VERIFY_AND_THROW(!prop->_isPersistent || (prop->_isMutable || prop->_isCoreProperty), "Persistent property must be mutable or core");
    FO_VERIFY_AND_THROW(!prop->_isNoDataBase || prop->_isPersistent, "NoDataBase property must be persistent");
    FO_VERIFY_AND_THROW(!prop->_isVirtual || !prop->_isSynced, "Virtual property cannot be synchronized");
    FO_VERIFY_AND_THROW(!prop->_isVirtual || !prop->_isPersistent, "Virtual property cannot be persistent");
    FO_VERIFY_AND_THROW(!prop->_isNullGetterForProto || prop->_isVirtual, "Null getter for proto is allowed only on virtual properties");
    FO_VERIFY_AND_THROW(!prop->_isPersistent || !prop->_isClientOnly, "Client-only property cannot be persistent");
    FO_VERIFY_AND_THROW(!prop->_isNullable || prop->IsBaseTypeProtoReference(), "Nullable property must reference a proto type");
    FO_VERIFY_AND_THROW(!(prop->_checkMinValue && prop->_checkMaxValue) || !prop->IsBaseTypeInt() || prop->_minValueInt <= prop->_maxValueInt, "Property Min value is greater than its Max value", _typeName, prop->GetName(), prop->_minValueInt, prop->_maxValueInt);
    FO_VERIFY_AND_THROW(!(prop->_checkMinValue && prop->_checkMaxValue) || !prop->IsBaseTypeFloat() || prop->_minValueFloat <= prop->_maxValueFloat, "Property Min value is greater than its Max value", _typeName, prop->GetName(), prop->_minValueFloat, prop->_maxValueFloat);

    if (prop->_isInventoryData) {
        FO_VERIFY_AND_THROW(_typeName.as_str() == "Item" && prop->_isCommon && prop->_isMutable && !prop->_isVirtual, "InventoryData requires a stored Common Mutable Item property", _typeName, prop->GetName());
        FO_VERIFY_AND_THROW(prop->IsPlainData() && (prop->IsBaseTypeInt() || prop->IsBaseTypeEnum() || prop->IsBaseTypeBool()), "InventoryData requires a scalar integer, boolean or enum", prop->GetName());
        FO_VERIFY_AND_THROW((!prop->_checkMinValue || prop->_minValueInt <= 0) && (!prop->_checkMaxValue || prop->_maxValueInt >= 0), "InventoryData value range must include zero", prop->GetName(), prop->_minValueInt, prop->_maxValueInt);

        if (prop->IsBaseTypeEnum()) {
            bool zero_missing {};
            (void)_nameResolver->ResolveEnumValueName(prop->GetBaseType().Name, 0, &zero_missing);
            FO_VERIFY_AND_THROW(!zero_missing, "InventoryData enum has no zero value", prop->GetName(), prop->GetBaseType().Name);
        }
    }

    auto reg_index {numeric_cast<uint16_t>(_registeredProperties.size())};

    // Disallow set or get accessors
    bool disabled {false};

    if (_side == EngineSideKind::ServerSide && prop->IsClientOnly()) {
        disabled = true;
    }
    if (_side == EngineSideKind::ClientSide && prop->IsServerOnly()) {
        disabled = true;
    }

    // PlainData property data offset — search for a free slot without mutating any member yet
    size_t prev_public_space_size {_publicPodDataSpace.size()};
    size_t prev_protected_space_size {_protectedPodDataSpace.size()};

    optional<size_t> pod_data_base_offset {};
    bool pod_is_public {false};
    bool pod_is_protected {false};
    size_t pod_fit_size {0};

    if (prop->IsPlainData() && !disabled && !prop->IsVirtual()) {
        bool is_public {prop->IsPublicSync()};
        bool is_protected {prop->IsOwnerSync()};
        auto& space {is_public ? _publicPodDataSpace : (is_protected ? _protectedPodDataSpace : _privatePodDataSpace)};

        size_t space_pos {0};

        while (true) {
            bool fail {false};

            for (size_t i {0}; i < prop->GetBaseSize(); i++) {
                if (space_pos + i >= space.size()) {
                    break;
                }
                if (space[space_pos + i]) {
                    fail = true;
                    break;
                }
            }

            if (!fail) {
                break;
            }

            space_pos += prop->GetBaseSize();
        }

        size_t fit_size {((space_pos + prop->GetBaseSize() + 7) / 8) * 8};

        // Validate the projected POD storage alignment on a local before the resize is committed below
        size_t projected_space_size {fit_size > space.size() ? fit_size : space.size()};
        size_t projected_whole_pod_size {_publicPodDataSpace.size() + _protectedPodDataSpace.size() + _privatePodDataSpace.size() - space.size() + projected_space_size};
        FO_VERIFY_AND_THROW((projected_whole_pod_size % 8) == 0, "Property POD storage size lost required 8-byte alignment after registering property", _typeName, prop->GetName(), projected_whole_pod_size);

        pod_data_base_offset = space_pos;
        pod_is_public = is_public;
        pod_is_protected = is_protected;
        pod_fit_size = fit_size;
    }

    // Complex property data index — read the slot index only, container growth is deferred to the tail
    optional<size_t> complex_data_index {};

    if (!prop->IsPlainData() && !disabled && !prop->IsVirtual()) {
        complex_data_index = _complexProperties.size();
    }

    // Other tokens (assigned onto the local property; registrar containers stay untouched until the tail)
    prop->_regIndex = reg_index;
    prop->_complexDataIndex = complex_data_index;
    prop->_podDataOffset = pod_data_base_offset;
    prop->_isDisabled = disabled;

    FO_VERIFY_AND_THROW(_registeredPropertiesLookup.count(prop->_propName) == 0, "Property name is already registered for this registrar", _typeName, prop->_propName, prop->_regIndex);

    // Commit tail: every step below mutates registrar state without throwing, so a throw from any
    // validation above leaves the registrar completely unchanged (strong exception safety)
    if (pod_data_base_offset.has_value()) {
        auto& space {pod_is_public ? _publicPodDataSpace : (pod_is_protected ? _protectedPodDataSpace : _privatePodDataSpace)};

        if (pod_fit_size > space.size()) {
            space.resize(pod_fit_size);
        }

        for (size_t i {0}; i < prop->GetBaseSize(); i++) {
            space[*pod_data_base_offset + i] = true;
        }

        _wholePodDataSize = _publicPodDataSpace.size() + _protectedPodDataSpace.size() + _privatePodDataSpace.size();
    }

    if (complex_data_index.has_value()) {
        _complexProperties.emplace_back(ptr<Property> {prop});

        if (prop->IsPublicSync()) {
            _publicComplexDataProps.emplace_back(reg_index);
            _publicComplexDataPropsLookup.emplace(reg_index);
            _publicProtectedComplexDataProps.emplace_back(reg_index);
            _publicProtectedComplexDataPropsLookup.emplace(reg_index);
        }
        else if (prop->IsOwnerSync()) {
            _protectedComplexDataProps.emplace_back(reg_index);
            _publicProtectedComplexDataProps.emplace_back(reg_index);
            _publicProtectedComplexDataPropsLookup.emplace(reg_index);
        }
    }

    // Fix plain data data offsets
    if (prop->_podDataOffset.has_value()) {
        if (prop->IsOwnerSync()) {
            *prop->_podDataOffset += _publicPodDataSpace.size();
        }
        else if (!prop->IsSynced()) {
            *prop->_podDataOffset += _publicPodDataSpace.size() + _protectedPodDataSpace.size();
        }
    }

    for (auto& other_prop_owner : _registeredProperties) {
        auto other_prop {other_prop_owner.as_nptr()};

        if (!other_prop) {
            continue;
        }

        if (!other_prop->_podDataOffset.has_value() || other_prop == prop.get()) {
            continue;
        }

        if (other_prop->IsOwnerSync()) {
            *other_prop->_podDataOffset -= prev_public_space_size;
            *other_prop->_podDataOffset += _publicPodDataSpace.size();
        }
        else if (!other_prop->IsSynced()) {
            *other_prop->_podDataOffset -= prev_public_space_size + prev_protected_space_size;
            *other_prop->_podDataOffset += _publicPodDataSpace.size() + _protectedPodDataSpace.size();
        }
    }

    for (auto& data_prop : _dataProperties) {
        if (data_prop.IsPlain) {
            FO_STRONG_ASSERT(data_prop.Prop->_podDataOffset.has_value(), "Plain data property has no pod data offset while finalizing registrar", data_prop.Prop->GetName(), _typeName);
            data_prop.DataIndex = numeric_cast<uint32_t>(*data_prop.Prop->_podDataOffset);
        }
    }

    _registeredPropertiesLookup.emplace(prop->_propName, ptr<const Property> {prop});

    if (!prop->IsDisabled() && !prop->IsVirtual()) {
        if (prop->IsPlainData()) {
            FO_STRONG_ASSERT(prop->_podDataOffset.has_value(), "Plain property has no pod data offset while finalizing registrar", prop->GetName(), _typeName);
            _dataProperties.emplace_back(DataPropertyEntry {.Prop = prop, .DataIndex = numeric_cast<uint32_t>(*prop->_podDataOffset), .DataSize = numeric_cast<uint16_t>(prop->GetBaseSize()), .IsPlain = true});
        }
        else {
            FO_STRONG_ASSERT(prop->_complexDataIndex.has_value(), "Complex property has no complex data index while finalizing registrar", prop->GetName(), _typeName);
            _dataProperties.emplace_back(DataPropertyEntry {.Prop = prop, .DataIndex = numeric_cast<uint32_t>(*prop->_complexDataIndex), .DataSize = 0, .IsPlain = false});
        }

        if (!prop->IsTemporary()) {
            _textProperties.emplace_back(ptr<Property> {prop});
        }

        if (prop->IsBaseTypeHash() || prop->IsBaseTypeProtoReference() || prop->IsDictKeyHash()) {
            _hashProperties.emplace_back(ptr<Property> {prop});
        }
    }

    if (is_component_marker) {
        _registeredComponents.emplace(prop->_propName, ptr<const Property> {prop});
    }

    for (const auto& [group, priority] : pending_groups) {
        if (auto it {_propertyGroups.find(group)}; it != _propertyGroups.end()) {
            it->second.emplace_back(pair {ptr<const Property> {prop}, priority});

            std::ranges::stable_sort(it->second, [](auto&& a, auto&& b) -> bool {
                return a.second < b.second; // Sort by priority
            });
        }
        else {
            _propertyGroups.emplace(group, vector<pair<ptr<const Property>, int32_t>> {pair {ptr<const Property> {prop}, priority}});
        }
    }

    if (prop->_isInventoryData) {
        _inventoryDataSize += prop->GetBaseSize();
        _inventoryProperties.emplace_back(ptr<const Property> {prop});
    }

    _registeredProperties.emplace_back(std::move(prop));
    return _registeredProperties.back();
}

FO_END_NAMESPACE
