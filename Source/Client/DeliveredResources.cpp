// FOnline Engine
// SPDX-License-Identifier: MIT

#include "DeliveredResources.h"

#include "FileSystem.h"
#include "OnDemandResources.h"

FO_BEGIN_NAMESPACE

static constexpr string_view SEGMENT_FILE_SUFFIX {".fores"};
static constexpr string_view SEGMENT_TEMP_PREFIX {"~"};
static constexpr string_view SEGMENT_LOCK_FILE_NAME {"lock"};
// More small segments than this are merged at a start; the size stops a merged one from being copied over and over
static constexpr size_t MAX_SMALL_SEGMENTS {16};
static constexpr uint64_t MERGED_SEGMENT_SIZE {64 * 1024 * 1024};
static constexpr uint64_t MERGE_STEP_SIZE {1024 * 1024};
// A payload is told apart by its content, but the file system takes a zero time for an unreadable file
static constexpr uint64_t DELIVERED_WRITE_TIME {1};

static auto MakeTempSegmentPath(string_view directory) -> string;
static auto ListSegments(string_view directory) -> vector<string>;

auto GetDeliveredResourcesDir(const ClientSettings& settings) -> string
{
    // A browser saves its files as a whole, which would cost more than receiving a map again
    if (build_condition<FO_WEB>()) {
        return {};
    }

    return strex(GetClientWritableResourceDir(settings)).combine_path(DELIVERED_RESOURCES_SUBDIR).str();
}

auto GetSupersededPackFiles(const ClientSettings& settings) -> vector<string>
{
    FO_TRACE_ZONE(FileSystem);

    vector<string> files {};

    if (build_condition<FO_WEB>() || !settings.Common.Packaged) {
        return files;
    }

    vector<string> pack_dirs {GetClientPackDirs(settings)};

    for (const string& pack_name : settings.GetClientResourcePacks()) {
        if (pack_name == EMBEDDED_PACK_NAME) {
            continue;
        }

        bool superseded {fs::exists(GetClientResourcePatchPath(settings, pack_name))};

        // The last directory is looked at first, and a pack found there hides the ones behind it
        for (const string& pack_dir : pack_dirs | std::views::reverse) {
            string path {strex(pack_dir).combine_path(strex("{}{}", pack_name, SEGMENT_FILE_SUFFIX)).str()};

            // A package may hold its packs inside an archive, where only their reader finds them
            if (!OpenResourcePackFile(path)) {
                continue;
            }

            if (superseded) {
                files.emplace_back(std::move(path));
            }

            superseded = true;
        }
    }

    return files;
}

auto MakeDeliveredResourcesOptions(const ClientSettings& settings) -> DeliveredResourcesOptions
{
    return DeliveredResourcesOptions {.Directory = GetDeliveredResourcesDir(settings), .InstalledPacks = GetSupersededPackFiles(settings)};
}

DeliveredSegmentWriter::DeliveredSegmentWriter(string_view directory) :
    _directory {directory},
    _tempPath {MakeTempSegmentPath(directory)},
    _writer {_tempPath}
{
}

DeliveredSegmentWriter::~DeliveredSegmentWriter()
{
    // The writer removes only what it did not finish, and a finished file still needs its final name
    if (!_published && fs::exists(_tempPath)) {
        (void)fs::remove_file(_tempPath);
    }
}

void DeliveredSegmentWriter::Add(const ResourcePackEntryRef& entry, const_span<uint8_t> stored)
{
    _writer.AddEncodedFile(entry, stored);
    _size += numeric_cast<uint64_t>(stored.size());
}

auto DeliveredSegmentWriter::Publish() -> shared_ptr<ResourcePackSource>
{
    FO_TRACE_ZONE(FileSystem);

    _writer.Finish();

    ResourcePackHeader header {};
    bool header_read {ReadResourcePackHeader(_tempPath, header)};
    FO_VERIFY_AND_THROW(header_read, "Can't read back a segment of delivered resources", _tempPath);

    // Named by the content, so writing the same segment twice, even from two processes, gives one file
    string name {strex("{:016x}", header.PackHash).str()};
    string path {strex(_directory).combine_path(strex("{}{}", name, SEGMENT_FILE_SUFFIX)).str()};

    // A file that has the name but not the content is the damaged copy this one replaces. A later start removes it
    for (size_t copy {1}; fs::exists(path) && !VerifyResourcePackFile(path, header.PackHash); copy++) {
        path = strex(_directory).combine_path(strex("{}-{}{}", name, copy, SEGMENT_FILE_SUFFIX)).str();
    }

    if (!fs::exists(path)) {
        bool published {fs::rename_durable(_tempPath, path)};
        _published = published;
        FO_VERIFY_AND_THROW(published || fs::exists(path), "Can't publish a segment of delivered resources", _tempPath, path);
    }

    return safe_alloc::make_shared<ResourcePackSource>(path);
}

