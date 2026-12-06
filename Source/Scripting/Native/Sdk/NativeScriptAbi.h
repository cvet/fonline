// FOnline Engine
// SPDX-License-Identifier: MIT

// C boundary between the engine and a native script library. The header is standalone: script libraries
// compile it without engine headers, so the library depends only on this contract and its own toolchain

#pragma once

#include <stddef.h>
#include <stdint.h>

// Layout version of every structure, callback and value encoding declared here. The engine compatibility
// version hashes this value, so a change here also changes FO_COMPATIBILITY_VERSION
#define FO_NATIVE_SCRIPT_ABI_VERSION 1u

// Exported entry point of a shared script library; a statically linked library appends `_<Role>`
#define FO_NATIVE_SCRIPT_ENTRY_NAME "FONativeScriptGetModuleInfo"

#define FO_NATIVE_SCRIPT_OK 0
#define FO_NATIVE_SCRIPT_ERROR 1

#ifdef __cplusplus
extern "C" {
#endif

// Borrowed engine entity; the host keeps it alive while the library holds a reference through AddEntityRef
typedef struct FONativeEntityOpaque* FONativeEntity;

// Engine script function descriptor; owned by the host until engine shutdown
typedef struct FONativeScriptFuncOpaque* FONativeScriptFunc;

// Read-only byte range; text is UTF-8 without a terminator
typedef struct FONativeBuffer
{
    const uint8_t* Data;
    uint64_t Size;
} FONativeBuffer;

// Library-owned output storage: the host reserves the exact encoded size once and fills it before returning
typedef struct FONativeSink
{
    void* Context;
    uint8_t* (*Reserve)(void* context, uint64_t size);
} FONativeSink;

// Encoded value lists use the remote-call wire format: little-endian primitives, bool as one byte, enums as
// their underlying integer, hstring as uint64 hash, string as int32 length plus bytes, value types as their
// fields in declaration order, arrays as int32 count plus elements and dictionaries as int32 count plus
// key/value pairs. Entities, script functions and fixed-type references travel as uint64 handles or hashes

// Library callback; `args` holds the encoded arguments, an optional `result` receives the encoded return value
typedef int32_t (*FONativeCallback)(void* context, FONativeBuffer args, FONativeSink* result);

// Releases a callback context when the host drops the subscription, handler or script function
typedef void (*FONativeContextRelease)(void* context);

typedef struct FONativeEntityInfo
{
    uint64_t Id;
    uint64_t ProtoId;
    uint64_t TypeName;
    int32_t IsDestroying;
    int32_t IsDestroyed;
} FONativeEntityInfo;

// Every function returns FO_NATIVE_SCRIPT_OK or FO_NATIVE_SCRIPT_ERROR; GetLastError reads the failure message
// of the last failed call on the calling thread. Identifiers refer to the manifest the library was generated for
typedef struct FONativeScriptHostApi
{
    uint32_t StructSize;
    uint32_t AbiVersion;
    void* Host;

    FONativeBuffer (*GetLastError)(void* host);
    void (*SetError)(void* host, FONativeBuffer message);
    void (*Log)(void* host, FONativeBuffer message);

    uint64_t (*ToHash)(void* host, FONativeBuffer text);
    int32_t (*ResolveHash)(void* host, uint64_t hash, FONativeBuffer* text);

    int32_t (*GetGlobalEntity)(void* host, FONativeEntity* entity);
    void (*AddEntityRef)(void* host, FONativeEntity entity);
    void (*ReleaseEntityRef)(void* host, FONativeEntity entity);
    int32_t (*GetEntityInfo)(void* host, FONativeEntity entity, FONativeEntityInfo* info);

    int32_t (*GetProperty)(void* host, FONativeEntity entity, int32_t property_id, FONativeSink* result);
    int32_t (*SetProperty)(void* host, FONativeEntity entity, int32_t property_id, FONativeBuffer value);

    // Writes the encoded mutable arguments in declaration order, then the return value
    int32_t (*CallMethod)(void* host, int32_t method_id, FONativeEntity self, FONativeBuffer args, FONativeSink* result);

    int32_t (*SubscribeEvent)(void* host, FONativeEntity entity, int32_t event_id, int32_t priority, FONativeCallback callback, void* context, FONativeContextRelease release, uint64_t* subscription);
    int32_t (*UnsubscribeEvent)(void* host, FONativeEntity entity, int32_t event_id, uint64_t subscription);
    int32_t (*FireEvent)(void* host, FONativeEntity entity, int32_t event_id, FONativeBuffer args, int32_t* stopped);

    // `signature` is the metadata spelling `ret(arg0,arg1,...)`
    int32_t (*CreateScriptFunc)(void* host, FONativeBuffer name, FONativeBuffer signature, int32_t register_globally, FONativeCallback callback, void* context, FONativeContextRelease release, FONativeScriptFunc* func);
    int32_t (*FindScriptFunc)(void* host, FONativeBuffer name, FONativeBuffer signature, FONativeScriptFunc* func);
    int32_t (*CallScriptFunc)(void* host, FONativeScriptFunc func, FONativeBuffer args, FONativeSink* result);

    // Handler arguments start with the caller entity handle, followed by the remote-call payload
    int32_t (*SendRemoteCall)(void* host, uint64_t name_hash, FONativeEntity caller, FONativeBuffer args);
    int32_t (*BindRemoteCall)(void* host, uint64_t name_hash, FONativeCallback callback, void* context, FONativeContextRelease release);

    // Settings travel as their configuration text
    int32_t (*GetSetting)(void* host, int32_t setting_id, FONativeSink* result);
    int32_t (*SetSetting)(void* host, int32_t setting_id, FONativeBuffer value);
} FONativeScriptHostApi;

typedef struct FONativeScriptModuleInfo
{
    uint32_t StructSize;
    uint32_t AbiVersion;
    const char* CompatibilityVersion;
    const char* Role;
    uint64_t ManifestHash;
    int32_t (*Init)(const FONativeScriptHostApi* host, int32_t is_baker);
    void (*Shutdown)(void);
} FONativeScriptModuleInfo;

typedef const FONativeScriptModuleInfo* (*FONativeScriptGetModuleInfoFunc)(void);

#ifdef __cplusplus
}
#endif
