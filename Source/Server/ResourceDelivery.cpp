// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ResourceDelivery.h"

#include "ClientDataValidation.h"
#include "DiskFileSystem.h"

FO_BEGIN_NAMESPACE

// A reply wakes the thread at once, and this catches what sends no signal: a drained transport or a passed pause
static constexpr std::chrono::milliseconds TRANSFER_POLL_PERIOD {10};
static constexpr std::chrono::milliseconds STALL_CHECK_PERIOD {1000};
// A route that became longer for good is taken for the usual one after this time
static constexpr std::chrono::seconds USUAL_DELAY_LIFETIME {30};
// Awaited resources may hold back a ping for this part of its period, preloaded ones a movement for this part of its tolerance
static constexpr int32_t AWAITED_PING_SHARE {4};
static constexpr int32_t PRELOAD_LATENESS_SHARE {3};
// A lost packet makes a portion late, and once most of this many are late, so is a ping that goes behind them
static constexpr size_t DELAY_SAMPLES {4};
// The rate limit is kept over this part of a second, so that one pass cannot spend a whole second at once
static constexpr int64_t RATE_BURST_SHARE {10};

ResourceDelivery::ResourceDelivery(ptr<const ServerNetworkSettings> settings, string_view resources_dir) :
    _settings {settings}
{
    LoadResources(resources_dir);
}

ResourceDelivery::~ResourceDelivery()
{
    _stopped = true;
}

void ResourceDelivery::Stop()
{
    FO_TRACE_ZONE(Network);

    _stopped = true;
    _thread.clear();
}

auto ResourceDelivery::HasResources(string_view resources_dir) -> bool
{
    return fs::exists(strex(resources_dir).combine_path(ON_DEMAND_INDEX_FILE_NAME).str());
}

auto ResourceDelivery::GetDiagnostics() const -> Diagnostics
{
    scoped_lock locker {_locker};

    Diagnostics diagnostics {
        .Resources = _resources.size(),
        .Players = _players.size(),
        .SentBytes = _sentBytes,
        .SentResources = _sentResources,
    };

    for (const PlayerDelivery& player : _players | std::views::values) {
        diagnostics.Waits += player.Waits.size();
        diagnostics.QueuedResources += player.Link.Awaited.size() + player.Link.Shown.size() + player.Link.Preloaded.size();
    }

    return diagnostics;
}

auto ResourceDelivery::GetMissingSize(ident_t player_id, const shared_ptr<ServerConnection>& connection, string_view owner_type, const vector<string>& owner_ids) -> optional<uint64_t>
{
    FO_TRACE_ZONE(Network);

    vector<uint32_t> resources {CollectResources(owner_type, owner_ids)};

    if (resources.empty()) {
        return 0;
    }

    scoped_lock locker {_locker};

    auto player {FindTransfer(player_id, connection)};

    if (!player || !player->Link.HeldKnown) {
        return std::nullopt;
    }

    uint64_t missing_size {0};

    for (uint32_t resource_index : resources) {
        if (player->Link.States[resource_index] == ResourceState::Held) {
            continue;
        }

        missing_size += _resources[resource_index].Entry.StoredSize;

        if (auto it {player->Link.Offsets.find(resource_index)}; it != player->Link.Offsets.end()) {
            missing_size -= it->second;
        }
    }

    return missing_size;
}

void ResourceDelivery::Preload(ident_t player_id, const shared_ptr<ServerConnection>& connection, string_view owner_type, const vector<string>& owner_ids)
{
    FO_TRACE_ZONE(Network);

    vector<uint32_t> resources {CollectResources(owner_type, owner_ids)};

    {
        scoped_lock locker {_locker};

        if (resources.empty() && !FindTransfer(player_id, connection)) {
            return;
        }

        PlayerDelivery& player {GetPlayer(player_id, connection)};

        // What was asked for last is wanted first: the player has moved on from the places asked for before
        player.Link.Preloaded.clear();

        for (uint32_t resource_index : resources) {
            player.Link.Preloaded.emplace_back(resource_index);
        }
    }

    RequestPump();
}

void ResourceDelivery::Require(ident_t player_id, const shared_ptr<ServerConnection>& connection, string_view owner_type, const vector<string>& owner_ids, WaitCallback callback)
{
    FO_TRACE_ZONE(Network);

    FO_VERIFY_AND_THROW(callback, "Wait for resources has no callback", player_id, owner_type);

    vector<uint32_t> resources {CollectResources(owner_type, owner_ids)};

    if (resources.empty()) {
        callback(ResourceWaitResult::Received);
        return;
    }

    vector<FinishedWait> finished {};

    {
        scoped_lock locker {_locker};

        PlayerDelivery& player {GetPlayer(player_id, connection)};
        Wait& wait {player.Waits.emplace_back(Wait {.Resources = std::move(resources), .ProgressTime = nanotime::now(), .Callback = std::move(callback)})};

        if (player.Link.HeldKnown) {
            StartWait(player, wait);
            TakeFinishedWaits(player, std::nullopt, finished);
        }
    }

    FinishWaits(finished);
    RequestPump();
}

