// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "ContentUpdater.h"
#include "ResourcePack.h"
#include "Settings.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(UpdaterException);

class Player;
class ContentUpdateSnapshotOwner;

struct ContentUpdateSourceFeedbackPolicy
{
    bool Enabled {};
    uint32_t MinReports {};
    uint32_t FailurePercent {};
    int64_t WindowMilliseconds {};
};

enum class ContentUpdateSourceFeedbackDecision : uint8_t
{
    Ignored,
    Recorded,
    ThresholdReached, // Recorded, and the first report of its window that brought the source to the failure threshold
};

struct ContentUpdateSourceFeedbackOutcome
{
    ContentUpdateSourceFeedbackDecision Decision {};
    uint64_t Generation {};
    uint32_t FileId {};
    string Provider {};
    string SourceKey {};
    uint32_t FailureCount {};
    uint32_t ReportCount {};
};

struct ContentUpdateSourceIdentity
{
    uint32_t FileId {};
    string Provider {};
    string SourceKey {};
};

inline auto operator<(const ContentUpdateSourceIdentity& left, const ContentUpdateSourceIdentity& right) noexcept -> bool
{
    return std::tie(left.FileId, left.Provider, left.SourceKey) < std::tie(right.FileId, right.Provider, right.SourceKey);
}

class ContentUpdateFileStorage final
{
public:
    ContentUpdateFileStorage(string disk_path, shared_ptr<const ContentUpdateSnapshotOwner> snapshot_owner, uint32_t file_id);
    ContentUpdateFileStorage(const ContentUpdateFileStorage&) = delete;
    ContentUpdateFileStorage(ContentUpdateFileStorage&&) noexcept = delete;
    auto operator=(const ContentUpdateFileStorage&) -> ContentUpdateFileStorage& = delete;
    auto operator=(ContentUpdateFileStorage&&) noexcept -> ContentUpdateFileStorage& = delete;
    ~ContentUpdateFileStorage();

    [[nodiscard]] auto GetDiskPath() const noexcept -> string_view { return _diskPath; }
    [[nodiscard]] auto GetSize() const noexcept -> uint64_t { return _size; }

    auto Read(uint64_t offset, span<uint8_t> data) const -> bool;

private:
    string _diskPath;
    shared_ptr<const ContentUpdateSnapshotOwner> _snapshotOwner;
    uint64_t _size {};
    mutable mutex _fileLocker {};
    mutable std::ifstream _file FO_TSA_GUARDED_BY(_fileLocker) {};
};

// Immutable snapshot metadata for one content update artifact
///@ ExportRefType Server RefCounted Export = GetGeneration, GetFileId, GetName, GetTarget, GetSize, GetHash, GetSha256, GetBinaryTargets
class ContentUpdateArtifact final : public refcounted<ContentUpdateArtifact>
{
public:
    ContentUpdateArtifact(uint64_t generation, uint32_t file_id, string name, UpdateFileTarget target, uint64_t size, uint64_t hash, Sha256Digest sha256, vector<string> binary_targets);
    ContentUpdateArtifact(const ContentUpdateArtifact&) = delete;
    ContentUpdateArtifact(ContentUpdateArtifact&&) noexcept = delete;
    auto operator=(const ContentUpdateArtifact&) -> ContentUpdateArtifact& = delete;
    auto operator=(ContentUpdateArtifact&&) noexcept -> ContentUpdateArtifact& = delete;
    ~ContentUpdateArtifact() = default;

    // Catalog generation that owns this artifact
    [[nodiscard]] auto GetGeneration() const noexcept -> uint64_t { return _generation; }
    // Stable file identifier within the catalog generation
    [[nodiscard]] auto GetFileId() const noexcept -> uint32_t { return _fileId; }
    // Client-relative artifact path
    [[nodiscard]] auto GetName() const -> string { return _name; }
    // Artifact destination category
    [[nodiscard]] auto GetTarget() const noexcept -> uint8_t { return static_cast<uint8_t>(_target); }
    // Artifact size in bytes
    [[nodiscard]] auto GetSize() const noexcept -> uint64_t { return _size; }
    // Resource pack hash or legacy content hash
    [[nodiscard]] auto GetHash() const noexcept -> uint64_t { return _hash; }
    // Lowercase SHA-256 digest of the complete artifact
    [[nodiscard]] auto GetSha256() const -> string { return Sha256DigestToHex(_sha256); }
    // Binary targets for which the artifact is published
    [[nodiscard]] auto GetBinaryTargets() const -> vector<string> { return _binaryTargets; }

