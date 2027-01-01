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

// Bounds the memory: a later segment is requested while a chunk of the first unwritten one is still being retried
static constexpr uint32_t MaxFastUpdateSegmentsInFlight {2};

UpdaterFastClient::UpdaterFastClient(const GlobalSettings& settings, const ContentUpdateManifest& manifest, const ContentUpdateFileInfo& file_info, string_view base_path) :
    _settings {make_ptr(&settings)},
    _sessionId {manifest.SessionId},
    _fileIndex {file_info.FileIndex},
    _fileSize {file_info.Size},
    _fileHash {file_info.Hash},
    _fileTarget {file_info.Target},
    _chunkSize {manifest.ChunkSize},
    _segmentSize {manifest.SegmentSize},
    _partialPath {strex("{}.__fastupd.part", base_path)}
{
    FO_TRACE_ZONE(Core);

    _endpoints.reserve(manifest.Endpoints.size());

    for (const auto& endpoint : manifest.Endpoints) {
        _endpoints.emplace_back(EndpointState {.Endpoint = endpoint});
    }

    std::sort(_endpoints.begin(), _endpoints.end(), [](const EndpointState& left, const EndpointState& right) { return left.Endpoint.Priority > right.Endpoint.Priority; });

    if (_endpoints.empty() || _chunkSize == 0) {
        Fail("Fast updater manifest has no usable endpoints");
        return;
    }

    if (_chunkSize > ContentUpdateMaxChunkPayloadSize) {
        Fail("Fast updater manifest chunk size is too large");
        return;
    }

    if (_segmentSize == 0 || _segmentSize > ContentUpdateMaxSegmentSize || _segmentSize % _chunkSize != 0) {
        Fail("Fast updater manifest segment size is invalid");
        return;
    }

    if (file_info.SegmentHashes.size() != numeric_cast<size_t>(GetContentUpdateChunkCount(_fileSize, _segmentSize))) {
        Fail("Fast updater manifest segment table is inconsistent");
        return;
    }

    const uint32_t chunk_count = GetContentUpdateChunkCount(_fileSize, _chunkSize);

    // The state of every chunk stays in memory, so the server's chunk size must not decide how much of it is used
    if ((_fileSize != 0 && chunk_count == 0) || chunk_count > ContentUpdateMaxFastUpdateChunkCount) {
        Fail("Fast updater file has too many chunks");
        return;
    }

    _receiveBuf.resize(numeric_cast<size_t>(_chunkSize) + 64);
    _chunksPerSegment = _segmentSize / _chunkSize;
    _segmentHashes = file_info.SegmentHashes;
    _chunks.reserve(chunk_count);

    for (uint32_t chunk_index = 0; chunk_index < chunk_count; chunk_index++) {
        ChunkState chunk;
        chunk.Size = GetContentUpdateChunkSize(_fileSize, _chunkSize, chunk_index);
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
    _segmentBuffers.clear();
    (void)fs::remove_file(_partialPath);
}

auto UpdaterFastClient::WriteContiguousData(fs::disk_write_file& temp_file, uint64_t& written_bytes) -> bool
{
    FO_TRACE_ZONE(Core);

    written_bytes = 0;
    _partialFile.close();

    {
        fs::disk_read_file partial_file {_partialPath};
        vector<uint8_t> segment_data {};

        for (uint32_t segment_index {0}; segment_index < _writtenSegmentCount; segment_index++) {
            if (!ReadVerifiedSegment(partial_file, segment_index, segment_data)) {
                break;
            }

            if (!temp_file.write(segment_data)) {
                return false;
            }

            written_bytes += segment_data.size();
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

    // The segments already lie in file order, so a finished partial file only has to be checked and renamed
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
        vector<uint8_t> segment_data {};

        while (_writtenSegmentCount < _segmentHashes.size() && ReadVerifiedSegment(partial_file, _writtenSegmentCount, segment_data)) {
            for (uint32_t chunk_index {GetSegmentFirstChunk(_writtenSegmentCount)}; chunk_index < GetSegmentChunkEnd(_writtenSegmentCount); chunk_index++) {
                _chunks[chunk_index].Complete = true;
            }

            _receivedBytes += segment_data.size();
            _writtenSegmentCount++;
        }
    }

    string dir {strex(_partialPath).extract_dir().str()};

    if (!dir.empty() && !fs::create_directories(dir)) {
        Fail("Fast updater partial file directory is unavailable");
        return;
    }

    _partialFile = fs::disk_write_file {_partialPath, fs::disk_write_mode::append};

    if (!_partialFile || !_partialFile.truncate_to(_receivedBytes)) {
        Fail("Fast updater partial file is unavailable");
    }
}

void UpdaterFastClient::ProcessTimeouts()
{
    FO_TRACE_ZONE(Core);

    const auto now = nanotime::now();
    const auto timeout = std::chrono::milliseconds {std::max(_settings->Network.FastUpdateRequestTimeoutMs, 1)};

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
        socket_state.Busy = false;
        FailAttempt(chunk, "Fast updater request timeout");

        if (_failed) {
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
                    auto& challenged_chunk {_chunks[challenge.ChunkIndex]};
                    socket_state.Cookie = challenge.Cookie;
                    socket_state.CookieExpiresAt = challenge.CookieExpiresAt;
                    challenged_chunk.Requested = false;
                    socket_state.Busy = false;

                    // An endpoint that answers a fresh cookie with one more challenge would otherwise hold the transfer forever
                    if (challenged_chunk.Challenged) {
                        FailAttempt(challenged_chunk, "Fast updater endpoint keeps challenging requests");

                        if (_failed) {
                            return;
                        }
                    }
                    else {
                        challenged_chunk.Challenged = true;
                    }
                }

                continue;
            }

            ContentUpdateChunkDataHeader header;
            const_span<uint8_t> payload {};

            if (!TryReadContentUpdateChunkData({_receiveBuf.data(), numeric_cast<size_t>(received)}, header, payload)) {
                continue;
            }

            if (header.SessionId != _sessionId || header.FileIndex != _fileIndex || header.ChunkIndex >= _chunks.size()) {
                continue;
            }

            auto& chunk = _chunks[header.ChunkIndex];

            // The datagram hash only catches transit corruption; wrong content shows up in the segment hash
            if (header.ChunkSize != chunk.Size || payload.size() != chunk.Size || fs::hash_data(payload) != header.ChunkHash) {
                continue;
            }

            if (!IsExpectedReply(chunk, remote_host, remote_port)) {
                continue;
            }

            chunk.Requested = false;

            if (socket_state.Busy && socket_state.ChunkIndex == header.ChunkIndex) {
                socket_state.Busy = false;
            }

            if (!chunk.Complete) {
                AcceptChunk(header.ChunkIndex, payload);

                if (_failed) {
                    return;
                }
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

        auto& endpoint = _endpoints[numeric_cast<size_t>(endpoint_index)];

        if (endpoint.Address.empty()) {
            auto resolved {net_sockets::resolve_ipv4(endpoint.Endpoint.Host)};
            endpoint.Address = resolved.has_value() ? net_sockets::ipv4_to_string(*resolved) : string {};
        }

        const int32_t sent = endpoint.Address.empty() ? 0 : socket_state.Socket.send_to(endpoint.Address, endpoint.Endpoint.Port, request_data);

        if (sent != numeric_cast<int32_t>(request_data.size())) {
            FailAttempt(chunk, "Fast updater send failed");

            if (_failed) {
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

    if (_writtenSegmentCount != _segmentHashes.size()) {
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

void UpdaterFastClient::FailAttempt(ChunkState& chunk, string_view error)
{
    FO_TRACE_ZONE(Core);

    chunk.AttemptCount++;
    chunk.Challenged = false;

    if (chunk.AttemptCount >= GetMaxAttempts()) {
        Fail(error);
    }
}

void UpdaterFastClient::AcceptChunk(uint32_t chunk_index, const_span<uint8_t> payload)
{
    FO_TRACE_ZONE(Core);

    auto& chunk {_chunks[chunk_index]};
    FO_VERIFY_AND_THROW(!chunk.Complete, "Chunk is already accepted", chunk_index);

    uint32_t segment_index {chunk_index / _chunksPerSegment};
    auto [it, inserted] {_segmentBuffers.try_emplace(segment_index)};
    SegmentBuffer& segment {it->second};

    if (inserted) {
        segment.Data.resize(GetContentUpdateChunkSize(_fileSize, _segmentSize, segment_index));
        segment.RemainingChunks = GetSegmentChunkEnd(segment_index) - GetSegmentFirstChunk(segment_index);
    }

    size_t offset {numeric_cast<size_t>(chunk_index - GetSegmentFirstChunk(segment_index)) * _chunkSize};
    FO_VERIFY_AND_THROW(segment.RemainingChunks != 0 && offset + payload.size() <= segment.Data.size(), "Chunk does not fit its segment", chunk_index, segment_index);
    memory::copy(make_ptr(segment.Data.data() + offset), payload.data(), payload.size());

    chunk.Complete = true;
    _receivedBytes += chunk.Size;
    segment.RemainingChunks--;

    if (segment.RemainingChunks == 0) {
        FinishSegment(segment_index);
    }
}

void UpdaterFastClient::FinishSegment(uint32_t segment_index)
{
    FO_TRACE_ZONE(Core);

    SegmentBuffer& segment {_segmentBuffers.at(segment_index)};

    if (fs::hash_data(segment.Data) != _segmentHashes[segment_index]) {
        RetrySegment(segment_index);
        return;
    }

    segment.Verified = true;
    WriteVerifiedSegments();
}

void UpdaterFastClient::RetrySegment(uint32_t segment_index)
{
    FO_TRACE_ZONE(Core);

    uint32_t first_chunk {GetSegmentFirstChunk(segment_index)};
    uint32_t chunk_end {GetSegmentChunkEnd(segment_index)};
    int32_t last_attempt {};

    for (uint32_t chunk_index {first_chunk}; chunk_index < chunk_end; chunk_index++) {
        last_attempt = std::max(last_attempt, _chunks[chunk_index].AttemptCount);
    }

    // The hash does not say which chunk was wrong, so the whole segment moves to one next endpoint
    int32_t next_attempt {last_attempt + 1};

    if (next_attempt >= GetMaxAttempts()) {
        Fail("Fast updater segment hash mismatch");
        return;
    }

    for (uint32_t chunk_index {first_chunk}; chunk_index < chunk_end; chunk_index++) {
        auto& chunk {_chunks[chunk_index]};
        chunk.Complete = false;
        chunk.Requested = false;
        chunk.Challenged = false;
        chunk.AttemptCount = next_attempt;
        chunk.FirstAttempt = next_attempt;
        _receivedBytes -= chunk.Size;
    }

    for (auto& socket_state : _sockets) {
        if (socket_state.Busy && socket_state.ChunkIndex >= first_chunk && socket_state.ChunkIndex < chunk_end) {
            socket_state.Busy = false;
        }
    }

    _segmentBuffers.erase(segment_index);
}

void UpdaterFastClient::WriteVerifiedSegments()
{
    FO_TRACE_ZONE(Core);

    for (auto it {_segmentBuffers.find(_writtenSegmentCount)}; it != _segmentBuffers.end() && it->second.Verified; it = _segmentBuffers.find(_writtenSegmentCount)) {
        if (!_partialFile.write(it->second.Data)) {
            Fail("Fast updater segment write failed");
            return;
        }

        _segmentBuffers.erase(it);
        _writtenSegmentCount++;
    }
}

auto UpdaterFastClient::ReadVerifiedSegment(const fs::disk_read_file& file, uint32_t segment_index, vector<uint8_t>& data) const -> bool
{
    FO_TRACE_ZONE(Core);

    FO_VERIFY_AND_THROW(segment_index < _segmentHashes.size(), "Segment index is out of the segment table range");

    uint64_t offset {GetContentUpdateChunkOffset(_segmentSize, segment_index)};
    uint32_t size {GetContentUpdateChunkSize(_fileSize, _segmentSize, segment_index)};

    if (!file || offset + size > file.get_size()) {
        return false;
    }

    data.resize(size);
    return file.read_at(offset, data) && fs::hash_data(data) == _segmentHashes[segment_index];
}

auto UpdaterFastClient::GetSegmentFirstChunk(uint32_t segment_index) const noexcept -> uint32_t
{
    FO_TRACE_ZONE(Core);

    return segment_index * _chunksPerSegment;
}

auto UpdaterFastClient::GetSegmentChunkEnd(uint32_t segment_index) const noexcept -> uint32_t
{
    FO_TRACE_ZONE(Core);

    return numeric_cast<uint32_t>(std::min(numeric_cast<size_t>(GetSegmentFirstChunk(segment_index)) + _chunksPerSegment, _chunks.size()));
}

auto UpdaterFastClient::FindNextChunkToRequest() const noexcept -> int32_t
{
    FO_TRACE_ZONE(Core);

    size_t first_chunk {numeric_cast<size_t>(_writtenSegmentCount) * _chunksPerSegment};
    size_t chunk_end {std::min(_chunks.size(), first_chunk + numeric_cast<size_t>(MaxFastUpdateSegmentsInFlight) * _chunksPerSegment)};

    for (size_t chunk_index {first_chunk}; chunk_index < chunk_end; chunk_index++) {
        const auto& chunk {_chunks[chunk_index]};

        if (!chunk.Complete && !chunk.Requested) {
            return numeric_cast<int32_t>(chunk_index);
        }
    }

    return -1;
}

auto UpdaterFastClient::IsExpectedReply(const ChunkState& chunk, string_view remote_host, uint16_t remote_port) const -> bool
{
    FO_TRACE_ZONE(Core);

    // Only requested chunks may take memory: requests stay within the segments in flight, a datagram names any chunk
    if (!chunk.Requested && chunk.AttemptCount == chunk.FirstAttempt) {
        return false;
    }

    // A late reply still counts, but an endpoint whose copy of the segment was rejected has no say in the next one
    int32_t endpoints_count {numeric_cast<int32_t>(_endpoints.size())};
    int32_t asked_endpoints {std::min(chunk.AttemptCount - chunk.FirstAttempt + 1, endpoints_count)};

    for (int32_t i {0}; i < asked_endpoints; i++) {
        const auto& endpoint {_endpoints[numeric_cast<size_t>((chunk.AttemptCount - i) % endpoints_count)]};

        if (endpoint.Endpoint.Port == remote_port && endpoint.Address == remote_host) {
            return true;
        }
    }

    return false;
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
