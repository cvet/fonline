// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "DataBase.h"

FO_BEGIN_NAMESPACE

namespace DataBaseMemory
{
    // What a test lets happen to a change
    enum class WriteFate : uint8_t
    {
        Apply,
        Fail, // The storage does not get it, the writer gets an error
        LoseAnswer, // The storage gets it, the writer gets an error
        Vanish, // The storage does not get it, the writer believes that it has: from outside the process looks dead
    };

    // The writer is known by its settings. Marks come as updates without a document, with the new mark in `KnownMark`
    using WriteHook = function<WriteFate(ptr<const DataBaseSettings> writer, const_span<DataBaseWrite> writes)>;
    using ReadHook = function<void(ptr<const DataBaseSettings> reader, string_view collection_name, const_span<DataBaseKey> ids)>;

    // Databases of one process that name the same storage share its records, an unnamed storage is private
    auto Create(ptr<DataBaseSettings> db_settings, string_view storage_name, DataBasePanicCallback panic_callback) -> unique_ptr<DataBaseImpl>;

    // Asked before every change of the named storage, and without writes before a reconnection. The storage has to be open.
    // Several writers may ask at once, and a hook that waits holds only the one that has asked
    void SetWriteHook(string_view storage_name, WriteHook hook);
    // Called before every read of records by their keys, under the same conditions
    void SetReadHook(string_view storage_name, ReadHook hook);
}

FO_END_NAMESPACE