    [[nodiscard]] auto GetTargetNative() const noexcept -> UpdateFileTarget { return _target; }
    [[nodiscard]] auto GetSha256Native() const noexcept -> const Sha256Digest& { return _sha256; }

private:
    uint64_t _generation {};
    uint32_t _fileId {};
    string _name;
    UpdateFileTarget _target {UpdateFileTarget::ClientResources};
    uint64_t _size {};
    uint64_t _hash {};
    Sha256Digest _sha256 {};
    vector<string> _binaryTargets {};
};

// Immutable snapshot of one published external source and the client reports it received in the current feedback window
///@ ExportRefType Server RefCounted Export = GetFileId, GetSha256, GetProvider, GetSourceKey, GetTransport, GetLocator, GetPriority, GetExpiresAt, GetReportCount, GetFailureCount
class ContentUpdateSourceState final : public refcounted<ContentUpdateSourceState>
{
public:
    ContentUpdateSourceState(uint32_t file_id, Sha256Digest sha256, ContentUpdateSource source, uint32_t report_count, uint32_t failure_count);
    ContentUpdateSourceState(const ContentUpdateSourceState&) = delete;
    ContentUpdateSourceState(ContentUpdateSourceState&&) noexcept = delete;
    auto operator=(const ContentUpdateSourceState&) -> ContentUpdateSourceState& = delete;
    auto operator=(ContentUpdateSourceState&&) noexcept -> ContentUpdateSourceState& = delete;
    ~ContentUpdateSourceState() = default;

    // File identifier within the catalog generation the snapshot was requested for
    [[nodiscard]] auto GetFileId() const noexcept -> uint32_t { return _fileId; }
    // Lowercase SHA-256 digest of the complete artifact the source serves
    [[nodiscard]] auto GetSha256() const -> string { return Sha256DigestToHex(_sha256); }
    // Provider that published the source
    [[nodiscard]] auto GetProvider() const -> string { return _source.Provider; }
    // Stable source key within the provider
    [[nodiscard]] auto GetSourceKey() const -> string { return _source.SourceKey; }
    // Client transport that downloads the source
    [[nodiscard]] auto GetTransport() const -> string { return _source.Transport; }
    // Transport-specific address of the artifact
    [[nodiscard]] auto GetLocator() const -> string { return _source.Locator; }
    // Selection priority; clients try higher values first
    [[nodiscard]] auto GetPriority() const noexcept -> int32_t { return _source.Priority; }
    // Synchronized time in milliseconds after which the source is no longer offered; zero never expires
    [[nodiscard]] auto GetExpiresAt() const noexcept -> int64_t { return _source.ExpiresAt; }
    // Distinct client hosts that reported a result in the current feedback window
    [[nodiscard]] auto GetReportCount() const noexcept -> int32_t { return numeric_cast<int32_t>(_reportCount); }
    // Distinct client hosts whose latest result in the current feedback window is a failure
    [[nodiscard]] auto GetFailureCount() const noexcept -> int32_t { return numeric_cast<int32_t>(_failureCount); }

private:
    uint32_t _fileId {};
    Sha256Digest _sha256 {};
    ContentUpdateSource _source {};
    uint32_t _reportCount {};
    uint32_t _failureCount {};
};

class ContentUpdateArtifactLease final
{
public:
    ContentUpdateArtifactLease(uint64_t generation, uint32_t file_id, string name, UpdateFileTarget target, uint64_t size, uint64_t hash, Sha256Digest sha256, vector<string> binary_targets, shared_ptr<const vector<uint8_t>> memory_data, shared_ptr<const ContentUpdateFileStorage> disk_storage);
    ContentUpdateArtifactLease(const ContentUpdateArtifactLease&) = delete;
    ContentUpdateArtifactLease(ContentUpdateArtifactLease&&) noexcept = delete;
    auto operator=(const ContentUpdateArtifactLease&) -> ContentUpdateArtifactLease& = delete;
    auto operator=(ContentUpdateArtifactLease&&) noexcept -> ContentUpdateArtifactLease& = delete;
    ~ContentUpdateArtifactLease() = default;

    [[nodiscard]] auto GetGeneration() const noexcept -> uint64_t { return _generation; }
    [[nodiscard]] auto GetFileId() const noexcept -> uint32_t { return _fileId; }
    [[nodiscard]] auto GetName() const noexcept -> string_view { return _name; }
    [[nodiscard]] auto GetTarget() const noexcept -> UpdateFileTarget { return _target; }
    [[nodiscard]] auto GetSize() const noexcept -> uint64_t { return _size; }
    [[nodiscard]] auto GetHash() const noexcept -> uint64_t { return _hash; }
    [[nodiscard]] auto GetSha256() const noexcept -> const Sha256Digest& { return _sha256; }
    [[nodiscard]] auto GetBinaryTargets() const noexcept -> const vector<string>& { return _binaryTargets; }

