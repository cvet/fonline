// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_NATIVE_SCRIPTING

#include "Entity.h"
#include "ScriptSystem.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(NativeScriptValueException);

class EngineMetadata;
class NativeScriptValueStorage;

// Script functions a library created. The library holds each one until it releases it and the engine through every
// descriptor shared out to it, while a function registered by name stays until shutdown
class NativeScriptFuncRegistry final
{
public:
    NativeScriptFuncRegistry() = default;
    NativeScriptFuncRegistry(const NativeScriptFuncRegistry&) = delete;
    NativeScriptFuncRegistry(NativeScriptFuncRegistry&&) noexcept = delete;
    auto operator=(const NativeScriptFuncRegistry&) = delete;
    auto operator=(NativeScriptFuncRegistry&&) noexcept = delete;
    ~NativeScriptFuncRegistry() = default;

    auto Add(shared_ptr<const ScriptFuncDesc> func) -> ptr<const ScriptFuncDesc>;
    // The engine keeps the address of a function registered by name, so the library release leaves it in place
    void Pin(ptr<const ScriptFuncDesc> func);
    void Release(ptr<const ScriptFuncDesc> func);

    // A descriptor that keeps a function of the library alive while the engine holds it; any other one is borrowed
    auto Share(ptr<const ScriptFuncDesc> func) const -> unique_del_ptr<const ScriptFuncDesc>;

private:
    struct Entry
    {
        shared_ptr<const ScriptFuncDesc> Func {};
        bool Pinned {};
        bool Released {};
    };

    mutable mutex _locker {};
    unordered_map<ptr<const ScriptFuncDesc>, Entry> _funcs FO_TSA_GUARDED_BY(_locker) {};
};

struct NativeScriptArrayData
{
    BaseTypeDesc ElementType {};
    vector<ptr<void>> Elements {};
    ptr<NativeScriptValueStorage> Storage;
};

struct NativeScriptDictData
{
    BaseTypeDesc KeyType {};
    BaseTypeDesc ValueType {};
    vector<pair<ptr<void>, ptr<void>>> Entries {};
    ptr<NativeScriptValueStorage> Storage;
};

// Engine-typed values of one boundary call in FuncCallData layout: scalars, handles and held script RefType
// instances take inline slots; collections use the native data accessor, callbacks are descriptors from `funcs`
class NativeScriptValueStorage final
{
public:
    NativeScriptValueStorage(ptr<EngineMetadata> meta, nptr<const NativeScriptFuncRegistry> funcs) noexcept;
    NativeScriptValueStorage(const NativeScriptValueStorage&) = delete;
    NativeScriptValueStorage(NativeScriptValueStorage&&) noexcept = delete;
    auto operator=(const NativeScriptValueStorage&) = delete;
    auto operator=(NativeScriptValueStorage&&) noexcept = delete;
    ~NativeScriptValueStorage() = default;

    auto Decode(data_reader& reader, const ComplexTypeDesc& type) -> ptr<void>;
    auto MakeOutput(const ComplexTypeDesc& type) -> ptr<void>;
    auto CopySimple(const BaseTypeDesc& type, ptr<void> value) -> ptr<void>;

private:
    struct PlainBytes
    {
        alignas(std::max_align_t) uint8_t Bytes[sizeof(uint64_t) * 2] {};
    };

    using Item = variant<PlainBytes, string, hstring, nptr<Entity>, nptr<void>, refcount_nptr<DynamicRefTypeInstance>, unique_del_ptr<void>, NativeScriptArrayData, NativeScriptDictData, unique_del_nptr<const ScriptFuncDesc>>;

    static constexpr size_t INLINE_SLOTS {8};

    auto DecodeSimple(data_reader& reader, const BaseTypeDesc& type) -> ptr<void>;
    auto MakeSimpleOutput(const BaseTypeDesc& type) -> ptr<void>;
    auto AllocateBytes(size_t size) -> ptr<uint8_t>;
    auto HoldHandle(nptr<Entity> entity) -> ptr<void>;
    auto AllocateHandle(nptr<Entity> entity) -> ptr<void>;
    auto AllocateRefObject(nptr<void> object) -> ptr<void>;
    auto AllocateRefValue(refcount_nptr<DynamicRefTypeInstance> value) -> ptr<void>;
    void DecodeStructFields(data_reader& reader, const BaseTypeDesc& type, ptr<uint8_t> destination);

    ptr<EngineMetadata> _meta;
    nptr<const NativeScriptFuncRegistry> _funcs;
    array<PlainBytes, INLINE_SLOTS> _plainSlots {};
    size_t _plainSlotsUsed {};
    array<nptr<Entity>, INLINE_SLOTS> _handleSlots {};
    size_t _handleSlotsUsed {};
    // A call may make the library give its last references back, and the list that an export returns ends with the export
    small_vector<refcount_ptr<Entity>, INLINE_SLOTS> _heldEntities {};
    deque<Item> _items {};
};

auto GetNativeScriptDataAccessor() noexcept -> ptr<const DataAccessor>;

// Wire encoding of an engine value read through the accessor of the call that produced it; `add_entity_refs`
// hands every encoded entity handle a reference the library adopts, as result values require
FO_LTA_RUNS_SCRIPTS void EncodeNativeScriptValue(data_writer& writer, ptr<void> data, const ComplexTypeDesc& type, const DataAccessor& accessor, EngineMetadata& meta, bool add_entity_refs);
FO_LTA_RUNS_SCRIPTS void EncodeNativeScriptSimpleValue(data_writer& writer, ptr<void> data, const BaseTypeDesc& type, EngineMetadata& meta, bool add_entity_refs);

// Decodes a library value into storage owned by another backend: simple values in place, collections through
// the accessor of the call that owns `destination`
FO_LTA_RUNS_SCRIPTS void DecodeNativeScriptValueInto(data_reader& reader, const ComplexTypeDesc& type, ptr<void> destination, const DataAccessor& accessor, NativeScriptValueStorage& storage);

// The two halves of it for several values that change together or not at all: the first one makes every check
auto DecodeNativeScriptValueFor(data_reader& reader, const ComplexTypeDesc& type, NativeScriptValueStorage& storage) -> ptr<void>;
FO_LTA_RUNS_SCRIPTS void AssignNativeScriptValue(const ComplexTypeDesc& type, ptr<void> value, ptr<void> destination, const DataAccessor& accessor);

// Entities, prototypes and fixed-type references travel as entity handles in calls, events and callbacks
auto IsNativeScriptHandleType(const BaseTypeDesc& type) noexcept -> bool;

// Runs a RefType export that takes only the object, as reference counting does
FO_LTA_RUNS_SCRIPTS void CallNativeScriptRefObjectMethod(const MethodDesc& method, ptr<void> object);

FO_END_NAMESPACE

#endif