void ResourceDelivery::ShowPlace(ident_t player_id, const shared_ptr<ServerConnection>& connection, string_view owner_type, string_view owner_id)
{
    FO_TRACE_ZONE(Network);

    if (!player_id) {
        return;
    }

    vector<uint32_t> resources {CollectResources(owner_type, {string {owner_id}})};

    {
        scoped_lock locker {_locker};

        // The former place is left behind even when the new one needs nothing
        if (resources.empty() && !FindTransfer(player_id, connection)) {
            return;
        }

        Transfer& transfer {GetPlayer(player_id, connection).Link};

        transfer.Shown.clear();
        transfer.Visible.clear();
        transfer.SeenBefore.clear();

        for (uint32_t resource_index : resources) {
            transfer.Shown.emplace_back(resource_index);
            transfer.Visible.emplace(resource_index);

            if (transfer.States[resource_index] != ResourceState::Missing) {
                transfer.SeenBefore.emplace(resource_index);
            }
        }
    }

    RequestPump();
}

void ResourceDelivery::ShowResource(ident_t player_id, const shared_ptr<ServerConnection>& connection, string_view path)
{
    FO_TRACE_ZONE(Network);

    if (!player_id) {
        return;
    }

    auto it {_paths.find(path)};

    if (it == _paths.end()) {
        return;
    }

    bool something_new {false};

    {
        scoped_lock locker {_locker};

        Transfer& transfer {GetPlayer(player_id, connection).Link};

        for (uint32_t resource_index : _resources[it->second].Closure) {
            if (transfer.Visible.emplace(resource_index).second) {
                transfer.Shown.emplace_back(resource_index);
                something_new = true;

                if (transfer.States[resource_index] != ResourceState::Missing) {
                    transfer.SeenBefore.emplace(resource_index);
                }
            }
        }
    }

    if (something_new) {
        RequestPump();
    }
}

void ResourceDelivery::ReplaceConnection(ident_t player_id, const shared_ptr<ServerConnection>& connection)
{
    FO_TRACE_ZONE(Network);

    scoped_lock locker {_locker};

    if (_players.contains(player_id)) {
        (void)GetPlayer(player_id, connection);
    }
}

void ResourceDelivery::RemovePlayer(ident_t player_id)
{
    FO_TRACE_ZONE(Network);

    vector<FinishedWait> finished {};

    {
        scoped_lock locker {_locker};

        auto it {_players.find(player_id)};

        if (it == _players.end()) {
            return;
        }

        for (Wait& wait : it->second.Waits) {
            finished.emplace_back(FinishedWait {.Callback = std::move(wait.Callback), .Result = ResourceWaitResult::PlayerLeft});
        }

        _players.erase(it);
    }

    FinishWaits(finished);
}

void ResourceDelivery::ProcessHeldResources(ident_t player_id, const shared_ptr<ServerConnection>& connection, uint64_t fingerprint, const vector<uint8_t>& bitmap)
{
    FO_TRACE_ZONE(Network);

    vector<FinishedWait> finished {};

    {
        scoped_lock locker {_locker};

        PlayerDelivery& player {GetPlayer(player_id, connection)};
        Transfer& transfer {player.Link};

        if (transfer.HeldKnown) {
            throw ClientDataValidationException("Client reports its on-demand resources again", player_id);
        }
        if (fingerprint == _fingerprint && bitmap.size() != (_resources.size() + 7) / 8) {
            throw ClientDataValidationException("Client reports a wrong number of on-demand resources", player_id, bitmap.size(), _resources.size());
        }

        transfer.HeldKnown = true;

        if (fingerprint != _fingerprint) {
            // The positions of its digests mean other resources here, so nothing can be sent to it
            logging::write(logging::type::warning, "Client {}:{} counts the on-demand resources of another build", connection->GetHost(), connection->GetPort());
            transfer.ForeignBuild = true;
            transfer.States.assign(_resources.size(), ResourceState::Failed);
        }
        else {
            for (size_t i {0}; i < _resources.size(); i++) {
                if ((bitmap[i / 8] & (1u << (i % 8))) != 0) {
                    transfer.States[i] = ResourceState::Held;
                }
            }
        }

        for (Wait& wait : player.Waits) {
            StartWait(player, wait);
        }

        TakeFinishedWaits(player, std::nullopt, finished);
    }

    FinishWaits(finished);
    RequestPump();
}

