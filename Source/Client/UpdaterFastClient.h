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

#pragma once

#include "Common.h"

#include "ContentUpdater.h"
#include "DiskFileSystem.h"
#include "NetSockets.h"
#include "Settings.h"

FO_BEGIN_NAMESPACE

class UpdaterFastClient final
{
public:
    UpdaterFastClient() = delete;
    UpdaterFastClient(const GlobalSettings& settings, const ContentUpdateManifest& manifest, const ContentUpdateFileInfo& file_info, string_view base_path);
    UpdaterFastClient(const UpdaterFastClient&) = delete;
    UpdaterFastClient(UpdaterFastClient&&) noexcept = delete;
    auto operator=(const UpdaterFastClient&) = delete;
    auto operator=(UpdaterFastClient&&) noexcept = delete;
    ~UpdaterFastClient() = default;

    void Process();
    void Cleanup();

    [[nodiscard]] auto IsFinished() const noexcept -> bool { return _finished; }
    [[nodiscard]] auto IsFailed() const noexcept -> bool { return _failed; }
    [[nodiscard]] auto GetError() const noexcept -> string_view { return _error; }
    [[nodiscard]] auto GetReceivedBytes() const noexcept -> uint64_t { return _receivedBytes; }
    [[nodiscard]] auto GetWrittenSegmentCount() const noexcept -> uint32_t { return _writtenSegmentCount; }
    [[nodiscard]] auto WriteContiguousData(fs::disk_write_file& temp_file, uint64_t& written_bytes) -> bool;
    [[nodiscard]] auto AssembleFile(string_view temp_file_path) -> bool;

private:
    struct ChunkState
    {
        uint32_t Size {};
        bool Complete {};
        bool Requested {};
        bool Challenged {}; // The current attempt already used its free cookie challenge
        int32_t AttemptCount {};
        int32_t FirstAttempt {}; // Attempts before it belong to a rejected copy of the segment
        nanotime RequestTime {};
    };

    // One segment gathered in memory: it reaches the disk only after its hash matched
    struct SegmentBuffer
    {
        vector<uint8_t> Data {};
        uint32_t RemainingChunks {};
        bool Verified {};
    };

    struct EndpointState
    {
        ContentUpdateEndpoint Endpoint {};
        string Address {}; // Resolved once, so every reply can be compared with the address that was asked
    };

    struct SocketState
    {
        udp_socket Socket {};
        ContentUpdateFastCookie Cookie {};
        uint64_t ClientNonce {};
        int64_t CookieExpiresAt {};
        bool Busy {};
        uint32_t ChunkIndex {};
    };

    void Fail(string_view message);
    void OpenPartialFile();
    void ProcessTimeouts();
    void ProcessReceives();
    void ProcessSends();
    void TryFinalize();
    void FailAttempt(ChunkState& chunk, string_view error);
    void AcceptChunk(uint32_t chunk_index, const_span<uint8_t> payload);
    void FinishSegment(uint32_t segment_index);
    void RetrySegment(uint32_t segment_index);
    void WriteVerifiedSegments();

    [[nodiscard]] auto ReadVerifiedSegment(const fs::disk_read_file& file, uint32_t segment_index, vector<uint8_t>& data) const -> bool;
    [[nodiscard]] auto GetSegmentFirstChunk(uint32_t segment_index) const noexcept -> uint32_t;
    [[nodiscard]] auto GetSegmentChunkEnd(uint32_t segment_index) const noexcept -> uint32_t;
    [[nodiscard]] auto FindNextChunkToRequest() const noexcept -> int32_t;
    [[nodiscard]] auto IsExpectedReply(const ChunkState& chunk, string_view remote_host, uint16_t remote_port) const -> bool;
    [[nodiscard]] auto GetChunkEndpointIndex(const ChunkState& chunk) const -> int32_t;
    [[nodiscard]] auto GetMaxAttempts() const -> int32_t;

    ptr<const GlobalSettings> _settings;
    uint32_t _sessionId {};
    uint32_t _fileIndex {};
    uint64_t _fileSize {};
    uint64_t _fileHash {};
    UpdateFileTarget _fileTarget {UpdateFileTarget::ClientResources};
    uint32_t _chunkSize {};
    uint32_t _segmentSize {};
    uint32_t _chunksPerSegment {};
    string _partialPath;
    fs::disk_write_file _partialFile {};
    uint32_t _writtenSegmentCount {};
    vector<uint64_t> _segmentHashes {};
    map<uint32_t, SegmentBuffer> _segmentBuffers {};
    vector<EndpointState> _endpoints {};
    vector<ChunkState> _chunks {};
    vector<SocketState> _sockets {};
    vector<uint8_t> _receiveBuf {};
    uint64_t _receivedBytes {};
    bool _finished {};
    bool _failed {};
    string _error;
};

FO_END_NAMESPACE
