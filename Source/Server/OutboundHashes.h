// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "NetBuffer.h"

FO_BEGIN_NAMESPACE

class EngineMetadata;
class Properties;
class Property;

// Finds the hashes an outbound message carries, so a client learns each string right before its first use instead of
// receiving every server string in its baked packs. Senders collect while they hold the entity and note the result
// into the message with NetOutBuffer::NoteHash
class OutboundHashCollector final
{
public:
    explicit OutboundHashCollector(const EngineMetadata& meta);
    OutboundHashCollector(const OutboundHashCollector&) = delete;
    OutboundHashCollector(OutboundHashCollector&&) noexcept = delete;
    auto operator=(const OutboundHashCollector&) = delete;
    auto operator=(OutboundHashCollector&&) noexcept = delete;
    ~OutboundHashCollector() = default;

    [[nodiscard]] auto GetClientKnownHashes() const noexcept -> shared_ptr<const unordered_set<hstring::hash_t>> { return _clientKnownHashes; }
    [[nodiscard]] auto MakeHashDelivery() const -> unique_ptr<NetHashDelivery>;

    void CollectEntityHashes(const Properties& props, bool owned, vector<hstring>& hashes) const;
    void CollectPropertyHashes(ptr<const Property> prop, const_span<uint8_t> data, vector<hstring>& hashes) const;
    void CollectRemoteCallHashes(const RemoteCallDesc& remote_call, const_span<uint8_t> data, vector<hstring>& hashes) const;

private:
    ptr<const EngineMetadata> _meta;
    unordered_map<hstring, vector<ptr<const Property>>> _syncedHashProperties {};
    shared_ptr<const unordered_set<hstring::hash_t>> _clientKnownHashes {};
};

FO_END_NAMESPACE
