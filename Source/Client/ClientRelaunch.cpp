// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ClientRelaunch.h"

FO_BEGIN_NAMESPACE

static constexpr const char* RelaunchTicketVariable {"FO_CLIENT_RELAUNCH"};
// A native update may be followed by one for the settings, and a server may publish again meanwhile. More restarts in a
// row mean that the update does not take, and only the player can break that circle
static constexpr int32_t MaxRelaunchesInRow {3};
static constexpr int32_t RelaunchWaitMs {15000};
static constexpr int32_t RelaunchWaitStepMs {20};

static auto ReadRelaunchTicket() noexcept -> optional<ClientRelaunchTicket>;

auto FormatClientRelaunchTicket(const ClientRelaunchTicket& ticket) -> string
{
    return strex("{}:{}:{}", ticket.Parent.pid, ticket.Parent.start_time, ticket.Generation).str();
}

auto ParseClientRelaunchTicket(string_view text) noexcept -> optional<ClientRelaunchTicket>
{
    ClientRelaunchTicket ticket {};
    const char* end {text.data() + text.size()};

    auto pid {std::from_chars(text.data(), end, ticket.Parent.pid)};

    if (pid.ec != std::errc {} || pid.ptr == end || *pid.ptr != ':') {
        return std::nullopt;
    }

    auto start_time {std::from_chars(pid.ptr + 1, end, ticket.Parent.start_time)};

    if (start_time.ec != std::errc {} || start_time.ptr == end || *start_time.ptr != ':') {
        return std::nullopt;
    }

    auto generation {std::from_chars(start_time.ptr + 1, end, ticket.Generation)};

    if (generation.ec != std::errc {} || generation.ptr != end || ticket.Parent.pid <= 0 || ticket.Generation <= 0) {
        return std::nullopt;
    }

    return ticket;
}

auto GetClientRelaunchGeneration() noexcept -> int32_t
{
    auto ticket {ReadRelaunchTicket()};
    return ticket.has_value() ? ticket->Generation : 0;
}

void WaitForRelaunchingClient() noexcept
{
    auto ticket {ReadRelaunchTicket()};

    if (!ticket.has_value()) {
        return;
    }

    nanotime deadline {nanotime::now() + std::chrono::milliseconds {RelaunchWaitMs}};

    while (platform::is_process_running(ticket->Parent) && nanotime::now() < deadline) {
        coarse_sleep(std::chrono::milliseconds {RelaunchWaitStepMs});
    }
}

auto RelaunchClient(int32_t generation) noexcept -> bool
{
    if (generation >= MaxRelaunchesInRow) {
        logging::write(logging::type::warning, "Client relaunch: refused after {} restarts in a row", generation);
        return false;
    }

    optional<int64_t> process_id {};

    safe_call([&] {
        ClientRelaunchTicket ticket {.Parent = platform::get_current_process_identity(), .Generation = generation + 1};
        process_id = platform::start_another_instance(RelaunchTicketVariable, FormatClientRelaunchTicket(ticket));
    });

    if (!process_id.has_value()) {
        logging::write(logging::type::warning, "Client relaunch: can't start another instance");
        return false;
    }

    logging::write("Client relaunch: started process {}, restart {} in a row", process_id.value(), generation + 1);
    return true;
}

static auto ReadRelaunchTicket() noexcept -> optional<ClientRelaunchTicket>
{
    auto text {make_nptr(std::getenv(RelaunchTicketVariable))};
    return text ? ParseClientRelaunchTicket(text.get()) : std::nullopt;
}

FO_END_NAMESPACE
