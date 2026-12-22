//      __________        ___               ______            _
//     / ____/ __ \____  / (_)___  ___     / ____/___  ____ _(_)___  ___
//    / /_  / / / / __ \/ / / __ \/ _ \   / __/ / __ \/ __ `/ / __ \/ _ \
//   / __/ / /_/ / / / / / / / / /  __/  / /___/ / / / /_/ / / / / /  __/
//  /_/    \____/_/ /_/_/_/_/ /_/\___/  /_____/_/ /_/\__, /_/_/ /_/\___/
//                                                  /____/
// FOnline Engine
// https://fonline.ru
// https://github.com/cvet/fonline
//
// MIT License
//
// Copyright (c) 2006 - 2026, Anton Tsvetinskiy aka cvet <cvet@tut.by>
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#include "UpdaterFastClient.h"

#include "ResourcePack.h"

FO_BEGIN_NAMESPACE

static constexpr int32_t MaxFastUpdateClientSockets = 64;

// Bounds the verified chunks held in memory while an earlier one is still being retried
static constexpr uint32_t MaxFastUpdateChunksAhead {1024};

static auto MakeOrderedEndpoints(const ContentUpdateManifest& manifest) -> vector<ContentUpdateEndpoint>
{
    FO_TRACE_ZONE(Core);

    auto endpoints = manifest.Endpoints;

    std::sort(endpoints.begin(), endpoints.end(), [](const ContentUpdateEndpoint& left, const ContentUpdateEndpoint& right) { return left.Priority > right.Priority; });

    return endpoints;
}

UpdaterFastClient::UpdaterFastClient(const GlobalSettings& settings, const ContentUpdateManifest& manifest, const ContentUpdateFileInfo& file_info, string_view base_path) :
    _settings {make_ptr(&settings)},
    _sessionId {manifest.SessionId},
    _fileIndex {file_info.FileIndex},
    _fileSize {file_info.Size},
    _fileHash {file_info.Hash},
    _fileTarget {file_info.Target},
    _chunkSize {manifest.ChunkSize},
    _partialPath {strex("{}.__fastupd.part", base_path)},
    _endpoints {MakeOrderedEndpoints(manifest)}
{
    FO_TRACE_ZONE(Core);

    if (_endpoints.empty() || _chunkSize == 0) {
        Fail("Fast updater manifest has no usable endpoints");
        return;
    }

    if (_chunkSize > ContentUpdateMaxChunkPayloadSize) {
        Fail("Fast updater manifest chunk size is too large");
        return;
    }

    _receiveBuf.resize(numeric_cast<size_t>(_chunkSize) + 64);

    const uint32_t expected_chunk_count = GetContentUpdateChunkCount(_fileSize, _chunkSize);

    if (file_info.ChunkHashes.size() != numeric_cast<size_t>(expected_chunk_count)) {
        Fail("Fast updater manifest chunk table is inconsistent");
        return;
    }

    _chunks.reserve(file_info.ChunkHashes.size());

    for (size_t chunk_index = 0; chunk_index < file_info.ChunkHashes.size(); chunk_index++) {
        ChunkState chunk;
        chunk.Hash = file_info.ChunkHashes[chunk_index];
        chunk.Size = GetContentUpdateChunkSize(_fileSize, _chunkSize, numeric_cast<uint32_t>(chunk_index));
        _chunks.emplace_back(std::move(chunk));
    }

    const size_t configured_sockets_count = numeric_cast<size_t>(std::clamp(_settings->Network.FastUpdateMaxSockets, 1, MaxFastUpdateClientSockets));
    const size_t useful_sockets_count = std::max(_chunks.size(), size_t {1});
    const size_t sockets_count = std::min(configured_sockets_count, useful_sockets_count);
    _sockets.reserve(sockets_count);

    for (size_t socket_index = 0; socket_index != sockets_count; ++socket_index) {
        SocketState socket_state;
        array<uint8_t, sizeof(socket_state.ClientNonce)> nonce_bytes {};

        if (!FillContentUpdateSecureRandom(nonce_bytes)) {
            Fail("Fast updater secure random source is unavailable");
            return;
        }

        memory::copy(make_ptr(&socket_state.ClientNonce), nonce_bytes.data(), nonce_bytes.size());

        if (socket_state.ClientNonce == 0) {
            socket_state.ClientNonce = numeric_cast<uint64_t>(socket_index) + 1;
        }

        if (socket_state.Socket.bind("0.0.0.0", 0, false)) {
            _sockets.emplace_back(std::move(socket_state));
        }
    }

    if (_sockets.empty()) {
        Fail("Fast updater UDP sockets are unavailable");
        return;
    }

    OpenPartialFile();
    TryFinalize();
}

