// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "DataBase.h"

FO_BEGIN_NAMESPACE

namespace DataBaseMemory
{
    // Databases of one process that name the same storage share its records, an unnamed storage is private
    auto Create(ptr<DataBaseSettings> db_settings, string_view storage_name, DataBasePanicCallback panic_callback) -> unique_ptr<DataBaseImpl>;
}

FO_END_NAMESPACE
