// FOnline Engine
// SPDX-License-Identifier: MIT

#include "UpdaterBackend.h"

#include "DiskFileSystem.h"
#include "FileSystem.h"
#include "Logging.h"
#include "MetadataRegistration.h"
#include "Player.h"
#include "ResourcePack.h"
#include "SafeArithmetics.h"
#include "ServerConnection.h"
#include "StringUtils.h"
#include "UpdateDescriptor.h"

#if FO_WINDOWS
#include <fcntl.h>
#include <io.h>
#include <share.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

FO_BEGIN_NAMESPACE

static constexpr size_t MaxContentUpdateSourceFeedbackReporters = 256;
static constexpr string_view ContentUpdateSnapshotBaseDir = "fonline-content-update-snapshots";
static constexpr string_view ContentUpdateSnapshotRootPrefix = "catalog-";
static constexpr string_view ContentUpdateSnapshotOwnerFile = "owner.lock";
static constexpr string_view ContentUpdateSnapshotOwnerHeader = "FONLINE_CONTENT_UPDATE_SNAPSHOT_V1\n";
static constexpr string_view ContentUpdateSnapshotFilePrefix = "content-";
static constexpr string_view ContentUpdateSnapshotFileSuffix = ".bin";
static constexpr size_t MaxContentUpdateSnapshotRootEntriesScanned = 128;
static constexpr size_t MaxContentUpdateSnapshotFileEntriesScanned = 256;
static constexpr size_t MaxContentUpdateSnapshotFilesDeleted = 64;
static constexpr size_t MaxContentUpdateSnapshotRootsDeleted = 8;

struct ContentUpdateSnapshotScavengeBudget final
{
    size_t RootEntriesRemaining {MaxContentUpdateSnapshotRootEntriesScanned};
    size_t FileEntriesRemaining {MaxContentUpdateSnapshotFileEntriesScanned};
    size_t FilesRemaining {MaxContentUpdateSnapshotFilesDeleted};
    size_t RootsRemaining {MaxContentUpdateSnapshotRootsDeleted};
};

UpdaterBackend::UpdaterBackend()
{
    FO_TRACE_ZONE(Core);

    FO_VERIFY_AND_THROW(FillContentUpdateSecureRandom(_sourceFeedbackSecret), "Can't initialize content update feedback secret");
}

static auto IsSameContentUpdateSource(const ContentUpdateSource& left, const ContentUpdateSource& right) noexcept -> bool
{
    FO_TRACE_ZONE(Core);

    return left.Provider == right.Provider && left.SourceKey == right.SourceKey && left.Transport == right.Transport && left.Locator == right.Locator && left.Priority == right.Priority && left.ExpiresAt == right.ExpiresAt;
}

static auto IsValidContentUpdateSourceResult(ContentUpdateSourceResult result) noexcept -> bool
{
    FO_TRACE_ZONE(Core);

    return result == ContentUpdateSourceResult::Success || result == ContentUpdateSourceResult::TransportFailure || result == ContentUpdateSourceResult::IntegrityFailure;
}

static auto IsContentUpdateSourceFailure(ContentUpdateSourceResult result) noexcept -> bool
{
    FO_TRACE_ZONE(Core);

    return result == ContentUpdateSourceResult::TransportFailure || result == ContentUpdateSourceResult::IntegrityFailure;
}

static auto TryAcquireContentUpdateSnapshotLock(const string& lock_path, bool create) noexcept -> int
{
    FO_TRACE_ZONE(Core);

    const auto path_cstr = make_ptr(lock_path.c_str());
    int fd = -1;

#if FO_WINDOWS
    const int open_flags = _O_BINARY | _O_NOINHERIT | _O_RDWR | (create ? _O_CREAT : 0);

    if (_sopen_s(&fd, path_cstr.get(), open_flags, _SH_DENYRW, _S_IREAD | _S_IWRITE) != 0) {
        return -1;
    }
#else
    const int open_flags = O_CLOEXEC | O_RDWR | (create ? O_CREAT : 0);
    fd = open(path_cstr.get(), open_flags, S_IRUSR | S_IWUSR);

    if (fd < 0) {
        return -1;
    }

    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        (void)close(fd);
        return -1;
    }
#endif

    return fd;
}

static void ReleaseContentUpdateSnapshotLock(int& fd) noexcept
{
    FO_TRACE_ZONE(Core);

    if (fd < 0) {
        return;
    }

#if FO_WINDOWS
    (void)_close(fd);
#else
    (void)flock(fd, LOCK_UN);
    (void)close(fd);
#endif

    fd = -1;
}

static auto WriteContentUpdateSnapshotOwner(int fd) noexcept -> bool
{
    FO_TRACE_ZONE(Core);

    const string owner = strex("{}{}\n", ContentUpdateSnapshotOwnerHeader, platform::get_current_process_id_str()).str();

#if FO_WINDOWS
    if (_chsize_s(fd, 0) != 0 || _lseeki64(fd, 0, SEEK_SET) < 0) {
        return false;
    }
#else
    if (ftruncate(fd, 0) != 0 || lseek(fd, 0, SEEK_SET) < 0) {
        return false;
    }
#endif

    size_t offset = 0;

    while (offset != owner.size()) {
        const size_t remaining = owner.size() - offset;

#if FO_WINDOWS
        const int write_size = numeric_cast<int>(std::min<size_t>(remaining, INT_MAX));
        const int written = _write(fd, owner.data() + offset, write_size);
#else
        const ssize_t written = write(fd, owner.data() + offset, remaining);
#endif

        if (written <= 0) {
            return false;
        }

        offset += numeric_cast<size_t>(written);
    }

#if FO_WINDOWS
    return _commit(fd) == 0;
#else
    return fsync(fd) == 0;
#endif
}

static auto IsDecimalContentUpdateSnapshotPart(string_view value) noexcept -> bool
{
    FO_TRACE_ZONE(Core);

    return !value.empty() && std::ranges::all_of(value, [](char ch) noexcept { return ch >= '0' && ch <= '9'; });
}

static auto IsContentUpdateSnapshotRootName(string_view name) noexcept -> bool
{
    FO_TRACE_ZONE(Core);

    if (!name.starts_with(ContentUpdateSnapshotRootPrefix)) {
        return false;
    }

    const string_view suffix = name.substr(ContentUpdateSnapshotRootPrefix.size());
    const size_t separator = suffix.find('-');
    return separator != string_view::npos && IsDecimalContentUpdateSnapshotPart(suffix.substr(0, separator)) && IsDecimalContentUpdateSnapshotPart(suffix.substr(separator + 1));
}

static auto IsContentUpdateSnapshotFileName(string_view name) noexcept -> bool
{
    FO_TRACE_ZONE(Core);

    if (!name.starts_with(ContentUpdateSnapshotFilePrefix) || !name.ends_with(ContentUpdateSnapshotFileSuffix)) {
        return false;
    }

    const size_t number_size = name.size() - ContentUpdateSnapshotFilePrefix.size() - ContentUpdateSnapshotFileSuffix.size();
    return number_size != 0 && number_size <= 10 && IsDecimalContentUpdateSnapshotPart(name.substr(ContentUpdateSnapshotFilePrefix.size(), number_size));
}

static auto GetContentUpdateSnapshotBasePath() -> std::filesystem::path
{
    FO_TRACE_ZONE(Core);

    return std::filesystem::temp_directory_path() / fs::make_path(ContentUpdateSnapshotBaseDir);
}

static auto IsContentUpdateSnapshotOwnerMarker(string_view marker_path) -> bool
{
    FO_TRACE_ZONE(Core);

    std::error_code error;
    const auto status = std::filesystem::symlink_status(std::filesystem::path {fs::make_path(marker_path)}, error);

    if (error || !std::filesystem::is_regular_file(status)) {
        return false;
    }

    const auto owner = fs::read_file(marker_path);

    if (!owner.has_value() || owner->size() <= ContentUpdateSnapshotOwnerHeader.size() + 1 || owner->size() > 128 || !string_view(*owner).starts_with(ContentUpdateSnapshotOwnerHeader) || !owner->ends_with('\n')) {
        return false;
    }

    const string_view owner_id = string_view(*owner).substr(ContentUpdateSnapshotOwnerHeader.size(), owner->size() - ContentUpdateSnapshotOwnerHeader.size() - 1);
    return IsDecimalContentUpdateSnapshotPart(owner_id);
}

static auto TryScavengeContentUpdateSnapshotRoot(const std::filesystem::path& snapshot_root, ContentUpdateSnapshotScavengeBudget& budget) -> bool
{
    FO_TRACE_ZONE(Core);

    vector<std::filesystem::path> content_files;
    bool complete_scan = true;
    bool unknown_entry = false;
    std::error_code error;
    std::filesystem::directory_iterator entry {snapshot_root, error};
    const std::filesystem::directory_iterator end;

    if (error) {
        return false;
    }

    while (entry != end) {
        if (budget.FileEntriesRemaining == 0 || content_files.size() >= budget.FilesRemaining) {
            complete_scan = false;
            break;
        }

        --budget.FileEntriesRemaining;
        const string entry_name = fs::path_to_string(entry->path().filename());

        if (entry_name != ContentUpdateSnapshotOwnerFile) {
            const auto status = entry->symlink_status(error);

            if (!error && std::filesystem::is_regular_file(status) && IsContentUpdateSnapshotFileName(entry_name)) {
                content_files.emplace_back(entry->path());
            }
            else {
                error.clear();
                unknown_entry = true;
            }
        }

        entry.increment(error);

        if (error) {
            complete_scan = false;
            break;
        }
    }

    bool all_files_removed = true;

    for (const auto& content_file : content_files) {
        error.clear();

        if (std::filesystem::remove(content_file, error) && !error) {
            --budget.FilesRemaining;
        }
        else {
            all_files_removed = false;
        }
    }

    return complete_scan && !unknown_entry && all_files_removed;
}

