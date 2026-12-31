// FOnline Engine
// SPDX-License-Identifier: MIT

#include "NativeScriptValues.h"

#if FO_NATIVE_SCRIPTING

#include "EngineBase.h"
#include "Entity.h"
#include "NativeScriptManifest.h"
#include "NativeScriptPropertyCodec.h"
#include "RemoteCall.h"

FO_BEGIN_NAMESPACE

class NativeScriptDataAccessor final : public DataAccessor
{
public:
    [[nodiscard]] auto GetBackendIndex() const noexcept -> int32_t override { return ScriptSystemBackend::NATIVE_BACKEND_INDEX; }
    [[nodiscard]] auto GetArraySize(ptr<void> data) const -> size_t override { return data.reinterpret_as<NativeScriptArrayData>()->Elements.size(); }
    [[nodiscard]] auto GetDictSize(ptr<void> data) const -> size_t override { return data.reinterpret_as<NativeScriptDictData>()->Entries.size(); }

    [[nodiscard]] auto GetArrayElement(ptr<void> data, size_t index) const -> ptr<void> override
    {
        auto array {data.reinterpret_as<NativeScriptArrayData>()};
        FO_VERIFY_AND_THROW(index < array->Elements.size(), "Native script array index is out of range", index, array->Elements.size());
        return array->Elements[index];
    }

    [[nodiscard]] auto GetDictElement(ptr<void> data, size_t index) const -> pair<ptr<void>, ptr<void>> override
    {
        auto dict {data.reinterpret_as<NativeScriptDictData>()};
        FO_VERIFY_AND_THROW(index < dict->Entries.size(), "Native script dictionary index is out of range", index, dict->Entries.size());
        return dict->Entries[index];
    }

    // The slot holds a borrowed descriptor; moving it out leaves the storage empty like the native accessor does
    [[nodiscard]] auto GetCallback(ptr<void> data) const -> unique_del_nptr<ScriptFuncDesc> override { return std::move(*data.reinterpret_as<unique_del_nptr<ScriptFuncDesc>>()); }

    void ClearArray(ptr<void> data) const override { data.reinterpret_as<NativeScriptArrayData>()->Elements.clear(); }
    void ClearDict(ptr<void> data) const override { data.reinterpret_as<NativeScriptDictData>()->Entries.clear(); }

    void AddArrayElement(ptr<void> data, ptr<void> value) const override
    {
        auto array {data.reinterpret_as<NativeScriptArrayData>()};
        ptr<void> element {array->Storage->CopySimple(array->ElementType, value)};
        array->Elements.emplace_back(element);
    }

    void AddDictElement(ptr<void> data, ptr<void> key, ptr<void> value) const override
    {
        auto dict {data.reinterpret_as<NativeScriptDictData>()};
        ptr<void> key_copy {dict->Storage->CopySimple(dict->KeyType, key)};
        ptr<void> value_copy {dict->Storage->CopySimple(dict->ValueType, value)};
        dict->Entries.emplace_back(key_copy, value_copy);
    }
};

static const NativeScriptDataAccessor NATIVE_SCRIPT_DATA_ACCESSOR {};

static void AssignNativeScriptSimpleValue(const BaseTypeDesc& type, ptr<void> source, ptr<void> destination);

// Handles are addresses this process gave the library earlier; turning one back is the boundary conversion
template<typename T>
static auto NativeScriptHandleToPointer(uint64_t handle) -> nptr<T>
{
    return cast_from_void<T*>(reinterpret_cast<void*>(numeric_cast<uintptr_t>(handle)));
}

static auto NativeScriptHandleToObject(uint64_t handle) -> nptr<void>
{
    return nptr<void> {reinterpret_cast<void*>(numeric_cast<uintptr_t>(handle))};
}

auto GetNativeScriptDataAccessor() noexcept -> ptr<const DataAccessor>
{
    return &NATIVE_SCRIPT_DATA_ACCESSOR;
}

auto IsNativeScriptHandleType(const BaseTypeDesc& type) noexcept -> bool
{
    return type.IsEntity || type.IsEntityProto || type.IsFixedType;
}

