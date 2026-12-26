// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "DataSource.h"
#include "ResourcePack.h"
#include "Settings.h"

FO_BEGIN_NAMESPACE

// Beside the installed packs, but in a directory of its own: the updater sweeps and repairs only what lies next to them
constexpr string_view DELIVERED_RESOURCES_SUBDIR {"Delivered"};

struct DeliveredResourcesOptions
{
    string Directory {}; // Empty keeps everything in memory, for this session alone
    vector<string> InstalledPacks {}; // Read as they are, never merged or removed
    uint64_t SegmentSize {8 * 1024 * 1024}; // Payloads waiting for the disk are written once they reach it
    uint64_t MemoryLimit {sizeof(void*) == 4 ? 64 * 1024 * 1024 : 256 * 1024 * 1024}; // Of payloads no segment holds
};

// Where a client keeps what servers send it between sessions; empty where files do not outlive one
auto GetDeliveredResourcesDir(const ClientSettings& settings) -> string;
// Files of installed packs that a patch or a newer copy has replaced. They still hold what the update left to delivery
auto GetSupersededPackFiles(const ClientSettings& settings) -> vector<string>;
auto MakeDeliveredResourcesOptions(const ClientSettings& settings) -> DeliveredResourcesOptions;

struct DeliveredResourceChange
{
    string Path {};
    uint32_t DigestIndex {}; // Position in the sorted digests of the build, the number a server knows it by
};

struct DeliveredResourcesChanges
{
    vector<DeliveredResourceChange> Arrived {}; // Can be read from now on
    vector<DeliveredResourceChange> Lost {}; // Refused or damaged: a server has to send them again
    vector<DeliveredResourceChange> Dropped {}; // Gone for lack of memory after they could be read for a while
};

// Builds one segment, a pack that takes its final name only when it is complete and is never modified afterwards
class DeliveredSegmentWriter final
{
public:
    explicit DeliveredSegmentWriter(string_view directory);
    DeliveredSegmentWriter(const DeliveredSegmentWriter&) = delete;
    DeliveredSegmentWriter(DeliveredSegmentWriter&&) noexcept = delete;
    auto operator=(const DeliveredSegmentWriter&) = delete;
    auto operator=(DeliveredSegmentWriter&&) noexcept = delete;
    ~DeliveredSegmentWriter();

    [[nodiscard]] auto GetSize() const noexcept -> uint64_t { return _size; }

    // The caller has already proved the payload by decoding it
    void Add(const ResourcePackEntryRef& entry, const_span<uint8_t> stored);
    auto Publish() -> shared_ptr<ResourcePackSource>;

private:
    string _directory;
    string _tempPath;
    ResourcePackWriter _writer;
    uint64_t _size {};
    bool _published {};
};

// What a server handed over while the game ran. Every entry it shows carries a digest of the installed build, so content of
// another build is never read. Belongs to the thread that reads the file system; decoding and disk writes go to a worker
class DeliveredResources final : public DataSource
{
public:
    DeliveredResources(vector<uint64_t> digests, DeliveredResourcesOptions options);
    DeliveredResources(const DeliveredResources&) = delete;
    DeliveredResources(DeliveredResources&&) noexcept = delete;
    auto operator=(const DeliveredResources&) = delete;
    auto operator=(DeliveredResources&&) noexcept = delete;
    ~DeliveredResources() override;

    [[nodiscard]] auto IsDiskDir() const -> bool override { return false; }
    [[nodiscard]] auto GetPackName() const -> string_view override { return DELIVERED_RESOURCES_SUBDIR; }
    [[nodiscard]] auto IsFileExists(string_view path) const -> bool override;
    [[nodiscard]] auto GetFileInfo(string_view path, size_t& size, uint64_t& write_time) const -> bool override;
    // A damaged payload reads as an absent file and leaves the source with the next TakeChanges
    [[nodiscard]] auto OpenFile(string_view path, size_t& size, uint64_t& write_time) const -> unique_del_nptr<const uint8_t> override;
    [[nodiscard]] auto GetFileNames(string_view dir, bool recursive, string_view ext) const -> vector<string> override;
    [[nodiscard]] auto GetIndexSnapshot() const -> optional<vector<IndexedFile>> override;
    // One bit for each digest of the build in their sorted order, the lowest bit of a byte first
    [[nodiscard]] auto MakeHeldBitmap() const -> vector<uint8_t>;

