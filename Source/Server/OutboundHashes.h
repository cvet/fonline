// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "NetBuffer.h"
#include "RemoteCall.h"

FO_BEGIN_NAMESPACE

class EngineMetadata;
class Properties;
class Property;

// What an outbound message carries that a client may lack: hashed strings, and keys of the text collections the
// server keeps to itself (the collections outside Baking.ClientTextCollections)
struct OutboundRefs
{
    vector<hstring> Hashes {};
    vector<TextPackKey> TextKeys {};
};

// Notes the collected references into the started message, so their strings and texts travel ahead of it
void NoteOutboundRefs(NetOutBuffer& out_buf, const OutboundRefs& refs);

// Finds the hashes and server text keys an outbound message carries, so a client learns each string and text right
// before its first use; senders collect while they hold the entity and note the result with NoteOutboundRefs
class OutboundHashCollector final
{
public:
    OutboundHashCollector(const EngineMetadata& meta, const_span<string> server_text_collections);
    OutboundHashCollector(const OutboundHashCollector&) = delete;
    OutboundHashCollector(OutboundHashCollector&&) noexcept = delete;
    auto operator=(const OutboundHashCollector&) = delete;
    auto operator=(OutboundHashCollector&&) noexcept = delete;
    ~OutboundHashCollector() = default;

    [[nodiscard]] auto GetClientKnownHashes() const noexcept -> shared_ptr<const unordered_set<hstring::hash_t>> { return _clientKnownHashes; }
    [[nodiscard]] auto MakeHashDelivery() const -> unique_ptr<NetHashDelivery>;

    void CollectEntityRefs(const Properties& props, bool owned, OutboundRefs& refs) const;
    void CollectPropertyRefs(ptr<const Property> prop, const_span<uint8_t> data, OutboundRefs& refs) const;
    void CollectRemoteCallRefs(const RemoteCallDesc& remote_call, const_span<uint8_t> data, OutboundRefs& refs) const;

private:
    ptr<const EngineMetadata> _meta;
    unordered_map<hstring, vector<ptr<const Property>>> _syncedHashProperties {};
    shared_ptr<const unordered_set<hstring::hash_t>> _clientKnownHashes {};
    nptr<const StructLayoutDesc> _textKeyLayout {};
    unordered_set<hstring::hash_t> _serverTextCollections {};
};

FO_END_NAMESPACE