void UpdaterFastClient::Process()
{
    FO_TRACE_ZONE(Core);

    if (_failed || _finished) {
        return;
    }

    // Drain already queued replies before expiring requests. A delayed client tick must not discard
    // a valid challenge or chunk that arrived before the timeout but was not processed yet
    ProcessReceives();

    if (_failed || _finished) {
        return;
    }

    ProcessTimeouts();

    if (_failed || _finished) {
        return;
    }

    ProcessSends();
    TryFinalize();
}

void UpdaterFastClient::Cleanup()
{
    FO_TRACE_ZONE(Core);

    _partialFile.close();
    _chunksAhead.clear();
    (void)fs::remove_file(_partialPath);
}

auto UpdaterFastClient::WriteContiguousData(fs::disk_write_file& temp_file, uint64_t& written_bytes) -> bool
{
    FO_TRACE_ZONE(Core);

    written_bytes = 0;
    _partialFile.close();

    {
        fs::disk_read_file partial_file {_partialPath};
        vector<uint8_t> chunk_data {};

        for (uint32_t chunk_index {0}; chunk_index < _writtenChunkCount; chunk_index++) {
            if (!ReadVerifiedChunk(partial_file, chunk_index, chunk_data)) {
                break;
            }

            if (!temp_file.write(chunk_data)) {
                return false;
            }

            written_bytes += chunk_data.size();
        }
    }

    if (!temp_file.flush()) {
        return false;
    }

    Cleanup();
    return true;
}

auto UpdaterFastClient::AssembleFile(string_view temp_file_path) -> bool
{
    FO_TRACE_ZONE(Core);

    if (!_finished) {
        return false;
    }

    // The chunks already lie in file order, so a finished partial file only has to be checked and renamed
    auto partial_size {fs::file_size(_partialPath)};

    if (!partial_size.has_value() || *partial_size != _fileSize) {
        return false;
    }

    if (_fileTarget == UpdateFileTarget::ClientResources) {
        if (!VerifyResourcePackFile(_partialPath, _fileHash)) {
            return false;
        }
    }
    else {
        auto partial_hash {fs::hash_file(_partialPath)};

        if (!partial_hash.has_value() || *partial_hash != _fileHash) {
            return false;
        }
    }

    return fs::rename(_partialPath, temp_file_path);
}

void UpdaterFastClient::Fail(string_view message)
{
    FO_TRACE_ZONE(Core);

    _failed = true;
    _error = message;
}

void UpdaterFastClient::OpenPartialFile()
{
    FO_TRACE_ZONE(Core);

    // The reading handle closes before the same file is opened for writing
    {
        fs::disk_read_file partial_file {_partialPath};
        vector<uint8_t> chunk_data {};

        while (_writtenChunkCount < _chunks.size() && ReadVerifiedChunk(partial_file, _writtenChunkCount, chunk_data)) {
            _chunks[_writtenChunkCount].Complete = true;
            _verifiedBytes += chunk_data.size();
            _writtenChunkCount++;
        }
    }

    string dir {strex(_partialPath).extract_dir().str()};

    if (!dir.empty() && !fs::create_directories(dir)) {
        Fail("Fast updater partial file directory is unavailable");
        return;
    }

    _partialFile = fs::disk_write_file {_partialPath, fs::disk_write_mode::append};

    if (!_partialFile || !_partialFile.truncate_to(_verifiedBytes)) {
        Fail("Fast updater partial file is unavailable");
    }
}

void UpdaterFastClient::ProcessTimeouts()
{
    FO_TRACE_ZONE(Core);

    const auto now = nanotime::now();
    const auto timeout = std::chrono::milliseconds {std::max(_settings->Network.FastUpdateRequestTimeout, 1)};

    for (int32_t socket_index = 0; socket_index < numeric_cast<int32_t>(_sockets.size()); socket_index++) {
        auto& socket_state = _sockets[numeric_cast<size_t>(socket_index)];

        if (!socket_state.Busy) {
            continue;
        }

        auto& chunk = _chunks[socket_state.ChunkIndex];

        if (chunk.Complete) {
            socket_state.Busy = false;
            continue;
        }

        if (now - chunk.RequestTime < timeout) {
            continue;
        }

        chunk.Requested = false;
        chunk.AttemptCount++;
        socket_state.Busy = false;

        if (chunk.AttemptCount >= GetMaxAttempts()) {
            Fail("Fast updater request timeout");
            return;
        }
    }
}

