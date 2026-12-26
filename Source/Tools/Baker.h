// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "BakingContext.h"
#include "BakingReport.h"
#include "DataSource.h"
#include "EngineBase.h"
#include "FileSystem.h"
#include "Settings.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(ResourceBakingException);

inline constexpr string_view BAKER_CACHE_DIR {".baker-cache"};
inline constexpr string_view REPORT_FILE_SUFFIX {".report.json"};
inline constexpr uint64_t ALWAYS_STALE_INPUT_WRITE_TIME {std::numeric_limits<uint64_t>::max()};
// Zero marks an output without a write time, so an output with no source inputs registers the earliest valid one
inline constexpr uint64_t NO_SOURCES_INPUT_WRITE_TIME {1};

class Properties;
class ScriptSystem;
struct ImageDependencyGraph;

using ResourceProviderCallback = function<vector<ptr<const FileSystem>>(string_view)>;

// Runs an external build tool of a baker without a console window of its own, logging its output line by line;
// returns the exit code of the tool
auto RunBakerCommand(string_view command) -> int32_t;

// Stage of a running bake: preparation, pack baking per order, then validation and output sweeps
struct MasterBakerProgress
{
    string Stage {};
    int32_t Order {};
    size_t PacksDone {};
    size_t PacksTotal {};
};

using MasterBakerProgressCallback = function<void(const MasterBakerProgress&)>;

class BaseBaker
{
public:
    explicit BaseBaker(shared_ptr<BakingContext> ctx, string_view baker_name, BakingOutputKind output_kind = BakingOutputKind::Required);
    BaseBaker(const BaseBaker&) = delete;
    BaseBaker(BaseBaker&&) noexcept = delete;
    auto operator=(const BaseBaker&) = delete;
    auto operator=(BaseBaker&&) noexcept = delete;
    virtual ~BaseBaker() = default;

    [[nodiscard]] virtual auto GetName() const -> string_view = 0;
    [[nodiscard]] virtual auto GetOrder() const -> int32_t = 0;

    virtual auto CollectResourceDependencies(const FileCollection& files, string_view path, const ResourceProviderCallback& providers = {}) const -> vector<string>;
    virtual void BakeFiles(const FileCollection& files, string_view target_path = "") const = 0;
    void SetImageDependencies(shared_ptr<const ImageDependencyGraph> graph) { _context->SetImageDependencies(std::move(graph)); }
    void SetExcludedContent(shared_ptr<const ExcludedContent> content) { _context->SetExcludedContent(std::move(content)); }

    static auto SetupBakers(span<const string> request_bakers, const string& pack_name, const BakingSettings& settings, const BakeCheckerCallback& bake_checker, const AsyncWriteDataCallback& write_data, ptr<const FileSystem> baked_files, shared_ptr<BakingReport> report = nullptr, bool output_discovery = false, nptr<const FileSystem> pack_baked_files = nullptr, shared_ptr<ResourceUsage> usage = nullptr) -> vector<unique_ptr<BaseBaker>>;

protected:
    auto CheckOutput(string_view path, uint64_t write_time, optional<bool> required = {}) const -> bool;
    auto GetAsyncMode() const -> async_launch_mode { return _context->GetAsyncMode(); }
    auto IsBakingReportEnabled() const noexcept -> bool { return _context->IsBakingReportEnabled(); }
    auto ValidateProperties(const Properties& props, string_view context_str, nptr<const ScriptSystem> script_sys) const -> size_t;
    auto GetAllSidesProtoSectionNames() const -> unordered_set<string>;

    void AddBakingReportCounter(string_view name, uint64_t value = 1) const;
    void AddBakingReportHistogramValue(string_view name, string_view value, uint64_t count = 1) const;
    void ReportDiagnostic(string_view file, int32_t line, BakingDiagnosticSeverity severity, string_view code, string_view text) const;
    void RecordSpriteMeshBakingSettings(const SpriteMeshBakingReportSettings& settings) const;
    void RecordSpriteMeshBakingFrame(const SpriteMeshBakingFrameReport& frame) const;
    void RecordSharedSpriteMeshBakingFrames(uint64_t count) const;

