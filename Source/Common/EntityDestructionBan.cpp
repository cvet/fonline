// FOnline Engine
// SPDX-License-Identifier: MIT

#include "EntityDestructionBan.h"

FO_BEGIN_NAMESPACE

// The depth belongs to a call stack, and one call stack never crosses engines
static thread_local int32_t ActiveBans {};

EntityDestructionBan::EntityDestructionBan() noexcept
{
    ActiveBans++;
}

EntityDestructionBan::~EntityDestructionBan()
{
    ActiveBans--;
}

void EntityDestructionBan::VerifyInactive()
{
    if (ActiveBans != 0) {
        throw EntityDestructionBanException("Entities cannot be destroyed while the engine writes a property or asks a predicate, do it from an event or a time event");
    }
}

FO_END_NAMESPACE
