// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "DeliveredResources.h"
#include "FileSystem.h"
#include "NetBuffer.h"

FO_BEGIN_NAMESPACE

// Client side of delivery on demand: tells the server what this installation holds, puts the received portions together
// and shows complete resources to the file system
class ResourceReceiver final
{
public:
    // The file system keeps the store and has to outlive this object
    explicit ResourceReceiver(ptr<FileSystem> resources, vector<uint64_t> digests, DeliveredResourcesOptions options);
    ResourceReceiver(const ResourceReceiver&) = delete;
    ResourceReceiver(ResourceReceiver&&) noexcept = delete;
    auto operator=(const ResourceReceiver&) = delete;
    auto operator=(ResourceReceiver&&) noexcept = delete;
    ~ResourceReceiver() = default;

    [[nodiscard]] auto GetStore() noexcept -> ptr<DeliveredResources> { return _store; }
    [[nodiscard]] auto GetReceivedBytes() const noexcept -> uint64_t { return _receivedBytes; }

    // A login over a new connection starts everything anew
    void StartSession(NetOutBuffer& out_buf);
    void EndSession();
    // Body of a ResourceData message
    void ReceiveData(NetInBuffer& in_buf);
    // Once per frame, before anything reads files. Returns the paths whose content has appeared or gone
    auto Process(nptr<NetOutBuffer> out_buf) -> vector<string>;
    void Flush();

private:
    struct PartialResource
    {
        ResourcePackEntryRef Entry {};
        vector<uint8_t> Stored {};
    };

    ptr<FileSystem> _resources;
    vector<uint64_t> _digests;
    ptr<DeliveredResources> _store;
    unordered_map<uint32_t, PartialResource> _partial {};
    bool _sessionStarted {};
    uint64_t _receivedBytes {};
    uint64_t _reportedBytes {};
    nanotime _unflushedSince {};
};

// Digests of the installed build, or nothing when everything is installed
auto ReadOnDemandResourceDigests(const FileSystem& resources) -> vector<uint64_t>;
// Sent after every login. A client without a receiver has no numbers for resources, and the server learns that from it
void WriteHeldResources(NetOutBuffer& out_buf, const vector<uint64_t>& digests, const vector<uint8_t>& bitmap);

FO_END_NAMESPACE
