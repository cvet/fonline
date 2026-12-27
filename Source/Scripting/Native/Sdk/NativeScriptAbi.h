// FOnline Engine
// SPDX-License-Identifier: MIT

// C boundary between the engine and a native script library. The header is standalone: script libraries
// compile it without engine headers, so the library depends only on this contract and its own toolchain

#pragma once

#include <stddef.h>
#include <stdint.h>

// Layout version of every structure, callback and value encoding declared here. The engine compatibility
// version hashes this value, so a change here also changes FO_COMPATIBILITY_VERSION
#define FO_NATIVE_SCRIPT_ABI_VERSION 13u

// Exported entry point of a shared script library; a statically linked library appends `_<Role>`
#define FO_NATIVE_SCRIPT_ENTRY_NAME "FONativeScriptGetModuleInfo"

#define FO_NATIVE_SCRIPT_OK 0
#define FO_NATIVE_SCRIPT_ERROR 1

// Receivers of an outbound remote call: the client or server of the caller, or every observer of a server critter
#define FO_NATIVE_REMOTE_CALL_OWNER 0
#define FO_NATIVE_REMOTE_CALL_OBSERVERS 1

// Read-only hooks receive borrowed entity handles and plain values in the listed order
// Server: map, observer critter, target critter -> CritterVisibilityMode
#define FO_NATIVE_HOOK_SERVER_CRITTER_VISIBILITY 0
// Server: map, observer critter, item on the map -> bool
#define FO_NATIVE_HOOK_SERVER_ITEM_VISIBILITY 1
// Server: map, nullable view context, target critter; view hex x, y -> CritterVisibilityMode
#define FO_NATIVE_HOOK_SERVER_VIEW_MAP_CRITTER_VISIBILITY 2
// Server: map, nullable view context, item on the map; view hex x, y -> bool
#define FO_NATIVE_HOOK_SERVER_VIEW_MAP_ITEM_VISIBILITY 3
// Server: item in a critter inventory -> bool, the same answer for every observer
#define FO_NATIVE_HOOK_SERVER_INVENTORY_ITEM_VISIBILITY 4
#define FO_NATIVE_HOOK_COUNT 5

#define FO_NATIVE_HOOK_MAX_ENTITIES 4
#define FO_NATIVE_HOOK_MAX_VALUES 4