void ResourceDelivery::ProcessResourceState(ident_t player_id, const shared_ptr<ServerConnection>& connection, uint32_t resource_index, OnDemandResourceState state)
{
    FO_TRACE_ZONE(Network);

    vector<FinishedWait> finished {};

    {
        scoped_lock locker {_locker};

        if (resource_index >= _resources.size()) {
            throw ClientDataValidationException("Client reports an unknown on-demand resource", player_id, resource_index, _resources.size());
        }

        auto player {FindTransfer(player_id, connection)};

        if (!player || !player->Link.HeldKnown) {
            throw ClientDataValidationException("Client reports a resource before the ones it holds", player_id, resource_index);
        }

        // Its number means another resource here, and nothing is sent to such a client anyway
        if (player->Link.ForeignBuild) {
            return;
        }

        Transfer& transfer {player->Link};
        ResourceState& known_state {transfer.States[resource_index]};
        optional<uint32_t> failed_resource {};

        if (state == OnDemandResourceState::Held) {
            known_state = ResourceState::Held;
            transfer.Offsets.erase(resource_index);

            for (Wait& wait : player->Waits) {
                wait.Missing.erase(resource_index);
            }
        }
        else if (state == OnDemandResourceState::Dropped && known_state == ResourceState::Held) {
            bool awaited {false};

            known_state = ResourceState::Missing;

            // Things of another place may have pushed it out, so it is sent once more. What is dropped again belongs to
            // something larger than the memory, and would only push out the rest of it
            for (Wait& wait : player->Waits) {
                if (std::ranges::find(wait.Resources, resource_index) == wait.Resources.end()) {
                    continue;
                }

                wait.Missing.emplace(resource_index);

                if (wait.Returned.emplace(resource_index).second) {
                    awaited = true;
                }
                else {
                    wait.TooLarge = true;
                }
            }

            if (awaited) {
                transfer.Awaited.emplace_back(resource_index);
            }
            else if (transfer.Visible.contains(resource_index)) {
                // It may still stand there from when it was held
                if (auto it {std::ranges::find(transfer.Shown, resource_index)}; it != transfer.Shown.end()) {
                    transfer.Shown.erase(it);
                }

                if (transfer.SeenBefore.erase(resource_index) != 0) {
                    transfer.Shown.emplace_back(resource_index);
                }
                else {
                    transfer.Visible.erase(resource_index);
                }
            }
        }
        else if (state == OnDemandResourceState::Unusable && (known_state == ResourceState::Sent || known_state == ResourceState::Held)) {
            bool awaited {false};
            bool visible {transfer.Visible.contains(resource_index)};

            known_state = ResourceState::Missing;

            for (Wait& wait : player->Waits) {
                if (std::ranges::find(wait.Resources, resource_index) != wait.Resources.end()) {
                    wait.Missing.emplace(resource_index);
                    awaited = true;
                }
            }

            if ((awaited || visible) && ++transfer.Refusals[resource_index] >= MAX_REFUSALS) {
                known_state = ResourceState::Failed;
                failed_resource = resource_index;
            }
            else if (awaited) {
                transfer.Awaited.emplace_front(resource_index);
            }
            else if (visible) {
                transfer.Shown.emplace_front(resource_index);
            }
        }

        TakeFinishedWaits(*player, failed_resource, finished);
    }

    FinishWaits(finished);
    RequestPump();
}

void ResourceDelivery::ProcessBytesReceived(ident_t player_id, const shared_ptr<ServerConnection>& connection, uint64_t received_bytes)
{
    FO_TRACE_ZONE(Network);

    {
        scoped_lock locker {_locker};

        auto player {FindTransfer(player_id, connection)};

        if (!player || !player->Link.HeldKnown) {
            throw ClientDataValidationException("Client received resources nobody sent", player_id, received_bytes);
        }

        FlowControl& flow {player->Link.Flow};
        bool portion_end {std::ranges::any_of(flow.Portions, [received_bytes](const SentPortion& portion) { return portion.EndPosition == received_bytes; })};

        // Portions arrive whole, and a client that has received nothing new has nothing to report
        if (!portion_end) {
            throw ClientDataValidationException("Client counts the received resources wrongly", player_id, received_bytes, flow.ReceivedBytes, flow.SentBytes);
        }

        nanotime now {nanotime::now()};
        AdjustWindow(player->Link, received_bytes, now);

        for (Wait& wait : player->Waits) {
            wait.ProgressTime = now;
        }
    }

    RequestPump();
}