void UpdaterFastClient::ProcessReceives()
{
    FO_TRACE_ZONE(Core);

    for (int32_t socket_index = 0; socket_index < numeric_cast<int32_t>(_sockets.size()); socket_index++) {
        auto& socket_state = _sockets[numeric_cast<size_t>(socket_index)];

        while (socket_state.Socket.can_read()) {
            string remote_host;
            uint16_t remote_port = 0;
            const int32_t received = socket_state.Socket.receive_from({_receiveBuf.data(), _receiveBuf.size()}, remote_host, remote_port);

            if (received <= 0) {
                break;
            }

            ContentUpdateCookieChallenge challenge;

            if (TryReadContentUpdateCookieChallengeData({_receiveBuf.data(), numeric_cast<size_t>(received)}, challenge)) {
                if (socket_state.Busy && challenge.SessionId == _sessionId && challenge.FileIndex == _fileIndex && challenge.ChunkIndex == socket_state.ChunkIndex && challenge.ChunkIndex < _chunks.size() && challenge.ClientNonce == socket_state.ClientNonce && challenge.CookieExpiresAt > 0) {
                    socket_state.Cookie = challenge.Cookie;
                    socket_state.CookieExpiresAt = challenge.CookieExpiresAt;
                    _chunks[challenge.ChunkIndex].Requested = false;
                    socket_state.Busy = false;
                }

                continue;
            }

            ignore_unused(remote_host);
            ignore_unused(remote_port);

            ContentUpdateChunkDataHeader header;
            const_span<uint8_t> payload {};

            if (!TryReadContentUpdateChunkData({_receiveBuf.data(), numeric_cast<size_t>(received)}, header, payload)) {
                continue;
            }

            if (header.SessionId != _sessionId || header.FileIndex != _fileIndex || header.ChunkIndex >= _chunks.size()) {
                continue;
            }

            auto& chunk = _chunks[header.ChunkIndex];

            if (header.ChunkSize != chunk.Size || header.ChunkHash != chunk.Hash || payload.size() != chunk.Size) {
                continue;
            }

            const uint64_t chunk_hash = fs::hash_data(payload);

            if (chunk_hash != chunk.Hash) {
                continue;
            }

            if (!chunk.Complete) {
                AcceptChunk(header.ChunkIndex, payload);

                if (_failed) {
                    return;
                }
            }

            chunk.Requested = false;

            if (socket_state.Busy && socket_state.ChunkIndex == header.ChunkIndex) {
                socket_state.Busy = false;
            }
        }
    }
}

void UpdaterFastClient::ProcessSends()
{
    FO_TRACE_ZONE(Core);

    for (int32_t socket_index = 0; socket_index < numeric_cast<int32_t>(_sockets.size()); socket_index++) {
        auto& socket_state = _sockets[numeric_cast<size_t>(socket_index)];

        if (socket_state.Busy) {
            continue;
        }

        const int32_t next_chunk_index = FindNextChunkToRequest();

        if (next_chunk_index < 0) {
            return;
        }

        auto& chunk = _chunks[numeric_cast<size_t>(next_chunk_index)];
        const int32_t endpoint_index = GetChunkEndpointIndex(chunk);

        FO_VERIFY_AND_THROW(endpoint_index >= 0, "Chunk endpoint index must be non-negative");
        FO_VERIFY_AND_THROW(endpoint_index < numeric_cast<int32_t>(_endpoints.size()), "Chunk endpoint index is out of the endpoints range");

        const auto request_data = MakeContentUpdateChunkRequestData(ContentUpdateChunkRequest {
            .SessionId = _sessionId,
            .FileIndex = _fileIndex,
            .ChunkIndex = numeric_cast<uint32_t>(next_chunk_index),
            .ClientNonce = socket_state.ClientNonce,
            .CookieExpiresAt = socket_state.CookieExpiresAt,
            .Cookie = socket_state.Cookie,
        });

        const auto& endpoint = _endpoints[numeric_cast<size_t>(endpoint_index)];
        const int32_t sent = socket_state.Socket.send_to(endpoint.Host, endpoint.Port, request_data);

        if (sent != numeric_cast<int32_t>(request_data.size())) {
            chunk.AttemptCount++;

            if (chunk.AttemptCount >= GetMaxAttempts()) {
                Fail("Fast updater send failed");
                return;
            }

            continue;
        }

        chunk.Requested = true;
        chunk.RequestTime = nanotime::now();
        socket_state.Busy = true;
        socket_state.ChunkIndex = numeric_cast<uint32_t>(next_chunk_index);
    }
}

