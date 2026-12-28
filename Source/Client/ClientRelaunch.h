// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

FO_BEGIN_NAMESPACE

// What a client hands to the copy of itself it starts to apply an update: whom to wait for before touching the shared
// files, and how many such restarts in a row have brought the player here
struct ClientRelaunchTicket
{
    platform::process_identity Parent {};
    int32_t Generation {};
};

auto FormatClientRelaunchTicket(const ClientRelaunchTicket& ticket) -> string;
auto ParseClientRelaunchTicket(string_view text) noexcept -> optional<ClientRelaunchTicket>;

// Zero for a client the player started
auto GetClientRelaunchGeneration() noexcept -> int32_t;

// Lets the client that started this one finish its exit, for a bounded time. Returns at once in any other client
void WaitForRelaunchingClient() noexcept;

// Starts this client again, or refuses when the restarts in a row reached their limit or the platform can't do it.
// The caller quits after a success and asks the player to restart after a refusal
auto RelaunchClient(int32_t generation) noexcept -> bool;

FO_END_NAMESPACE
