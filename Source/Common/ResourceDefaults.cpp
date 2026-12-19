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
}

FO_END_NAMESPACE