void UpdaterFastClient::TryFinalize()
{
    FO_TRACE_ZONE(Core);

    if (_finished || _failed) {
        return;
    }

    if (_writtenChunkCount != _chunks.size()) {
        return;
    }

    bool flushed {_partialFile.flush()};
    _partialFile.close();

    if (!flushed) {
        Fail("Fast updater partial file flush failed");
        return;
    }

    _finished = true;
}

void UpdaterFastClient::AcceptChunk(uint32_t chunk_index, const_span<uint8_t> payload)
{
    FO_TRACE_ZONE(Core);

    auto& chunk {_chunks[chunk_index]};
    FO_VERIFY_AND_THROW(!chunk.Complete, "Chunk is already accepted", chunk_index);

    chunk.Complete = true;
    _verifiedBytes += chunk.Size;

    if (chunk_index != _writtenChunkCount) {
        _chunksAhead.emplace(chunk_index, vector<uint8_t>(payload.begin(), payload.end()));
        return;
    }

    if (!_partialFile.write(payload)) {
        Fail("Fast updater chunk write failed");
        return;
    }

    _writtenChunkCount++;

    for (auto it {_chunksAhead.begin()}; it != _chunksAhead.end() && it->first == _writtenChunkCount; it = _chunksAhead.erase(it)) {
        if (!_partialFile.write(it->second)) {
            Fail("Fast updater chunk write failed");
            return;
        }

        _writtenChunkCount++;
    }
}

auto UpdaterFastClient::ReadVerifiedChunk(const fs::disk_read_file& file, uint32_t chunk_index, vector<uint8_t>& data) const -> bool
{
    FO_TRACE_ZONE(Core);

    FO_VERIFY_AND_THROW(chunk_index < _chunks.size(), "Chunk index is out of the chunk table range");

    const auto& chunk {_chunks[chunk_index]};
    uint64_t offset {numeric_cast<uint64_t>(chunk_index) * _chunkSize};

    if (!file || offset + chunk.Size > file.get_size()) {
        return false;
    }

    data.resize(chunk.Size);
    return file.read_at(offset, data) && fs::hash_data(data) == chunk.Hash;
}

auto UpdaterFastClient::FindNextChunkToRequest() const noexcept -> int32_t
{
    FO_TRACE_ZONE(Core);

    size_t chunk_end {std::min(_chunks.size(), size_t {_writtenChunkCount} + MaxFastUpdateChunksAhead)};

    for (size_t chunk_index {_writtenChunkCount}; chunk_index < chunk_end; chunk_index++) {
        const auto& chunk {_chunks[chunk_index]};

        if (!chunk.Complete && !chunk.Requested) {
            return numeric_cast<int32_t>(chunk_index);
        }
    }

    return -1;
}

auto UpdaterFastClient::GetChunkEndpointIndex(const ChunkState& chunk) const -> int32_t
{
    FO_TRACE_ZONE(Core);

    FO_VERIFY_AND_THROW(!_endpoints.empty(), "Fast updater endpoints must not be empty");
    return chunk.AttemptCount % numeric_cast<int32_t>(_endpoints.size());
}

auto UpdaterFastClient::GetMaxAttempts() const -> int32_t
{
    FO_TRACE_ZONE(Core);

    FO_VERIFY_AND_THROW(!_endpoints.empty(), "Fast updater endpoints must not be empty");

    const int64_t attempts_per_endpoint = numeric_cast<int64_t>(std::max(_settings->Network.FastUpdateMaxRetries, 0)) + 1;
    const int64_t endpoints_count = numeric_cast<int64_t>(_endpoints.size());
    const int32_t max_attempts = std::numeric_limits<int32_t>::max();

    if (attempts_per_endpoint > numeric_cast<int64_t>(max_attempts) / endpoints_count) {
        return max_attempts;
    }

    return numeric_cast<int32_t>(attempts_per_endpoint * endpoints_count);
}

FO_END_NAMESPACE