DeliveredResources::DeliveredResources(vector<uint64_t> digests, DeliveredResourcesOptions options) :
    _digests {std::move(digests)},
    _options {std::move(options)}
{
    FO_TRACE_ZONE(FileSystem);

    FO_VERIFY_AND_THROW(std::ranges::is_sorted(_digests), "Digests of on-demand resources are not sorted", _digests.size());

    // The browser build has no threads, so its jobs run where they are added
    if (!build_condition<FO_WEB>()) {
        _worker = safe_alloc::make_unique<work_thread>("DeliveredResources");
    }

    if (!_options.Directory.empty()) {
        MountSegments();
    }
    if (!_options.InstalledPacks.empty()) {
        MountInstalledPacks();
    }
}

DeliveredResources::~DeliveredResources()
{
    _stopping = true;
    Flush();
}

auto DeliveredResources::IsFileExists(string_view path) const -> bool
{
    return _entries.contains(path);
}

auto DeliveredResources::GetFileInfo(string_view path, size_t& size, uint64_t& write_time) const -> bool
{
    auto it {_entries.find(path)};

    if (it == _entries.end()) {
        return false;
    }

    size = numeric_cast<size_t>(it->second.Ref.DecodedSize);
    write_time = DELIVERED_WRITE_TIME;
    return true;
}

auto DeliveredResources::OpenFile(string_view path, size_t& size, uint64_t& write_time) const -> unique_del_nptr<const uint8_t>
{
    FO_TRACE_ZONE(FileSystem);

    auto it {_entries.find(path)};

    if (it == _entries.end()) {
        return nullptr;
    }

    const HeldEntry& entry {it->second};

    try {
        vector<uint8_t> data {entry.Segment ? DecodeResourceData(entry.Segment->ReadStoredEntry(entry.Ref), entry.Ref) : DecodeResourceData(*entry.Stored, entry.Ref)};

        size = data.size();
        write_time = DELIVERED_WRITE_TIME;
        return MakeFileBufferHolder(std::move(data));
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Delivered resources: {} is damaged and has to be received again, {}", path, ex.what());
        _damagedPaths.emplace_back(path);
        return nullptr;
    }
}

auto DeliveredResources::GetFileNames(string_view dir, bool recursive, string_view ext) const -> vector<string>
{
    FO_TRACE_ZONE(FileSystem);

    vector<string_view> names {};
    names.reserve(_entries.size());

    for (const auto& [path, entry] : _entries) {
        names.emplace_back(path);
    }

    std::ranges::sort(names);

    return GetFileNamesGeneric(names, dir, recursive, ext);
}

auto DeliveredResources::GetIndexSnapshot() const -> optional<vector<IndexedFile>>
{
    vector<IndexedFile> snapshot {};
    snapshot.reserve(_entries.size());

    for (const auto& [path, entry] : _entries) {
        snapshot.emplace_back(IndexedFile {string {path}, numeric_cast<size_t>(entry.Ref.DecodedSize), DELIVERED_WRITE_TIME});
    }

    return snapshot;
}

auto DeliveredResources::MakeHeldBitmap() const -> vector<uint8_t>
{
    vector<uint8_t> bitmap {vector<uint8_t>((_digests.size() + 7) / 8)};

    for (const auto& [path, entry] : _entries) {
        ignore_unused(path);
        uint8_t& bits {bitmap[entry.DigestIndex / 8]};
        bits = static_cast<uint8_t>(bits | (1u << (entry.DigestIndex % 8)));
    }

    return bitmap;
}

void DeliveredResources::Receive(ResourcePackEntryRef entry, vector<uint8_t> stored)
{
    FO_TRACE_ZONE(FileSystem);

    optional<uint32_t> digest_index {FindDigest(entry)};
    FO_VERIFY_AND_THROW(digest_index.has_value(), "Received a resource the installed build does not expect", entry.Path, entry.DecodedSize);

    HeldEntry received {.Ref = std::move(entry), .DigestIndex = *digest_index, .Stored = safe_alloc::make_shared<vector<uint8_t>>(std::move(stored))};

    RunOnWorker([this, received = std::move(received)]() { ProveEntry(received); });
}