auto ResourceDelivery::MakeOwnerKey(string_view owner_type, string_view owner_id) -> string
{
    return strex("{}:{}", owner_type, owner_id).str();
}

auto ResourceDelivery::GetQueue(Transfer& transfer, Urgency urgency) -> deque<uint32_t>&
{
    switch (urgency) {
    case Urgency::Awaited:
        return transfer.Awaited;
    case Urgency::Shown:
        return transfer.Shown;
    case Urgency::Preloaded:
        return transfer.Preloaded;
    }

    FO_UNREACHABLE_PLACE();
}

void ResourceDelivery::FinishWaits(vector<FinishedWait>& finished)
{
    for (FinishedWait& wait : finished) {
        // The others still have to learn how they ended
        try {
            wait.Callback(wait.Result);
        }
        catch (const std::exception& ex) {
            exceptions::report_and_continue(ex);
        }
    }
}

void ResourceDelivery::LoadResources(string_view resources_dir)
{
    FO_TRACE_ZONE(FileSystem);

    string index_path {strex(resources_dir).combine_path(ON_DEMAND_INDEX_FILE_NAME).str()};
    optional<string> index_data {fs::read_file(index_path)};
    FO_VERIFY_AND_THROW(index_data.has_value(), "Can't read the index of on-demand resources", index_path);

    OnDemandResourceIndex index {DecodeOnDemandResourceIndex({reinterpret_cast<const uint8_t*>(index_data->data()), index_data->size()})};
    vector<uint64_t> digests {MakeOnDemandResourceDigests(index)};

    _fingerprint = MakeOnDemandResourcesFingerprint(digests);
    _resources.resize(index.Resources.size());

    map<string, ptr<const ResourcePackSource>> packs {};
    unordered_map<string, ResourcePackEntryRef> entries {};
    vector<uint32_t> digest_indices {};
    digest_indices.reserve(index.Resources.size());
    uint64_t total_size {0};

    for (const OnDemandResource& resource : index.Resources) {
        if (!packs.contains(resource.Pack)) {
            unique_ptr<ResourcePackSource> pack {safe_alloc::make_unique<ResourcePackSource>(strex(resources_dir).combine_path(strex("{}.fores", resource.Pack)).str())};

            for (ResourcePackEntryRef& entry : pack->GetEntryRefs()) {
                string path {entry.Path};
                entries.insert_or_assign(std::move(path), std::move(entry));
            }

            packs.emplace(resource.Pack, pack.as_ptr());
            _packs.emplace_back(std::move(pack));
        }

        auto entry_it {entries.find(resource.Path)};
        FO_VERIFY_AND_THROW(entry_it != entries.end(), "On-demand resource is missing from its pack", resource.Pack, resource.Path);
        FO_VERIFY_AND_THROW(entry_it->second.DecodedSize == resource.Size && entry_it->second.FileContentHash == resource.ContentHash, "On-demand resource differs from the index beside its pack", resource.Pack, resource.Path);

        uint64_t digest {MakeOnDemandResourceDigest(resource.Path, resource.Size, resource.ContentHash)};
        auto digest_index {numeric_cast<uint32_t>(std::distance(digests.begin(), std::ranges::lower_bound(digests, digest)))};
        total_size += entry_it->second.StoredSize;

        digest_indices.emplace_back(digest_index);
        _resources[digest_index] = Resource {.Entry = std::move(entry_it->second), .Pack = packs.at(resource.Pack)};
        _paths.emplace(resource.Path, digest_index);
    }

    for (size_t i {0}; i < index.Resources.size(); i++) {
        vector<uint32_t>& closure {_resources[digest_indices[i]].Closure};
        unordered_set<uint32_t> found {numeric_cast<uint32_t>(i)};
        vector<pair<uint32_t, size_t>> visits {}; // Resources on the way from this one and how many of their needs are done
        visits.emplace_back(numeric_cast<uint32_t>(i), size_t {0});

        // A client tries a resource as soon as it has it, so what it needs goes first
        while (!visits.empty()) {
            auto& [resource_index, done_count] {visits.back()};
            const vector<uint32_t>& dependencies {index.Resources[resource_index].Dependencies};

            if (done_count == dependencies.size()) {
                closure.emplace_back(digest_indices[resource_index]);
                visits.pop_back();
                continue;
            }

            uint32_t dependency {dependencies[done_count]};
            done_count++;

            if (found.emplace(dependency).second) {
                visits.emplace_back(dependency, size_t {0});
            }
        }
    }

    for (const OnDemandResourceOwner& owner : index.Owners) {
        vector<uint32_t> named {};
        named.reserve(owner.Resources.size());

        for (uint32_t resource_index : owner.Resources) {
            named.emplace_back(digest_indices[resource_index]);
        }

        // Small ones first: a place fills with pictures sooner, and the few largest take most of the time anyway
        std::ranges::sort(named, [this](uint32_t left, uint32_t right) {
            uint64_t left_size {_resources[left].Entry.StoredSize};
            uint64_t right_size {_resources[right].Entry.StoredSize};
            return left_size != right_size ? left_size < right_size : left < right;
        });

        vector<uint32_t>& resources {_owners[MakeOwnerKey(owner.Type, owner.Id)]};
        unordered_set<uint32_t> collected {};

        for (uint32_t resource_index : named) {
            AppendClosure(resource_index, collected, resources);
        }
    }

    logging::write("On-demand resources: {} in {} packs, {} bytes, {} owners", _resources.size(), _packs.size(), total_size, _owners.size());
}