    auto Read(uint64_t offset, span<uint8_t> data) const -> bool;

private:
    uint64_t _generation {};
    uint32_t _fileId {};
    string _name;
    UpdateFileTarget _target {UpdateFileTarget::ClientResources};
    uint64_t _size {};
    uint64_t _hash {};
    Sha256Digest _sha256 {};
    vector<string> _binaryTargets {};
    shared_ptr<const vector<uint8_t>> _memoryData {};
    shared_ptr<const ContentUpdateFileStorage> _diskStorage {};
};

class UpdaterBackend final
{
public:
    UpdaterBackend();
    UpdaterBackend(const UpdaterBackend&) = delete;
    UpdaterBackend(UpdaterBackend&&) = delete;
    auto operator=(const UpdaterBackend&) -> UpdaterBackend& = delete;
    auto operator=(UpdaterBackend&&) -> UpdaterBackend& = delete;

    // A given provider list limits a personalized descriptor to its sources and sets the order in which the client tries them
    [[nodiscard]] auto GetUpdateDescriptor(string_view binary_target_name, int64_t current_synchronized_time_ms, uint64_t feedback_session_id = 0, nptr<const vector<string>> offered_providers = nullptr) -> shared_ptr<const vector<uint8_t>>;
    // Distinct providers whose sources the descriptor of the target offers, by their highest priority and then by name
    [[nodiscard]] auto GetContentUpdateProviders(string_view binary_target_name, int64_t current_synchronized_time_ms) -> vector<string>;
    [[nodiscard]] auto GetFastUpdateSessionId() const noexcept -> uint32_t;
    [[nodiscard]] auto IsFastUpdateEnabled() const noexcept -> bool;
    [[nodiscard]] auto GetContentUpdateCatalogGeneration() const noexcept -> uint64_t;
    [[nodiscard]] auto GetContentUpdateCatalog() const -> vector<refcount_ptr<ContentUpdateArtifact>>;
    // Null when the generation is stale or the source is not offered at the given time
    [[nodiscard]] auto GetContentUpdateSource(uint64_t generation, uint32_t file_id, string_view provider, string_view source_key, int64_t current_synchronized_time_ms, int64_t feedback_window_ms) -> refcount_nptr<ContentUpdateSourceState>;

    static auto GetFeedbackWindowMilliseconds(const ServerSettings& settings) -> int64_t;

    void LoadFromClientResources(const GlobalSettings& settings, string_view server_metadata_version);

    auto AcquireContentUpdateArtifact(uint64_t generation, uint32_t file_id, const Sha256Digest& expected_sha256) const -> shared_ptr<ContentUpdateArtifactLease>;
    auto UpsertContentUpdateSource(uint64_t generation, uint32_t file_id, const Sha256Digest& expected_sha256, ContentUpdateSource source) -> bool;
    auto RemoveContentUpdateSource(uint64_t generation, uint32_t file_id, const Sha256Digest& expected_sha256, string_view provider, string_view source_key) -> bool;
    auto ClearContentUpdateSources(uint64_t generation, string_view provider) -> bool;

    auto BeginContentUpdateFeedbackSession() -> uint64_t;
    auto ProcessContentUpdateSourceReport(ptr<Player> player, int64_t current_synchronized_time_ms, const ServerSettings& settings) -> ContentUpdateSourceFeedbackOutcome;
    auto ReportContentUpdateSourceResult(uint64_t generation, uint32_t file_id, const ContentUpdateSourceReportToken& report_token, uint64_t feedback_session_id, ContentUpdateSourceResult result, uint64_t reporter_id, int64_t current_synchronized_time_ms, const ContentUpdateSourceFeedbackPolicy& policy) -> ContentUpdateSourceFeedbackOutcome;

    void ProcessUpdateFile(ptr<Player> player, int32_t update_file_max_portion_size);
    auto ReadFastUpdateChunk(uint32_t file_index, uint32_t chunk_index, vector<uint8_t>& data, uint64_t& chunk_hash) const -> bool;

private:
    struct SourceFeedbackState
    {
        int64_t WindowStart {};
        map<uint64_t, bool> ReporterFailures {};
        bool ThresholdReached {};
    };

    struct UpdateFileData
    {
        shared_ptr<const vector<uint8_t>> MemoryData {};
        shared_ptr<const ContentUpdateFileStorage> DiskStorage {};
        uint64_t Size {};
        uint64_t Hash {};
        Sha256Digest Sha256 {};
        ResourcePackHeader PackHeader {};
        vector<uint64_t> SegmentHashes {};
    };