auto DeliveredResources::TakeChanges() -> DeliveredResourcesChanges
{
    FO_TRACE_ZONE(FileSystem);

    DeliveredResourcesChanges changes {};
    WorkerResults results {};

    {
        scoped_lock lock {_resultsLocker};
        results = std::exchange(_results, {});
    }

    for (HeldEntry& entry : results.Proved) {
        string path {entry.Ref.Path};
        uint64_t stored_size {entry.Ref.StoredSize};
        uint32_t digest_index {entry.DigestIndex};

        // A payload sent twice changes nothing, the first copy is as good. The sender still waits for an answer
        if (_entries.try_emplace(path, std::move(entry)).second) {
            _memorySize += stored_size;
            _memoryOrder.emplace_back(path);
        }

        changes.Arrived.emplace_back(DeliveredResourceChange {std::move(path), digest_index});
    }

    for (const shared_ptr<ResourcePackSource>& segment : results.Segments) {
        AdoptSegment(segment, changes);
    }

    changes.Lost = std::move(results.Refused);

    for (string& path : std::exchange(_damagedPaths, {})) {
        if (auto it {_entries.find(path)}; it != _entries.end()) {
            if (!it->second.Segment) {
                _memorySize -= it->second.Ref.StoredSize;
            }

            changes.Lost.emplace_back(DeliveredResourceChange {std::move(path), it->second.DigestIndex});
            _entries.erase(it);
        }
    }

    LimitMemory(changes);

    // Their content is in the merged segments by now. A file somebody still has open goes with its last reader
    for (const string& path : results.ObsoleteFiles) {
        (void)fs::remove_file(path);
    }

    if (results.MergeFinished) {
        _mergeLock.reset();
    }

    return changes;
}

void DeliveredResources::Flush()
{
    RunOnWorker([this]() { WriteBatch(); });
}

void DeliveredResources::WaitForWorker() const
{
    if (_worker) {
        _worker->wait();
    }
}

auto DeliveredResources::FindDigest(const ResourcePackEntryRef& entry) const -> optional<uint32_t>
{
    uint64_t digest {MakeOnDemandResourceDigest(entry.Path, entry.DecodedSize, entry.FileContentHash)};
    auto it {std::ranges::lower_bound(_digests, digest)};

    if (it == _digests.end() || *it != digest) {
        return std::nullopt;
    }

    return numeric_cast<uint32_t>(std::distance(_digests.begin(), it));
}

void DeliveredResources::MountSegments()
{
    FO_TRACE_ZONE(FileSystem);

    if (!fs::create_directories(_options.Directory)) {
        logging::write(logging::type::warning, "Delivered resources: can't create {}, this session keeps them in memory", _options.Directory);
        _diskFailed = true;
        return;
    }

    // Only its owner removes and merges files. Another client on the same folder reads them and adds its own
    _mergeLock = fs::try_lock_file(strex(_options.Directory).combine_path(SEGMENT_LOCK_FILE_NAME).str());

    if (_mergeLock.owns_lock()) {
        RemoveAbandonedFiles();
    }

    vector<pair<uint64_t, string>> files {};

    for (string& path : ListSegments(_options.Directory)) {
        uint64_t write_time {fs::last_write_time(path)};
        files.emplace_back(write_time, std::move(path));
    }

    // The first copy of a resource is the one in use, and what was damaged has been received again into a newer segment
    std::ranges::sort(files, std::greater {});

    vector<MountedSegment> segments {};

    for (const string& path : files | std::views::values) {
        try {
            segments.emplace_back(MountPack(path));
        }
        catch (const std::exception& ex) {
            logging::write(logging::type::warning, "Delivered resources: segment {} is unusable, its content will be received again, {}", path, ex.what());

            if (_mergeLock.owns_lock()) {
                (void)fs::remove_file(path);
            }
        }
    }

    logging::write("Delivered resources: {} of {} are on disk in {} segments", _entries.size(), _digests.size(), segments.size());

    if (_mergeLock.owns_lock()) {
        PlanMerge(segments);
    }
}

