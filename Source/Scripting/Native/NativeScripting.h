// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_NATIVE_SCRIPTING

#include "EngineBase.h"
#include "NativeScriptAbi.h"

// Entry of the client library linked into the executable, null where the client loads it from the baked resources.
// Only the client links statically, so one executable never carries two NativeApi modules
#if FO_NATIVE_SCRIPTING_STATIC
extern "C" auto FONativeScriptGetModuleInfo_Client() -> const FONativeScriptModuleInfo*;
#define FO_NATIVE_SCRIPT_CLIENT_STATIC_ENTRY (&FONativeScriptGetModuleInfo_Client)
#else
#define FO_NATIVE_SCRIPT_CLIENT_STATIC_ENTRY (static_cast<FONativeScriptGetModuleInfoFunc>(nullptr))
#endif

FO_BEGIN_NAMESPACE

// Starts the library of `role`: a linked `static_entry` wins, else the baked one is restored into `cache_dir`.
// A role whose metadata records a library fails without it, any other role runs no native scripts
void InitNativeScripting(ptr<EngineMetadata> meta, nptr<GlobalSettings> settings, const FileSystem& resources, string_view cache_dir, string_view role, FONativeScriptGetModuleInfoFunc static_entry);

// Whether the statically linked library comes from another bake than the server runs, so the client has to be
// replaced; false without a static library, which then arrives with the resources
auto IsNativeScriptLibraryOutdated(FONativeScriptGetModuleInfoFunc static_entry, string_view server_metadata_version) -> bool;

FO_END_NAMESPACE

#endif