    struct UpdateFileInfo
    {
        uint32_t FileIndex {};
        string ClientPath {};
        UpdateFileTarget Target {UpdateFileTarget::ClientResources};
        vector<string> BinaryTargets {};
    };

    struct CatalogState
    {
        uint64_t Generation {};
        shared_ptr<const ContentUpdateSnapshotOwner> SnapshotOwner {};
        vector<shared_ptr<const UpdateFileData>> UpdateFiles {};
        vector<UpdateFileInfo> CommonUpdateFiles {};
        map<string, vector<UpdateFileInfo>> BinaryTargetUpdateFiles {};
        vector<shared_ptr<const vector<ContentUpdateSource>>> UpdateFileSources {};
        vector<refcount_ptr<ContentUpdateArtifact>> Artifacts {};
        shared_ptr<const vector<uint8_t>> CommonUpdateFilesDesc {};
        shared_ptr<const vector<uint8_t>> CommonSignedUpdateFilesDesc {};
        map<string, shared_ptr<const vector<uint8_t>>> BinaryTargetUpdateFilesDesc {};
        map<string, shared_ptr<const vector<uint8_t>>> BinaryTargetSignedUpdateFilesDesc {};
        vector<ContentUpdateEndpoint> FastUpdateEndpoints {};
        int64_t NextSourceExpiry {};
        uint32_t FastUpdateSessionId {};
        uint32_t FastUpdateChunkSize {};
        uint32_t FastUpdateSegmentSize {};
        bool FastUpdateEnabled {};
        bool SelfHostedFastUpdateEnabled {};
        bool HasSources {};
        bool ManifestSignatureRequired {};
        uint64_t ManifestReleaseSequence {};
        optional<ContentUpdateSigningKey> ManifestSigningKey {};
    };

    // Clang reads the lock annotations of the methods below before the fields, so the mutex comes first
    mutable mutex _catalogLocker {};

    auto GetCatalogSnapshot() const noexcept -> shared_ptr<const CatalogState>;
    auto BuildDescriptorSnapshot(const CatalogState& catalog, nptr<const vector<UpdateFileInfo>> platform_files) const -> shared_ptr<const vector<uint8_t>>;
    auto BuildSignedDescriptorSnapshot(const CatalogState& catalog, const shared_ptr<const vector<uint8_t>>& descriptor, string_view binary_target_name) const -> shared_ptr<const vector<uint8_t>>;
    void BuildDescriptorSnapshots(CatalogState& catalog) const;
    void BuildAffectedDescriptorSnapshots(CatalogState& catalog, const vector<uint32_t>& affected_file_ids) const;
    void BuildCommonDescriptorSnapshot(CatalogState& catalog) const;
    void BuildBinaryTargetDescriptorSnapshot(CatalogState& catalog, string_view binary_target_name) const;
    void RecalculateNextSourceExpiry(CatalogState& catalog) const;
    auto GetCurrentCatalogLocked(int64_t current_synchronized_time_ms) -> shared_ptr<const CatalogState> FO_TSA_REQUIRES(_catalogLocker);
    void PruneExpiredSourcesLocked(int64_t current_synchronized_time_ms) FO_TSA_REQUIRES(_catalogLocker);
    auto MakeSourceReportToken(uint64_t feedback_session_id, const CatalogState& catalog, uint32_t file_id, const ContentUpdateSource& source) const -> ContentUpdateSourceReportToken;
    static auto GetDescriptorFiles(const CatalogState& catalog, nptr<const vector<UpdateFileInfo>> platform_files) -> vector<ptr<const UpdateFileInfo>>;
    static auto IsFeedbackWindowOpen(const SourceFeedbackState& feedback, int64_t current_synchronized_time_ms, int64_t feedback_window_ms) noexcept -> bool;
    static auto CountFailureReports(const SourceFeedbackState& feedback) -> uint32_t;
    static void VerifyClientResourcesMetadata(const GlobalSettings& settings, string_view server_metadata_version);
    shared_ptr<const CatalogState> _catalog FO_TSA_GUARDED_BY(_catalogLocker) {};
    uint64_t _catalogGenerationCounter FO_TSA_GUARDED_BY(_catalogLocker) {};
    uint64_t _sourceFeedbackSessionCounter FO_TSA_GUARDED_BY(_catalogLocker) {};
    Sha256Digest _sourceFeedbackSecret {};
    map<ContentUpdateSourceIdentity, SourceFeedbackState> _sourceFeedback FO_TSA_GUARDED_BY(_catalogLocker) {};
};

FO_END_NAMESPACE