auto ResourceDelivery::CollectResources(string_view owner_type, const vector<string>& owner_ids) const -> vector<uint32_t>
{
    vector<uint32_t> resources {};
    unordered_set<uint32_t> collected {};

    for (const string& owner_id : owner_ids) {
        auto it {_owners.find(MakeOwnerKey(owner_type, owner_id))};

        // Most owners have everything they need in the installation, and the index does not list them
        if (it == _owners.end()) {
            continue;
        }

        for (uint32_t resource_index : it->second) {
            if (collected.emplace(resource_index).second) {
                resources.emplace_back(resource_index);
            }
        }
    }

    return resources;
}

void ResourceDelivery::AppendClosure(uint32_t resource_index, unordered_set<uint32_t>& collected, vector<uint32_t>& resources) const
{
    for (uint32_t needed_index : _resources[resource_index].Closure) {
        if (collected.emplace(needed_index).second) {
            resources.emplace_back(needed_index);
        }
    }
}

void ResourceDelivery::RequestPump()
{
    if (!_stopped && !_pumpRequested.exchange(true)) {
        _thread.add_job([this]() -> optional<timespan> {
            Pump();
            return std::nullopt;
        });
    }
}

void ResourceDelivery::SchedulePump(timespan delay)
{
    nanotime now {nanotime::now()};
    nanotime pump_time {now + delay};

    if (_scheduledPumpTime > now && _scheduledPumpTime <= pump_time) {
        return;
    }

    _scheduledPumpTime = pump_time;

    _thread.add_job(delay, [this]() -> optional<timespan> {
        Pump();
        return std::nullopt;
    });
}

void ResourceDelivery::Pump()
{
    FO_TRACE_ZONE(Network);

    _pumpRequested = false;

    if (_stopped) {
        return;
    }

    optional<timespan> retry_delay {};
    vector<FinishedWait> finished {};

    while (!_stopped) {
        optional<Portion> portion {};
        retry_delay.reset();

        {
            scoped_lock locker {_locker};

            portion = TakeNextPortion(nanotime::now(), retry_delay);
        }

        if (!portion.has_value()) {
            break;
        }

        SendPortion(*portion);
    }

    {
        scoped_lock locker {_locker};

        TakeStalledWaits(nanotime::now(), finished);
        RemoveGonePlayers(finished);

        bool has_waits {std::ranges::any_of(_players | std::views::values, [](const PlayerDelivery& player) { return !player.Waits.empty(); })};

        if (has_waits && !retry_delay.has_value()) {
            retry_delay = STALL_CHECK_PERIOD;
        }
    }

    FinishWaits(finished);

    if (retry_delay.has_value()) {
        SchedulePump(*retry_delay);
    }
}

void ResourceDelivery::SendPortion(Portion& portion)
{
    FO_TRACE_ZONE(Network);

    const Resource& resource {_resources[portion.ResourceIndex]};
    vector<uint8_t> data {vector<uint8_t>(numeric_cast<size_t>(portion.Size))};

    try {
        resource.Pack->ReadStoredRange(resource.Entry, portion.Offset, data);
    }
    catch (const std::exception& ex) {
        FailResource(portion, ex);
        return;
    }

    try {
        portion.Connection->SendResourceData(portion.ResourceIndex, resource.Entry, portion.Offset, data);
    }
    catch (const std::exception& ex) {
        // The stream of this connection is broken now, and its owner ends the player with it
        exceptions::report_and_continue(ex);
        portion.Connection->HardDisconnect(DisconnectReason::ProtocolError);
    }
}