void DeliveredResources::MountInstalledPacks()
{
    FO_TRACE_ZONE(FileSystem);

    uint64_t used_size {0};

    for (const string& path : _options.InstalledPacks) {
        try {
            used_size += MountPack(path).UsedSize;
        }
        catch (const std::exception& ex) {
            logging::write(logging::type::warning, "Delivered resources: installed pack {} is unusable, {}", path, ex.what());
        }
    }

    logging::write("Delivered resources: {} superseded installed packs still give {} bytes", _options.InstalledPacks.size(), used_size);
}

auto DeliveredResources::MountPack(string_view path) -> MountedSegment
{
    MountedSegment segment {.Path = string {path}, .Source = safe_alloc::make_shared<ResourcePackSource>(path)};

    for (ResourcePackEntryRef& entry : segment.Source->GetEntryRefs()) {
        uint64_t stored_size {entry.StoredSize};
        segment.TotalSize += stored_size;

        if (optional<uint32_t> digest_index {FindDigest(entry)}; digest_index.has_value()) {
            string entry_path {entry.Path};

            if (_entries.try_emplace(std::move(entry_path), HeldEntry {.Ref = std::move(entry), .DigestIndex = *digest_index, .Segment = segment.Source}).second) {
                segment.UsedSize += stored_size;
            }
        }
    }

    return segment;
}

void DeliveredResources::RemoveAbandonedFiles() const
{
    for (const string& name : fs::list_dir_file_names(_options.Directory)) {
        if (!name.starts_with(SEGMENT_TEMP_PREFIX)) {
            continue;
        }

        string path {strex(_options.Directory).combine_path(name).str()};

        // A writer in another process still holds its file, and one that died does not
        if (fs::exclusive_file_lock probe {fs::try_lock_file(path)}; probe.owns_lock()) {
            probe.reset();
            (void)fs::remove_file(path);
        }
    }
}

void DeliveredResources::PlanMerge(const vector<MountedSegment>& segments)
{
    FO_TRACE_ZONE(FileSystem);

    size_t small_segments {0};

    for (const MountedSegment& segment : segments) {
        if (segment.TotalSize < _options.SegmentSize) {
            small_segments++;
        }
    }

    set<ptr<const ResourcePackSource>> merged {};
    vector<string> obsolete_files {};

    for (const MountedSegment& segment : segments) {
        bool mostly_outdated {segment.UsedSize < segment.TotalSize / 2 || segment.UsedSize == 0};

        if (mostly_outdated || (small_segments > MAX_SMALL_SEGMENTS && segment.TotalSize < _options.SegmentSize)) {
            merged.emplace(segment.Source.as_ptr());
            obsolete_files.emplace_back(segment.Path);
        }
    }

    if (merged.empty()) {
        _mergeLock.reset();
        return;
    }

    shared_ptr<MergeTask> task {safe_alloc::make_shared<MergeTask>()};
    task->ObsoleteFiles = std::move(obsolete_files);

    for (const HeldEntry& entry : _entries | std::views::values) {
        if (merged.contains(entry.Segment.as_ptr())) {
            task->Entries.emplace_back(entry);
        }
    }

    std::ranges::sort(task->Entries, [](const HeldEntry& left, const HeldEntry& right) { return left.Ref.Path < right.Ref.Path; });
    logging::write("Delivered resources: merging {} segments, {} entries are still in use", merged.size(), task->Entries.size());
    RunOnWorkerInSteps([this, task]() mutable { return MergeStep(*task); });
}

void DeliveredResources::AdoptSegment(const shared_ptr<ResourcePackSource>& segment, DeliveredResourcesChanges& changes)
{
    FO_TRACE_ZONE(FileSystem);

    for (ResourcePackEntryRef& ref : segment->GetEntryRefs()) {
        // Another process may have written the same segment for another build, so its entries are not taken on trust
        optional<uint32_t> digest_index {FindDigest(ref)};

        if (!digest_index.has_value()) {
            continue;
        }

        string path {ref.Path};
        auto [it, inserted] {_entries.try_emplace(path)};

        if (inserted) {
            changes.Arrived.emplace_back(DeliveredResourceChange {std::move(path), *digest_index});
        }
        else if (!it->second.Segment) {
            _memorySize -= it->second.Ref.StoredSize;
        }

        it->second = HeldEntry {.Ref = std::move(ref), .DigestIndex = *digest_index, .Segment = segment};
    }
}

