// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "DataSerialization.h"
#include "HashedString.h"

FO_BEGIN_NAMESPACE

struct GlobalSettings;

// A declared literal, or the Group.Name integer setting the receiving side reads; neither means no limit
struct RemoteCallLimit
{
    size_t Value {};
    string SettingName {};
};

// Limits of one node of an argument value: its serialized size, length or count prefix included, and a collection's element count
struct RemoteCallNodeLimits
{
    RemoteCallLimit MaxBytes {};
    RemoteCallLimit MaxCount {};
};

// Structural limits of one declared argument by node: the argument itself, each dictionary key, each dictionary value or
// nested array, and each array item, the items of nested arrays included
struct RemoteCallArgLimits
{
    RemoteCallNodeLimits Arg {};
    RemoteCallNodeLimits Key {};
    RemoteCallNodeLimits Value {};
    RemoteCallNodeLimits Item {};
};

// Node limits the receiving side resolved; zero leaves that size or count unbounded
struct RemoteCallNodeBounds
{
    size_t MaxBytes {};
    size_t MaxCount {};
};

struct RemoteCallArgBounds
{
    RemoteCallNodeBounds Arg {};
    RemoteCallNodeBounds Key {};
    RemoteCallNodeBounds Value {};
    RemoteCallNodeBounds Item {};
};

struct RemoteCallDesc
{
    hstring Name {};
    vector<ArgDesc> Args {};
    vector<RemoteCallArgLimits> ArgLimits {}; // One entry per Args element
    string SubsystemHint {}; // File extension: fos, cs
};

// Backend hooks for ref-type values: the wire layout is fixed here, but reading/creating the backend's script
// object is backend-specific
struct RemoteCallWireHooks
{
    // Write: produce the raw bytes for the ref-type value at `arg` (the FuncCallData argument pointer).
    function<vector<uint8_t>(const BaseTypeDesc&, ptr<void>)> RefTypeToRaw {};
    // Read: create a backend ref-type value from raw bytes and return the FuncCallData argument pointer. The
    // backend owns the created object's lifetime (e.g. via storage captured in the callback).
    function<ptr<void>(const BaseTypeDesc&, span<const uint8_t>)> RawToRefType {};
};

// Owns the deserialized scalar storage of one inbound call: ReadRemoteCallSimple returns pointers into this
// storage, never into the transient reader buffer
class RemoteCallReadStorage final
{
public:
    ~RemoteCallReadStorage();

    auto StoreString(string&& value) -> ptr<void> { return make_ptr(&std::get<string>(_items.emplace_back(std::move(value)))).reinterpret_as<void>(); }
    auto StoreHashed(hstring value) -> ptr<void> { return make_ptr(&std::get<hstring>(_items.emplace_back(value))).reinterpret_as<void>(); }
    auto StoreStructBytes(size_t size) -> ptr<uint8_t>;
    void StoreStructHash(ptr<uint8_t> address, hstring value);
    auto StorePlainBytes() -> ptr<uint8_t> { return std::get<PlainData>(_items.emplace_back(PlainData {})).Bytes; }

private:
    struct PlainData
    {
        alignas(uint64_t) uint8_t Bytes[sizeof(uint64_t)] {};
    };

    list<variant<string, hstring, unique_del_ptr<void>, PlainData>> _items {};
    vector<ptr<hstring>> _structHashes {};
};

// Remote-call contract shared by the baker, the metadata registry, the receivers and the script backends: argument
// limits by node, their resolution against the receiving side's settings, the wire size they bound and the wire format
namespace RemoteCall
{
    // Selectors a declaration may give an argument limit, in the order baked metadata lists them
    inline constexpr array<string_view, 7> LIMIT_SELECTORS {"MaxBytes", "MaxCount", "Key.MaxBytes", "Value.MaxBytes", "Value.MaxCount", "Item.MaxBytes", "Value.Item.MaxBytes"};

    auto GetSimpleValueMinWireSize(const BaseTypeDesc& type) -> size_t;
    auto HasFixedWireSize(const BaseTypeDesc& type) -> bool; // Strings and ref types vary in size
    auto FindLimit(RemoteCallArgLimits& limits, const ComplexTypeDesc& type, string_view selector) -> nptr<RemoteCallLimit>; // The limit a selector such as Item.MaxBytes names, none for a node the type lacks or has of fixed size
    auto IsArgBounded(const ComplexTypeDesc& type, const RemoteCallArgLimits& limits) -> bool; // Whether every collection level has a count and every value of variable size its own MaxBytes
    auto ParseLimitValue(string_view text) -> optional<int64_t>; // Plain decimal digits only, no sign or spaces
    // A setting-backed limit reads the receiving side's current value, which must be a positive integer
    auto ResolveLimit(const RemoteCallLimit& limit, const GlobalSettings& settings) -> size_t;
    auto ResolveArgLimits(const RemoteCallArgLimits& limits, const GlobalSettings& settings) -> RemoteCallArgBounds;
    // The largest legitimate body of a call, or none while the declared limits of some argument leave it unbounded
    auto GetMaxPayloadSize(const RemoteCallDesc& remote_call, const GlobalSettings& settings) -> optional<size_t>;

    // Serialize one simple (non-collection) remote-call value to the wire. Mirrors the format the AngelScript
    // backend has always written; keep byte-compatible
    void WriteSimple(data_writer& writer, ptr<void> value, const BaseTypeDesc& type, const RemoteCallWireHooks& hooks);
    // Deserialize one simple (non-collection) remote-call value from the wire; returns the FuncCallData argument
    // pointer (into `storage` for scalars, or — for ref types — a backend object via the hook).
    auto ReadSimple(data_reader& reader, const BaseTypeDesc& type, const hash_resolver& hashes, RemoteCallReadStorage& storage, const RemoteCallWireHooks& hooks) -> ptr<void>;
}

FO_END_NAMESPACE