void CallNativeScriptRefObjectMethod(const MethodDesc& method, ptr<void> object)
{
    FO_VERIFY_AND_THROW(method.Call, "Native script RefType method has no implementation", method.Name);

    nptr<void> self_slot {object};
    array<ptr<void>, 1> args_data {make_ptr(self_slot.get_pp()).void_cast()};
    FuncCallData call {.Accessor = GetNativeScriptDataAccessor()};
    call.ArgsData = args_data;
    method.Call(call);
}

auto NativeScriptFuncRegistry::Add(shared_ptr<ScriptFuncDesc> func) -> ptr<ScriptFuncDesc>
{
    FO_VERIFY_AND_THROW(func, "Native script function is null");

    ptr<ScriptFuncDesc> desc {func.get()};

    scoped_lock locker {_locker};

    _funcs.emplace(desc, Entry {.Func = std::move(func), .Pinned = false, .Released = false});
    return desc;
}

void NativeScriptFuncRegistry::Pin(ptr<const ScriptFuncDesc> func)
{
    scoped_lock locker {_locker};

    auto it {_funcs.find(func)};
    FO_VERIFY_AND_THROW(it != _funcs.end(), "Native script function is not created by the library", func->Name);
    it->second.Pinned = true;
}

void NativeScriptFuncRegistry::Release(ptr<const ScriptFuncDesc> func)
{
    // The last engine-held descriptor may be the one dropped here, so the function dies outside the lock
    shared_ptr<ScriptFuncDesc> released {};

    {
        scoped_lock locker {_locker};

        auto it {_funcs.find(func)};

        if (it == _funcs.end() || it->second.Released) {
            throw NativeScriptValueException("Native script function is not held by the library");
        }

        if (it->second.Pinned) {
            it->second.Released = true;
        }
        else {
            released = std::move(it->second.Func);
            _funcs.erase(it);
        }
    }
}

auto NativeScriptFuncRegistry::Share(ptr<ScriptFuncDesc> func) const -> unique_del_ptr<ScriptFuncDesc>
{
    shared_ptr<ScriptFuncDesc> owner {};

    {
        scoped_lock locker {_locker};

        if (auto it {_funcs.find(func)}; it != _funcs.end()) {
            owner = it->second.Func;
        }
    }

    if (!owner) {
        return MakeBorrowedScriptFuncDesc(func);
    }

    return make_unique_del_ptr(func, [owner = std::move(owner)](ptr<ScriptFuncDesc> desc) noexcept { ignore_unused(desc); });
}

NativeScriptValueStorage::NativeScriptValueStorage(ptr<EngineMetadata> meta, nptr<const NativeScriptFuncRegistry> funcs) noexcept :
    _meta {meta},
    _funcs {funcs}
{
}

auto NativeScriptValueStorage::Decode(data_reader& reader, const ComplexTypeDesc& type) -> ptr<void>
{
    switch (type.Kind) {
    case ComplexTypeKind::Simple:
        return DecodeSimple(reader, type.BaseType);
    case ComplexTypeKind::Array: {
        int32_t count {reader.read<int32_t>()};
        FO_VERIFY_AND_THROW(count >= 0, "Native script array length is negative", count);
        reader.verify_payload_count(numeric_cast<size_t>(count), 1);

        auto& array {std::get<NativeScriptArrayData>(_items.emplace_back(NativeScriptArrayData {.ElementType = type.BaseType, .Elements = {}, .Storage = this}))};
        array.Elements.reserve(numeric_cast<size_t>(count));

        for (int32_t i {0}; i < count; i++) {
            ptr<void> element {DecodeSimple(reader, type.BaseType)};
            array.Elements.emplace_back(element);
        }

        return ptr<void> {&array};
    }
    case ComplexTypeKind::Dict: {
        FO_VERIFY_AND_THROW(type.KeyType.has_value(), "Native script dictionary has no key type", type.BaseType.Name);
        int32_t count {reader.read<int32_t>()};
        FO_VERIFY_AND_THROW(count >= 0, "Native script dictionary length is negative", count);
        reader.verify_payload_count(numeric_cast<size_t>(count), 2);

        auto& dict {std::get<NativeScriptDictData>(_items.emplace_back(NativeScriptDictData {.KeyType = *type.KeyType, .ValueType = type.BaseType, .Entries = {}, .Storage = this}))};
        dict.Entries.reserve(numeric_cast<size_t>(count));

        for (int32_t i {0}; i < count; i++) {
            ptr<void> key {DecodeSimple(reader, *type.KeyType)};
            ptr<void> value {DecodeSimple(reader, type.BaseType)};
            dict.Entries.emplace_back(key, value);
        }

        return ptr<void> {&dict};
    }
    case ComplexTypeKind::Callback: {
        nptr<ScriptFuncDesc> func {NativeScriptHandleToPointer<ScriptFuncDesc>(reader.read<uint64_t>())};
        FO_VERIFY_AND_THROW(func, "Native script callback argument is null");

        // The engine may keep the callback past the call, so a library function goes out with a share of it
        unique_del_ptr<ScriptFuncDesc> desc {_funcs ? _funcs->Share(func.as_ptr()) : MakeBorrowedScriptFuncDesc(func.as_ptr())};
        auto& slot {std::get<unique_del_nptr<ScriptFuncDesc>>(_items.emplace_back(unique_del_nptr<ScriptFuncDesc>(std::move(desc))))};
        return ptr<void> {&slot};
    }
    case ComplexTypeKind::DictOfArray:
    case ComplexTypeKind::None:
        break;
    }

    throw NativeScriptValueException("Native script value type is not supported", MakeScriptTypeSignature(type));
}

