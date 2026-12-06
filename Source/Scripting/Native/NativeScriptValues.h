// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_NATIVE_SCRIPTING

#include "ScriptSystem.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(NativeScriptValueException);

class Entity;
class NativeScriptValueStorage;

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

// Engine-typed values of one boundary call, laid out the way FuncCallData arguments expect them; collections
// use the native script data accessor
class NativeScriptValueStorage final
{
public:
    explicit NativeScriptValueStorage(ptr<hash_resolver> hashes) noexcept;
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

    using Item = variant<PlainBytes, string, hstring, nptr<Entity>, unique_del_ptr<void>, NativeScriptArrayData, NativeScriptDictData, unique_del_nptr<ScriptFuncDesc>>;

    auto DecodeSimple(data_reader& reader, const BaseTypeDesc& type) -> ptr<void>;
    auto MakeSimpleOutput(const BaseTypeDesc& type) -> ptr<void>;
    auto AllocateBytes(size_t size) -> ptr<uint8_t>;
    void DecodeStructFields(data_reader& reader, const BaseTypeDesc& type, ptr<uint8_t> destination);

    ptr<hash_resolver> _hashes;
    list<Item> _items {};
};

auto GetNativeScriptDataAccessor() noexcept -> ptr<const DataAccessor>;

// Wire encoding of an engine value read through the accessor of the call that produced it; `add_entity_refs`
// hands every encoded entity handle a reference the library adopts, as result values require
void EncodeNativeScriptValue(data_writer& writer, ptr<void> data, const ComplexTypeDesc& type, const DataAccessor& accessor, bool add_entity_refs);
void EncodeNativeScriptSimpleValue(data_writer& writer, ptr<void> data, const BaseTypeDesc& type, bool add_entity_refs);

// Decodes a library value into storage owned by another backend: simple values in place, collections through
// the accessor of the call that owns `destination`
void DecodeNativeScriptValueInto(data_reader& reader, const ComplexTypeDesc& type, ptr<void> destination, const DataAccessor& accessor, NativeScriptValueStorage& storage);

// Entities, prototypes and fixed-type references travel as entity handles in calls, events and callbacks
auto IsNativeScriptHandleType(const BaseTypeDesc& type) noexcept -> bool;

FO_END_NAMESPACE

#endif
