// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ResourceReceiver.h"

#include "OnDemandResources.h"

FO_BEGIN_NAMESPACE

// Payloads short of a full segment reach the disk after this pause in the delivery, so a killed client loses little
static constexpr std::chrono::seconds IDLE_FLUSH_TIME {10};

static auto MountStore(ptr<FileSystem> resources, const vector<uint64_t>& digests, DeliveredResourcesOptions options) -> ptr<DeliveredResources>;

ResourceReceiver::ResourceReceiver(ptr<FileSystem> resources, vector<uint64_t> digests, DeliveredResourcesOptions options) :
    _resources {resources},
    _digests {std::move(digests)},
    _store {MountStore(resources, _digests, std::move(options))}
{
}

void ResourceReceiver::StartSession(NetOutBuffer& out_buf)
{
    FO_TRACE_ZONE(Network);

    EndSession();
    WriteHeldResources(out_buf, _digests, _store->MakeHeldBitmap());
    _sessionStarted = true;
}

void ResourceReceiver::EndSession()
{
    _sessionStarted = false;
    _partial.clear();
    _receivedBytes = 0;
    _reportedBytes = 0;

    if (_unflushedSince) {
        Flush();
    }
}

void ResourceReceiver::ReceiveData(NetInBuffer& in_buf)
{
    FO_TRACE_ZONE(Network);

    uint32_t resource_index {in_buf.Read<uint32_t>()};
    uint64_t offset {in_buf.Read<uint64_t>()};

    if (resource_index >= _digests.size()) {
        throw NetBufferException("Received an unknown on-demand resource", resource_index, _digests.size());
    }

    // The first portion describes the resource, and one that is sent again starts from it as well
    if (offset == 0) {
        ResourcePackEntryRef entry {};
        entry.Path = in_buf.Read<string>();
        entry.StoredSize = in_buf.Read<uint64_t>();
        entry.DecodedSize = in_buf.Read<uint64_t>();
        entry.Codec = in_buf.Read<uint32_t>();
        entry.FileContentHash = in_buf.Read<uint64_t>();

        if (MakeOnDemandResourceDigest(entry.Path, entry.DecodedSize, entry.FileContentHash) != _digests[resource_index]) {
            throw NetBufferException("Received on-demand resource is not the announced one", entry.Path, resource_index);
        }

        _partial.insert_or_assign(resource_index, PartialResource {.Entry = std::move(entry)});
    }

    uint32_t portion_size {in_buf.Read<uint32_t>()};
    auto it {_partial.find(resource_index)};

    if (it == _partial.end() || it->second.Stored.size() != offset || portion_size > it->second.Entry.StoredSize - offset || portion_size > in_buf.GetUnreadSize()) {
        throw NetBufferException("Portion of an on-demand resource is out of place", resource_index, offset, portion_size);
    }

    vector<uint8_t>& stored {it->second.Stored};
    stored.resize(stored.size() + portion_size);
    in_buf.Pop(stored.data() + offset, portion_size);
    _receivedBytes += portion_size;

    if (stored.size() == it->second.Entry.StoredSize) {
        PartialResource resource {std::move(it->second)};
        _partial.erase(it);
        _store->Receive(std::move(resource.Entry), std::move(resource.Stored));
    }

    _unflushedSince = nanotime::now();
}

auto ResourceReceiver::Process(nptr<NetOutBuffer> out_buf) -> vector<string>
{
    FO_TRACE_ZONE(Network);

    DeliveredResourcesChanges changes {_store->TakeChanges()};
    vector<string> paths {};
    paths.reserve(changes.Arrived.size() + changes.Lost.size() + changes.Dropped.size());

    auto take_changes {[&](vector<DeliveredResourceChange>& resources, OnDemandResourceState state) {
        for (DeliveredResourceChange& resource : resources) {
            if (_sessionStarted && out_buf) {
                out_buf->StartMsg(NetMessage::SendResourceState);
                out_buf->Write(resource.DigestIndex);
                out_buf->Write(static_cast<uint8_t>(state));
                out_buf->EndMsg();
            }

            paths.emplace_back(std::move(resource.Path));
        }
    }};

    take_changes(changes.Arrived, OnDemandResourceState::Held);
    take_changes(changes.Lost, OnDemandResourceState::Unusable);
    take_changes(changes.Dropped, OnDemandResourceState::Dropped);

    if (!paths.empty()) {
        _resources->ReindexFallbackFiles(paths);
    }

    // The server sends more only as fast as this number grows
    if (_sessionStarted && out_buf && _receivedBytes != _reportedBytes) {
        out_buf->StartMsg(NetMessage::SendResourceBytesReceived);
        out_buf->Write(_receivedBytes);
        out_buf->EndMsg();
        _reportedBytes = _receivedBytes;
    }

    if (_unflushedSince && nanotime::now() - _unflushedSince > timespan {IDLE_FLUSH_TIME}) {
        Flush();
    }

    return paths;
}

void ResourceReceiver::Flush()
{
    _store->Flush();
    _unflushedSince = {};
}

auto ReadOnDemandResourceDigests(const FileSystem& resources) -> vector<uint64_t>
{
    FO_TRACE_ZONE(FileSystem);

    File file {resources.ReadFile(ON_DEMAND_DIGESTS_FILE_NAME)};

    if (!file) {
        return {};
    }

    return DecodeOnDemandResourceDigests(file.GetDataSpan());
}

void WriteHeldResources(NetOutBuffer& out_buf, const vector<uint64_t>& digests, const vector<uint8_t>& bitmap)
{
    out_buf.StartMsg(NetMessage::SendHeldResources);
    out_buf.Write(MakeOnDemandResourcesFingerprint(digests));
    out_buf.Write(numeric_cast<uint32_t>(bitmap.size()));
    out_buf.Push(bitmap);
    out_buf.EndMsg();
}

static auto MountStore(ptr<FileSystem> resources, const vector<uint64_t>& digests, DeliveredResourcesOptions options) -> ptr<DeliveredResources>
{
    unique_ptr<DeliveredResources> store {safe_alloc::make_unique<DeliveredResources>(digests, std::move(options))};
    ptr<DeliveredResources> mounted {store.as_ptr()};
    resources->AddFallbackSource(std::move(store));
    return mounted;
}

FO_END_NAMESPACE
