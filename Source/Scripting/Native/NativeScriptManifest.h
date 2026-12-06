// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_NATIVE_SCRIPTING

#include "EngineBase.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(NativeScriptManifestException);

class Property;

// Roles a native script library can be built for; Common modules are compiled into every runtime role
[[nodiscard]] auto GetNativeScriptLibraryRoles() -> const vector<string>&;

struct NativeScriptManifestProperty
{
    int32_t Id {};
    string Owner {};
    string Name {};
    ComplexTypeDesc Type {};
    ptr<const Property> Prop;
    bool Writable {};
};

struct NativeScriptManifestMethod
{
    int32_t Id {};
    string Owner {};
    size_t OwnerIndex {};
    ptr<const MethodDesc> Method;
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
    string Name {};
    bool IsGlobal {};
    bool HasProtos {};
};

struct NativeScriptManifestRemoteCall
{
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
    vector<NativeScriptManifestEntity> Entities {};
    vector<NativeScriptManifestProperty> Properties {};
    vector<NativeScriptManifestMethod> Methods {};
    vector<NativeScriptManifestEvent> Events {};
    vector<NativeScriptManifestSetting> Settings {};
    vector<NativeScriptManifestRemoteCall> RemoteCalls {};
    vector<string> Enums {};
    vector<string> ValueTypes {};
};

[[nodiscard]] auto BuildNativeScriptManifest(const EngineMetadata& meta, string_view role) -> NativeScriptManifest;

// Whether a value of this type can cross the script library boundary
[[nodiscard]] auto IsNativeScriptAbiType(const ComplexTypeDesc& type, bool allow_callback) noexcept -> bool;
[[nodiscard]] auto IsNativeScriptAbiMethod(const MethodDesc& method) noexcept -> bool;
[[nodiscard]] auto IsNativeScriptAbiEvent(const EntityEventDesc& event) noexcept -> bool;
[[nodiscard]] auto IsNativeScriptAbiRemoteCall(const RemoteCallDesc& call) noexcept -> bool;

// Metadata spelling of a type: `int32`, `string[]`, `hstring=>int32[]`, `callback(void,int32)`
[[nodiscard]] auto MakeNativeScriptTypeSignature(const ComplexTypeDesc& type) -> string;
[[nodiscard]] auto MakeNativeScriptPropertyType(ptr<const Property> prop) -> ComplexTypeDesc;

FO_END_NAMESPACE

#endif
