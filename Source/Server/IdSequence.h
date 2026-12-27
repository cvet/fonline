// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "Properties.h"

FO_BEGIN_NAMESPACE

class ServerEngine;

// Hands out ids that no other server of the same database hands out. They come from a counter in the database in blocks,
// so one request pays for many ids, and a short failure of the database does not stop those who need them
class IdSequence final
{
public:
    // While one server at a time works with the database, no id above the persistent Game property `bound_prop` is in use,
    // so a server without the counter can go on after it
    explicit IdSequence(ptr<ServerEngine> engine, string_view counter_name, ptr<const Property> bound_prop);
    IdSequence(const IdSequence&) = delete;
    IdSequence(IdSequence&&) noexcept = delete;
    auto operator=(const IdSequence&) = delete;
    auto operator=(IdSequence&&) noexcept = delete;
    ~IdSequence() = default;

    // Notes an id that is in use, but was not taken here
    void SkipId(ident_t id);
    // Without an id at hand it takes the Game lock and waits for the database, and throws when the database is away
    auto TakeId() -> ident_t;
    // Takes a block from the database, unless there are enough ids for a while
    void TakeBlock();
    // Gives the unused ids back to the database and saves the exact bound
    void ReturnBlocks();

private:
    struct IdBlock
    {
        int64_t LastTaken {};
        int64_t End {};
    };

    bool HasEnoughIds() const FO_TSA_REQUIRES(_locker);

    ptr<ServerEngine> _engine;
    string _counterName;
    ptr<const Property> _boundProp;
    int64_t _blockSize;
    mutable mutex _locker {};
    vector<IdBlock> _blocks FO_TSA_GUARDED_BY(_locker) {}; // Sorted, every block has a free id
    int64_t _lastId FO_TSA_GUARDED_BY(_locker) {}; // The highest known id in use
    bool _blockRequested FO_TSA_GUARDED_BY(_locker) {};
};

FO_END_NAMESPACE