void DeliveredResources::LimitMemory(DeliveredResourcesChanges& changes)
{
    // The order lists what arrived in memory; what has reached a segment since then is only taken off the list
    while (!_memoryOrder.empty()) {
        auto it {_entries.find(_memoryOrder.front())};
        bool in_memory {it != _entries.end() && !it->second.Segment};

        if (in_memory) {
            if (_memorySize <= _options.MemoryLimit) {
                break;
            }

            _memorySize -= it->second.Ref.StoredSize;
            changes.Dropped.emplace_back(DeliveredResourceChange {it->first, it->second.DigestIndex});
            _entries.erase(it);
        }

        _memoryOrder.pop_front();
    }
}

void DeliveredResources::RunOnWorker(function<void()> job)
{
    RunOnWorkerInSteps([job = std::move(job)]() {
        job();
        return false;
    });
}

void DeliveredResources::RunOnWorkerInSteps(function<bool()> step)
{
    if (!_worker) {
        while (step()) {
        }

        return;
    }

    _worker->add_job([step = std::move(step)]() -> optional<timespan> { return step() ? optional<timespan> {timespan::zero} : std::nullopt; });
}

void DeliveredResources::ProveEntry(HeldEntry entry)
{
    FO_TRACE_ZONE(FileSystem);

    try {
        (void)DecodeResourceData(*entry.Stored, entry.Ref);
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Delivered resources: refused {}, {}", entry.Ref.Path, ex.what());
        scoped_lock lock {_resultsLocker};
        _results.Refused.emplace_back(DeliveredResourceChange {entry.Ref.Path, entry.DigestIndex});
        return;
    }

    {
        scoped_lock lock {_resultsLocker};
        _results.Proved.emplace_back(entry);
    }

    if (_options.Directory.empty() || _diskFailed) {
        return;
    }

    _batchSize += entry.Ref.StoredSize;
    _batch.emplace_back(std::move(entry));

    if (_batchSize >= _options.SegmentSize) {
        WriteBatch();
    }
}

void DeliveredResources::WriteBatch()
{
    FO_TRACE_ZONE(FileSystem);

    vector<HeldEntry> batch {std::exchange(_batch, {})};
    _batchSize = 0;

    if (batch.empty()) {
        return;
    }

    try {
        DeliveredSegmentWriter writer {_options.Directory};
        set<string_view> written {};

        for (const HeldEntry& entry : batch) {
            if (written.emplace(entry.Ref.Path).second) {
                writer.Add(entry.Ref, *entry.Stored);
            }
        }

        shared_ptr<ResourcePackSource> segment {writer.Publish()};
        scoped_lock lock {_resultsLocker};
        _results.Segments.emplace_back(std::move(segment));
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Delivered resources: can't write to {}, this session keeps the rest in memory, {}", _options.Directory, ex.what());
        _diskFailed = true;
    }
}

auto DeliveredResources::MergeStep(MergeTask& task) -> bool
{
    FO_TRACE_ZONE(FileSystem);

    // The old files are complete, so a merge the client does not wait for loses nothing
    if (_stopping) {
        return false;
    }

    try {
        uint64_t copied {0};

        while (task.Next != task.Entries.size() && copied < MERGE_STEP_SIZE) {
            const HeldEntry& entry {task.Entries[task.Next++]};
            copied += entry.Ref.StoredSize;
            MergeEntry(task, entry);
        }

        if (task.Next != task.Entries.size()) {
            return true;
        }

        if (task.Writer) {
            task.Segments.emplace_back(task.Writer->Publish());
        }
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Delivered resources: segments stay as they are, the merge failed, {}", ex.what());
        task.ObsoleteFiles.clear();
    }

    // A merge that comes to the content of one of its sources has published it under the same name
    for (const shared_ptr<ResourcePackSource>& segment : task.Segments) {
        std::erase(task.ObsoleteFiles, segment->GetPackName());
    }

    scoped_lock lock {_resultsLocker};
    _results.Segments.insert(_results.Segments.end(), task.Segments.begin(), task.Segments.end());
    _results.ObsoleteFiles = std::move(task.ObsoleteFiles);
    _results.MergeFinished = true;
    return false;
}