#ifdef __cplusplus
extern "C"
{
#endif

    // Engine entity handle; a handle the library keeps beyond one call holds a reference through AddEntityRef
    typedef struct FONativeEntityOpaque* FONativeEntity;

    // Object of an engine RefType; a handle the library keeps beyond one call holds a reference through AddRefObjectRef
    typedef struct FONativeRefObjectOpaque* FONativeRefObject;

    // Engine script function descriptor. One the library creates stays valid until the library releases it, and an
    // engine-held copy keeps it running beyond that; one the library finds or receives is not released
    typedef struct FONativeScriptFuncOpaque* FONativeScriptFunc;

    // Read-only byte range; text is UTF-8 without a terminator
    typedef struct FONativeBuffer
    {
        const uint8_t* Data;
        uint64_t Size;
    } FONativeBuffer;

    // Output storage owned by the caller: the writer reserves the exact encoded size once and fills it before returning
    typedef struct FONativeSink
    {
        void* Context;
        uint8_t* (*Reserve)(void* context, uint64_t size);
    } FONativeSink;

    // Values travel in the remote-call wire format, entities as reference-counted handles

    // Library callback; `args` holds the encoded arguments. On success `result` receives the encoded return value (an
    // event callback its int32 chain result when it has one, then its mutable arguments), on failure the error message
    typedef int32_t (*FONativeCallback)(void* context, FONativeBuffer args, FONativeSink* result);

    // Releases a callback context when the host drops the subscription, handler or script function. The host owns a
    // context from the call that receives it and releases it exactly once, also when that call fails
    typedef void (*FONativeContextRelease)(void* context);

    // Arguments of a hook call; slots the hook does not use are null or zero
    typedef struct FONativeHookArgs
    {
        FONativeEntity Entities[FO_NATIVE_HOOK_MAX_ENTITIES];
        int32_t Values[FO_NATIVE_HOOK_MAX_VALUES];
    } FONativeHookArgs;

    // Library hook; writes the result of the hook into `result`, on failure the error message into `error`
    typedef int32_t (*FONativeHookCallback)(void* context, const FONativeHookArgs* args, int64_t* result, FONativeSink* error);

    typedef struct FONativeEntityInfo
    {
        uint64_t Id;
        uint64_t ProtoId;
        uint64_t TypeName;
        int32_t IsDestroying;
        int32_t IsDestroyed;
    } FONativeEntityInfo;

    // Every function returning int32_t returns FO_NATIVE_SCRIPT_OK or FO_NATIVE_SCRIPT_ERROR; GetLastError copies
    // the message of the last failed call on the calling thread. Identifiers index the manifest of the library role
    typedef struct FONativeScriptHostApi
    {
        uint32_t StructSize;
        uint32_t AbiVersion;
        void* Host;

        int32_t (*GetLastError)(void* host, FONativeSink* message);
        void (*Log)(void* host, FONativeBuffer message);

        uint64_t (*ToHash)(void* host, FONativeBuffer text);
        int32_t (*ResolveHash)(void* host, uint64_t hash, FONativeSink* text);

        // The returned handle carries a reference the library adopts
        int32_t (*GetGlobalEntity)(void* host, FONativeEntity* entity);
        void (*AddEntityRef)(void* host, FONativeEntity entity);
        void (*ReleaseEntityRef)(void* host, FONativeEntity entity);
        int32_t (*GetEntityInfo)(void* host, FONativeEntity entity, FONativeEntityInfo* info);
        // The engine name the logs print for the entity
        int32_t (*GetEntityName)(void* host, FONativeEntity entity, FONativeSink* name);

        // Prototype of an entity type or entry of a fixed type by its name hash, null when there is none;
        // `entity_type_id` indexes the manifest entity types. Returned handles carry references the library adopts
        int32_t (*GetProto)(void* host, int32_t entity_type_id, uint64_t proto_id, FONativeEntity* proto);
        // Every prototype of the type ordered by name, encoded as an entity array
        int32_t (*GetProtos)(void* host, int32_t entity_type_id, FONativeSink* protos);

        // Inner entities under a manifest holder entry, encoded as an entity array in their engine order
        int32_t (*GetInnerEntities)(void* host, FONativeEntity holder, int32_t holder_entry_id, FONativeSink* entities);
        // The inner entity with this identifier, null when the entry holds none
        int32_t (*GetInnerEntity)(void* host, FONativeEntity holder, int32_t holder_entry_id, uint64_t id, FONativeEntity* entity);
        // Server only; `proto_id` is zero for a target type without prototypes
        int32_t (*CreateInnerEntity)(void* host, FONativeEntity holder, int32_t holder_entry_id, uint64_t proto_id, FONativeEntity* entity);

        int32_t (*GetProperty)(void* host, FONativeEntity entity, int32_t property_id, FONativeSink* result);
        int32_t (*SetProperty)(void* host, FONativeEntity entity, int32_t property_id, FONativeBuffer value);
        // A scalar property the manifest marks plain travels as its `size` raw bytes, without an encoded value
        int32_t (*GetPlainProperty)(void* host, FONativeEntity entity, int32_t property_id, void* data, uint64_t size);
        int32_t (*SetPlainProperty)(void* host, FONativeEntity entity, int32_t property_id, const void* data, uint64_t size);
        // Plain properties of one entity read at once: their raw bytes in `property_ids` order without padding
        int32_t (*GetPlainProperties)(void* host, FONativeEntity entity, const int32_t* property_ids, int32_t count, void* data, uint64_t size);

        // Accepted only while the library initializes; arguments are the borrowed entity handle, then for a setter the
        // incoming value. A getter writes the value of a virtual property, a setter the value to store
        int32_t (*SetPropertyGetter)(void* host, int32_t property_id, FONativeCallback callback, void* context, FONativeContextRelease release);
        int32_t (*AddPropertySetter)(void* host, int32_t property_id, FONativeCallback callback, void* context, FONativeContextRelease release);
        int32_t (*AddPropertyPostSetter)(void* host, int32_t property_id, FONativeCallback callback, void* context, FONativeContextRelease release);

        // Writes the return value, then the mutable arguments in declaration order
        int32_t (*CallMethod)(void* host, int32_t method_id, FONativeEntity self, FONativeBuffer args, FONativeSink* result);

        // `ref_type_id` indexes the manifest RefTypes; a created object carries a reference the library adopts
        void (*AddRefObjectRef)(void* host, int32_t ref_type_id, FONativeRefObject object);
        void (*ReleaseRefObjectRef)(void* host, int32_t ref_type_id, FONativeRefObject object);
        int32_t (*CreateRefObject)(void* host, int32_t ref_type_id, FONativeRefObject* object);
        // A method of a RefType object; results as CallMethod writes them
        int32_t (*CallRefObjectMethod)(void* host, int32_t method_id, FONativeRefObject self, FONativeBuffer args, FONativeSink* result);

        // Arguments of an entity event start with the owner entity; a global event passes only its declared arguments
        int32_t (*SubscribeEvent)(void* host, FONativeEntity entity, int32_t event_id, int32_t priority, int32_t has_result, FONativeCallback callback, void* context, FONativeContextRelease release, uint64_t* subscription);
        int32_t (*UnsubscribeEvent)(void* host, FONativeEntity entity, int32_t event_id, uint64_t subscription);
        // Writes the mutable arguments in declaration order, as the handlers left them
        int32_t (*FireEvent)(void* host, FONativeEntity entity, int32_t event_id, FONativeBuffer args, int32_t* stopped, FONativeSink* mutable_args);

        // `signature` is the metadata callback spelling `callback(ret,arg0,arg1,...)`, with `void` for no result
        int32_t (*CreateScriptFunc)(void* host, FONativeBuffer name, FONativeBuffer signature, int32_t register_globally, FONativeCallback callback, void* context, FONativeContextRelease release, FONativeScriptFunc* func);
        int32_t (*FindScriptFunc)(void* host, FONativeBuffer name, FONativeBuffer signature, FONativeScriptFunc* func);
        int32_t (*CallScriptFunc)(void* host, FONativeScriptFunc func, FONativeBuffer args, FONativeSink* result);
        // Drops the library reference to a function it created, once; a global function stays until engine shutdown
        void (*ReleaseScriptFunc)(void* host, FONativeScriptFunc func);
        // Runs a function without arguments or result with the module initializers of every backend, in ascending
        // `priority`, where Managed initializers take 0; accepted only while the library initializes
        int32_t (*AddInitFunc)(void* host, FONativeScriptFunc func, int32_t priority);

        // Handler arguments start with the nullable caller entity handle, followed by the remote-call payload. Sending
        // takes an outbound call identifier and an FO_NATIVE_REMOTE_CALL_* audience, binding and loopback an inbound one
        int32_t (*SendRemoteCall)(void* host, int32_t remote_call_id, FONativeEntity caller, FONativeBuffer args, int32_t audience);
        int32_t (*BindRemoteCall)(void* host, int32_t remote_call_id, FONativeCallback callback, void* context, FONativeContextRelease release);
        // Dispatches an inbound call of this role through the engine inbound path in-process, as the network would
        int32_t (*LoopbackRemoteCall)(void* host, int32_t remote_call_id, FONativeEntity caller, FONativeBuffer args);

        // Settings are read-only configuration and travel as their configuration text
        int32_t (*GetSetting)(void* host, int32_t setting_id, FONativeSink* result);

        // Claims an FO_NATIVE_HOOK_* hook of the library role; accepted only while the library initializes, once per hook
        int32_t (*SetHook)(void* host, int32_t hook_id, FONativeHookCallback callback, void* context, FONativeContextRelease release);
    } FONativeScriptHostApi;

    // One library serves every engine of the process: Init creates the state of one engine and Shutdown releases it
    // while the host is still alive. An Init failure writes the UTF-8 message into `error`
    typedef struct FONativeScriptModuleInfo
    {
        uint32_t StructSize;
        uint32_t AbiVersion;
        const char* CompatibilityVersion;
        // Metadata version of the bake the library was generated in
        const char* MetadataVersion;
        const char* Role;
        uint64_t ManifestHash;
        int32_t (*Init)(const FONativeScriptHostApi* host, void** instance, FONativeSink* error);
        void (*Shutdown)(void* instance);
    } FONativeScriptModuleInfo;

    typedef const FONativeScriptModuleInfo* (*FONativeScriptGetModuleInfoFunc)(void);

#ifdef __cplusplus
}
#endif
