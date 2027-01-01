// FOnline Engine
// SPDX-License-Identifier: MIT

#include "WorldChangeBan.h"

FO_BEGIN_NAMESPACE

static thread_local int32_t ActiveBans {};

WorldChangeBan::WorldChangeBan() noexcept
{
    ActiveBans++;
}

WorldChangeBan::~WorldChangeBan()
{
    ActiveBans--;
}

auto WorldChangeBan::IsActive() noexcept -> bool
{
    return ActiveBans != 0;
}

void WorldChangeBan::VerifyInactive()
{
    if (IsActive()) {
        throw WorldChangeBanException("Entities cannot be added, moved or destroyed while the engine writes a property or asks a predicate, do it from an event or a time event");
    }
}

FO_END_NAMESPACE
