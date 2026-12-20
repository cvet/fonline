// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ResourceDefaults.h"

FO_BEGIN_NAMESPACE

namespace ResourceExtensions
{
    auto MakePackOutputName(string_view pack_name, string_view extension) -> string
    {
        return strex("{}.{}", pack_name, extension).str();
    }

#if FO_NATIVE_SCRIPTING
    auto IsNativeScriptModule(string_view path) -> bool
    {
        string ext {strex(path).get_file_extension().str()};
        return ext == Cppm || ext == Ixx;
    }
#endif
}

FO_END_NAMESPACE