auto NativeScriptValueStorage::MakeOutput(const ComplexTypeDesc& type) -> ptr<void>
{
    switch (type.Kind) {
    case ComplexTypeKind::Simple:
        return MakeSimpleOutput(type.BaseType);
    case ComplexTypeKind::Array: {
        auto& array {std::get<NativeScriptArrayData>(_items.emplace_back(NativeScriptArrayData {.ElementType = type.BaseType, .Elements = {}, .Storage = this}))};
        return ptr<void> {&array};
    }
    case ComplexTypeKind::Dict: {
        FO_VERIFY_AND_THROW(type.KeyType.has_value(), "Native script dictionary has no key type", type.BaseType.Name);
        auto& dict {std::get<NativeScriptDictData>(_items.emplace_back(NativeScriptDictData {.KeyType = *type.KeyType, .ValueType = type.BaseType, .Entries = {}, .Storage = this}))};
        return ptr<void> {&dict};
    }
    case ComplexTypeKind::DictOfArray:
    case ComplexTypeKind::Callback:
    case ComplexTypeKind::None:
        break;
    }

    throw NativeScriptValueException("Native script output type is not supported", MakeScriptTypeSignature(type));
}

auto NativeScriptValueStorage::CopySimple(const BaseTypeDesc& type, ptr<void> value) -> ptr<void>
{
    if (IsNativeScriptHandleType(type)) {
        nptr<Entity> entity {NativeDataProvider::ReadTypedHandleSlot<Entity>(value)};

        // A returned list may be the last owner of its entities, and it is gone before the copy is encoded
        if (entity) {
            _heldEntities.emplace_back(entity.as_ptr().hold_ref());
        }

        return AllocateHandle(entity);
    }
    if (IsNativeScriptFieldRefType(type)) {
        nptr<DynamicRefTypeInstance> instance {NativeDataProvider::ReadTypedHandleSlot<DynamicRefTypeInstance>(value)};
        return AllocateRefValue(refcount_nptr<DynamicRefTypeInstance>::from_addref(instance.get()));
    }
    if (type.IsString) {
        auto& str {std::get<string>(_items.emplace_back(*value.reinterpret_as<const string>()))};
        return ptr<void> {&str};
    }
    if (type.IsHashedString) {
        auto& hstr {std::get<hstring>(_items.emplace_back(*value.reinterpret_as<const hstring>()))};
        return ptr<void> {&hstr};
    }
    if (type.IsPrimitive || type.IsEnum || type.IsStruct) {
        FO_VERIFY_AND_THROW(type.Size != 0, "Native script value has no size", type.Name);
        ptr<uint8_t> bytes {AllocateBytes(type.Size)};
        memory::copy(bytes, value, type.Size);
        return ptr<void> {bytes};
    }

    throw NativeScriptValueException("Native script value type is not supported", type.Name);
}

