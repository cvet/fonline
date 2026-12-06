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

// Starts the native script library of `role` and registers its backend; a statically linked `static_entry` wins,
// otherwise the baked library is restored into `cache_dir` first. A role without a library runs no native scripts
void InitNativeScripting(ptr<EngineMetadata> meta, nptr<GlobalSettings> settings, const FileSystem& resources, string_view cache_dir, string_view role, FONativeScriptGetModuleInfoFunc static_entry);

FO_END_NAMESPACE

#endif
