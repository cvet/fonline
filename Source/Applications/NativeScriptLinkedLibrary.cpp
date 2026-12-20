// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "NativeScripting.h"

#if FO_NATIVE_SCRIPTING

// Each application compiles this file with the role its build links (FO_NATIVE_SCRIPT_LINKED_ROLE), so one executable
// carries at most one NativeApi module and every other role it hosts loads its library from the resources
#ifdef FO_NATIVE_SCRIPT_LINKED_ROLE
extern "C" auto FO_CONCAT(FONativeScriptGetModuleInfo_, FO_NATIVE_SCRIPT_LINKED_ROLE)() -> const FONativeScriptModuleInfo*;
#endif

FO_BEGIN_NAMESPACE

auto GetLinkedNativeScriptLibrary(string_view role) -> FONativeScriptGetModuleInfoFunc
{
#ifdef FO_NATIVE_SCRIPT_LINKED_ROLE
    if (role == FO_STRINGIFY(FO_NATIVE_SCRIPT_LINKED_ROLE)) {
        return &FO_CONCAT(FONativeScriptGetModuleInfo_, FO_NATIVE_SCRIPT_LINKED_ROLE);
    }
#else
    ignore_unused(role);
#endif

    return nullptr;
}

FO_END_NAMESPACE

#endif