static void ScavengeContentUpdateSnapshotDirs() noexcept
{
    FO_TRACE_ZONE(Core);

    try {
        const auto base_dir = GetContentUpdateSnapshotBasePath();
        std::error_code error;
        const auto base_status = std::filesystem::symlink_status(base_dir, error);

        if (error || !std::filesystem::is_directory(base_status)) {
            return;
        }

        ContentUpdateSnapshotScavengeBudget budget;
        std::filesystem::directory_iterator entry {base_dir, error};
        const std::filesystem::directory_iterator end;

        while (!error && entry != end && budget.RootEntriesRemaining != 0 && budget.FileEntriesRemaining != 0 && budget.FilesRemaining != 0 && budget.RootsRemaining != 0) {
            --budget.RootEntriesRemaining;
            const auto snapshot_root = entry->path();
            entry.increment(error);

            std::error_code entry_error;
            const auto root_status = std::filesystem::symlink_status(snapshot_root, entry_error);
            const string root_name = fs::path_to_string(snapshot_root.filename());

            if (entry_error || !std::filesystem::is_directory(root_status) || !IsContentUpdateSnapshotRootName(root_name)) {
                continue;
            }

            const string owner_path = fs::path_to_string(snapshot_root / fs::make_path(ContentUpdateSnapshotOwnerFile));

            // A recognizable owner marker plus an obtainable exclusive lock proves an updater snapshot whose
            // owning process is gone; locked and unknown roots are deliberately preserved
            if (!IsContentUpdateSnapshotOwnerMarker(owner_path)) {
                continue;
            }

            int owner_fd = TryAcquireContentUpdateSnapshotLock(owner_path, false);

            if (owner_fd < 0) {
                continue;
            }

            const bool root_ready_to_remove = TryScavengeContentUpdateSnapshotRoot(snapshot_root, budget);
            ReleaseContentUpdateSnapshotLock(owner_fd);

            if (root_ready_to_remove) {
                entry_error.clear();
                const bool owner_removed = std::filesystem::remove(std::filesystem::path {fs::make_path(owner_path)}, entry_error);

                if (owner_removed && !entry_error) {
                    entry_error.clear();

                    if (std::filesystem::remove(snapshot_root, entry_error) && !entry_error) {
                        --budget.RootsRemaining;
                        logging::write("Removed orphaned content update snapshot {}", fs::path_to_string(snapshot_root));
                    }
                }
            }
        }
    }
    catch (const std::exception& ex) {
        logging::write(logging::type::warning, "Can't scavenge content update disk snapshots: {}", ex.what());
    }
    catch (...) {
        FO_UNKNOWN_EXCEPTION();
    }
}

static auto CreateContentUpdateSnapshotDir(uint64_t snapshot_id) -> string
{
    FO_TRACE_ZONE(Core);

    const auto base_dir = GetContentUpdateSnapshotBasePath();
    std::error_code error;
    std::filesystem::create_directories(base_dir, error);
    const auto base_status = std::filesystem::symlink_status(base_dir, error);
    FO_VERIFY_AND_THROW(!error && std::filesystem::is_directory(base_status), "Can't create content update snapshot base directory", fs::path_to_string(base_dir), error.message());

    for (uint32_t attempt = 0; attempt != 1024; ++attempt) {
        const auto candidate = base_dir / fs::make_path(strex("{}{}-{}", ContentUpdateSnapshotRootPrefix, snapshot_id, attempt).str());
        error.clear();

        if (std::filesystem::create_directory(candidate, error)) {
            return fs::path_to_string(candidate);
        }
        if (error && error != std::errc::file_exists) {
            throw UpdaterException("Can't create content update disk snapshot directory", fs::path_to_string(candidate), error.message());
        }
    }

    throw UpdaterException("Can't allocate unique content update disk snapshot directory", snapshot_id);
}

class ContentUpdateSnapshotOwner final
{
public:
    explicit ContentUpdateSnapshotOwner(uint64_t snapshot_id) :
        _snapshotDir {CreateContentUpdateSnapshotDir(snapshot_id)}
    {
        FO_TRACE_ZONE(Core);

        auto cleanup_snapshot = scope_exit([this]() noexcept {
            ReleaseContentUpdateSnapshotLock(_snapshotLockFd);
            const bool snapshot_removed = fs::remove_dir_tree(_snapshotDir);
            ignore_unused(snapshot_removed);
        });
        const string owner_path = strex(_snapshotDir).combine_path(ContentUpdateSnapshotOwnerFile).str();
        _snapshotLockFd = TryAcquireContentUpdateSnapshotLock(owner_path, true);
        FO_VERIFY_AND_THROW(_snapshotLockFd >= 0, "Can't acquire content update disk snapshot owner lock", owner_path);
        FO_VERIFY_AND_THROW(WriteContentUpdateSnapshotOwner(_snapshotLockFd), "Can't write content update disk snapshot owner marker", owner_path);
        cleanup_snapshot.release();
    }

    ContentUpdateSnapshotOwner(const ContentUpdateSnapshotOwner&) = delete;
    ContentUpdateSnapshotOwner(ContentUpdateSnapshotOwner&&) noexcept = delete;
    auto operator=(const ContentUpdateSnapshotOwner&) -> ContentUpdateSnapshotOwner& = delete;
    auto operator=(ContentUpdateSnapshotOwner&&) noexcept -> ContentUpdateSnapshotOwner& = delete;

    ~ContentUpdateSnapshotOwner()
    {
        FO_TRACE_ZONE(Core);

        ReleaseContentUpdateSnapshotLock(_snapshotLockFd);
        const bool snapshot_removed = fs::remove_dir_tree(_snapshotDir);
        ignore_unused(snapshot_removed);
    }

    [[nodiscard]] auto MakeFilePath(uint32_t file_id) const -> string
    {
        FO_TRACE_ZONE(Core);

        return strex(_snapshotDir).combine_path(strex("{}{}{}", ContentUpdateSnapshotFilePrefix, file_id, ContentUpdateSnapshotFileSuffix)).str();
    }

private:
    string _snapshotDir;
    int _snapshotLockFd {-1};
};

static void CopyContentUpdateSnapshot(string_view source_path, string_view snapshot_path)
{
    FO_TRACE_ZONE(Core);

    auto source = fs::open_ifstream(source_path);

    if (!source) {
        throw UpdaterException("Resource pack for client not found", source_path);
    }

    std::ofstream snapshot {std::filesystem::path {fs::make_path(snapshot_path)}, std::ios::binary | std::ios::trunc};
    FO_VERIFY_AND_THROW(snapshot, "Can't create content update disk snapshot", source_path);
    array<char, 0x10000> buffer {};

    while (source) {
        source.read(buffer.data(), numeric_cast<std::streamsize>(buffer.size()));
        const std::streamsize read_size = source.gcount();

        if (read_size > 0) {
            snapshot.write(buffer.data(), read_size);
            FO_VERIFY_AND_THROW(snapshot, "Can't write content update disk snapshot", source_path);
        }
    }

    FO_VERIFY_AND_THROW(!source.bad(), "Can't read resource pack into content update disk snapshot", source_path);
    snapshot.flush();
    FO_VERIFY_AND_THROW(snapshot, "Can't flush content update disk snapshot", source_path);
}

ContentUpdateFileStorage::ContentUpdateFileStorage(string disk_path, shared_ptr<const ContentUpdateSnapshotOwner> snapshot_owner, uint32_t file_id) :
    _diskPath {std::move(disk_path)},
    _snapshotOwner {std::move(snapshot_owner)}
{
    FO_TRACE_ZONE(Core);

    FO_VERIFY_AND_THROW(_snapshotOwner, "Missing content update disk snapshot owner", _diskPath, file_id);
    const string snapshot_path = _snapshotOwner->MakeFilePath(file_id);
    auto cleanup_snapshot = scope_exit([&snapshot_path]() noexcept {
        const bool snapshot_removed = fs::remove_file(snapshot_path);
        ignore_unused(snapshot_removed);
    });
    CopyContentUpdateSnapshot(_diskPath, snapshot_path);

    // Declared after the cleanup, so a failure closes the file before the snapshot is removed
    auto file = fs::open_ifstream(snapshot_path);
    FO_VERIFY_AND_THROW(file, "Can't open content update disk snapshot", _diskPath);
    _size = numeric_cast<uint64_t>(fs::stream_get_size(file));

    scoped_lock locker {_fileLocker};
    _file = std::move(file);
    cleanup_snapshot.release();
}

ContentUpdateFileStorage::~ContentUpdateFileStorage()
{
    FO_TRACE_ZONE(Core);

    scoped_lock locker {_fileLocker};
    _file.close();
}

auto ContentUpdateFileStorage::Read(uint64_t offset, span<uint8_t> data) const -> bool
{
    FO_TRACE_ZONE(Core);

    if (offset > _size || numeric_cast<uint64_t>(data.size()) > _size - offset) {
        return false;
    }
    if (data.empty()) {
        return true;
    }

    scoped_lock locker {_fileLocker};
    _file.clear();
    _file.seekg(numeric_cast<std::streamoff>(offset), std::ios::beg);

    return _file && fs::stream_read_exact(_file, data);
}