auto NativeScriptValueStorage::DecodeSimple(data_reader& reader, const BaseTypeDesc& type) -> ptr<void>
{
    if (IsNativeScriptHandleType(type)) {
        return AllocateHandle(NativeScriptHandleToPointer<Entity>(reader.read<uint64_t>()));
    }
    if (IsNativeScriptFieldRefType(type)) {
        return AllocateRefValue(ReadNativeScriptRefTypeValue(reader, type, _meta->Hashes, *_meta));
    }
    // The library keeps its reference for the whole call, so the engine borrows the object
    if (type.IsRefType) {
        FO_VERIFY_AND_THROW(IsNativeScriptAbiRefType(type), "Native script RefType does not cross the library boundary", type.Name);
        return AllocateRefObject(NativeScriptHandleToObject(reader.read<uint64_t>()));
    }
    if (type.IsString) {
        int32_t length {reader.read<int32_t>()};
        FO_VERIFY_AND_THROW(length >= 0, "Native script string length is negative", length);
        auto& str {std::get<string>(_items.emplace_back(string {reader.read_string_view(numeric_cast<size_t>(length))}))};
        return ptr<void> {&str};
    }
    if (type.IsHashedString) {
        hstring::hash_t hash {reader.read<hstring::hash_t>()};
        auto& hstr {std::get<hstring>(_items.emplace_back(_meta->Hashes.resolve_hash(hash)))};
        return ptr<void> {&hstr};
    }
    if (type.IsPrimitive || type.IsEnum) {
        FO_VERIFY_AND_THROW(type.Size != 0 && type.Size <= sizeof(uint64_t), "Native script scalar size is invalid", type.Name, type.Size);
        ptr<uint8_t> bytes {AllocateBytes(type.Size)};
        reader.read_bytes(make_span(bytes, type.Size));
        return ptr<void> {bytes};
    }
    if (type.IsStruct) {
        FO_VERIFY_AND_THROW(type.StructLayout, "Native script value type has no layout", type.Name);
        ptr<uint8_t> bytes {AllocateBytes(type.Size)};
        DecodeStructFields(reader, type, bytes);
        return ptr<void> {bytes};
    }

    throw NativeScriptValueException("Native script value type is not supported", type.Name);
}

auto NativeScriptValueStorage::MakeSimpleOutput(const BaseTypeDesc& type) -> ptr<void>
{
    if (IsNativeScriptHandleType(type)) {
        return AllocateHandle(nullptr);
    }
    // A script function hands a foreign caller the reference of its result, which the slot adopts
    if (IsNativeScriptFieldRefType(type)) {
        return AllocateRefValue(nullptr);
    }
    if (type.IsRefType) {
        return AllocateRefObject(nullptr);
    }
    if (type.IsString) {
        auto& str {std::get<string>(_items.emplace_back(string {}))};
        return ptr<void> {&str};
    }
    if (type.IsHashedString) {
        auto& hstr {std::get<hstring>(_items.emplace_back(hstring {}))};
        return ptr<void> {&hstr};
    }
    if (type.IsPrimitive || type.IsEnum || type.IsStruct) {
        FO_VERIFY_AND_THROW(type.Size != 0, "Native script value has no size", type.Name);
        return ptr<void> {AllocateBytes(type.Size)};
    }

    throw NativeScriptValueException("Native script output type is not supported", type.Name);
}

auto NativeScriptValueStorage::AllocateBytes(size_t size) -> ptr<uint8_t>
{
    if (size <= sizeof(PlainBytes::Bytes)) {
        if (_plainSlotsUsed < _plainSlots.size()) {
            PlainBytes& plain {_plainSlots[_plainSlotsUsed++]};
            return make_ptr(&plain.Bytes[0]);
        }

        auto& plain {std::get<PlainBytes>(_items.emplace_back(PlainBytes {}))};
        return make_ptr(&plain.Bytes[0]);
    }

    auto buffer {make_unique_del_ptr(safe_alloc::malloc_aligned_raw(size, alignof(std::max_align_t)).as_ptr(), [](nptr<void> data) noexcept { safe_alloc::free_aligned_raw(data); })};
    ptr<uint8_t> bytes {make_ptr(buffer.get()).reinterpret_as<uint8_t>()};
    memory::fill(bytes, 0, size);
    _items.emplace_back(std::move(buffer));
    return bytes;
}

auto NativeScriptValueStorage::AllocateHandle(nptr<Entity> entity) -> ptr<void>
{
    if (_handleSlotsUsed < _handleSlots.size()) {
        nptr<Entity>& slot {_handleSlots[_handleSlotsUsed++]};
        slot = entity;
        return make_ptr(slot.get_pp()).void_cast();
    }

    auto& slot {std::get<nptr<Entity>>(_items.emplace_back(entity))};
    return make_ptr(slot.get_pp()).void_cast();
}