    shared_ptr<BakingContext> _context {};

private:
    // Fallback for a property script func the AngelScript-only bake script system can't resolve: a managed func
    // bound by attribute (e.g. a C# [ItemTrigger]). Consults the manifest ManagedScriptBaker emits
};

class MasterBaker final
{
public:
    explicit MasterBaker(ptr<BakingSettings> settings) noexcept;
    MasterBaker(const MasterBaker&) = delete;
    MasterBaker(MasterBaker&&) noexcept = delete;
    auto operator=(const MasterBaker&) = delete;
    auto operator=(MasterBaker&&) noexcept = delete;
    ~MasterBaker() = default;

    static auto LockOutput(string_view bake_output) -> fs::exclusive_file_lock;
    auto BakeAll() noexcept -> bool;
    [[nodiscard]] auto GetFailureMessage() const noexcept -> const string& { return _failureMessage; }

    // Both run on the thread of BakeAll: progress on every stage change, poll about every 100 ms while packs bake
    void SetProgressCallback(MasterBakerProgressCallback progress, function<void()> poll);
    // Thread-safe; the bake stops with a failure at the next stage or bake order boundary
    void RequestCancel() noexcept;

private:
    // Per-pack baking state, and the two views of "what this run produced" that the output sweeps consume.
    // Both are defined in the translation unit: they are pure implementation detail of one bake
    struct PackBakeContext;
    struct ExpectedOutputs;

    auto MakeOutputPath(string_view path) const -> string;
    auto MakeContentSelection() const -> string;
    void AppendInputSelection(string& selection, string_view previous_inputs, vector<unique_ptr<PackBakeContext>>& contexts) const;
    auto MakeResourceSelectionRules() const -> ResourceSelectionRules;
    auto CollectExpectedOutputs(vector<unique_ptr<PackBakeContext>>& pack_bake_contexts) const -> ExpectedOutputs;

    void BakeAllInternal();
    auto ResolveRebuildMode(string_view build_hash_path, string_view selection, string& previous_inputs) -> bool;
    auto MountSharedInputDirs() const -> unordered_map<string, unique_ptr<DataSource>>;
    auto PreparePackContexts(unordered_map<string, unique_ptr<DataSource>>& input_dirs, FileSystem& baking_output, std::atomic_bool& force_baking) -> vector<unique_ptr<PackBakeContext>>;
    auto PreparePackContext(const ResourcePackInfo& res_pack, unordered_map<string, unique_ptr<DataSource>>& input_dirs, const string& output_dir, FileSystem& baking_output, std::atomic_bool& force_baking) -> unique_ptr<PackBakeContext>;
    void VerifyExcludedContentPatterns(const vector<unique_ptr<PackBakeContext>>& pack_bake_contexts) const;
    void RunPackBakers(vector<unique_ptr<PackBakeContext>>& pack_bake_contexts, FileSystem& baking_output, std::atomic_bool& force_baking);
    void VerifyExcludedContentClosure(vector<unique_ptr<PackBakeContext>>& pack_bake_contexts) const;
    void ValidateImageEffects(const vector<unique_ptr<PackBakeContext>>& contexts, const FileSystem& resources) const;
    void WriteOnDemandResourceFiles(const vector<unique_ptr<PackBakeContext>>& contexts, const ResourceSelection& selection) const;
    auto SelectResources(const vector<unique_ptr<PackBakeContext>>& contexts, const FileSystem& resources, const ResourceSelectionRules& rules) const -> ResourceSelection;
    void ReconcileStaleCasedOutputDirs(const ExpectedOutputs& expected);
    void SweepOutdatedOutputs(const ExpectedOutputs& expected);
    void SweepOutdatedBakerCache(const ExpectedOutputs& expected);

    static void BakePackOrder(ptr<PackBakeContext> bake_context, int32_t bake_order);
    void ReportProgress(string_view stage, int32_t order, size_t packs_done, size_t packs_total);
    void VerifyNotCancelled() const;