ContentUpdateArtifact::ContentUpdateArtifact(uint64_t generation, uint32_t file_id, string name, UpdateFileTarget target, uint64_t size, uint64_t hash, Sha256Digest sha256, vector<string> binary_targets) :
    _generation {generation},
    _fileId {file_id},
    _name {std::move(name)},
    _target {target},
    _size {size},
    _hash {hash},
    _sha256 {sha256},
    _binaryTargets {std::move(binary_targets)}
{
    FO_TRACE_ZONE(Core);
}

ContentUpdateSourceState::ContentUpdateSourceState(uint32_t file_id, Sha256Digest sha256, ContentUpdateSource source, uint32_t report_count, uint32_t failure_count) :
    _fileId {file_id},
    _sha256 {sha256},
    _source {std::move(source)},
    _reportCount {report_count},
    _failureCount {failure_count}
{
    FO_TRACE_ZONE(Core);
}

ContentUpdateArtifactLease::ContentUpdateArtifactLease(uint64_t generation, uint32_t file_id, string name, UpdateFileTarget target, uint64_t size, uint64_t hash, Sha256Digest sha256, vector<string> binary_targets, shared_ptr<const vector<uint8_t>> memory_data, shared_ptr<const ContentUpdateFileStorage> disk_storage) :
    _generation {generation},
    _fileId {file_id},
    _name {std::move(name)},
    _target {target},
    _size {size},
    _hash {hash},
    _sha256 {sha256},
    _binaryTargets {std::move(binary_targets)},
    _memoryData {std::move(memory_data)},
    _diskStorage {std::move(disk_storage)}
{
    FO_TRACE_ZONE(Core);

    if (_memoryData) {
        FO_VERIFY_AND_THROW(_memoryData->size() == numeric_cast<size_t>(_size), "Content update artifact memory size differs from catalog size", _name, _memoryData->size(), _size);
        FO_VERIFY_AND_THROW(!_diskStorage, "Content update artifact has both memory and disk storage", _name);
    }
    else {
        FO_VERIFY_AND_THROW(_diskStorage, "Content update artifact has no storage", _name);
        FO_VERIFY_AND_THROW(_diskStorage->GetSize() == _size, "Content update artifact disk size differs from catalog size", _name, _diskStorage->GetSize(), _size);
    }
}

auto ContentUpdateArtifactLease::Read(uint64_t offset, span<uint8_t> data) const -> bool
{
    FO_TRACE_ZONE(Core);

    if (offset > _size || numeric_cast<uint64_t>(data.size()) > _size - offset) {
        return false;
    }
    if (data.empty()) {
        return true;
    }

    if (_memoryData) {
        const size_t memory_offset = numeric_cast<size_t>(offset);
        memory::copy(make_ptr(data.data()), _memoryData->data() + memory_offset, data.size());
        return true;
    }

    return _diskStorage->Read(offset, data);
}

