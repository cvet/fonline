// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(WorldChangeBanException);

// Scripts that run below an active ban on this call stack can neither change which entities exist and who holds them nor
// give locks away, so native code may keep using its entities after a property write or a predicate without new checks
class FO_LTA_TRUSTED(BanStopsChanges, "e4d457b9") WorldChangeBan final
{
public:
    WorldChangeBan() noexcept;
    WorldChangeBan(const WorldChangeBan&) = delete;
    WorldChangeBan(WorldChangeBan&&) noexcept = delete;
    auto operator=(const WorldChangeBan&) = delete;
    auto operator=(WorldChangeBan&&) noexcept = delete;
    ~WorldChangeBan();

    [[nodiscard]] static auto IsActive() noexcept -> bool;

    // Every operation that adds, moves, links or destroys entities calls it before it changes anything
    static void VerifyInactive();
};

FO_END_NAMESPACE