void DeliveredResources::MergeEntry(MergeTask& task, const HeldEntry& entry) const
{
    vector<uint8_t> stored {};

    try {
        stored = entry.Segment->ReadStoredEntry(entry.Ref);
        (void)DecodeResourceData(stored, entry.Ref);
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Delivered resources: {} is damaged and is left out of the merge, {}", entry.Ref.Path, ex.what());
        return;
    }

    if (!task.Writer) {
        task.Writer = safe_alloc::make_unique<DeliveredSegmentWriter>(_options.Directory);
    }

    task.Writer->Add(entry.Ref, stored);

    if (task.Writer->GetSize() >= MERGED_SEGMENT_SIZE) {
        task.Segments.emplace_back(task.Writer->Publish());
        task.Writer.reset();
    }
}

InstalledResourceKeeper::InstalledResourceKeeper(string_view base_path, string_view patch_path, string_view directory, const vector<uint64_t>& digests, bool base_stays) :
    _pair {base_path, patch_path},
    _directory {directory}
{
    FO_TRACE_ZONE(FileSystem);

    auto make_digest {[](const ResourcePackEntryRef& entry) { return MakeOnDemandResourceDigest(entry.Path, entry.DecodedSize, entry.FileContentHash); }};

    auto find_deliverable {[&](vector<ResourcePackEntryRef> entries) {
        for (ResourcePackEntryRef& entry : entries) {
            if (std::ranges::binary_search(digests, make_digest(entry))) {
                _entries.emplace_back(std::move(entry));
            }
        }
    }};

    find_deliverable(_pair.GetEntryRefs());

    if (base_stays) {
        std::erase_if(_entries, [](const ResourcePackEntryRef& entry) { return entry.Source == 0; });
    }
    else {
        // The catalog of a pair does not name what an earlier patch has taken out, but the base still holds it
        find_deliverable(ResourcePackSource {base_path}.GetEntryRefs());
    }

    if (_entries.empty()) {
        return;
    }

    unordered_set<uint64_t> delivered {};

    for (const string& path : ListSegments(_directory)) {
        try {
            for (const ResourcePackEntryRef& entry : ResourcePackSource(path).GetEntryRefs()) {
                delivered.emplace(make_digest(entry));
            }
        }
        catch (const std::exception& ex) {
            logging::write(logging::type::warning, "Delivered resources: segment {} is unusable, {}", path, ex.what());
        }
    }

    std::erase_if(_entries, [&](const ResourcePackEntryRef& entry) { return !delivered.emplace(make_digest(entry)).second; });

    for (const ResourcePackEntryRef& entry : _entries) {
        _totalBytes += entry.StoredSize;
    }
}

void InstalledResourceKeeper::Step(uint64_t byte_budget)
{
    FO_TRACE_ZONE(FileSystem);

    uint64_t copied {0};

    while (_next != _entries.size() && copied < byte_budget) {
        const ResourcePackEntryRef& entry {_entries[_next++]};
        copied += entry.StoredSize;
        vector<uint8_t> stored {};

        try {
            stored = _pair.ReadStoredEntry(entry);
            (void)DecodeResourceData(stored, entry);
        }
        catch (const std::exception& ex) {
            logging::write(logging::type::warning, "Delivered resources: installed {} is damaged and is not kept, {}", entry.Path, ex.what());
            continue;
        }

        if (!_writer) {
            bool directory_created {fs::create_directories(_directory)};
            FO_VERIFY_AND_THROW(directory_created, "Can't create the directory of delivered resources", _directory);
            _writer = safe_alloc::make_unique<DeliveredSegmentWriter>(_directory);
        }

        _writer->Add(entry, stored);
    }

    _keptBytes += copied;

    if (_next == _entries.size() && _writer) {
        (void)_writer->Publish();
        _writer.reset();
    }
}

static auto MakeTempSegmentPath(string_view directory) -> string
{
    // One store and one updater write into a directory, never at the same time, so a process and a moment tell files apart
    return strex(directory).combine_path(strex("{}{}-{}{}", SEGMENT_TEMP_PREFIX, platform::get_current_process_id_str(), nanotime::now().nanoseconds(), SEGMENT_FILE_SUFFIX)).str();
}

static auto ListSegments(string_view directory) -> vector<string>
{
    vector<string> paths {};

    if (!fs::is_dir(directory)) {
        return paths;
    }

    for (const string& name : fs::list_dir_file_names(directory)) {
        if (name.ends_with(SEGMENT_FILE_SUFFIX) && !name.starts_with(SEGMENT_TEMP_PREFIX)) {
            paths.emplace_back(strex(directory).combine_path(name).str());
        }
    }

    std::ranges::sort(paths);

    return paths;
}

FO_END_NAMESPACE