static auto MakeFastUpdateSessionId(const GlobalSettings& settings) -> uint32_t
{
    FO_TRACE_ZONE(Core);

    const uint64_t time_part = numeric_cast<uint64_t>(nanotime::now().nanoseconds());
    const string& compatibility_version = settings.Network.CompatibilityVersion;
    const uint64_t settings_part = compatibility_version.empty() ? 0 : fs::hash_data({make_ptr(compatibility_version.data()).reinterpret_as<const uint8_t>().get(), compatibility_version.size()});
    const uint64_t mixed = (time_part >> 32U) ^ time_part ^ settings_part;
    uint32_t session_id = numeric_cast<uint32_t>((mixed >> 32U) ^ (mixed & 0xFFFF'FFFFULL));

    if (session_id == 0) {
        session_id = 1;
    }

    return session_id;
}

static auto MakeOrderedFastUpdateEndpoints(const ServerNetworkSettings& settings) -> vector<ContentUpdateEndpoint>
{
    FO_TRACE_ZONE(Core);

    vector<ContentUpdateEndpoint> endpoints;

    for (const auto& endpoint_entry : settings.ServerNetwork.FastUpdateEndpoints) {
        if (const auto endpoint = ParseContentUpdateEndpoint(endpoint_entry); endpoint.has_value()) {
            endpoints.emplace_back(*endpoint);
        }
        else {
            logging::write(logging::type::warning, "Skip invalid fast updater endpoint '{}'", endpoint_entry);
        }
    }

    std::sort(endpoints.begin(), endpoints.end(), [](const ContentUpdateEndpoint& left, const ContentUpdateEndpoint& right) { return left.Priority > right.Priority; });

    return endpoints;
}

struct UpdateFileIdentity final
{
    uint64_t Hash {};
    Sha256Digest Sha256 {};
};

static auto CalculateUpdateFileIdentity(const ContentUpdateFileStorage& storage) -> UpdateFileIdentity
{
    FO_TRACE_ZONE(Core);

    constexpr uint64_t fnv_offset = UINT64_C(0xcbf29ce484222325);
    constexpr uint64_t fnv_prime = UINT64_C(0x100000001b3);

    uint64_t hash = fnv_offset;
    Sha256Hasher sha256_hasher;
    array<uint8_t, 0x10000> buffer {};
    uint64_t offset = 0;

    while (offset < storage.GetSize()) {
        const size_t portion_size = numeric_cast<size_t>(std::min<uint64_t>(buffer.size(), storage.GetSize() - offset));
        span<uint8_t> portion {buffer.data(), portion_size};
        FO_VERIFY_AND_THROW(storage.Read(offset, portion), "Can't read content update file storage while hashing", storage.GetDiskPath(), offset, portion_size);

        for (const uint8_t value : portion) {
            hash = (hash ^ value) * fnv_prime;
        }

        sha256_hasher.Update(portion);
        offset += portion_size;
    }

    return UpdateFileIdentity {.Hash = hash, .Sha256 = sha256_hasher.Finalize()};
}

template<typename T>
static auto ReadUpdateFileData(const T& update_file, uint64_t start_offset, vector<uint8_t>& data) -> bool
{
    FO_TRACE_ZONE(Core);

    if (data.empty()) {
        return true;
    }

    if (update_file.MemoryData) {
        const size_t offset = numeric_cast<size_t>(start_offset);

        if (offset > update_file.MemoryData->size() || data.size() > update_file.MemoryData->size() - offset) {
            return false;
        }

        memory::copy(make_ptr(data.data()), update_file.MemoryData->data() + offset, data.size());
        return true;
    }

    return update_file.DiskStorage && update_file.DiskStorage->Read(start_offset, data);
}

void UpdaterBackend::LoadFromClientResources(const GlobalSettings& settings, string_view server_metadata_version)
{
    FO_TRACE_ZONE(Core);

    logging::write("Load client data packs for synchronization");

    if (!settings.ServerNetwork.UpdateFilesInMemory) {
        ScavengeContentUpdateSnapshotDirs();
    }

    // Build the complete immutable catalog off to the side. Any failure while reading or hashing
    // resources leaves the currently published catalog and its descriptors untouched
    auto catalog = safe_alloc::make_shared<CatalogState>();

    catalog->ManifestSignatureRequired = settings.Network.UpdateManifestSignatureRequired;

    if (catalog->ManifestSignatureRequired) {
        ContentUpdateSigningKey signing_key;

        if (!TryParseContentUpdateSigningKey(settings.ServerNetwork.UpdateManifestSigningKey, signing_key)) {
            throw UpdaterException("Content update manifest signing key is missing or invalid");
        }
        if (settings.ServerNetwork.UpdateManifestReleaseSequence <= 0) {
            throw UpdaterException("Content update manifest release sequence must be positive", settings.ServerNetwork.UpdateManifestReleaseSequence);
        }

        bool signing_key_trusted = false;
        set<uint32_t> trusted_key_ids;

        for (const auto& trusted_key_entry : settings.Network.UpdateManifestTrustedPublicKeys) {
            ContentUpdateTrustedPublicKey trusted_key;

            if (!TryParseContentUpdateTrustedPublicKey(trusted_key_entry, trusted_key)) {
                throw UpdaterException("Invalid trusted content update manifest public key entry");
            }
            if (!trusted_key_ids.emplace(trusted_key.KeyId).second) {
                throw UpdaterException("Duplicate trusted content update manifest public key id", trusted_key.KeyId);
            }

            if (trusted_key.KeyId == signing_key.KeyId && trusted_key.PublicKey == signing_key.PublicKey) {
                signing_key_trusted = true;
            }
        }

        if (!signing_key_trusted) {
            throw UpdaterException("Content update manifest signing key is not present in the trusted public-key set", signing_key.KeyId);
        }

        catalog->ManifestReleaseSequence = numeric_cast<uint64_t>(settings.ServerNetwork.UpdateManifestReleaseSequence);
        catalog->ManifestSigningKey = signing_key;
    }

    {
        scoped_lock locker {_catalogLocker};
        FO_VERIFY_AND_THROW(_catalogGenerationCounter != std::numeric_limits<uint64_t>::max(), "Content update catalog generation overflow");
        catalog->Generation = ++_catalogGenerationCounter;
    }

    catalog->FastUpdateSessionId = MakeFastUpdateSessionId(settings);
    catalog->FastUpdateChunkSize = settings.Network.FastUpdateChunkSize > 0 && settings.Network.FastUpdateChunkSize <= numeric_cast<int32_t>(ContentUpdateMaxChunkPayloadSize) ? numeric_cast<uint32_t>(settings.Network.FastUpdateChunkSize) : 0;
    catalog->FastUpdateSegmentSize = GetContentUpdateSegmentSize(catalog->FastUpdateChunkSize);

    if (!settings.ServerNetwork.UpdateFilesInMemory) {
        const uint64_t snapshot_id = (numeric_cast<uint64_t>(catalog->FastUpdateSessionId) << 32U) | (catalog->Generation & UINT64_C(0xFFFF'FFFF));
        catalog->SnapshotOwner = safe_alloc::make_shared<ContentUpdateSnapshotOwner>(snapshot_id);
    }

    const auto fast_update_endpoints = MakeOrderedFastUpdateEndpoints(settings);
    const bool fast_update_enabled = settings.Network.FastUpdateEnabled && catalog->FastUpdateChunkSize != 0 && !fast_update_endpoints.empty();
    const bool fast_update_bind_port_valid = settings.ServerNetwork.FastUpdateBindPort > 0 && settings.ServerNetwork.FastUpdateBindPort <= numeric_cast<int32_t>(std::numeric_limits<uint16_t>::max());
    const bool self_hosted_fast_update_enabled = fast_update_enabled && settings.ServerNetwork.FastUpdateServerEnabled && fast_update_bind_port_valid;
    catalog->FastUpdateEnabled = fast_update_enabled;
    catalog->SelfHostedFastUpdateEnabled = self_hosted_fast_update_enabled;
    catalog->FastUpdateEndpoints = fast_update_endpoints;

    if (settings.Network.FastUpdateEnabled && catalog->FastUpdateChunkSize == 0) {
        logging::write(logging::type::warning, "Fast updater is disabled because chunk size {} is outside the supported range 1..{}", settings.Network.FastUpdateChunkSize, ContentUpdateMaxChunkPayloadSize);
    }

    const auto add_sync_file = [&settings, &catalog, fast_update_enabled](string_view disk_path, string_view client_path, UpdateFileTarget target, vector<string> binary_targets) -> UpdateFileInfo {
        UpdateFileData data {};

        if (settings.ServerNetwork.UpdateFilesInMemory) {
            auto file = fs::open_ifstream(disk_path);

            if (!file) {
                throw UpdaterException("Resource pack for client not found", disk_path);
            }

            const size_t file_size = fs::stream_get_size(file);
            auto memory_data = safe_alloc::make_shared<vector<uint8_t>>();
            memory_data->resize(file_size);

            if (!fs::stream_read_exact(file, *memory_data)) {
                throw UpdaterException("Can't read resource pack for client", disk_path);
            }

            data.Size = numeric_cast<uint64_t>(file_size);
            data.Hash = fs::hash_data(*memory_data);
            data.Sha256 = ComputeSha256(*memory_data);
            data.MemoryData = std::move(memory_data);
        }
        else {
            FO_STRONG_ASSERT(catalog->SnapshotOwner, "Missing disk-backed content update catalog snapshot owner");
            const uint32_t file_id = numeric_cast<uint32_t>(catalog->UpdateFiles.size());
            auto disk_storage = safe_alloc::make_shared<ContentUpdateFileStorage>(string(disk_path), catalog->SnapshotOwner, file_id);
            const UpdateFileIdentity identity = CalculateUpdateFileIdentity(*disk_storage);
            data.Size = disk_storage->GetSize();
            data.Hash = identity.Hash;
            data.Sha256 = identity.Sha256;
            data.DiskStorage = std::move(disk_storage);
        }

        if (target == UpdateFileTarget::ClientResources) {
            // The header comes from the bytes this catalog serves, so a pack replaced on disk meanwhile can't pair its hash with the old payload
            vector<uint8_t> header_bytes {vector<uint8_t>(RESOURCE_PACK_HEADER_SIZE)};
            ResourcePackHeader pack_header {};
            bool header_valid {ReadUpdateFileData(data, 0, header_bytes) && ParseResourcePackHeader(header_bytes, data.Size, pack_header)};
            FO_VERIFY_AND_THROW(header_valid, "Client update resource header is invalid", disk_path);
            data.Hash = pack_header.PackHash;
            data.PackHeader = pack_header;
        }

        if (fast_update_enabled && catalog->FastUpdateChunkSize != 0) {
            const uint32_t segment_count = GetContentUpdateChunkCount(data.Size, catalog->FastUpdateSegmentSize);
            data.SegmentHashes.reserve(segment_count);

            vector<uint8_t> segment_data;

            for (uint32_t segment_index = 0; segment_index < segment_count; segment_index++) {
                segment_data.resize(GetContentUpdateChunkSize(data.Size, catalog->FastUpdateSegmentSize, segment_index));

                if (!ReadUpdateFileData(data, GetContentUpdateChunkOffset(catalog->FastUpdateSegmentSize, segment_index), segment_data)) {
                    throw UpdaterException("Can't read update file segment for fast updater", disk_path);
                }

                data.SegmentHashes.emplace_back(fs::hash_data(segment_data));
            }
        }

        auto data_owner = safe_alloc::make_shared<UpdateFileData>(std::move(data));
        shared_ptr<const UpdateFileData> immutable_data = std::move(data_owner);
        catalog->UpdateFiles.emplace_back(std::move(immutable_data));

        UpdateFileInfo info {};
        info.FileIndex = numeric_cast<uint32_t>(catalog->UpdateFiles.size() - 1);
        info.ClientPath = string(client_path);
        info.Target = target;
        info.BinaryTargets = std::move(binary_targets);

        const auto& stored_data = catalog->UpdateFiles.back();
        catalog->Artifacts.emplace_back(safe_alloc::make_refcounted<ContentUpdateArtifact>(catalog->Generation, info.FileIndex, info.ClientPath, info.Target, stored_data->Size, stored_data->Hash, stored_data->Sha256, info.BinaryTargets));

        return info;
    };

    auto client_resources_dir {std::filesystem::path {fs::make_path(strex(settings.Common.ResourcesPath).combine_path(CLIENT_RESOURCE_PACKS_SUBDIR).str())}};
    set<string> client_resource_pack_names {};

    for (const auto& resource_entry : settings.GetClientResourcePacks()) {
        if (resource_entry != EMBEDDED_PACK_NAME) {
            string pack_name {strex("{}.fores", resource_entry).str()};
            client_resource_pack_names.emplace(pack_name);
            string pack_disk_path {fs::path_to_string(client_resources_dir / fs::make_path(pack_name))};
            auto info {add_sync_file(pack_disk_path, pack_name, UpdateFileTarget::ClientResources, {})};
            catalog->CommonUpdateFiles.emplace_back(std::move(info));
        }
    }

    VerifyClientResourcesMetadata(settings, server_metadata_version);

    auto platform_binaries_dir {std::filesystem::path {fs::make_path(settings.Common.PlatformBinariesPath)}};
    string platform_binaries_path {fs::path_to_string(platform_binaries_dir)};

    if (std::filesystem::exists(platform_binaries_dir)) {
        FO_VERIFY_AND_THROW(std::filesystem::is_directory(platform_binaries_dir), "Platform binaries path exists but is not a directory", platform_binaries_path);

        for (const auto& platform_entry : std::filesystem::directory_iterator {platform_binaries_dir}) {
            if (!platform_entry.is_directory()) {
                continue;
            }

            string binary_target_name {fs::path_to_string(platform_entry.path().filename())};
            FO_VERIFY_AND_THROW(!binary_target_name.empty(), "Updater backend found a platform binaries directory entry with an empty target name", platform_binaries_path, fs::path_to_string(platform_entry.path()));

            for (const auto& binary_entry : std::filesystem::recursive_directory_iterator {platform_entry.path()}) {
                FO_VERIFY_AND_THROW(binary_entry.is_regular_file(), "Updater backend binary target contains a non-file entry", binary_target_name, fs::path_to_string(binary_entry.path()));
                string disk_path {fs::path_to_string(binary_entry.path())};
                string client_file_name {fs::path_to_string(binary_entry.path().filename())};
                auto target {client_resource_pack_names.contains(client_file_name) ? UpdateFileTarget::ClientResources : UpdateFileTarget::ClientBinaries};
                auto info {add_sync_file(disk_path, client_file_name, target, {binary_target_name})};
                catalog->BinaryTargetUpdateFiles[string(binary_target_name)].emplace_back(std::move(info));
            }
        }
    }

    catalog->UpdateFileSources.reserve(catalog->UpdateFiles.size());

    for (size_t index = 0; index < catalog->UpdateFiles.size(); ++index) {
        auto empty_sources = safe_alloc::make_shared<vector<ContentUpdateSource>>();
        shared_ptr<const vector<ContentUpdateSource>> immutable_sources = std::move(empty_sources);
        catalog->UpdateFileSources.emplace_back(std::move(immutable_sources));
    }
    BuildDescriptorSnapshots(*catalog);

    // No-throw commit tail: clearing feedback destroys only owned values and moving the shared
    // catalog pointer cannot throw, so readers never observe a partially rebuilt catalog
    {
        scoped_lock locker {_catalogLocker};
        FO_VERIFY_AND_THROW(!_catalog || _catalog->Generation < catalog->Generation, "Stale content update catalog load completion", catalog->Generation, _catalog ? _catalog->Generation : 0);
        _sourceFeedback.clear();
        _catalog = std::move(catalog);
    }
}

void UpdaterBackend::VerifyClientResourcesMetadata(const GlobalSettings& settings, string_view server_metadata_version)
{
    FO_TRACE_ZONE(Network);

    // The server runs on its own resource directory and hands out another one, so a deploy that refreshed only
    // one of them would hand every synced client a property layout this server cannot talk to
    FileSystem client_resources {};

    for (const string& name : settings.GetClientResourcePacks()) {
        if (name != EMBEDDED_PACK_NAME) {
            client_resources.AddCustomSource(safe_alloc::make_unique<ResourcePackSource>(strex(strex(settings.Common.ResourcesPath).combine_path(CLIENT_RESOURCE_PACKS_SUBDIR).str()).combine_path(strex("{}.fores", name)).str()));
        }
    }

    vector<uint8_t> metadata_bin {ReadMetadataBin(&client_resources, "Client")};
    string client_metadata_version {ReadMetadataVersion(metadata_bin)};

    if (client_metadata_version != server_metadata_version) {
        throw UpdaterException("Distributed client resources were baked apart from the server resources", strex(settings.Common.ResourcesPath).combine_path(CLIENT_RESOURCE_PACKS_SUBDIR).str(), client_metadata_version, settings.Common.ResourcesPath, server_metadata_version);
    }

    logging::write("Client data packs match the server metadata version {}", client_metadata_version);
}

static void ApplyOfferedProviders(vector<ContentUpdateSource>& sources, const vector<string>& offered_providers)
{
    FO_TRACE_ZONE(Core);

    auto offered_end {sources.begin()};

    // Sources of one provider keep their own order. A repeated name finds nothing left to move
    for (const string& provider : offered_providers) {
        offered_end = std::stable_partition(offered_end, sources.end(), [&provider](const ContentUpdateSource& source) { return source.Provider == provider; });
    }

    sources.erase(offered_end, sources.end());

    // The client reads the order from priorities, larger first
    int32_t priority {numeric_cast<int32_t>(sources.size())};

    for (auto& source : sources) {
        source.Priority = priority--;
    }
}

auto UpdaterBackend::GetUpdateDescriptor(string_view binary_target_name, int64_t current_synchronized_time_ms, uint64_t feedback_session_id, nptr<const vector<string>> offered_providers) -> shared_ptr<const vector<uint8_t>>
{
    FO_TRACE_ZONE(Core);

    shared_ptr<const CatalogState> catalog;
    shared_ptr<const vector<uint8_t>> raw_descriptor;
    shared_ptr<const vector<uint8_t>> signed_descriptor;

    {
        scoped_lock locker {_catalogLocker};
        catalog = GetCurrentCatalogLocked(current_synchronized_time_ms);

        if (!catalog) {
            return {};
        }

        const auto desc_it = catalog->BinaryTargetUpdateFilesDesc.find(string(binary_target_name));

        if (desc_it != catalog->BinaryTargetUpdateFilesDesc.end()) {
            raw_descriptor = desc_it->second;
            const auto signed_desc_it = catalog->BinaryTargetSignedUpdateFilesDesc.find(string(binary_target_name));
            signed_descriptor = signed_desc_it != catalog->BinaryTargetSignedUpdateFilesDesc.end() ? signed_desc_it->second : shared_ptr<const vector<uint8_t>> {};
        }
        else {
            raw_descriptor = catalog->CommonUpdateFilesDesc;
            signed_descriptor = catalog->CommonSignedUpdateFilesDesc;
        }
    }

    if (!raw_descriptor) {
        return raw_descriptor;
    }

    if (feedback_session_id == 0 || !catalog->HasSources) {
        FO_STRONG_ASSERT(!catalog->ManifestSignatureRequired || signed_descriptor, "Missing cached signed content update descriptor", binary_target_name);
        return catalog->ManifestSignatureRequired ? signed_descriptor : raw_descriptor;
    }

    ContentUpdateManifest manifest = DeserializeContentUpdateManifest(*raw_descriptor);

    for (auto& file : manifest.Files) {
        // A report token covers the published source, so it is issued before the order of this client replaces the priorities
        for (auto& source : file.Sources) {
            source.ReportToken = MakeSourceReportToken(feedback_session_id, *catalog, file.FileIndex, source);
        }

        if (offered_providers) {
            ApplyOfferedProviders(file.Sources, *offered_providers);
        }
    }

    auto personalized_descriptor = safe_alloc::make_shared<vector<uint8_t>>();
    SerializeContentUpdateManifest(manifest, *personalized_descriptor);

    if (!catalog->ManifestSignatureRequired) {
        return personalized_descriptor;
    }

    FO_VERIFY_AND_THROW(catalog->ManifestSigningKey.has_value(), "Signed content update catalog has no signing key");
    auto personalized_signed_descriptor = safe_alloc::make_shared<vector<uint8_t>>();
    SignContentUpdateManifestDescriptor(*personalized_descriptor, binary_target_name, catalog->ManifestReleaseSequence, *catalog->ManifestSigningKey, *personalized_signed_descriptor);
    shared_ptr<const vector<uint8_t>> immutable_descriptor = std::move(personalized_signed_descriptor);
    return immutable_descriptor;
}

auto UpdaterBackend::GetContentUpdateProviders(string_view binary_target_name, int64_t current_synchronized_time_ms) -> vector<string>
{
    FO_TRACE_ZONE(Core);

    shared_ptr<const CatalogState> catalog;

    {
        scoped_lock locker {_catalogLocker};
        catalog = GetCurrentCatalogLocked(current_synchronized_time_ms);
    }

    if (!catalog || !catalog->HasSources) {
        return {};
    }

    const auto platform_it = catalog->BinaryTargetUpdateFiles.find(string(binary_target_name));
    const auto platform_files = platform_it != catalog->BinaryTargetUpdateFiles.end() ? make_nptr(&platform_it->second) : nptr<const vector<UpdateFileInfo>> {};
    map<string, int32_t> priorities {};

    for (const auto& info : GetDescriptorFiles(*catalog, platform_files)) {
        for (const auto& source : *catalog->UpdateFileSources[info->FileIndex]) {
            auto [it, added] {priorities.emplace(source.Provider, source.Priority)};

            if (!added) {
                it->second = std::max(it->second, source.Priority);
            }
        }
    }

    vector<string> providers {};
    providers.reserve(priorities.size());

    for (const auto& [provider, priority] : priorities) {
        providers.emplace_back(provider);
    }

    std::ranges::stable_sort(providers, [&priorities](const string& left, const string& right) { return priorities.at(left) > priorities.at(right); });
    return providers;
}

auto UpdaterBackend::GetContentUpdateSource(uint64_t generation, uint32_t file_id, string_view provider, string_view source_key, int64_t current_synchronized_time_ms, int64_t feedback_window_ms) -> refcount_nptr<ContentUpdateSourceState>
{
    FO_TRACE_ZONE(Core);

    scoped_lock locker {_catalogLocker};
    const auto catalog = GetCurrentCatalogLocked(current_synchronized_time_ms);

    if (!catalog || catalog->Generation != generation || file_id >= catalog->UpdateFileSources.size()) {
        return nullptr;
    }

    const auto& sources = *catalog->UpdateFileSources[file_id];
    const auto source_it = std::ranges::find_if(sources, [provider, source_key](const ContentUpdateSource& source) { return source.Provider == provider && source.SourceKey == source_key; });

    if (source_it == sources.end()) {
        return nullptr;
    }

    uint32_t report_count = 0;
    uint32_t failure_count = 0;
    const auto feedback_it = _sourceFeedback.find(ContentUpdateSourceIdentity {.FileId = file_id, .Provider = source_it->Provider, .SourceKey = source_it->SourceKey});

    if (feedback_it != _sourceFeedback.end() && IsFeedbackWindowOpen(feedback_it->second, current_synchronized_time_ms, feedback_window_ms)) {
        report_count = numeric_cast<uint32_t>(feedback_it->second.ReporterFailures.size());
        failure_count = CountFailureReports(feedback_it->second);
    }

    return safe_alloc::make_refcounted<ContentUpdateSourceState>(file_id, catalog->UpdateFiles[file_id]->Sha256, *source_it, report_count, failure_count);
}

auto UpdaterBackend::GetCurrentCatalogLocked(int64_t current_synchronized_time_ms) -> shared_ptr<const CatalogState>
{
    FO_TRACE_ZONE(Core);

    if (_catalog && _catalog->NextSourceExpiry != 0 && _catalog->NextSourceExpiry <= current_synchronized_time_ms) {
        PruneExpiredSourcesLocked(current_synchronized_time_ms);
    }

    return _catalog;
}

auto UpdaterBackend::BeginContentUpdateFeedbackSession() -> uint64_t
{
    FO_TRACE_ZONE(Core);

    scoped_lock locker {_catalogLocker};
    ++_sourceFeedbackSessionCounter;

    if (_sourceFeedbackSessionCounter == 0) {
        ++_sourceFeedbackSessionCounter;
    }

    return _sourceFeedbackSessionCounter;
}

auto UpdaterBackend::GetFastUpdateSessionId() const noexcept -> uint32_t
{
    FO_TRACE_ZONE(Core);

    const auto catalog = GetCatalogSnapshot();
    return catalog ? catalog->FastUpdateSessionId : 0;
}

auto UpdaterBackend::IsFastUpdateEnabled() const noexcept -> bool
{
    FO_TRACE_ZONE(Network);

    const auto catalog = GetCatalogSnapshot();
    return catalog && catalog->FastUpdateEnabled;
}

auto UpdaterBackend::GetContentUpdateCatalogGeneration() const noexcept -> uint64_t
{
    FO_TRACE_ZONE(Core);

    const auto catalog = GetCatalogSnapshot();
    return catalog ? catalog->Generation : 0;
}

auto UpdaterBackend::GetContentUpdateCatalog() const -> vector<refcount_ptr<ContentUpdateArtifact>>
{
    FO_TRACE_ZONE(Core);

    const auto catalog = GetCatalogSnapshot();
    return catalog ? catalog->Artifacts : vector<refcount_ptr<ContentUpdateArtifact>> {};
}

auto UpdaterBackend::AcquireContentUpdateArtifact(uint64_t generation, uint32_t file_id, const Sha256Digest& expected_sha256) const -> shared_ptr<ContentUpdateArtifactLease>
{
    FO_TRACE_ZONE(Core);

    const auto catalog = GetCatalogSnapshot();

    if (!catalog || catalog->Generation != generation || file_id >= catalog->UpdateFiles.size()) {
        return {};
    }

    const auto& data = catalog->UpdateFiles[file_id];

    if (data->Sha256 != expected_sha256) {
        return {};
    }

    const auto& artifact = catalog->Artifacts[file_id];
    return safe_alloc::make_shared<ContentUpdateArtifactLease>(catalog->Generation, file_id, artifact->GetName(), artifact->GetTargetNative(), data->Size, data->Hash, data->Sha256, artifact->GetBinaryTargets(), data->MemoryData, data->DiskStorage);
}

auto UpdaterBackend::UpsertContentUpdateSource(uint64_t generation, uint32_t file_id, const Sha256Digest& expected_sha256, ContentUpdateSource source) -> bool
{
    FO_TRACE_ZONE(Core);

    ValidateContentUpdateSource(source);

    scoped_lock locker {_catalogLocker};

    if (!_catalog || _catalog->Generation != generation || file_id >= _catalog->UpdateFiles.size() || _catalog->UpdateFiles[file_id]->Sha256 != expected_sha256) {
        return false;
    }

    const auto& current_sources = *_catalog->UpdateFileSources[file_id];
    const auto current_source_it = std::ranges::find_if(current_sources, [&source](const ContentUpdateSource& existing) { return existing.Provider == source.Provider && existing.SourceKey == source.SourceKey; });

    if (current_source_it != current_sources.end() && IsSameContentUpdateSource(*current_source_it, source)) {
        return true;
    }

    source.ReportToken = {};
    const ContentUpdateSourceIdentity source_identity {.FileId = file_id, .Provider = source.Provider, .SourceKey = source.SourceKey};

    auto next_catalog = safe_alloc::make_shared<CatalogState>(*_catalog);
    auto next_sources = safe_alloc::make_shared<vector<ContentUpdateSource>>(current_sources);
    const auto source_it = std::ranges::find_if(*next_sources, [&source](const ContentUpdateSource& existing) { return existing.Provider == source.Provider && existing.SourceKey == source.SourceKey; });

    if (source_it != next_sources->end()) {
        if (IsSameContentUpdateSource(*source_it, source)) {
            return true;
        }

        *source_it = std::move(source);
    }
    else {
        next_sources->emplace_back(std::move(source));
    }

    CanonicalizeContentUpdateSources(*next_sources);
    next_catalog->UpdateFileSources[file_id] = std::move(next_sources);
    BuildAffectedDescriptorSnapshots(*next_catalog, {file_id});

    // No-throw commit tail: a failed descriptor rebuild must preserve both the published catalog
    // and its accumulated feedback/token state
    _catalog = std::move(next_catalog);
    _sourceFeedback.erase(source_identity);
    return true;
}

auto UpdaterBackend::RemoveContentUpdateSource(uint64_t generation, uint32_t file_id, const Sha256Digest& expected_sha256, string_view provider, string_view source_key) -> bool
{
    FO_TRACE_ZONE(Core);

    ValidateContentUpdateSource(ContentUpdateSource {.Provider = string(provider), .SourceKey = string(source_key), .Transport = "validation", .Locator = "validation"});

    scoped_lock locker {_catalogLocker};

    if (!_catalog || _catalog->Generation != generation || file_id >= _catalog->UpdateFiles.size() || _catalog->UpdateFiles[file_id]->Sha256 != expected_sha256) {
        return false;
    }

    const auto& current_sources = *_catalog->UpdateFileSources[file_id];
    const auto source_it = std::ranges::find_if(current_sources, [provider, source_key](const ContentUpdateSource& existing) { return existing.Provider == provider && existing.SourceKey == source_key; });

    if (source_it == current_sources.end()) {
        return true;
    }

    auto next_catalog = safe_alloc::make_shared<CatalogState>(*_catalog);
    auto next_sources = safe_alloc::make_shared<vector<ContentUpdateSource>>(current_sources);
    next_sources->erase(std::ranges::find_if(*next_sources, [provider, source_key](const ContentUpdateSource& existing) { return existing.Provider == provider && existing.SourceKey == source_key; }));
    next_catalog->UpdateFileSources[file_id] = std::move(next_sources);
    const ContentUpdateSourceIdentity source_identity {.FileId = file_id, .Provider = string(provider), .SourceKey = string(source_key)};

    BuildAffectedDescriptorSnapshots(*next_catalog, {file_id});
    _catalog = std::move(next_catalog);
    _sourceFeedback.erase(source_identity);
    return true;
}

auto UpdaterBackend::ClearContentUpdateSources(uint64_t generation, string_view provider) -> bool
{
    FO_TRACE_ZONE(Core);

    ValidateContentUpdateSource(ContentUpdateSource {.Provider = string(provider), .SourceKey = "validation", .Transport = "validation", .Locator = "validation"});

    scoped_lock locker {_catalogLocker};

    if (!_catalog || _catalog->Generation != generation) {
        return false;
    }

    bool changed = false;
    auto next_catalog = safe_alloc::make_shared<CatalogState>(*_catalog);
    vector<uint32_t> affected_file_ids;
    vector<ContentUpdateSourceIdentity> feedback_to_erase;

    for (size_t file_id = 0; file_id < next_catalog->UpdateFileSources.size(); file_id++) {
        const auto& current_sources = *next_catalog->UpdateFileSources[file_id];
        auto next_sources = safe_alloc::make_shared<vector<ContentUpdateSource>>(current_sources);

        for (const auto& source : current_sources) {
            if (source.Provider == provider) {
                const ContentUpdateSourceIdentity source_identity {.FileId = numeric_cast<uint32_t>(file_id), .Provider = source.Provider, .SourceKey = source.SourceKey};
                feedback_to_erase.emplace_back(source_identity);
            }
        }

        std::erase_if(*next_sources, [provider](const ContentUpdateSource& source) { return source.Provider == provider; });

        if (next_sources->size() != current_sources.size()) {
            next_catalog->UpdateFileSources[file_id] = std::move(next_sources);
            affected_file_ids.emplace_back(numeric_cast<uint32_t>(file_id));
            changed = true;
        }
    }

    if (!changed) {
        return true;
    }

    BuildAffectedDescriptorSnapshots(*next_catalog, affected_file_ids);
    _catalog = std::move(next_catalog);

    for (const auto& source_identity : feedback_to_erase) {
        _sourceFeedback.erase(source_identity);
    }

    return true;
}

auto UpdaterBackend::MakeSourceReportToken(uint64_t feedback_session_id, const CatalogState& catalog, uint32_t file_id, const ContentUpdateSource& source) const -> ContentUpdateSourceReportToken
{
    FO_TRACE_ZONE(Core);

    if (feedback_session_id == 0) {
        return {};
    }

    vector<uint8_t> token_data;
    data_writer writer {token_data};
    writer.write_string("FOnline.ContentUpdate.SourceReport.v1");
    writer.write<uint64_t>(feedback_session_id);
    writer.write<uint64_t>(catalog.Generation);
    writer.write<uint32_t>(file_id);
    writer.write_string(source.Provider);
    writer.write_string(source.SourceKey);
    writer.write_string(source.Transport);
    writer.write_string(source.Locator);
    writer.write<int32_t>(source.Priority);
    writer.write<int64_t>(source.ExpiresAt);

    const Sha256Digest digest = ComputeHmacSha256(_sourceFeedbackSecret, token_data);
    ContentUpdateSourceReportToken token {};
    memory::copy(make_ptr(token.data()), digest.data(), token.size());
    return token;
}

auto UpdaterBackend::ReportContentUpdateSourceResult(uint64_t generation, uint32_t file_id, const ContentUpdateSourceReportToken& report_token, uint64_t feedback_session_id, ContentUpdateSourceResult result, uint64_t reporter_id, int64_t current_synchronized_time_ms, const ContentUpdateSourceFeedbackPolicy& policy) -> ContentUpdateSourceFeedbackOutcome
{
    FO_TRACE_ZONE(Core);

    if (!policy.Enabled || policy.MinReports < 2 || policy.FailurePercent == 0 || policy.FailurePercent > 100 || policy.WindowMilliseconds <= 0 || feedback_session_id == 0 || IsContentUpdateSourceReportTokenEmpty(report_token) || current_synchronized_time_ms < 0 || !IsValidContentUpdateSourceResult(result)) {
        return {};
    }

    scoped_lock locker {_catalogLocker};

    if (!_catalog || _catalog->Generation != generation || file_id >= _catalog->UpdateFileSources.size()) {
        return {};
    }

    const auto& sources = *_catalog->UpdateFileSources[file_id];
    const auto source_it = std::ranges::find_if(sources, [this, feedback_session_id, file_id, &report_token](const ContentUpdateSource& source) { return MakeSourceReportToken(feedback_session_id, *_catalog, file_id, source) == report_token; });

    if (source_it == sources.end()) {
        return {};
    }

    if (source_it->ExpiresAt != 0 && source_it->ExpiresAt <= current_synchronized_time_ms) {
        return {};
    }

    const ContentUpdateSourceIdentity source_identity {.FileId = file_id, .Provider = source_it->Provider, .SourceKey = source_it->SourceKey};

    auto& feedback = _sourceFeedback[source_identity];

    if (!IsFeedbackWindowOpen(feedback, current_synchronized_time_ms, policy.WindowMilliseconds)) {
        feedback.WindowStart = current_synchronized_time_ms;
        feedback.ReporterFailures.clear();
        feedback.ThresholdReached = false;
    }

    const bool failure = IsContentUpdateSourceFailure(result);
    const auto reporter_it = feedback.ReporterFailures.find(reporter_id);

    if (reporter_it == feedback.ReporterFailures.end()) {
        if (feedback.ReporterFailures.size() >= MaxContentUpdateSourceFeedbackReporters) {
            return {};
        }

        feedback.ReporterFailures.emplace(reporter_id, failure);
    }
    else {
        reporter_it->second = failure;
    }

    const uint32_t total_reports = numeric_cast<uint32_t>(feedback.ReporterFailures.size());
    const uint32_t failure_reports = CountFailureReports(feedback);

    ContentUpdateSourceFeedbackOutcome outcome {
        .Decision = ContentUpdateSourceFeedbackDecision::Recorded,
        .Generation = generation,
        .FileId = file_id,
        .Provider = source_identity.Provider,
        .SourceKey = source_identity.SourceKey,
        .FailureCount = failure_reports,
        .ReportCount = total_reports,
    };

    if (total_reports < policy.MinReports || numeric_cast<uint64_t>(failure_reports) * 100 < numeric_cast<uint64_t>(total_reports) * policy.FailurePercent) {
        return outcome;
    }

    if (!feedback.ThresholdReached) {
        feedback.ThresholdReached = true;
        outcome.Decision = ContentUpdateSourceFeedbackDecision::ThresholdReached;
        logging::write(logging::type::warning, "Content update source '{}'/'{}' file {} reached {}/{} distinct-client failures; reports are advisory and clients already fell back locally, so no provider-wide suppression was applied", source_identity.Provider, source_identity.SourceKey, source_identity.FileId, failure_reports, total_reports);
    }

    return outcome;
}

auto UpdaterBackend::IsFeedbackWindowOpen(const SourceFeedbackState& feedback, int64_t current_synchronized_time_ms, int64_t feedback_window_ms) noexcept -> bool
{
    FO_TRACE_ZONE(Core);

    return !feedback.ReporterFailures.empty() && current_synchronized_time_ms >= feedback.WindowStart && current_synchronized_time_ms - feedback.WindowStart < feedback_window_ms;
}

auto UpdaterBackend::CountFailureReports(const SourceFeedbackState& feedback) -> uint32_t
{
    FO_TRACE_ZONE(Core);

    return numeric_cast<uint32_t>(std::ranges::count_if(feedback.ReporterFailures, [](const auto& entry) { return entry.second; }));
}

auto UpdaterBackend::GetFeedbackWindowMilliseconds(const ServerSettings& settings) -> int64_t
{
    FO_TRACE_ZONE(Core);

    return numeric_cast<int64_t>(std::clamp(settings.ServerNetwork.UpdateSourceFeedbackWindowSeconds, 1, 24 * 60 * 60)) * 1000;
}

auto UpdaterBackend::GetCatalogSnapshot() const noexcept -> shared_ptr<const CatalogState>
{
    FO_TRACE_ZONE(Core);

    scoped_lock locker {_catalogLocker};
    return _catalog;
}

auto UpdaterBackend::BuildDescriptorSnapshot(const CatalogState& catalog, nptr<const vector<UpdateFileInfo>> platform_files) const -> shared_ptr<const vector<uint8_t>>
{
    FO_TRACE_ZONE(Core);

    ContentUpdateManifest manifest {};
    manifest.CatalogGeneration = catalog.Generation;
    manifest.FastUpdateEnabled = catalog.FastUpdateEnabled;
    manifest.SelfHostedServerEnabled = catalog.SelfHostedFastUpdateEnabled;
    manifest.SessionId = catalog.FastUpdateSessionId;
    manifest.ChunkSize = catalog.FastUpdateChunkSize;
    manifest.SegmentSize = catalog.FastUpdateSegmentSize;

    if (catalog.FastUpdateEnabled) {
        manifest.Endpoints = catalog.FastUpdateEndpoints;
    }

    const auto add_file_info = [&catalog, &manifest](const UpdateFileInfo& info) {
        const auto& data = catalog.UpdateFiles[info.FileIndex];
        ContentUpdateFileInfo file_info {};
        file_info.FileIndex = info.FileIndex;
        file_info.Name = info.ClientPath;
        file_info.Size = data->Size;
        file_info.Hash = data->Hash;
        file_info.Sha256 = data->Sha256;
        file_info.Target = info.Target;
        file_info.PackHeader = data->PackHeader;

        for (const auto& source : *catalog.UpdateFileSources[info.FileIndex]) {
            file_info.Sources.emplace_back(source);
        }

        if (catalog.FastUpdateEnabled) {
            file_info.SegmentHashes = data->SegmentHashes;
        }

        manifest.Files.emplace_back(std::move(file_info));
    };

    for (const auto& info : GetDescriptorFiles(catalog, platform_files)) {
        add_file_info(*info);
    }

    auto desc = safe_alloc::make_shared<vector<uint8_t>>();
    SerializeContentUpdateManifest(manifest, *desc);
    shared_ptr<const vector<uint8_t>> immutable_desc = std::move(desc);
    return immutable_desc;
}

auto UpdaterBackend::GetDescriptorFiles(const CatalogState& catalog, nptr<const vector<UpdateFileInfo>> platform_files) -> vector<ptr<const UpdateFileInfo>>
{
    FO_TRACE_ZONE(Core);

    vector<ptr<const UpdateFileInfo>> files;

    for (const auto& info : catalog.CommonUpdateFiles) {
        const bool overridden {platform_files && std::ranges::any_of(*platform_files, [&info](const UpdateFileInfo& platform_info) { return platform_info.Target == info.Target && platform_info.ClientPath == info.ClientPath; })};

        if (!overridden) {
            files.emplace_back(&info);
        }
    }

    if (platform_files) {
        for (const auto& info : *platform_files) {
            files.emplace_back(&info);
        }
    }

    return files;
}

auto UpdaterBackend::BuildSignedDescriptorSnapshot(const CatalogState& catalog, const shared_ptr<const vector<uint8_t>>& descriptor, string_view binary_target_name) const -> shared_ptr<const vector<uint8_t>>
{
    FO_TRACE_ZONE(Network);

    FO_VERIFY_AND_THROW(descriptor, "Missing raw content update descriptor while building signed snapshot", binary_target_name);

    if (!catalog.ManifestSignatureRequired) {
        return descriptor;
    }

    FO_VERIFY_AND_THROW(catalog.ManifestSigningKey.has_value(), "Signed content update catalog has no signing key");
    auto signed_descriptor = safe_alloc::make_shared<vector<uint8_t>>();
    SignContentUpdateManifestDescriptor(*descriptor, binary_target_name, catalog.ManifestReleaseSequence, *catalog.ManifestSigningKey, *signed_descriptor);
    shared_ptr<const vector<uint8_t>> immutable_descriptor = std::move(signed_descriptor);
    return immutable_descriptor;
}

void UpdaterBackend::BuildDescriptorSnapshots(CatalogState& catalog) const
{
    FO_TRACE_ZONE(Core);

    catalog.CommonUpdateFilesDesc.reset();
    catalog.CommonSignedUpdateFilesDesc.reset();
    catalog.BinaryTargetUpdateFilesDesc.clear();
    catalog.BinaryTargetSignedUpdateFilesDesc.clear();

    BuildCommonDescriptorSnapshot(catalog);

    for (const auto& [binary_target_name, files] : catalog.BinaryTargetUpdateFiles) {
        ignore_unused(files);
        BuildBinaryTargetDescriptorSnapshot(catalog, binary_target_name);
    }

    RecalculateNextSourceExpiry(catalog);
}

void UpdaterBackend::BuildAffectedDescriptorSnapshots(CatalogState& catalog, const vector<uint32_t>& affected_file_ids) const
{
    FO_TRACE_ZONE(Core);

    bool rebuild_all_descriptors = false;
    set<string> affected_binary_targets;

    for (const uint32_t file_id : affected_file_ids) {
        FO_STRONG_ASSERT(file_id < catalog.Artifacts.size(), "Affected content update file id is outside the catalog");
        const auto binary_targets = catalog.Artifacts[file_id]->GetBinaryTargets();

        if (binary_targets.empty()) {
            rebuild_all_descriptors = true;
            break;
        }

        affected_binary_targets.insert(binary_targets.begin(), binary_targets.end());
    }

    if (rebuild_all_descriptors) {
        BuildDescriptorSnapshots(catalog);
        return;
    }

    for (const auto& binary_target_name : affected_binary_targets) {
        BuildBinaryTargetDescriptorSnapshot(catalog, binary_target_name);
    }

    RecalculateNextSourceExpiry(catalog);
}

void UpdaterBackend::BuildCommonDescriptorSnapshot(CatalogState& catalog) const
{
    FO_TRACE_ZONE(Core);

    const auto descriptor = BuildDescriptorSnapshot(catalog, nullptr);
    const auto signed_descriptor = BuildSignedDescriptorSnapshot(catalog, descriptor, "");
    catalog.CommonUpdateFilesDesc = descriptor;
    catalog.CommonSignedUpdateFilesDesc = signed_descriptor;
}

void UpdaterBackend::BuildBinaryTargetDescriptorSnapshot(CatalogState& catalog, string_view binary_target_name) const
{
    FO_TRACE_ZONE(Core);

    const auto files_it = catalog.BinaryTargetUpdateFiles.find(string(binary_target_name));
    FO_STRONG_ASSERT(files_it != catalog.BinaryTargetUpdateFiles.end(), "Missing content update binary target while rebuilding descriptor", binary_target_name);
    const auto descriptor = BuildDescriptorSnapshot(catalog, &files_it->second);
    const auto signed_descriptor = BuildSignedDescriptorSnapshot(catalog, descriptor, binary_target_name);
    catalog.BinaryTargetUpdateFilesDesc[string(binary_target_name)] = descriptor;
    catalog.BinaryTargetSignedUpdateFilesDesc[string(binary_target_name)] = signed_descriptor;
}

void UpdaterBackend::RecalculateNextSourceExpiry(CatalogState& catalog) const
{
    FO_TRACE_ZONE(Core);

    catalog.NextSourceExpiry = 0;
    catalog.HasSources = false;

    for (const auto& sources : catalog.UpdateFileSources) {
        catalog.HasSources = catalog.HasSources || !sources->empty();

        for (const auto& source : *sources) {
            if (source.ExpiresAt != 0 && (catalog.NextSourceExpiry == 0 || source.ExpiresAt < catalog.NextSourceExpiry)) {
                catalog.NextSourceExpiry = source.ExpiresAt;
            }
        }
    }
}

void UpdaterBackend::PruneExpiredSourcesLocked(int64_t current_synchronized_time_ms)
{
    FO_TRACE_ZONE(Core);

    FO_STRONG_ASSERT(_catalog, "Missing content update catalog while pruning sources");

    auto next_catalog = safe_alloc::make_shared<CatalogState>(*_catalog);
    bool changed = false;
    vector<uint32_t> affected_file_ids;
    vector<ContentUpdateSourceIdentity> feedback_to_erase;

    for (size_t file_id = 0; file_id < next_catalog->UpdateFileSources.size(); file_id++) {
        const auto& current_sources = *next_catalog->UpdateFileSources[file_id];
        auto next_sources = safe_alloc::make_shared<vector<ContentUpdateSource>>(current_sources);

        for (const auto& source : current_sources) {
            if (source.ExpiresAt != 0 && source.ExpiresAt <= current_synchronized_time_ms) {
                const ContentUpdateSourceIdentity source_identity {.FileId = numeric_cast<uint32_t>(file_id), .Provider = source.Provider, .SourceKey = source.SourceKey};
                feedback_to_erase.emplace_back(source_identity);
            }
        }

        std::erase_if(*next_sources, [current_synchronized_time_ms](const ContentUpdateSource& source) { return source.ExpiresAt != 0 && source.ExpiresAt <= current_synchronized_time_ms; });

        if (next_sources->size() != current_sources.size()) {
            next_catalog->UpdateFileSources[file_id] = std::move(next_sources);
            affected_file_ids.emplace_back(numeric_cast<uint32_t>(file_id));
            changed = true;
        }
    }

    if (changed) {
        BuildAffectedDescriptorSnapshots(*next_catalog, affected_file_ids);
        _catalog = std::move(next_catalog);

        for (const auto& source_identity : feedback_to_erase) {
            _sourceFeedback.erase(source_identity);
        }
    }
    else {
        FO_STRONG_ASSERT(_catalog->NextSourceExpiry == 0 || _catalog->NextSourceExpiry > current_synchronized_time_ms, "Content update source expiry index is inconsistent");
    }
}

auto UpdaterBackend::ProcessContentUpdateSourceReport(ptr<Player> player, int64_t current_synchronized_time_ms, const ServerSettings& settings) -> ContentUpdateSourceFeedbackOutcome
{
    FO_TRACE_ZONE(Core);

    auto connection = player->GetConnection();
    ServerConnection::InBufAccessor in_buf {connection};
    const uint64_t generation = in_buf->Read<uint64_t>();
    const uint32_t file_id = in_buf->Read<uint32_t>();
    ContentUpdateSourceReportToken report_token {};
    in_buf->Pop(report_token.data(), report_token.size());
    const auto result = in_buf->Read<ContentUpdateSourceResult>();
    in_buf.Unlock();

    if (!IsValidContentUpdateSourceResult(result)) {
        logging::write(logging::type::warning, "Invalid content update source result {} from client host '{}'", result, connection->GetHost());
        connection->HardDisconnect(DisconnectReason::UpdaterError);
        return {};
    }

    const uint64_t feedback_session_id = connection->GetContentUpdateFeedbackSessionId();

    if (!connection->ConsumeContentUpdateSourceReportToken(report_token)) {
        return {};
    }

    const int32_t min_reports = std::clamp(settings.ServerNetwork.UpdateSourceFeedbackMinReports, 2, 64);
    const int32_t failure_percent = std::clamp(settings.ServerNetwork.UpdateSourceFeedbackFailurePercent, 1, 100);
    const ContentUpdateSourceFeedbackPolicy policy {
        .Enabled = settings.ServerNetwork.UpdateSourceFeedbackEnabled,
        .MinReports = numeric_cast<uint32_t>(min_reports),
        .FailurePercent = numeric_cast<uint32_t>(failure_percent),
        .WindowMilliseconds = GetFeedbackWindowMilliseconds(settings),
    };
    const string_view reporter_host = connection->GetHost();
    const uint64_t reporter_id = hashing::detail::hash_bytes(reporter_host.data(), reporter_host.size());
    return ReportContentUpdateSourceResult(generation, file_id, report_token, feedback_session_id, result, reporter_id, current_synchronized_time_ms, policy);
}

void UpdaterBackend::ProcessUpdateFile(ptr<Player> player, int32_t update_file_max_portion_size)
{
    FO_TRACE_ZONE(Network);

    const auto catalog = GetCatalogSnapshot();
    auto connection = player->GetConnection();
    ServerConnection::InBufAccessor in_buf {connection};

    auto file_index {in_buf->Read<uint32_t>()};
    auto start_offset {in_buf->Read<uint64_t>()};
    uint64_t requested_size {in_buf->Read<uint64_t>()};
    uint64_t expected_hash {in_buf->Read<uint64_t>()};

    in_buf.Unlock();

    if (!catalog || file_index >= catalog->UpdateFiles.size()) {
        logging::write(logging::type::warning, "Wrong file index {}, from host '{}'", file_index, connection->GetHost());
        connection->HardDisconnect(DisconnectReason::UpdaterError);
        return;
    }

    if (update_file_max_portion_size <= 0) {
        logging::write(logging::type::warning, "Wrong update file max portion size {}, client host '{}'", update_file_max_portion_size, connection->GetHost());
        connection->HardDisconnect(DisconnectReason::UpdaterError);
        return;
    }

    const auto& update_file = catalog->UpdateFiles[file_index];
    const uint64_t file_size = update_file->Size;

    if (expected_hash != update_file->Hash || start_offset > file_size || requested_size > file_size - start_offset) {
        logging::write(logging::type::warning, "Wrong update file offset {}, file index {}, client host '{}'", start_offset, file_index, connection->GetHost());
        connection->HardDisconnect(DisconnectReason::UpdaterError);
        return;
    }

    uint64_t update_portion_limit {numeric_cast<uint64_t>(update_file_max_portion_size)};
    uint64_t update_portion {connection->TakeUpdatePortionSize(requested_size, update_portion_limit, nanotime::now())};
    size_t max_portion_size {numeric_cast<size_t>(update_portion_limit)};
    size_t update_portion_size {numeric_cast<size_t>(update_portion)};

    // Disk-backed files are read into a temporary buffer; in-memory packs are pushed directly to avoid a per-portion copy
    vector<uint8_t> disk_update_data;

    if (update_portion_size != 0 && !update_file->MemoryData) {
        // Disk-backed packs are served from this catalog generation's private snapshot copy, so the bytes
        // always match the announced hash even when the source pack is replaced under a live server
        disk_update_data.resize(update_portion_size);

        if (!ReadUpdateFileData(*update_file, start_offset, disk_update_data)) {
            logging::write(logging::type::warning, "Can't read update file '{}', file index {}, client host '{}'", update_file->DiskStorage->GetDiskPath(), file_index, connection->GetHost());
            connection->HardDisconnect(DisconnectReason::UpdaterError);
            return;
        }
    }

    const_span<uint8_t> update_data {};

    if (update_portion_size != 0) {
        if (update_file->MemoryData) {
            const size_t offset = numeric_cast<size_t>(start_offset);
            FO_STRONG_ASSERT(offset < update_file->MemoryData->size(), "Byte offset is past the end of the update data buffer");
            update_data = {update_file->MemoryData->data() + offset, update_portion_size};
        }
        else {
            update_data = {disk_update_data.data(), update_portion_size};
        }
    }

    bool output_queued {player->Send_UpdateFileData(update_data, max_portion_size)};

    if (!output_queued) {
        logging::write(logging::type::warning, "Update output queue limit exceeded, client host '{}'", connection->GetHost());
        connection->HardDisconnect(DisconnectReason::UpdaterError);
        return;
    }

    connection->RegisterUpdateFileProgress(file_index, start_offset, update_portion, nanotime::now());
}

auto UpdaterBackend::ReadFastUpdateChunk(uint32_t file_index, uint32_t chunk_index, vector<uint8_t>& data, uint64_t& chunk_hash) const -> bool
{
    FO_TRACE_ZONE(Core);

    data.clear();
    chunk_hash = 0;

    const auto catalog = GetCatalogSnapshot();

    if (!catalog || !catalog->FastUpdateEnabled || catalog->FastUpdateChunkSize == 0 || file_index >= catalog->UpdateFiles.size()) {
        return false;
    }

    const auto& update_file = catalog->UpdateFiles[file_index];

    const uint32_t chunk_size = GetContentUpdateChunkSize(update_file->Size, catalog->FastUpdateChunkSize, chunk_index);

    if (chunk_size == 0) {
        return false;
    }

    data.resize(chunk_size);

    if (!ReadUpdateFileData(*update_file, GetContentUpdateChunkOffset(catalog->FastUpdateChunkSize, chunk_index), data)) {
        data.clear();
        return false;
    }

    chunk_hash = fs::hash_data(data);
    return true;
}

FO_END_NAMESPACE