void ResourceDelivery::FailResource(const Portion& portion, const std::exception& ex)
{
    exceptions::report_and_continue(ex);

    uint32_t resource_index {portion.ResourceIndex};
    vector<FinishedWait> finished {};

    {
        scoped_lock locker {_locker};

        // An honest client never confirms what has not left. Only this thread adds portions, so it is still the last one
        auto player {FindTransfer(portion.PlayerId, portion.Connection)};

        if (player && !player->Link.Flow.Portions.empty() && player->Link.Flow.Portions.back().EndPosition == player->Link.Flow.SentBytes) {
            FlowControl& flow {player->Link.Flow};
            flow.SentBytes -= portion.Size;
            flow.Portions.pop_back();
            flow.HalvedUntil = std::min(flow.HalvedUntil, flow.SentBytes);
            _sentBytes -= portion.Size;

            if (portion.Offset + portion.Size == _resources[resource_index].Entry.StoredSize) {
                _sentResources--;
            }
        }

        for (PlayerDelivery& other_player : _players | std::views::values) {
            if (other_player.Link.HeldKnown && other_player.Link.States[resource_index] != ResourceState::Held) {
                other_player.Link.States[resource_index] = ResourceState::Failed;
                TakeFinishedWaits(other_player, resource_index, finished);
            }
        }
    }

    FinishWaits(finished);
}

auto ResourceDelivery::GetPlayer(ident_t player_id, const shared_ptr<ServerConnection>& connection) -> PlayerDelivery&
{
    FO_VERIFY_AND_THROW(player_id, "Resources are delivered to a player without an id");
    FO_VERIFY_AND_THROW(connection, "Resources are delivered to a player without a connection", player_id);

    PlayerDelivery& player {_players[player_id]};

    // A player that came back over another connection may sit at another computer, so all that was known is asked again
    if (player.Link.Connection != connection) {
        player.Link = Transfer {.Connection = connection, .States = vector<ResourceState>(_resources.size())};
    }

    return player;
}

auto ResourceDelivery::FindTransfer(ident_t player_id, const shared_ptr<ServerConnection>& connection) -> nptr<PlayerDelivery>
{
    auto it {_players.find(player_id)};

    if (it == _players.end() || it->second.Link.Connection != connection) {
        return nullptr;
    }

    return &it->second;
}

void ResourceDelivery::StartWait(PlayerDelivery& player, Wait& wait)
{
    wait.Missing.clear();
    wait.Returned.clear();
    wait.ProgressTime = nanotime::now();

    for (uint32_t resource_index : wait.Resources) {
        ResourceState state {player.Link.States[resource_index]};

        if (state == ResourceState::Held) {
            continue;
        }

        wait.Missing.emplace(resource_index);

        if (state == ResourceState::Missing) {
            player.Link.Awaited.emplace_back(resource_index);
        }
    }
}

void ResourceDelivery::TakeFinishedWaits(PlayerDelivery& player, optional<uint32_t> failed_resource, vector<FinishedWait>& finished)
{
    bool given_up {false};

    for (auto it {player.Waits.begin()}; it != player.Waits.end();) {
        bool failed {it->TooLarge || (failed_resource.has_value() ? it->Missing.contains(*failed_resource) : std::ranges::any_of(it->Missing, [&player](uint32_t resource_index) { return player.Link.States[resource_index] == ResourceState::Failed; }))};

        if (failed || it->Missing.empty()) {
            finished.emplace_back(FinishedWait {.Callback = std::move(it->Callback), .Result = failed ? ResourceWaitResult::Failed : ResourceWaitResult::Received});
            it = player.Waits.erase(it);
            given_up |= failed;
        }
        else {
            ++it;
        }
    }

    if (given_up) {
        LimitAwaited(player);
    }
}

void ResourceDelivery::TakeStalledWaits(nanotime now, vector<FinishedWait>& finished)
{
    if (_settings->ServerNetwork.ResourceDeliveryStallTime <= 0) {
        return;
    }

    timespan stall_time {std::chrono::milliseconds {_settings->ServerNetwork.ResourceDeliveryStallTime}};

    for (PlayerDelivery& player : _players | std::views::values) {
        bool given_up {false};

        for (auto it {player.Waits.begin()}; it != player.Waits.end();) {
            if (now - it->ProgressTime >= stall_time) {
                finished.emplace_back(FinishedWait {.Callback = std::move(it->Callback), .Result = ResourceWaitResult::Stalled});
                it = player.Waits.erase(it);
                given_up = true;
            }
            else {
                ++it;
            }
        }

        if (given_up) {
            LimitAwaited(player);
        }
    }
}