auto NativeScriptValueStorage::AllocateRefObject(nptr<void> object) -> ptr<void>
{
    auto& slot {std::get<nptr<void>>(_items.emplace_back(std::in_place_type<nptr<void>>, object))};
    return make_ptr(slot.get_pp()).void_cast();
}

auto NativeScriptValueStorage::AllocateRefValue(refcount_nptr<DynamicRefTypeInstance> value) -> ptr<void>
{
    auto& slot {std::get<refcount_nptr<DynamicRefTypeInstance>>(_items.emplace_back(std::move(value)))};
    return make_ptr(slot.get_pp()).void_cast();
}

void NativeScriptValueStorage::DecodeStructFields(data_reader& reader, const BaseTypeDesc& type, ptr<uint8_t> destination)
{
    FO_VERIFY_AND_THROW(type.StructLayout, "Native script value type has no layout", type.Name);

    for (const FieldDesc& field : type.StructLayout->Fields) {
        FO_VERIFY_AND_THROW(field.Offset <= type.Size && field.Type.Size <= type.Size - field.Offset, "Native script field exceeds value type storage", type.Name, field.Name);
        ptr<uint8_t> field_destination {destination.offset(field.Offset)};

        if (field.Type.IsHashedString) {
            hstring value {_meta->Hashes.resolve_hash(reader.read<hstring::hash_t>())};
            memory::copy(field_destination, &value, sizeof(value));
        }
        else if (field.Type.IsStruct) {
            DecodeStructFields(reader, field.Type, field_destination);
        }
        else {
            FO_VERIFY_AND_THROW(field.Type.IsPrimitive || field.Type.IsEnum, "Native script value type field is not supported", type.Name, field.Name);
            reader.read_bytes(make_span(field_destination, field.Type.Size));
        }
    }
}

void EncodeNativeScriptSimpleValue(data_writer& writer, ptr<void> data, const BaseTypeDesc& type, EngineMetadata& meta, bool add_entity_refs)
{
    if (IsNativeScriptHandleType(type)) {
        nptr<Entity> entity {NativeDataProvider::ReadTypedHandleSlot<Entity>(data)};

        if (add_entity_refs && entity) {
            entity->AddRef();
        }

        writer.write<uint64_t>(numeric_cast<uint64_t>(entity.as_uintptr()));
        return;
    }

    if (IsNativeScriptFieldRefType(type)) {
        WriteNativeScriptRefTypeValue(writer, type, NativeDataProvider::ReadTypedHandleSlot<DynamicRefTypeInstance>(data), meta.Hashes, meta);
        return;
    }

    // An encoded result hands the library a reference to the object, as with entities
    if (type.IsRefType) {
        FO_VERIFY_AND_THROW(IsNativeScriptAbiRefType(type), "Native script RefType does not cross the library boundary", type.Name);
        nptr<void> object {NativeDataProvider::ReadTypedHandleSlot<void>(data)};

        if (add_entity_refs && object) {
            nptr<const MethodDesc> add_ref {FindNativeScriptRefTypeMethod(*type.RefType, "__AddRef")};
            FO_VERIFY_AND_THROW(add_ref, "Native script RefType has no reference counting", type.Name);
            CallNativeScriptRefObjectMethod(*add_ref, object.as_ptr());
        }

        writer.write<uint64_t>(numeric_cast<uint64_t>(object.as_uintptr()));
        return;
    }

    RemoteCall::WriteSimple(writer, data, type, RemoteCallWireHooks {});
}

