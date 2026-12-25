// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(EntityDestructionBanException);

// Scripts that run below an active ban on this call stack cannot destroy server entities, so native code may keep
// using its entities after a property write or a predicate without checking them again
class EntityDestructionBan final
{
public:
    EntityDestructionBan() noexcept;
    EntityDestructionBan(const EntityDestructionBan&) = delete;
    EntityDestructionBan(EntityDestructionBan&&) noexcept = delete;
    auto operator=(const EntityDestructionBan&) = delete;
    auto operator=(EntityDestructionBan&&) noexcept = delete;
    ~EntityDestructionBan();

    // Every destruction entry point calls it before it changes anything
    static void VerifyInactive();
};

FO_END_NAMESPACE
