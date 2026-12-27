// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

FO_BEGIN_NAMESPACE

// Frame of the standalone client: brings the resources up to date, then creates the client and runs its loop
void ClientFrame() noexcept;
void CleanupClient() noexcept;

// Set when the updater has staged a new client runtime: the host has to promote it and end the process
auto GetClientReloadPath() noexcept -> const optional<string>&;

FO_END_NAMESPACE