// What only a wait that has been given up asked for goes at the pace of things nobody waits for, or not at all
void ResourceDelivery::LimitAwaited(PlayerDelivery& player)
{
    deque<uint32_t> queue {std::exchange(player.Link.Awaited, {})};

    for (uint32_t resource_index : queue) {
        if (std::ranges::any_of(player.Waits, [resource_index](const Wait& wait) { return wait.Missing.contains(resource_index); })) {
            player.Link.Awaited.emplace_back(resource_index);
        }
        else if (player.Link.Visible.contains(resource_index)) {
            player.Link.Shown.emplace_back(resource_index);
        }
    }
}

// Scripts may still ask for something, or show it, just after the removal. Such a client never tells what it holds
void ResourceDelivery::RemoveGonePlayers(vector<FinishedWait>& finished)
{
    for (auto it {_players.begin()}; it != _players.end();) {
        PlayerDelivery& player {it->second};

        if (!player.Link.HeldKnown && player.Link.Connection->IsHardDisconnected()) {
            for (Wait& wait : player.Waits) {
                finished.emplace_back(FinishedWait {.Callback = std::move(wait.Callback), .Result = ResourceWaitResult::PlayerLeft});
            }

            it = _players.erase(it);
        }
        else {
            ++it;
        }
    }
}

// One portion for one player, then the turn of the next one. Players who wait go before those who do not
auto ResourceDelivery::TakeNextPortion(nanotime now, optional<timespan>& retry_delay) -> optional<Portion>
{
    // The limit stops everybody at once: a small portion of one player must not take the turn of a large one of another
    if (timespan rate_delay {GetRateDelay(now)}; rate_delay > timespan::zero) {
        retry_delay = rate_delay;
        return std::nullopt;
    }

    for (Urgency urgency : {Urgency::Awaited, Urgency::Shown, Urgency::Preloaded}) {
        auto first_it {_players.upper_bound(_lastServedPlayer)};

        for (size_t i {0}; i < _players.size(); i++, ++first_it) {
            if (first_it == _players.end()) {
                first_it = _players.begin();
            }

            optional<Portion> portion {TakePortion(first_it->first, first_it->second.Link, urgency, now, retry_delay)};

            if (portion.has_value()) {
                _lastServedPlayer = first_it->first;
                return portion;
            }
        }
    }

    return std::nullopt;
}

auto ResourceDelivery::TakePortion(ident_t player_id, Transfer& transfer, Urgency urgency, nanotime now, optional<timespan>& retry_delay) -> optional<Portion>
{
    if (!transfer.HeldKnown || transfer.Connection->IsHardDisconnected()) {
        return std::nullopt;
    }

    deque<uint32_t>& queue {GetQueue(transfer, urgency)};

    while (!queue.empty() && transfer.States[queue.front()] != ResourceState::Missing) {
        queue.pop_front();
    }

    if (queue.empty()) {
        return std::nullopt;
    }

    auto wait_for {[&retry_delay](timespan delay) { retry_delay = retry_delay.has_value() ? std::min(*retry_delay, delay) : delay; }};
    FlowControl& flow {transfer.Flow};
    bool awaited {urgency == Urgency::Awaited};
    bool more_urgent_left {(!awaited && !transfer.Awaited.empty()) || (urgency == Urgency::Preloaded && !transfer.Shown.empty())};

    if (more_urgent_left || (!awaited && now < flow.PauseUntil)) {
        wait_for(TRANSFER_POLL_PERIOD);
        return std::nullopt;
    }

    uint32_t resource_index {queue.front()};
    uint64_t stored_size {_resources[resource_index].Entry.StoredSize};
    uint64_t offset {0};

    if (auto it {transfer.Offsets.find(resource_index)}; it != transfer.Offsets.end()) {
        offset = it->second;
    }

    uint64_t window {std::min(flow.Window, awaited ? MAX_AWAITED_WINDOW_SIZE : MAX_PRELOAD_WINDOW_SIZE)};
    // Two portions fill the window, so that one leaves while the reply to the other is on its way
    uint64_t size {std::min({stored_size - offset, MAX_PORTION_SIZE, std::max(window / 2, MIN_WINDOW_SIZE)})};
    uint64_t bytes_on_way {flow.SentBytes - flow.ReceivedBytes};
    bool window_full {bytes_on_way != 0 && bytes_on_way + size > window};

    if (window_full || transfer.Connection->GetUnsentOutputSize() + size > MAX_UNSENT_OUTPUT_SIZE) {
        wait_for(TRANSFER_POLL_PERIOD);
        return std::nullopt;
    }

    _rateBudget -= numeric_cast<int64_t>(size);
    flow.SentBytes += size;
    flow.Portions.emplace_back(SentPortion {.EndPosition = flow.SentBytes, .Time = now});
    _sentBytes += size;

    if (offset + size == stored_size) {
        queue.pop_front();
        transfer.Offsets.erase(resource_index);
        transfer.States[resource_index] = ResourceState::Sent;
        _sentResources++;
    }
    else {
        transfer.Offsets[resource_index] = offset + size;
    }

    return Portion {.PlayerId = player_id, .Connection = transfer.Connection, .ResourceIndex = resource_index, .Offset = offset, .Size = size};
}

