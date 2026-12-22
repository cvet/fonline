// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_NATIVE_SCRIPTING

#include "EngineBase.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(NativeScriptManifestException);

class Property;

// Roles a native script library can be built for; a module joins those its role conditions leave active
auto GetNativeScriptLibraryRoles() -> const vector<string>&;

// Target whose libraries this process loads, `<Platform>-<Arch>` as packages name it (`Windows-win64`,
// `Windows-win32`, `Linux-x64`, `macOS-arm64`); empty where nothing loads dynamically
auto GetNativeScriptHostTarget() noexcept -> string_view;
auto GetNativeScriptLibraryExtension(string_view target) -> string_view;

// Baked libraries live in `NativeScripts/NativeScripts-<role>/` as `<Pack>.<Role>.<Target>.<extension>`
auto MakeNativeScriptResourceDir(string_view role) -> string;
auto MakeNativeScriptLibraryFileName(string_view pack_name, string_view role, string_view target) -> string;

struct NativeScriptManifestProperty
{
    int32_t Id {};
    string Owner {};
    string Name {};
    ComplexTypeDesc Type {};
    ptr<const Property> Prop;
    bool Writable {};
    // A component marker: a read-only bool telling whether the entity carries the component
    bool IsComponent {};
    // Size of a scalar whose raw bytes are its wire value, which crosses without encoding; zero for the rest
    size_t PlainSize {};
};

struct NativeScriptManifestMethod
{
    int32_t Id {};
    string Owner {};
    size_t OwnerIndex {};
    ptr<const MethodDesc> Method;
    // A method of a RefType object rather than of an entity
    bool OnRefType {};
};

struct NativeScriptManifestEvent
{
    int32_t Id {};
    string Owner {};
    bool IsGlobal {};
    ptr<const EntityEventDesc> Event;
};

struct NativeScriptManifestSetting
{
    int32_t Id {};
    string Name {};
    string TypeName {};
};

struct NativeScriptManifestEntity
{
    int32_t Id {};
    string Name {};
    bool IsGlobal {};
    bool HasProtos {};
    // A fixed type has only its entries, the read-only prototypes the bake loads
    bool IsFixedType {};
    ptr<const EntityTypeDesc> Desc;
};

// Inner entities an entity holds under one entry name, all of the target custom entity type
struct NativeScriptManifestHolderEntry
{
    int32_t Id {};
    string Owner {};
    string Name {};
    string Target {};
    hstring Entry {};
};

// An engine RefType whose objects the library holds through reference counting; the type exports these methods
struct NativeScriptManifestRefType
{
    int32_t Id {};
    string Name {};
    ptr<const RefTypeDesc> Desc;
    ptr<const MethodDesc> AddRef;
    ptr<const MethodDesc> Release;
    nptr<const MethodDesc> Factory {};
};

struct NativeScriptManifestRemoteCall
{
    int32_t Id {};
    string Name {};
    bool Inbound {};
    ptr<const RemoteCallDesc> Call;
};

// Deterministic identifiers of everything a script library reaches through the C boundary, plus a hash
// over their names and signatures; a library generated from one manifest binds only to an equal hash
struct NativeScriptManifest
{
    string Role {};
    uint64_t Hash {};
    // Bake the manifest comes from; a library carries it apart from the hash, which covers the API alone
    string MetadataVersion {};
    vector<NativeScriptManifestEntity> Entities {};
    vector<NativeScriptManifestHolderEntry> HolderEntries {};
    vector<NativeScriptManifestProperty> Properties {};
    vector<NativeScriptManifestMethod> Methods {};
    vector<NativeScriptManifestEvent> Events {};
    vector<NativeScriptManifestRefType> RefTypes {};
    vector<NativeScriptManifestSetting> Settings {};
    vector<NativeScriptManifestRemoteCall> RemoteCalls {};
    vector<string> Enums {};
    vector<string> ValueTypes {};
    // Script RefTypes whose fields all cross, sorted by name; the library holds them as value classes
    vector<string> ValueRefTypes {};
};

auto BuildNativeScriptManifest(const EngineMetadata& meta, string_view role) -> NativeScriptManifest;

// A parameter of a catalog hook: an entity type name, `Entity` for an opaque entity, or `mpos`
struct NativeScriptHookParam
{
    string Type {};
    string Name {};
    bool Nullable {};
};

// A hook of the engine catalog, `FO_NATIVE_HOOK_*`, that a library of its role may own. Entity parameters take the
// entity slots of the call in order, an `mpos` the next two value slots
struct NativeScriptHookDesc
{
    int32_t Id {};
    string Role {};
    string Name {};
    // An enumeration name or `bool`
    string Result {};
    vector<NativeScriptHookParam> Params {};
};

auto GetNativeScriptHooks() -> const vector<NativeScriptHookDesc>&;

// Whether a value of this type can cross the script library boundary
auto IsNativeScriptAbiType(const ComplexTypeDesc& type, bool allow_callback) noexcept -> bool;
auto IsNativeScriptAbiMethod(const MethodDesc& method) noexcept -> bool;
auto IsNativeScriptAbiEvent(const EntityEventDesc& event) noexcept -> bool;
auto IsNativeScriptAbiRemoteCall(const RemoteCallDesc& call) noexcept -> bool;
// An engine RefType crosses as a reference-counted object, a script RefType with fields as a copy of its fields
auto IsNativeScriptAbiRefType(const BaseTypeDesc& type) noexcept -> bool;
auto IsNativeScriptAbiValueRefType(const BaseTypeDesc& type) noexcept -> bool;
// A script RefType has fields and crosses as a value; an engine one crosses as an object handle
auto IsNativeScriptFieldRefType(const BaseTypeDesc& type) noexcept -> bool;
auto FindNativeScriptRefTypeMethod(const RefTypeDesc& ref_type, string_view name) noexcept -> nptr<const MethodDesc>;

// Metadata spelling of a type: `int32`, `string[]`, `hstring=>int32[]`, `callback(void,int32)`
auto MakeNativeScriptTypeSignature(const ComplexTypeDesc& type) -> string;
auto MakeNativeScriptPropertyType(ptr<const Property> prop) -> ComplexTypeDesc;

FO_END_NAMESPACE

#endif