void EncodeNativeScriptValue(data_writer& writer, ptr<void> data, const ComplexTypeDesc& type, const DataAccessor& accessor, EngineMetadata& meta, bool add_entity_refs)
{
    switch (type.Kind) {
    case ComplexTypeKind::Simple:
        EncodeNativeScriptSimpleValue(writer, data, type.BaseType, meta, add_entity_refs);
        return;
    case ComplexTypeKind::Array: {
        size_t count {accessor.GetArraySize(data)};
        writer.write<int32_t>(numeric_cast<int32_t>(count));

        for (size_t i {0}; i < count; i++) {
            EncodeNativeScriptSimpleValue(writer, accessor.GetArrayElement(data, i), type.BaseType, meta, add_entity_refs);
        }

        return;
    }
    case ComplexTypeKind::Dict: {
        FO_VERIFY_AND_THROW(type.KeyType.has_value(), "Native script dictionary has no key type", type.BaseType.Name);
        size_t count {accessor.GetDictSize(data)};
        writer.write<int32_t>(numeric_cast<int32_t>(count));

        for (size_t i {0}; i < count; i++) {
            auto [key, value] {accessor.GetDictElement(data, i)};
            EncodeNativeScriptSimpleValue(writer, key, *type.KeyType, meta, add_entity_refs);
            EncodeNativeScriptSimpleValue(writer, value, type.BaseType, meta, add_entity_refs);
        }

        return;
    }
    case ComplexTypeKind::DictOfArray:
    case ComplexTypeKind::Callback:
    case ComplexTypeKind::None:
        break;
    }

    throw NativeScriptValueException("Native script value type is not supported", MakeScriptTypeSignature(type));
}

void DecodeNativeScriptValueInto(data_reader& reader, const ComplexTypeDesc& type, ptr<void> destination, const DataAccessor& accessor, NativeScriptValueStorage& storage)
{
    ptr<void> value {DecodeNativeScriptValueFor(reader, type, destination, accessor, storage)};
    AssignNativeScriptValue(type, value, destination, accessor);
}

auto DecodeNativeScriptValueFor(data_reader& reader, const ComplexTypeDesc& type, ptr<void> destination, const DataAccessor& accessor, NativeScriptValueStorage& storage) -> ptr<void>
{
    const BaseTypeDesc& base_type {type.BaseType};

    switch (type.Kind) {
    case ComplexTypeKind::Simple:
        if (!IsNativeScriptHandleType(base_type) && !base_type.IsString && !base_type.IsHashedString && !base_type.IsPrimitive && !base_type.IsEnum && !base_type.IsStruct) {
            throw NativeScriptValueException("Native script result type is not supported", base_type.Name);
        }

        return storage.Decode(reader, type);
    case ComplexTypeKind::Array: {
        ptr<void> value {storage.Decode(reader, type)};

        for (ptr<void> element : value.reinterpret_as<NativeScriptArrayData>()->Elements) {
            if (!accessor.AcceptsArrayElement(destination, element)) {
                throw NativeScriptValueException("Native script left an entry that does not fit the native array: it is null or an entity of another type", base_type.Name);
            }
        }

        return value;
    }
    case ComplexTypeKind::Dict:
        return storage.Decode(reader, type);
    case ComplexTypeKind::DictOfArray:
    case ComplexTypeKind::Callback:
    case ComplexTypeKind::None:
        break;
    }

    throw NativeScriptValueException("Native script result type is not supported", MakeScriptTypeSignature(type));
}

void AssignNativeScriptValue(const ComplexTypeDesc& type, ptr<void> value, ptr<void> destination, const DataAccessor& accessor)
{
    if (type.Kind == ComplexTypeKind::Array) {
        accessor.ClearArray(destination);

        for (ptr<void> element : value.reinterpret_as<NativeScriptArrayData>()->Elements) {
            accessor.AddArrayElement(destination, element);
        }
    }
    else if (type.Kind == ComplexTypeKind::Dict) {
        accessor.ClearDict(destination);

        for (const auto& [key, element] : value.reinterpret_as<NativeScriptDictData>()->Entries) {
            accessor.AddDictElement(destination, key, element);
        }
    }
    else {
        AssignNativeScriptSimpleValue(type.BaseType, value, destination);
    }
}

static void AssignNativeScriptSimpleValue(const BaseTypeDesc& type, ptr<void> source, ptr<void> destination)
{
    if (IsNativeScriptHandleType(type)) {
        NativeDataProvider::WriteTypedHandleSlot<Entity>(destination, NativeDataProvider::ReadTypedHandleSlot<Entity>(source));
    }
    else if (type.IsString) {
        *destination.reinterpret_as<string>() = std::move(*source.reinterpret_as<string>());
    }
    else if (type.IsHashedString) {
        *destination.reinterpret_as<hstring>() = *source.reinterpret_as<hstring>();
    }
    else {
        memory::copy(destination, source, type.Size);
    }
}

FO_END_NAMESPACE

#endif