// The budget all players share gains bytes with time, and a portion may leave it in debt for as long as it takes to repay
auto ResourceDelivery::GetRateDelay(nanotime now) -> timespan
{
    int64_t rate {_settings->ServerNetwork.ResourceDeliveryRate};

    if (rate <= 0) {
        _rateBudget = 0;
        return timespan::zero;
    }

    int64_t max_budget {std::max(rate / RATE_BURST_SHARE, numeric_cast<int64_t>(MAX_PORTION_SIZE))};

    if (!_rateTime) {
        _rateBudget = max_budget;
        _rateTime = now;
    }
    else {
        // The part of a millisecond that has passed stays in the old time instead of being lost pass after pass
        int64_t passed_ms {(now - _rateTime).milliseconds()};
        int64_t refill_ms {(max_budget - _rateBudget) * 1000 / rate + 1};
        _rateBudget = passed_ms < refill_ms ? _rateBudget + rate * passed_ms / 1000 : max_budget;
        _rateTime = _rateTime + std::chrono::milliseconds {passed_ms};
    }

    return _rateBudget > 0 ? timespan::zero : timespan {std::chrono::milliseconds {-_rateBudget * 1000 / rate + 1}};
}

void ResourceDelivery::AdjustWindow(Transfer& transfer, uint64_t received_bytes, nanotime now) const
{
    FlowControl& flow {transfer.Flow};
    uint64_t arrived_bytes {received_bytes - flow.ReceivedBytes};
    optional<timespan> delay {};

    flow.ReceivedBytes = received_bytes;

    while (!flow.Portions.empty() && flow.Portions.front().EndPosition <= received_bytes) {
        delay = now - flow.Portions.front().Time;
        flow.Portions.pop_front();
    }

    if (!delay.has_value()) {
        return;
    }

    flow.RecentDelays.emplace_back(*delay);

    if (flow.RecentDelays.size() > DELAY_SAMPLES) {
        flow.RecentDelays.erase(flow.RecentDelays.begin());
    }

    vector<timespan> sorted_delays {flow.RecentDelays};
    std::ranges::sort(sorted_delays);
    timespan steady_delay {sorted_delays.front()};
    timespan typical_delay {sorted_delays[sorted_delays.size() / 2]};

    if (!flow.UsualDelayTime || steady_delay < flow.UsualDelay || now - flow.UsualDelayTime > timespan {USUAL_DELAY_LIFETIME}) {
        flow.UsualDelay = steady_delay;
        flow.UsualDelayTime = now;
    }

    bool awaited {!transfer.Awaited.empty()};
    uint64_t max_window {awaited ? MAX_AWAITED_WINDOW_SIZE : MAX_PRELOAD_WINDOW_SIZE};
    timespan max_lateness {std::chrono::milliseconds {awaited ? _settings->ServerNetwork.ClientPingTime / AWAITED_PING_SHARE : _settings->Network.MoveLateCatchUpMinMs / PRELOAD_LATENESS_SHARE}};

    if (*delay - flow.UsualDelay > max_lateness) {
        flow.WindowFound = true;

        // The window of an awaited transfer is large enough to delay a ping too far, so that one gives way at once.
        // Others do once most portions are late, since a single one may have waited for a lost packet
        if (!awaited && typical_delay - flow.UsualDelay <= max_lateness) {
            return;
        }

        if (received_bytes >= flow.HalvedUntil) {
            flow.Window = std::max(std::min(flow.Window, max_window) / 2, MIN_WINDOW_SIZE);
            flow.HalvedUntil = flow.SentBytes;
        }

        // The smallest window still fills a very slow link, so the transfer leaves it to others half of the time
        if (!awaited && flow.Window == MIN_WINDOW_SIZE) {
            flow.PauseUntil = now + *delay;
        }

        return;
    }

    uint64_t growth {flow.WindowFound ? std::max<uint64_t>(arrived_bytes * MIN_WINDOW_SIZE / flow.Window, 1) : arrived_bytes};
    flow.Window = std::min(flow.Window + growth, std::max(max_window, flow.Window));
}

FO_END_NAMESPACE