    ptr<BakingSettings> _settings;
    shared_ptr<BakingReport> _report {};
    shared_ptr<ResourceUsage> _resourceUsage {};
    shared_ptr<const ExcludedContent> _excludedContent {};
    MasterBakerProgressCallback _progressCallback {};
    function<void()> _pollCallback {};
    std::atomic_bool _cancelRequested {};
    string _failureMessage {};
};

class BakerDataSource final : public DataSource
{
public:
    explicit BakerDataSource(ptr<BakingSettings> settings);
    BakerDataSource(const BakerDataSource&) = delete;
    BakerDataSource(BakerDataSource&&) noexcept = delete;
    auto operator=(const BakerDataSource&) = delete;
    auto operator=(BakerDataSource&&) noexcept = delete;
    ~BakerDataSource() override = default;

    [[nodiscard]] auto IsDiskDir() const -> bool override { return false; }
    [[nodiscard]] auto GetPackName() const -> string_view override { return "Baker"; }
    [[nodiscard]] auto IsFileExists(string_view path) const -> bool override;
    [[nodiscard]] auto GetFileInfo(string_view path, size_t& size, uint64_t& write_time) const -> bool override;
    [[nodiscard]] auto OpenFile(string_view path, size_t& size, uint64_t& write_time) const -> unique_del_nptr<const uint8_t> override;
    [[nodiscard]] auto GetFileNames(string_view dir, bool recursive, string_view ext) const -> vector<string> override;

    auto Reindex() -> bool override;

private:
    struct ResourcesInputEntry
    {
        string Name {};
        FileSystem InputDir {};
        FileCollection InputFiles {};
        FileCollection AllInputFiles {};
        shared_ptr<const ImageDependencyGraph> ImageDependencies {};
        vector<unique_ptr<BaseBaker>> Bakers {};
    };

    auto MakeOutputPath(string_view res_pack_name, string_view path) const -> string;
    auto ResolveFilePath(string_view path, uint64_t& write_time) const -> optional<string>;
    auto FindFile(string_view path, size_t& size, uint64_t& write_time) const -> bool;

    auto CheckData(string_view res_pack_name, string_view path, uint64_t write_time) -> bool;
    void WriteData(string_view res_pack_name, string_view path, span<const uint8_t> data);

    ptr<BakingSettings> _settings;
    vector<ResourcesInputEntry> _inputResources {};
    unordered_map<string, pair<size_t, uint64_t>> _inputFileIndex {}; // Resource pack/path and input file size/write time
    FileSystem _outputResources {};
    mutable mutex _outputFilesLocker {};
    mutable unordered_map<string, uint64_t> _outputFiles FO_TSA_GUARDED_BY(_outputFilesLocker) {}; // Path and input file last write time
    unordered_map<string, string> _outputPacks FO_TSA_GUARDED_BY(_outputFilesLocker) {};
};

class BakerServerEngine : public EngineMetadata, public ScriptSystem, public EntityManagerApi
{
public:
    explicit BakerServerEngine(const FileSystem& resources);

    // Entity API stub
    auto CreateCustomInnerEntity(ptr<Entity> /*holder*/, hstring /*entry*/, hstring /*pid*/) -> nptr<Entity> override { return nullptr; }
    auto CreateCustomEntity(hstring /*type_name*/, hstring /*pid*/) -> nptr<Entity> override { return nullptr; }
    auto GetCustomEntity(hstring /*type_name*/, ident_t /*id*/) -> refcount_nptr<Entity> override { return nullptr; }
    void DestroyEntity(ptr<Entity> /*entity*/) override { }
};

class BakerClientEngine : public EngineMetadata
{
public:
    explicit BakerClientEngine(const FileSystem& resources);
};

class BakerMapperEngine : public EngineMetadata
{
public:
    explicit BakerMapperEngine(const FileSystem& resources);
};

FO_END_NAMESPACE
