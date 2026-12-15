// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_NATIVE_SCRIPTING

#include "EngineBase.h"
#include "NativeScriptAbi.h"

FO_BEGIN_NAMESPACE

// Entry of the `role` library linked into this executable, null for a role it loads from the resources. Defined by
// the application (Source/Applications/NativeScriptLinkedLibrary.cpp), whose build links at most one role
auto GetLinkedNativeScriptLibrary(string_view role) -> FONativeScriptGetModuleInfoFunc;

// Starts the library of `role`: a `linked_entry` wins, else the baked one is restored into `cache_dir`.
// A role whose metadata records a library fails without it, any other role runs no native scripts
void InitNativeScripting(ptr<EngineMetadata> meta, nptr<GlobalSettings> settings, const FileSystem& resources, string_view cache_dir, string_view role, FONativeScriptGetModuleInfoFunc linked_entry);

// Whether the linked library comes from another bake than the server runs, so the executable has to be replaced;
// false without a linked library, which then arrives with the resources
auto IsNativeScriptLibraryOutdated(FONativeScriptGetModuleInfoFunc linked_entry, string_view server_metadata_version) -> bool;

FO_END_NAMESPACE

#endif
