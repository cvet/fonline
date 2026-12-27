// FOnline Engine
// SPDX-License-Identifier: MIT

#include "IdSequence.h"

#include "Server.h"

FO_BEGIN_NAMESPACE

IdSequence::IdSequence(ptr<ServerEngine> engine, string_view counter_name, ptr<const Property> bound_prop) :
    _engine {engine},
    _counterName {counter_name},
    _boundProp {bound_prop},
    _blockSize {engine->Settings->Server.EntityIdReserveBatch}
{
    FO_VERIFY_AND_THROW(_blockSize > 0, "Entity id reserve batch must be positive", _blockSize);
}

void IdSequence::SkipId(ident_t id)
{
    int64_t id_num {id.underlying_value()};

    scoped_lock locker {_locker};

    _lastId = std::max(_lastId, id_num);

    for (auto it {_blocks.begin()}; it != _blocks.end(); ++it) {
        if (id_num <= it->LastTaken || id_num > it->End) {
            continue;
        }

        it->LastTaken = id_num;

        if (it->LastTaken == it->End) {
            _blocks.erase(it);
        }

        break;
    }
}

auto IdSequence::TakeId() -> ident_t
{
    while (true) {
        int64_t id_num {0};
        bool request_block {false};

        {
            scoped_lock locker {_locker};

            if (!_blocks.empty()) {
                auto& block {_blocks.front()};
                id_num = ++block.LastTaken;
                _lastId = std::max(_lastId, id_num);

                if (block.LastTaken == block.End) {
                    _blocks.erase(_blocks.begin());
                }

                request_block = !_blockRequested && !HasEnoughIds();
                _blockRequested = _blockRequested || request_block;
            }
        }

        if (request_block && !_engine->RequestIdBlock(this)) {
            scoped_lock locker {_locker};

            _blockRequested = false;
        }

        if (id_num != 0) {
            return ident_t {id_num};
        }

        TakeBlock();
    }
}

void IdSequence::TakeBlock()
{
    FO_TRACE_ZONE(Database);

    int64_t last_id {0};

    {
        scoped_lock locker {_locker};

        // Whatever becomes of this block, the next shortage asks again
        _blockRequested = false;

        if (HasEnoughIds()) {
            return;
        }

        last_id = _lastId;
    }

    // Threads without ids don't wait for each other: one of them may hold the Game lock that the rest need below
    int64_t block_begin {_engine->DbStorage.AdvanceCounter(_engine->CountersCollectionName, _counterName, _blockSize, last_id)};
    int64_t block_end {checked_add(block_begin, _blockSize)};

    _engine->LockForPropertyAccess();
    auto unlock_game {scope_exit([this]() noexcept { _engine->UnlockForPropertyAccess(); })};

    // The bound is saved before any id of the block is in use, so a crash cannot keep an id above it
    if (_engine->GetProperties()->GetValueFast<ident_t>(_boundProp).underlying_value() < block_end) {
        _engine->GetPropertiesForEdit()->SetValue(_boundProp, ident_t {block_end});
    }

    scoped_lock locker {_locker};

    IdBlock block {.LastTaken = std::clamp(_lastId, block_begin, block_end), .End = block_end};

    if (block.LastTaken != block.End) {
        _blocks.insert(std::ranges::upper_bound(_blocks, block.End, {}, &IdBlock::End), block);
    }
}

void IdSequence::ReturnBlocks()
{
    FO_TRACE_ZONE(Database);

    // A block that is being taken needs this lock to save its bound, so it saves the bound over the exact one
    _engine->LockForPropertyAccess();
    auto unlock_game {scope_exit([this]() noexcept { _engine->UnlockForPropertyAccess(); })};

    vector<IdBlock> blocks {};

    {
        scoped_lock locker {_locker};

        blocks.swap(_blocks);
    }

    // The newest block goes first, and the counter takes back only what no other server has overtaken
    safe_call([&]() {
        while (!blocks.empty() && _engine->DbStorage.InValidState()) {
            // Lost when the outcome is unknown: the counter could have got these ids back
            IdBlock block {blocks.back()};
            blocks.pop_back();

            if (!_engine->DbStorage.RewindCounter(_engine->CountersCollectionName, _counterName, block.End, block.LastTaken + 1)) {
                blocks.emplace_back(block);
                break;
            }
        }
    });

    int64_t bound {0};

    {
        scoped_lock locker {_locker};

        bound = blocks.empty() ? _lastId : std::max(_lastId, blocks.back().End);
        _blocks = std::move(blocks);
    }

    _engine->GetPropertiesForEdit()->SetValue(_boundProp, ident_t {bound});
}

bool IdSequence::HasEnoughIds() const
{
    int64_t free_ids {0};

    for (const auto& block : _blocks) {
        free_ids += block.End - block.LastTaken;
    }

    return free_ids >= std::max(_blockSize / 2, int64_t {1});
}

FO_END_NAMESPACE