    // The answer comes with a later TakeChanges, once the worker has decoded the payload
    void Receive(ResourcePackEntryRef entry, vector<uint8_t> stored);
    // Called between the reads of a frame: files appear and disappear only here
    auto TakeChanges() -> DeliveredResourcesChanges;
    // Writes what still waits for a full segment
    void Flush();
    void WaitForWorker() const;

private:
    struct HeldEntry
    {
        ResourcePackEntryRef Ref {};
        uint32_t DigestIndex {};
        shared_ptr<ResourcePackSource> Segment {}; // Empty while only memory holds the payload
        shared_ptr<vector<uint8_t>> Stored {};
    };

    struct MountedSegment
    {
        string Path {};
        shared_ptr<ResourcePackSource> Source {};
        uint64_t TotalSize {};
        uint64_t UsedSize {};
    };

    struct MergeTask
    {
        vector<HeldEntry> Entries {};
        vector<string> ObsoleteFiles {};
        size_t Next {};
        unique_nptr<DeliveredSegmentWriter> Writer {};
        vector<shared_ptr<ResourcePackSource>> Segments {};
    };

    struct WorkerResults
    {
        vector<HeldEntry> Proved {};
        vector<DeliveredResourceChange> Refused {};
        vector<shared_ptr<ResourcePackSource>> Segments {};
        vector<string> ObsoleteFiles {};
        bool MergeFinished {};
    };

    [[nodiscard]] auto FindDigest(const ResourcePackEntryRef& entry) const -> optional<uint32_t>;

    void MountSegments();
    void MountInstalledPacks();
    auto MountPack(string_view path) -> MountedSegment;
    void RemoveAbandonedFiles() const;
    void PlanMerge(const vector<MountedSegment>& segments);
    void AdoptSegment(const shared_ptr<ResourcePackSource>& segment, DeliveredResourcesChanges& changes);
    void LimitMemory(DeliveredResourcesChanges& changes);
    void RunOnWorker(function<void()> job);
    // Whatever else waits for the worker runs between the steps. A step that returns false is the last one
    void RunOnWorkerInSteps(function<bool()> step);

    void ProveEntry(HeldEntry entry);
    void WriteBatch();
    auto MergeStep(MergeTask& task) -> bool;
    void MergeEntry(MergeTask& task, const HeldEntry& entry) const;

    vector<uint64_t> _digests;
    DeliveredResourcesOptions _options;
    unordered_map<string, HeldEntry> _entries {};
    deque<string> _memoryOrder {};
    uint64_t _memorySize {};
    mutable vector<string> _damagedPaths {};
    fs::exclusive_file_lock _mergeLock {};
    std::atomic_bool _stopping {};

    // Touched by the jobs of the worker alone, which run one after another
    vector<HeldEntry> _batch {};
    uint64_t _batchSize {};
    bool _diskFailed {};

    mutex _resultsLocker {};
    WorkerResults _results FO_TSA_GUARDED_BY(_resultsLocker) {};

    unique_nptr<work_thread> _worker {}; // The last member: its thread ends before anything a job uses goes away
};

// Saves from an installed pair what the new build leaves to delivery on demand, before an update changes its files. A base
// that stays is still read by the store in its place, while the content of a patch is lost with the catalog that names it
class InstalledResourceKeeper final
{
public:
    InstalledResourceKeeper(string_view base_path, string_view patch_path, string_view directory, const vector<uint64_t>& digests, bool base_stays);
    InstalledResourceKeeper(const InstalledResourceKeeper&) = delete;
    InstalledResourceKeeper(InstalledResourceKeeper&&) noexcept = delete;
    auto operator=(const InstalledResourceKeeper&) = delete;
    auto operator=(InstalledResourceKeeper&&) noexcept = delete;
    ~InstalledResourceKeeper() = default;

    [[nodiscard]] auto IsFinished() const noexcept -> bool { return _next == _entries.size() && !_writer; }
    [[nodiscard]] auto GetTotalBytes() const noexcept -> uint64_t { return _totalBytes; }
    [[nodiscard]] auto GetKeptBytes() const noexcept -> uint64_t { return _keptBytes; }
    [[nodiscard]] auto GetEntryCount() const noexcept -> size_t { return _entries.size(); }

    // Copies at least one payload and stops once the budget is spent, so a large payload may overrun it
    void Step(uint64_t byte_budget);

private:
    ResourcePackSource _pair;
    string _directory;
    vector<ResourcePackEntryRef> _entries {};
    size_t _next {};
    uint64_t _totalBytes {};
    uint64_t _keptBytes {};
    unique_nptr<DeliveredSegmentWriter> _writer {};
};

FO_END_NAMESPACE
