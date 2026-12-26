// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Baker.h"

#include "AngelScriptBaker.h"
#include "Application.h"
#include "AudioBaker.h"
#include "ConfigBaker.h"
#include "ConfigFile.h"
#include "EffectBaker.h"
#include "EngineBase.h"
#include "FileSystem.h"
#include "ImageBaker-Fofrm.h"
#include "ImageBaker.h"
#include "ImageDependencyCache.h"
#include "ImageDependencyGraph.h"
#include "ManagedScriptBaker.h"
#include "MapBaker.h"
#include "MapLoader.h"
#include "MetadataBaker.h"
#include "MetadataRegistration.h"
#include "ModelInfoBaker.h"
#include "ModelMeshBaker.h"
#include "NativeScriptBaker.h"
#include "NativeScripting.h"
#include "ParticleBaker.h"
#include "ProtoBaker.h"
#include "ProtoManager.h"
#include "ProtoTextBaker.h"
#include "RawCopyBaker.h"
#include "ResourceDefaults.h"
#include "ScriptSystem.h"
#include "Settings.h"
#include "SpriteGeometryBaker.h"
#include "TextBaker.h"

FO_BEGIN_NAMESPACE

static constexpr std::chrono::milliseconds BAKE_POLL_INTERVAL {100};

namespace BakerStub
{
    class Item
    {
    };
    class StaticItem
    {
    };
    class Critter
    {
    };
    class Map
    {
    };
    class Location
    {
    };
}

void SetupBakersHook(span<const string>, vector<unique_ptr<BaseBaker>>&, shared_ptr<BakingContext>);

BaseBaker::BaseBaker(shared_ptr<BakingContext> ctx, string_view baker_name, BakingOutputKind output_kind)
{
    FO_VERIFY_AND_THROW(ctx, "Missing required context");

    _context = safe_alloc::make_shared<BakingContext>(*ctx, baker_name, output_kind);
}

auto BaseBaker::CollectResourceDependencies(const FileCollection& files, string_view path, const ResourceProviderCallback& providers) const -> vector<string>
{
    ignore_unused(files, path, providers);
    return {};
}

auto RunBakerCommand(string_view command) -> int32_t
{
    FO_TRACE_ZONE(Baking);

    string pending_output {};

    auto log_complete_lines {[&pending_output](string_view chunk) {
        pending_output.append(chunk);
        size_t line_end {pending_output.find('\n')};

        while (line_end != string::npos) {
            string line {strex(string_view {pending_output}.substr(0, line_end)).trim().str()};

            if (!line.empty()) {
                logging::write("{}", line);
            }

            pending_output.erase(0, line_end + 1);
            line_end = pending_output.find('\n');
        }
    }};

    // std::system would hand the command to a console of its own, which a windowed host such as a server baking
    // on startup shows as a separate terminal; the hidden-window runner routes the tool output to the log instead
#if FO_WINDOWS
    int32_t exit_code {winapi::run_process_capturing_output(strex("cmd.exe /d /s /c \"{}\"", command).str(), log_complete_lines)};
#else
    int32_t exit_code {posix::run_process_capturing_output(string(command), log_complete_lines)};
#endif

    log_complete_lines("\n");
    return exit_code;
}

auto BaseBaker::CheckOutput(string_view path, uint64_t write_time, optional<bool> required) const -> bool
{
    return _context->CheckOutput(path, write_time, required);
}

auto BaseBaker::SetupBakers(span<const string> request_bakers, const string& pack_name, const BakingSettings& settings, const BakeCheckerCallback& bake_checker, const AsyncWriteDataCallback& write_data, ptr<const FileSystem> baked_files, shared_ptr<BakingReport> report, bool output_discovery, nptr<const FileSystem> pack_baked_files, shared_ptr<ResourceUsage> usage) -> vector<unique_ptr<BaseBaker>>
{
    FO_TRACE_ZONE(Baking);

    vector<unique_ptr<BaseBaker>> bakers {};

    auto ctx {safe_alloc::make_shared<BakingContext>(BakingContextOptions {.Settings = make_ptr(&settings), .PackName = pack_name, .BakeChecker = bake_checker, .WriteData = write_data, .BakedFiles = baked_files, .PackBakedFiles = pack_baked_files, .Report = std::move(report), .OutputDiscovery = output_discovery, .Usage = std::move(usage), .RequestedBakers = vector<string>(request_bakers.begin(), request_bakers.end())})};

    if (vec_exists(request_bakers, MetadataBaker::NAME)) {
        bakers.emplace_back(safe_alloc::make_unique<MetadataBaker>(ctx));
    }
    if (vec_exists(request_bakers, ConfigBaker::NAME)) {
        bakers.emplace_back(safe_alloc::make_unique<ConfigBaker>(ctx));
    }
    if (vec_exists(request_bakers, ClientConfigBaker::NAME)) {
        bakers.emplace_back(safe_alloc::make_unique<ClientConfigBaker>(ctx));
    }
    if (vec_exists(request_bakers, RawCopyBaker::NAME)) {
        bakers.emplace_back(safe_alloc::make_unique<RawCopyBaker>(ctx));
    }
    if (vec_exists(request_bakers, ImageBaker::NAME)) {
        bakers.emplace_back(safe_alloc::make_unique<ImageBaker>(ctx));
    }
    if (vec_exists(request_bakers, SpriteGeometryBaker::NAME)) {
        bakers.emplace_back(safe_alloc::make_unique<SpriteGeometryBaker>(ctx));
    }
    if (vec_exists(request_bakers, AudioBaker::NAME)) {
        bakers.emplace_back(safe_alloc::make_unique<AudioBaker>(ctx));
    }
    if (vec_exists(request_bakers, EffectBaker::NAME)) {
        bakers.emplace_back(safe_alloc::make_unique<EffectBaker>(ctx));
    }
    if (vec_exists(request_bakers, ParticleBaker::NAME)) {
        bakers.emplace_back(safe_alloc::make_unique<ParticleBaker>(ctx));
    }
    if (vec_exists(request_bakers, ProtoBaker::NAME)) {
        bakers.emplace_back(safe_alloc::make_unique<ProtoBaker>(ctx));
    }
    if (vec_exists(request_bakers, MapBaker::NAME)) {
        bakers.emplace_back(safe_alloc::make_unique<MapBaker>(ctx));
    }
    if (vec_exists(request_bakers, TextBaker::NAME)) {
        bakers.emplace_back(safe_alloc::make_unique<TextBaker>(ctx));
    }
    if (vec_exists(request_bakers, ProtoTextBaker::NAME)) {
        bakers.emplace_back(safe_alloc::make_unique<ProtoTextBaker>(ctx));
    }
#if FO_ENABLE_3D
    if (vec_exists(request_bakers, ModelMeshBaker::NAME)) {
        bakers.emplace_back(safe_alloc::make_unique<ModelMeshBaker>(ctx));
    }
    if (vec_exists(request_bakers, ModelInfoBaker::NAME)) {
        bakers.emplace_back(safe_alloc::make_unique<ModelInfoBaker>(ctx));
    }
#endif
#if FO_ANGELSCRIPT_SCRIPTING
    if (vec_exists(request_bakers, AngelScriptBaker::NAME)) {
        bakers.emplace_back(safe_alloc::make_unique<AngelScriptBaker>(ctx));
    }
#endif
#if FO_MANAGED_SCRIPTING
    if (vec_exists(request_bakers, ManagedScriptBaker::NAME)) {
        bakers.emplace_back(safe_alloc::make_unique<ManagedScriptBaker>(ctx));
    }
#endif
#if FO_NATIVE_SCRIPTING
    if (vec_exists(request_bakers, NativeScriptBaker::NAME)) {
        bakers.emplace_back(safe_alloc::make_unique<NativeScriptBaker>(ctx));
    }
#endif

    SetupBakersHook(request_bakers, bakers, std::move(ctx));

    return bakers;
}

void BaseBaker::AddBakingReportCounter(string_view name, uint64_t value) const
{
    _context->AddBakingReportCounter(name, value);
}

void BaseBaker::AddBakingReportHistogramValue(string_view name, string_view value, uint64_t count) const
{
    _context->AddBakingReportHistogramValue(name, value, count);
}

void BaseBaker::ReportDiagnostic(string_view file, int32_t line, BakingDiagnosticSeverity severity, string_view code, string_view text) const
{
    _context->ReportDiagnostic(file, line, severity, code, text);
}

void BaseBaker::RecordSpriteMeshBakingSettings(const SpriteMeshBakingReportSettings& settings) const
{
    _context->RecordSpriteMeshBakingSettings(settings);
}

void BaseBaker::RecordSpriteMeshBakingFrame(const SpriteMeshBakingFrameReport& frame) const
{
    _context->RecordSpriteMeshBakingFrame(frame);
}

void BaseBaker::RecordSharedSpriteMeshBakingFrames(uint64_t count) const
{
    _context->RecordSharedSpriteMeshBakingFrames(count);
}

MasterBaker::MasterBaker(ptr<BakingSettings> settings) noexcept :
    _settings {settings}
{
}

void MasterBaker::SetProgressCallback(MasterBakerProgressCallback progress, function<void()> poll)
{
    _progressCallback = std::move(progress);
    _pollCallback = std::move(poll);
}

void MasterBaker::RequestCancel() noexcept
{
    _cancelRequested.store(true, std::memory_order_release);
}

void MasterBaker::ReportProgress(string_view stage, int32_t order, size_t packs_done, size_t packs_total)
{
    VerifyNotCancelled();

    if (_progressCallback) {
        _progressCallback(MasterBakerProgress {.Stage = string {stage}, .Order = order, .PacksDone = packs_done, .PacksTotal = packs_total});
    }
}

void MasterBaker::VerifyNotCancelled() const
{
    if (_cancelRequested.load(std::memory_order_acquire)) {
        throw ResourceBakingException("Baking cancelled on request");
    }
}

auto MasterBaker::LockOutput(string_view bake_output) -> fs::exclusive_file_lock
{
    FO_VERIFY_AND_THROW(!bake_output.empty(), "Resource baker cannot lock an empty output path");
    std::error_code path_error {};
    auto output_path {std::filesystem::weakly_canonical(std::filesystem::path {fs::make_path(fs::resolve_path(bake_output))}, path_error)};
    FO_VERIFY_AND_THROW(!path_error, "Unable to resolve resource baking output", bake_output, path_error.message());

    if (output_path.filename().empty()) {
        output_path = output_path.parent_path();
    }

    FO_VERIFY_AND_THROW(!output_path.filename().empty(), "Resource baking output must be below a filesystem root");
    string parent_path {fs::path_to_string(output_path.parent_path())};
    bool parent_created {fs::create_directories(parent_path)};
    FO_VERIFY_AND_THROW(parent_created, "Unable to create resource baking output parent", parent_path);
    auto lock_path {output_path};
    lock_path += ".lock";
    string lock_name {fs::path_to_string(lock_path)};
    auto output_lock {fs::try_lock_file(lock_name)};
    FO_VERIFY_AND_THROW(output_lock.owns_lock(), "Resource baking output lock is unavailable", lock_name);
    return output_lock;
}

auto MasterBaker::BakeAll() noexcept -> bool
{
    FO_TRACE_ZONE(Baking);

    bool success {false};
    string failure_message {};
    string report_path {};
    fs::exclusive_file_lock output_lock {};
#if FO_ANGELSCRIPT_SCRIPTING && defined(AS_DEBUG)
    fs::exclusive_file_lock diagnostics_lock;
#endif
    _report.reset();
    _failureMessage.clear();

    try {
        output_lock = LockOutput(_settings->Baking.BakeOutput);

#if FO_ANGELSCRIPT_SCRIPTING && defined(AS_DEBUG)
        if (std::ranges::any_of(_settings->GetResourcePacks(), [](const auto& pack) { return vec_exists(pack.Bakers, AngelScriptBaker::NAME); })) {
            diagnostics_lock = fs::try_lock_file("AS_DEBUG.lock");
            FO_VERIFY_AND_THROW(diagnostics_lock.owns_lock(), "AngelScript debug output lock is unavailable", fs::resolve_path("AS_DEBUG.lock"));
        }
#endif

        _report = safe_alloc::make_shared<BakingReport>(_settings);
        report_path = GetBakingReportPath(_settings->Baking.BakeOutput);

        if (!report_path.empty()) {
            bool remove_old_report_ok {fs::remove_file(report_path)};
            FO_VERIFY_AND_THROW(remove_old_report_ok, "Unable to delete the previous baking report", report_path);
        }

        BakeAllInternal();
        success = true;
    }
    catch (const std::exception& ex) {
        logging::write("Baking error: {}", ex.what());
        failure_message = ex.what();
        _failureMessage = failure_message;
    }
    catch (...) {
        FO_UNKNOWN_EXCEPTION();
    }

    if (_report) {
        _report->Complete(success, failure_message);

        if (!report_path.empty()) {
            try {
                string report_dir {static_cast<string&&>(strex(report_path).extract_dir())};
                if (!report_dir.empty()) {
                    bool create_report_dir_ok {fs::create_directories(report_dir)};
                    FO_VERIFY_AND_THROW(create_report_dir_ok, "Unable to create the baking report directory", report_dir);
                }

                string report_data {_report->Serialize()};
                bool write_report_ok {fs::write_file(report_path, report_data)};
                FO_VERIFY_AND_THROW(write_report_ok, "Unable to write the baking report", report_path);
                logging::write("Baking report saved to {}", report_path);

                if (success && _report->IsFullRebuild()) {
                    string full_report_path {GetFullBakingReportPath(_settings->Baking.BakeOutput)};
                    bool write_full_report_ok {fs::write_file(full_report_path, report_data)};
                    FO_VERIFY_AND_THROW(write_full_report_ok, "Unable to write the full baking report", full_report_path);
                    logging::write("Full baking report saved to {}", full_report_path);
                }
            }
            catch (const std::exception& ex) {
                logging::write("Baking report error: {}", ex.what());
                _failureMessage = ex.what();
                success = false;
            }
        }
    }

    return success;
}

struct MasterBaker::PackBakeContext
{
    string PackName {};
    string OutputDir {};
    FileSystem InputFiles {};
    FileSystem PackBakedFiles {};
    FileCollection FilteredFiles {};
    FileCollection AllInputFiles {};
    vector<FileHeader> ExcludedFiles {};
    unordered_set<string> MatchedExcludePatterns {};
    shared_ptr<const ImageDependencyGraph> ImageDependencies {};
    vector<unique_ptr<BaseBaker>> Bakers {};
    shared_ptr<BakingReport> Report {};
    uint64_t InputBytes {};
    std::atomic_int BakedFiles {};
    mutex BakedFilePathsLocker {};
    unordered_set<string> BakedFilePaths FO_TSA_GUARDED_BY(BakedFilePathsLocker) {};
    unordered_set<string> BakedOutputPaths FO_TSA_GUARDED_BY(BakedFilePathsLocker) {};
    bool InputsChanged {};
    bool RemovedOutputs {};
    bool FirstBake {};
    bool OutputAdded {};
    time_meter BakingTime {};
    bool Done {};
};

// What the bakers addressed this run, in the two shapes the output sweeps need: resource identity for deciding
// what is outdated, and exact relative paths for deciding what is merely misspelled
struct MasterBaker::ExpectedOutputs
{
    unordered_set<string> ResourceNames {};
    unordered_map<string, string> Paths {};
    unordered_set<string> SuppressedImagePaths {};
};

struct ImageBakingInputs
{
    string Pack {};
    ptr<const FileCollection> Sources;
    ptr<const FileCollection> Outputs;
    ptr<vector<unique_ptr<BaseBaker>>> Bakers;
};

// A profile matches its exclusions against paths relative to the config declaring the pack, like the pack inputs
static auto ExcludeProfileContent(const FileCollection& files, const ResourcePackInfo& res_pack, const vector<string>& patterns, vector<FileHeader>& excluded_files, unordered_set<string>& matched_patterns) -> FileCollection
{
    FO_TRACE_ZONE(Baking);

    string config_root {strex(fs::resolve_path(res_pack.ConfigDir.empty() ? string_view {"."} : string_view {res_pack.ConfigDir})).normalize_path_slashes().str()};

    if (!config_root.ends_with('/')) {
        config_root += '/';
    }

    vector<FileHeader> kept_files {};
    kept_files.reserve(files.GetFilesCount());

    for (const FileHeader& file : files) {
        if (patterns.empty() || !file.GetDataSource()->IsDiskDir()) {
            kept_files.emplace_back(file.Copy());
            continue;
        }

        string disk_path {strex(file.GetDiskPath()).normalize_path_slashes().str()};
        string_view config_path {disk_path.starts_with(config_root) ? string_view {disk_path}.substr(config_root.length()) : string_view {disk_path}};
        bool excluded {false};

        for (const string& pattern : patterns) {
            if (MatchResourcePathGlob(config_path, strex(pattern).normalize_path_slashes())) {
                matched_patterns.emplace(pattern);
                excluded = true;
            }
        }

        if (excluded) {
            excluded_files.emplace_back(file.Copy());
        }
        else {
            kept_files.emplace_back(file.Copy());
        }
    }

    return FileCollection {std::move(kept_files)};
}

static auto PrepareImageDependencies(span<ImageBakingInputs> inputs, const BakingSettings& settings, bool complete_cache = true) -> shared_ptr<const ImageDependencyGraph>
{
    ImageSourceCatalog sources {};
    vector<ImageOutputCandidate> candidates {};
    unordered_map<string, ImageImport::Loader> loaders {};

    for (const auto& input : inputs) {
        sources.AddFiles(*input.Sources);

        for (const auto& baker : *input.Bakers) {
            nptr<const ImageBaker> image_baker {baker.dyn_cast<ImageBaker>()};

            if (!image_baker) {
                continue;
            }

            auto outputs {image_baker->CollectOutputCandidates(input.Pack, *input.Outputs)};
            candidates.insert(candidates.end(), std::make_move_iterator(outputs.begin()), std::make_move_iterator(outputs.end()));

            for (const auto& [extension, loader] : image_baker->GetLoaders()) {
                loaders.insert_or_assign(extension, loader);
            }
        }
    }

    auto graph {safe_alloc::make_shared<ImageDependencyGraph>(BuildImageDependencyGraph(std::move(sources), candidates, loaders, MakeImageBakingFingerprint(settings)))};

    if (complete_cache) {
        for (const auto& candidate : graph->Candidates) {
            if (graph->Consumed.contains(candidate.Source.Path)) {
                graph->Outputs.Roots[candidate.Pack].emplace_back(candidate);
            }
        }
    }

    for (auto& input : inputs) {
        for (auto& baker : *input.Bakers) {
            baker->SetImageDependencies(graph);
        }
    }

    return graph;
}

// Compound asset suffixes can name several outputs of one input. Each text language and map instead
// registers its exact role-specific path, including any dots within the name
static auto OutputResourceIdentity(string_view folded_path) -> string
{
    size_t extension {folded_path.rfind('.')};
    string_view ext {extension == string_view::npos ? string_view {} : folded_path.substr(extension + 1)};

    if (ext == ResourceExtensions::FotxtBin || ext == ResourceExtensions::FotxtBinServer || ext == ResourceExtensions::FomapBinServer || ext == ResourceExtensions::FomapBinClient) {
        return string {folded_path};
    }

    size_t dir {folded_path.rfind('/')};
    size_t pos {folded_path.find('.', dir != string_view::npos ? dir : 0)};
    return string {folded_path.substr(0, pos)};
}

void MasterBaker::BakeAllInternal()
{
    FO_TRACE_ZONE(Baking);

    time_meter backing_time {};

    logging::write("Start baking");
    VerifyNotCancelled();

    FO_VERIFY_AND_THROW(!_settings->Baking.BakeOutput.empty(), "Resource baker cannot write outputs because BakeOutput is empty", _settings->GetResourcePacks().size());

    // Checked up front: the rules apply only after every pack is baked
    ResourceSelectionRules selection_rules {MakeResourceSelectionRules()};
    VerifyResourceSelectionRules(selection_rules);

    size_t packs_total {_settings->GetResourcePacks().size()};
    ReportProgress("prepare", 0, 0, packs_total);

    _resourceUsage = safe_alloc::make_shared<ResourceUsage>();

    for (const auto& pack : _settings->GetResourcePacks()) {
        _resourceUsage->RegisterPack(pack.Name);
    }

    string usage_path {MakeOutputPath("Resources.usage.json")};
    bool usage_removed {fs::remove_file(usage_path)};
    FO_VERIFY_AND_THROW(usage_removed, "Unable to invalidate the resource usage manifest", usage_path);

    for (string_view name : {ON_DEMAND_INDEX_FILE_NAME, ON_DEMAND_DIGESTS_FILE_NAME}) {
        string on_demand_path {MakeOutputPath(name)};
        bool on_demand_removed {fs::remove_file(on_demand_path)};
        FO_VERIFY_AND_THROW(on_demand_removed, "Unable to invalidate an on-demand resource file", on_demand_path);
    }

    string build_hash_path {MakeOutputPath("Resources.build-hash")};
    string content_selection {MakeContentSelection()};
    string previous_inputs {};
    std::atomic_bool force_baking {ResolveRebuildMode(build_hash_path, content_selection, previous_inputs)};

    // Outputs of already baked packs are mounted here as they complete, so a later pack can read what an earlier
    // one produced
    FileSystem baking_output {};

    // Outlives the pack contexts, which borrow from it rather than mounting their own copy
    auto input_dirs {MountSharedInputDirs()};
    auto pack_bake_contexts {PreparePackContexts(input_dirs, baking_output, force_baking)};
    VerifyExcludedContentPatterns(pack_bake_contexts);
    AppendInputSelection(content_selection, previous_inputs, pack_bake_contexts);
    RunPackBakers(pack_bake_contexts, baking_output, force_baking);

    ReportProgress("validate", 0, packs_total, packs_total);
    VerifyExcludedContentClosure(pack_bake_contexts);
    ValidateImageEffects(pack_bake_contexts, baking_output);

    ReportProgress("finalize", 0, packs_total, packs_total);
    ExpectedOutputs expected {CollectExpectedOutputs(pack_bake_contexts)};
    ReconcileStaleCasedOutputDirs(expected);
    SweepOutdatedOutputs(expected);
    SweepOutdatedBakerCache(expected);

    // Root discovery reads the mounted map and prototype files, including any obsolete ones left on disk
    ResourceSelection selection {SelectResources(pack_bake_contexts, baking_output, selection_rules)};
    string usage_manifest {MakeResourceUsageManifest(selection, FO_BUILD_HASH, FO_BAKING_CONFIG_HASH)};

    logging::write("Time {}", backing_time.get_duration());
    logging::write("Baking complete!");

    // Written before the manifest: a published manifest promises that everything it describes is in place
    if (!selection_rules.OnDemandPacks.empty()) {
        WriteOnDemandResourceFiles(pack_bake_contexts, selection);
    }

    string temporary_usage_path {usage_path + ".tmp"};
    bool usage_written {fs::write_file(temporary_usage_path, usage_manifest)};
    FO_VERIFY_AND_THROW(usage_written, "Unable to write the resource usage manifest", temporary_usage_path);
    bool usage_published {fs::rename(temporary_usage_path, usage_path)};
    FO_VERIFY_AND_THROW(usage_published, "Unable to publish the resource usage manifest", usage_path);

    string baking_config_hash_path {MakeOutputPath("Resources.baking-config-hash")};
    bool baking_config_hash_write_ok {fs::write_file(baking_config_hash_path, FO_BAKING_CONFIG_HASH)};
    FO_VERIFY_AND_THROW(baking_config_hash_write_ok, "Unable to write the baking configuration hash file", baking_config_hash_path);

    string content_selection_path {MakeOutputPath("Resources.content-selection")};
    bool content_selection_write_ok {fs::write_file(content_selection_path, content_selection)};
    FO_VERIFY_AND_THROW(content_selection_write_ok, "Unable to write the content selection file", content_selection_path);

    bool build_hash_write_ok {fs::write_file(build_hash_path, FO_BUILD_HASH)};
    FO_VERIFY_AND_THROW(build_hash_write_ok, "Unable to write the build hash file", build_hash_path);
}

// ConfigBaker writes every profile. Selecting another profile can change a conversion without changing any config file
auto MasterBaker::MakeContentSelection() const -> string
{
    string selection {"ContentSelectionV2\n"};
    auto append_list {[&](string_view key, const vector<string>& values) {
        std::format_to(std::back_inserter(selection), "{}={}", key, values.size());

        for (const string& value : values) {
            std::format_to(std::back_inserter(selection), " {}:{}", value.size(), value);
        }

        selection += '\n';
    }};

    for (const auto& res_pack : _settings->GetResourcePacks()) {
        std::format_to(std::back_inserter(selection), "Pack={}:{} {} {} {}\n", res_pack.Name.size(), res_pack.Name, res_pack.ServerOnly, res_pack.ClientOnly, res_pack.MapperOnly);
        append_list("Bakers", res_pack.Bakers);
        append_list("InputDirs", res_pack.InputDirs);
        append_list("InputFiles", res_pack.InputFiles);
        append_list("Include", res_pack.IncludePatterns);
        append_list("Exclude", res_pack.ExcludePatterns);
    }

    const auto& baking {_settings->Baking};
    append_list("ExcludeContent", baking.ExcludeContent);
    append_list("RawCopyFileExtensions", baking.RawCopyFileExtensions);
    append_list("ProtoFileExtensions", baking.ProtoFileExtensions);
    append_list("BakeLanguages", baking.BakeLanguages);
    append_list("ProtoTextPacks", baking.ProtoTextPacks);
    append_list("ClientTextCollections", baking.ClientTextCollections);
    std::format_to(std::back_inserter(selection), "AllowRepeatedProtoParents={}\nAudioVorbisQuality={}\nDirect3DLevel9Shaders={}\n", baking.AllowRepeatedProtoParents, baking.AudioVorbisQuality, baking.Direct3DLevel9Shaders);
#if FO_ENABLE_3D
    std::format_to(std::back_inserter(selection), "ModelBounds={} {} {}\n", baking.PreciseModelBounds, baking.ModelAttachmentMinExtent, baking.ModelAttachmentMaxExtent);
    std::format_to(std::back_inserter(selection), "PreviewAnimation={} {}\n", static_cast<int32_t>(_settings->Animation.PreviewStateAnim), static_cast<int32_t>(_settings->Animation.PreviewActionAnim));
#endif

    return selection;
}

// Maximum write times cannot see a deletion, an older file added to an aggregate, or a switch to another provider
void MasterBaker::AppendInputSelection(string& selection, string_view previous_inputs, vector<unique_ptr<PackBakeContext>>& contexts) const
{
    FO_TRACE_ZONE(Baking);

    string excluded {};

    for (const auto& [name, path] : _excludedContent->Files) {
        std::format_to(std::back_inserter(excluded), "F{}:{}{}:{}", name.size(), name, path.size(), path);
    }
    for (const auto& [key, path] : _excludedContent->Protos) {
        std::format_to(std::back_inserter(excluded), "P{}:{}{}:{}{}:{}", key.first.size(), key.first, key.second.size(), key.second, path.size(), path);
    }

    for (auto& context : contexts) {
        auto has_baker {[&](string_view name) { return std::ranges::any_of(context->Bakers, [name](const auto& baker) { return baker->GetName() == name; }); }};
        bool text {has_baker(TextBaker::NAME) || has_baker(ProtoTextBaker::NAME)};
        bool scripts {has_baker(MetadataBaker::NAME)};
#if FO_MANAGED_SCRIPTING
        scripts = scripts || has_baker(ManagedScriptBaker::NAME);
#endif
#if FO_ANGELSCRIPT_SCRIPTING
        scripts = scripts || has_baker(AngelScriptBaker::NAME);
#endif

        if (!text && !scripts && !has_baker(ProtoBaker::NAME) && !has_baker(MapBaker::NAME)) {
            continue;
        }

        vector<pair<string_view, string_view>> names {};
        names.reserve(context->FilteredFiles.GetFilesCount());

        for (const FileHeader& file : context->FilteredFiles) {
            names.emplace_back(file.GetDataSource()->GetPackName(), file.GetPath());
        }

        std::ranges::sort(names);
        string inputs {};

        for (const auto& [source, path] : names) {
            std::format_to(std::back_inserter(inputs), "{}:{}{}:{}", source.size(), source, path.size(), path);
        }

        // Text filters see excluded names from every pack, not only the pack supplying the text
        if (text) {
            inputs += excluded;
        }

        string record {strex("Inputs={}:{} {:016x}\n", context->PackName.size(), context->PackName, fs::hash_data(make_const_span(inputs))).str()};
        selection += record;

        if (!_report->IsFullRebuild() && !previous_inputs.starts_with(record)) {
            logging::write("Recheck {} because its input set changed", context->PackName);
            context->InputsChanged = true;
        }

        previous_inputs.remove_prefix(std::min(previous_inputs.size(), record.size()));
    }
}

auto MasterBaker::MakeResourceSelectionRules() const -> ResourceSelectionRules
{
    ResourceSelectionRules rules {};
    rules.FilterResources = _settings->Baking.FilterResources;
    rules.OnDemandPacks = _settings->Baking.OnDemandPacks;
    rules.OnDemandReferences = _settings->Baking.OnDemandReferences;
    rules.OnDemandOwners = _settings->Baking.OnDemandOwners;

    for (const string& name : rules.OnDemandPacks) {
        const auto& packs {_settings->GetResourcePacks()};
        auto pack {std::ranges::find_if(packs, [&](const ResourcePackInfo& info) { return info.Name == name; })};
        FO_VERIFY_AND_THROW(pack != packs.end(), "On-demand pack is not a resource pack of this project", name);
        FO_VERIFY_AND_THROW(!pack->ServerOnly && !pack->MapperOnly && pack->Name != "Embedded", "On-demand pack is not installed on clients", name);
    }

    return rules;
}

auto MasterBaker::MakeOutputPath(string_view path) const -> string
{
    return strex(_settings->Baking.BakeOutput).combine_path(path);
}

// Decides whether this run reuses the existing output or starts from scratch. The build hash is deleted up front
// and rewritten only on success, so an aborted run cannot leave a half-written tree looking like a complete base
auto MasterBaker::ResolveRebuildMode(string_view build_hash_path, string_view selection, string& previous_inputs) -> bool
{
    FO_TRACE_ZONE(Baking);

    auto prev_build_hash {fs::read_file(build_hash_path)};
    string baking_config_hash_path {MakeOutputPath("Resources.baking-config-hash")};
    auto prev_baking_config_hash {fs::read_file(baking_config_hash_path)};
    bool baking_config_hash_deleted {fs::remove_file(baking_config_hash_path)};
    FO_VERIFY_AND_THROW(baking_config_hash_deleted, "Unable to delete the previous baking configuration hash file", baking_config_hash_path);

    string content_selection_path {MakeOutputPath("Resources.content-selection")};
    auto prev_content_selection {fs::read_file(content_selection_path)};
    bool content_selection_deleted {fs::remove_file(content_selection_path)};
    FO_VERIFY_AND_THROW(content_selection_deleted, "Unable to delete the previous content selection file", content_selection_path);

    bool build_hash_deleted {fs::remove_file(build_hash_path)};
    FO_VERIFY_AND_THROW(build_hash_deleted, "Unable to delete the previous build hash file", build_hash_path);

    bool force_baking {false};
    string rebuild_reason {"incremental"};

    if (_settings->Baking.ForceBaking) {
        logging::write("Force rebuild all resources");
        force_baking = true;
        rebuild_reason = "requested";
    }
    else if (prev_build_hash.has_value() && prev_build_hash.value() != FO_BUILD_HASH) {
        logging::write("Force rebuild all resources due to build hash changed");
        force_baking = true;
        rebuild_reason = "build_hash_changed";
    }
    else if (!prev_baking_config_hash.has_value() || prev_baking_config_hash.value() != FO_BAKING_CONFIG_HASH) {
        logging::write("Force rebuild all resources due to baking configuration changed");
        force_baking = true;
        rebuild_reason = "baking_config_changed";
    }
    // Another profile feeds the packs another input set, which output timestamps alone cannot detect
    else if (!prev_content_selection.has_value() || !prev_content_selection->starts_with(selection)) {
        logging::write("Force rebuild all resources due to content selection changed");
        force_baking = true;
        rebuild_reason = "content_selection_changed";
    }
    else {
        previous_inputs = prev_content_selection->substr(selection.size());
    }

    if (force_baking) {
        bool delete_output_ok {fs::remove_dir_tree(_settings->Baking.BakeOutput)};
        FO_VERIFY_AND_THROW(delete_output_ok, "Unable to delete baking output dir");
    }

    // A missing build hash also marks an incomplete run; configuration invalidation above discards its stale outputs
    if (!prev_build_hash.has_value()) {
        force_baking = true;

        if (rebuild_reason == "incremental" || rebuild_reason == "baking_config_changed") {
            rebuild_reason = "missing_build_hash";
        }
    }

    _report->SetRebuildMode(force_baking, rebuild_reason);

    bool make_output_ok {fs::create_directories(_settings->Baking.BakeOutput)};
    FO_VERIFY_AND_THROW(make_output_ok, "Unable to recreate baking output dir");

    return force_baking;
}

// One mount per distinct input dir: a dozen packs may share one art tree, and a private mount per pack walked
// it a dozen times. Done here, not on demand, because mounting walks the tree while packs prepare concurrently
auto MasterBaker::MountSharedInputDirs() const -> unordered_map<string, unique_ptr<DataSource>>
{
    FO_TRACE_ZONE(Baking);

    unordered_map<string, unique_ptr<DataSource>> input_dirs {};

    for (const auto& res_pack : _settings->GetResourcePacks()) {
        for (const auto& input_dir : res_pack.InputDirs) {
            if (!input_dirs.contains(input_dir)) {
                input_dirs.emplace(input_dir, DataSource::MountDir(input_dir, true, false, false));
            }
        }
    }

    return input_dirs;
}

auto MasterBaker::PreparePackContexts(unordered_map<string, unique_ptr<DataSource>>& input_dirs, FileSystem& baking_output, std::atomic_bool& force_baking) -> vector<unique_ptr<PackBakeContext>>
{
    FO_TRACE_ZONE(Baking);

    const auto& res_packs {_settings->GetResourcePacks()};
    async_launch_mode async_mode {_settings->Baking.SingleThreadBaking ? launch_deferred_only : launch_async_and_deferred};

    vector<std::future<unique_ptr<PackBakeContext>>> prepare_res_bakings {};

    for (const auto& res_pack : res_packs) {
        auto res_pack_ptr {make_ptr(&res_pack)};
        string output_path {MakeOutputPath(res_pack.Name)};
        prepare_res_bakings.emplace_back(run_async(async_mode, strex("PreparePack-{}", res_pack_ptr->Name), [this, res_pack_ptr, output_path, &input_dirs, &baking_output, &force_baking]() FO_DEFERRED { return PreparePackContext(*res_pack_ptr, input_dirs, output_path, baking_output, force_baking); }));
    }

    vector<unique_ptr<PackBakeContext>> pack_bake_contexts {};
    string first_prepare_error {};
    size_t errors {0};

    for (auto& prepare_res_baking : prepare_res_bakings) {
        try {
            auto pack_bake_context {prepare_res_baking.get()};
            pack_bake_contexts.emplace_back(std::move(pack_bake_context));
        }
        catch (const std::exception& ex) {
            logging::write("Resource pack prepare for baking error: {}", ex.what());

            if (first_prepare_error.empty()) {
                first_prepare_error = ex.what();
            }

            errors++;
        }
        catch (...) {
            FO_UNKNOWN_EXCEPTION();
        }
    }

    if (errors != 0) {
        throw ResourceBakingException("Resource pack preparation failed", first_prepare_error, errors);
    }

    vector<ImageBakingInputs> image_inputs {};
    image_inputs.reserve(pack_bake_contexts.size());

    for (auto& context : pack_bake_contexts) {
        image_inputs.push_back({context->PackName, &context->AllInputFiles, &context->FilteredFiles, &context->Bakers});
    }

    auto image_dependencies {PrepareImageDependencies(image_inputs, *_settings, true)};

    for (auto& context : pack_bake_contexts) {
        context->ImageDependencies = image_dependencies;
    }

    // Texts may name content of another pack, so every baker sees what the whole bake leaves out
    auto excluded_content {safe_alloc::make_shared<ExcludedContent>()};

    for (const auto& context : pack_bake_contexts) {
        CollectExcludedContent(*excluded_content, context->PackName, context->ExcludedFiles, _settings->Baking.ProtoFileExtensions);
    }

    _excludedContent = excluded_content;

    for (auto& context : pack_bake_contexts) {
        for (auto& baker : context->Bakers) {
            baker->SetExcludedContent(_excludedContent);
        }
    }

    return pack_bake_contexts;
}

auto MasterBaker::PreparePackContext(const ResourcePackInfo& res_pack, unordered_map<string, unique_ptr<DataSource>>& input_dirs, const string& output_dir, FileSystem& baking_output, std::atomic_bool& force_baking) -> unique_ptr<PackBakeContext>
{
    FO_TRACE_ZONE(Baking);

    auto pack_bake_context {safe_alloc::make_unique<PackBakeContext>()};
    shared_ptr<BakingReport> pack_report {_report};

    pack_bake_context->PackName = res_pack.Name;
    pack_bake_context->OutputDir = output_dir;
    pack_bake_context->Report = pack_report;
    bool make_output_ok {fs::create_directories(output_dir)};
    FO_VERIFY_AND_THROW(make_output_ok, "Unable to create the resource pack output directory", output_dir);
    pack_bake_context->PackBakedFiles.AddDirSource(output_dir, true, true);

    // Read-only here, as the concurrent prepare requires; the borrow is non-const only because an owner
    // propagates const to what it owns and DataSourceRef forwards a non-const Reindex
    for (const auto& input_dir : res_pack.InputDirs) {
        auto it {input_dirs.find(input_dir)};
        FO_VERIFY_AND_THROW(it != input_dirs.end(), "Resource pack input dir was not mounted before the prepare pass", res_pack.Name, input_dir);
        pack_bake_context->InputFiles.AddCustomSource(safe_alloc::make_unique<DataSourceRef>(it->second));
    }
    for (const auto& input_file : res_pack.InputFiles) {
        string dir {strex(input_file).extract_dir().str()};
        string pack {strex(input_file).extract_file_name().erase_file_extension().str()};
        pack_bake_context->InputFiles.AddCustomSource(DataSource::MountPack(dir, pack, false));
    }

    // Excluded content reaches no baker, so no side receives any output of it
    FileCollection pack_files {pack_bake_context->InputFiles.FilterFiles(res_pack.IncludePatterns, res_pack.ExcludePatterns)};
    pack_bake_context->FilteredFiles = ExcludeProfileContent(pack_files, res_pack, _settings->Baking.ExcludeContent, pack_bake_context->ExcludedFiles, pack_bake_context->MatchedExcludePatterns);
    pack_bake_context->AllInputFiles = pack_bake_context->InputFiles.GetAllFiles();

    for (const FileHeader& file : pack_bake_context->FilteredFiles) {
        pack_report->RecordPackInput(res_pack.Name, file.GetPath(), file.GetSize());
        pack_bake_context->InputBytes += numeric_cast<uint64_t>(file.GetSize());
    }

    auto bake_checker {[context = pack_bake_context.as_ptr(), &force_baking](string_view path, uint64_t write_time) mutable -> bool {
        // ModelInfoBaker fans BakeChecker calls across PPL tasks, so the path set has
        // to be guarded; without it concurrent emplace() races on the bucket array
        {
            scoped_lock lock {context->BakedFilePathsLocker};

            context->BakedFilePaths.emplace(path);
        }

        if (!force_baking && !context->InputsChanged) {
            uint64_t file_write_time {fs::last_write_time(strex(context->OutputDir).combine_path(path))};
            return write_time > file_write_time;
        }
        else {
            return true;
        }
    }};

    auto write_data {[context = pack_bake_context.as_ptr()](string_view path, span<const uint8_t> baked_data) mutable -> BakingWriteResult {
        {
            scoped_lock lock {context->BakedFilePathsLocker};

            context->BakedOutputPaths.emplace(path);
        }

        string res_path {strex(context->OutputDir).combine_path(path).str()};

        if (!fs::compare_file_content(res_path, baked_data)) {
            bool res_file_write_ok {fs::write_file(res_path, baked_data)};
            FO_VERIFY_AND_THROW(res_file_write_ok, "Unable to write baked resource file", res_path);
            ++context->BakedFiles;
            return BakingWriteResult::Changed;
        }
        else {
            bool res_file_touch_ok {fs::touch_file(res_path)};
            FO_VERIFY_AND_THROW(res_file_touch_ok, "Unable to update the timestamp of an unchanged baked resource file", res_path);
            return BakingWriteResult::Unchanged;
        }
    }};

    pack_bake_context->Bakers = BaseBaker::SetupBakers(res_pack.Bakers, res_pack.Name, *_settings, bake_checker, write_data, &baking_output, pack_report, false, &pack_bake_context->PackBakedFiles, _resourceUsage);

    for (const auto& baker : pack_bake_context->Bakers) {
        pack_report->RecordBakerRegistration(res_pack.Name, baker->GetName(), baker->GetOrder());
    }

    pack_bake_context->BakingTime.pause();
    return pack_bake_context;
}

// A pattern that matches nothing is a misspelling or a stale entry, and either leaves content baked unnoticed
void MasterBaker::VerifyExcludedContentPatterns(const vector<unique_ptr<PackBakeContext>>& pack_bake_contexts) const
{
    FO_TRACE_ZONE(Baking);

    for (const string& pattern : _settings->Baking.ExcludeContent) {
        bool matched {std::ranges::any_of(pack_bake_contexts, [&pattern](const unique_ptr<PackBakeContext>& context) { return context->MatchedExcludePatterns.contains(pattern); })};

        if (!matched) {
            throw ResourceBakingException("Excluded content pattern matches no resource pack input file", pattern);
        }
    }
}

// Included content names other content by strings, and the server packs carry every authored string of the bake,
// so a token there that names an excluded prototype or file means the profile cut out something still in use
void MasterBaker::VerifyExcludedContentClosure(vector<unique_ptr<PackBakeContext>>& pack_bake_contexts) const
{
    FO_TRACE_ZONE(Baking);

    FO_VERIFY_AND_THROW(_excludedContent, "Excluded content is not collected before the closure check");

    unordered_map<string, string> excluded_names {};

    for (const auto& [name, source_path] : _excludedContent->Files) {
        excluded_names.emplace(name, source_path);
    }
    for (const auto& [proto, source_path] : _excludedContent->Protos) {
        excluded_names.emplace(proto.second, source_path);
    }

    if (excluded_names.empty()) {
        return;
    }

    auto is_name_char {[](char ch) { return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '.' || ch == '-' || ch == '/'; }};
    size_t violations {0};

    auto check_strings {[&](string_view output_path, data_reader& reader) {
        uint32_t count {reader.read<uint32_t>()};
        reader.verify_payload_count(count, sizeof(uint32_t));

        for (uint32_t i {0}; i < count; i++) {
            string str {reader.read_string()};
            size_t pos {0};

            while (pos < str.length()) {
                size_t end {pos};

                while (end < str.length() && is_name_char(str[end])) {
                    end++;
                }

                if (end != pos) {
                    string token {str.substr(pos, end - pos)};

                    if (auto it {excluded_names.find(token)}; it != excluded_names.end()) {
                        logging::write("Included content {} references '{}' excluded with {}", output_path, token, it->second);
                        violations++;
                    }
                }

                pos = end + 1;
            }
        }
    }};

    for (auto& context : pack_bake_contexts) {
        vector<string> output_names {};

        {
            scoped_lock lock {context->BakedFilePathsLocker};

            output_names.assign(context->BakedFilePaths.begin(), context->BakedFilePaths.end());
        }

        for (const string& output_name : output_names) {
            bool is_protos {output_name.ends_with(".fopro-bin-server")};
            bool is_map {output_name.ends_with(".fomap-bin-server")};

            if (!is_protos && !is_map) {
                continue;
            }

            string output_path {strex(context->OutputDir).combine_path(output_name).str()};
            optional<string> output_data {fs::read_file(output_path)};
            FO_VERIFY_AND_THROW(output_data.has_value(), "Unable to read a baked server pack for the excluded content check", output_path);

            vector<uint8_t> bytes {output_data->begin(), output_data->end()};
            data_reader reader {bytes};

            if (is_map) {
                MapLoader::ReadBakedFileHeader(reader, output_name);
            }

            check_strings(strex(context->PackName).combine_path(output_name).str(), reader);
        }
    }

    if (violations != 0) {
        throw ResourceBakingException("Included content references content the profile excludes", violations);
    }
}

// Bakers carry an order number and packs advance through those orders together, so a baker that depends on
// another pack's earlier-order output always finds it already written
void MasterBaker::RunPackBakers(vector<unique_ptr<PackBakeContext>>& pack_bake_contexts, FileSystem& baking_output, std::atomic_bool& force_baking)
{
    FO_TRACE_ZONE(Baking);

    async_launch_mode async_mode {_settings->Baking.SingleThreadBaking ? launch_deferred_only : launch_async_and_deferred};
    int32_t bake_order {-10};

#if FO_NATIVE_SCRIPTING
    bool native_scripts_requested {std::ranges::any_of(pack_bake_contexts, [](const auto& context) { return std::ranges::any_of(context->Bakers, [](const auto& baker) { return baker->GetName() == NativeScriptBaker::NAME; }); })};
    // Hosts the baker native script library for the rest of this bake session
    unique_nptr<BakerServerEngine> native_script_engine {};
#endif

    while (true) {
        size_t packs_done {numeric_cast<size_t>(std::ranges::count_if(pack_bake_contexts, [](auto&& context) { return context->Done; }))};
        ReportProgress("bake", bake_order, packs_done, pack_bake_contexts.size());

        vector<std::future<void>> res_bakings {};
        string first_bake_error {};
        size_t errors {0};

        for (auto& bake_context_holder : pack_bake_contexts) {
            if (!bake_context_holder->Done) {
                auto bake_context {bake_context_holder.as_ptr()};
                async_launch_mode pack_async_mode {async_mode};
#if FO_ANGELSCRIPT_SCRIPTING && defined(AS_DEBUG)
                // AS_DEBUG diagnostics use shared filenames across roles and packs
                if (std::ranges::any_of(bake_context->Bakers, [bake_order](const auto& baker) { return baker->GetOrder() == bake_order && baker->GetName() == AngelScriptBaker::NAME; })) {
                    pack_async_mode = launch_deferred_only;
                }
#endif
                res_bakings.emplace_back(run_async(pack_async_mode, strex("BakePack-{}-order{}", bake_context->PackName, bake_order), [bake_context, bake_order]() FO_DEFERRED { BakePackOrder(bake_context, bake_order); }));
            }
        }

        // The owner keeps serving its agent calls while asynchronous packs bake; deferred ones run on get
        if (_pollCallback) {
            for (auto& res_baking : res_bakings) {
                while (res_baking.wait_for(BAKE_POLL_INTERVAL) == std::future_status::timeout) {
                    _pollCallback();
                }
            }
        }

        for (auto& res_baking : res_bakings) {
            try {
                res_baking.get();
            }
            catch (const std::exception& ex) {
                logging::write("Resource pack baking error: {}", ex.what());

                if (first_bake_error.empty()) {
                    first_bake_error = ex.what();
                }

                errors++;
            }
            catch (...) {
                FO_UNKNOWN_EXCEPTION();
            }
        }

        if (errors != 0) {
            throw ResourceBakingException("Baking resource packs failed", first_bake_error, errors);
        }

        for (auto& bake_context : pack_bake_contexts) {
            if (!bake_context->OutputAdded && bake_context->FirstBake) {
                baking_output.AddDirSource(bake_context->OutputDir, true, true);
                bake_context->OutputAdded = true;
            }

            // Any produced file invalidates the incremental assumption for the orders still to come, because a
            // later baker may read what was just rewritten
            if (bake_context->BakedFiles != 0 || bake_context->RemovedOutputs) {
                force_baking = true;
            }
        }

#if FO_NATIVE_SCRIPTING
        if (native_scripts_requested && !native_script_engine && bake_order == NativeScriptBaker::ORDER) {
            // Later orders run with the baker library that was just built; the baker has no game settings
            native_script_engine = safe_alloc::make_unique<BakerServerEngine>(baking_output);
            native_script_engine->MapScriptTypes(native_script_engine);
            InitNativeScripting(native_script_engine, nullptr, baking_output, fs::make_writable_path(_settings->Common.UserWritablePath, _settings->Common.CachePath), "Baker", nullptr);
        }
#endif

        if (std::ranges::all_of(pack_bake_contexts, [](auto&& context) { return context->Done; })) {
            break;
        }

        bake_order++;
    }

#if FO_NATIVE_SCRIPTING
    FO_STRONG_ASSERT(!native_scripts_requested || native_script_engine, "Native script baker library context was not initialized during resource baking");
#endif
}

void MasterBaker::BakePackOrder(ptr<PackBakeContext> bake_context, int32_t bake_order)
{
    FO_TRACE_ZONE(Baking);

    // Removing the final source leaves no aggregate for the next order to consume. A sweep after
    // all orders would let scripts or maps read the old metadata or prototypes from the mounted pack
    auto drop_unclaimed {[&](string_view extension) {
        string name {ResourceExtensions::MakePackOutputName(bake_context->PackName, extension)};
        {
            scoped_lock lock {bake_context->BakedFilePathsLocker};

            if (bake_context->BakedFilePaths.contains(name) || bake_context->BakedOutputPaths.contains(name)) {
                return;
            }
        }

        string path {strex(bake_context->OutputDir).combine_path(name).str()};

        if (fs::exists(path)) {
            bool removed {fs::remove_file(path)};
            FO_VERIFY_AND_THROW(removed, "Unable to remove outdated baked aggregate", path);
            bake_context->RemovedOutputs = true;
            bake_context->Report->RecordOutdatedFile(strex(bake_context->PackName).combine_path(name));
        }
    }};

    for (size_t i {0}; i != bake_context->Bakers.size(); ++i) {
        auto baker {bake_context->Bakers[i].as_ptr()};

        if (baker->GetOrder() == bake_order) {
            if (!bake_context->FirstBake) {
                logging::write("Bake {}", bake_context->PackName);
                bake_context->FirstBake = true;

                bake_context->BakingTime.resume();
                bool make_res_output_ok {fs::create_directories(bake_context->OutputDir)};
                FO_VERIFY_AND_THROW(make_res_output_ok, "Unable to create the resource pack output directory", bake_context->OutputDir);
                bake_context->BakingTime.pause();
            }

            bake_context->BakingTime.resume();
            time_meter baker_time {};

            try {
                baker->BakeFiles(bake_context->FilteredFiles);

                if (baker->GetName() == MetadataBaker::NAME) {
                    drop_unclaimed(ResourceExtensions::FometaServer);
                    drop_unclaimed(ResourceExtensions::FometaClient);
                    drop_unclaimed(ResourceExtensions::FometaMapper);
                }
                if (baker->GetName() == ProtoBaker::NAME) {
                    drop_unclaimed(ResourceExtensions::FoproBinServer);
                    drop_unclaimed(ResourceExtensions::FoproBinClient);
                    drop_unclaimed(ResourceExtensions::FoproBinMapper);
                }

                bake_context->BakingTime.pause();
                bake_context->Report->RecordBakerInvocation(bake_context->PackName, baker->GetName(), baker->GetOrder(), bake_context->FilteredFiles.GetFilesCount(), bake_context->InputBytes, baker_time.get_duration(), true, {});
            }
            catch (const std::exception& ex) {
                bake_context->BakingTime.pause();
                bake_context->Report->RecordBakerInvocation(bake_context->PackName, baker->GetName(), baker->GetOrder(), bake_context->FilteredFiles.GetFilesCount(), bake_context->InputBytes, baker_time.get_duration(), false, ex.what());
                throw;
            }
            catch (...) {
                FO_UNKNOWN_EXCEPTION();
            }
        }
    }

    // Check if it's last iteration for this pack
    if (bake_context->FirstBake && !bake_context->Done) {
        auto it {std::ranges::max_element(bake_context->Bakers, {}, [](auto&& baker) { return baker->GetOrder(); })};
        FO_VERIFY_AND_THROW(it != bake_context->Bakers.end(), "Lookup failed in bake context bakers");
        int32_t max_order {(*it)->GetOrder()};

        if (bake_order == max_order) {
            logging::write("Baking of {} complete in {}, baked {} file{}", bake_context->PackName, //
                bake_context->BakingTime.get_duration(), bake_context->BakedFiles, bake_context->BakedFiles != 1 ? "s" : "");
            bake_context->Report->RecordPackDuration(bake_context->PackName, bake_context->BakingTime.get_duration());
            bake_context->Done = true;
        }
    }
}

// Effects live in other packs than the images that name them, so the check waits for every pack to finish baking
void MasterBaker::ValidateImageEffects(const vector<unique_ptr<PackBakeContext>>& contexts, const FileSystem& resources) const
{
    FO_TRACE_ZONE(Baking);

    size_t errors {0};

    for (const auto& context : contexts) {
        for (const string& error : ImageBakerFofrm::CheckEffects(context->AllInputFiles, resources)) {
            logging::write("Image effect error in pack {}: {}", context->PackName, error);
            errors++;
        }
    }

    if (errors != 0) {
        throw ResourceBakingException("Image effects do not fit sprites", errors);
    }
}

auto MasterBaker::SelectResources(const vector<unique_ptr<PackBakeContext>>& contexts, const FileSystem& resources, const ResourceSelectionRules& rules) const -> ResourceSelection
{
    FO_TRACE_ZONE(Baking);

    shared_ptr<ResourceUsage> usage {_resourceUsage};

    if (_settings->Baking.FilterResources) {
        usage->CollectReferences(resources);

        for (string_view name : {"Render.ImGuiDefaultEffect", "Render.CritterStubSpriteName", "Render.ItemStubSpriteName"}) {
            auto value {_settings->FindSettingValue(name)};

            if (value && !value->empty() && resources.IsFileExists(*value)) {
                usage->AddReference(*value, strex("Setting {}", name));
            }
        }
    }

    map<string, ptr<const PackBakeContext>> packs {};

    for (const auto& context : contexts) {
        packs.emplace(context->PackName, context);
    }

    map<string, vector<ptr<const FileSystem>>> providers {};

    for (const ResourceOutput& output : usage->GetOutputs()) {
        const auto& files {packs.at(output.Pack)->PackBakedFiles};

        if (files.IsFileExists(output.Path)) {
            providers[output.Path].emplace_back(make_ptr(&files));
        }
    }

    ResourceProviderCallback resolve {[&providers](string_view path) -> vector<ptr<const FileSystem>> {
        auto found {providers.find(string {path})};
        return found != providers.end() ? found->second : vector<ptr<const FileSystem>> {};
    }};

    return usage->Select(
        rules, [&](const ResourceOutput& output) { return packs.at(output.Pack)->PackBakedFiles.IsFileExists(output.Path); },
        [&](const ResourceOutput& output) {
            auto pack {packs.at(output.Pack)};
            auto owner {std::ranges::find_if(pack->Bakers, [&](const auto& baker) { return baker->GetName() == output.Baker; })};
            FO_VERIFY_AND_THROW(owner != pack->Bakers.end(), "Resource usage output owner is missing", output.Pack, output.Path, output.Baker);
            return (*owner)->CollectResourceDependencies(pack->AllInputFiles, output.Path, resolve);
        });
}

void MasterBaker::WriteOnDemandResourceFiles(const vector<unique_ptr<PackBakeContext>>& contexts, const ResourceSelection& selection) const
{
    FO_TRACE_ZONE(Baking);

    map<string, ptr<const PackBakeContext>> packs {};

    for (const auto& context : contexts) {
        packs.emplace(context->PackName, context);
    }

    OnDemandResourceIndex index {MakeOnDemandResourceIndex(selection, [&packs](const ResourceOutput& output) {
        File file {packs.at(output.Pack)->PackBakedFiles.ReadFile(output.Path)};
        FO_VERIFY_AND_THROW(file, "On-demand resource has no baked file", output.Pack, output.Path);
        return file.GetData();
    })};

    auto write_file {[this](string_view name, const vector<uint8_t>& data) {
        string path {MakeOutputPath(name)};
        bool written {fs::write_file(path, data)};
        FO_VERIFY_AND_THROW(written, "Unable to write an on-demand resource file", path);
    }};

    write_file(ON_DEMAND_INDEX_FILE_NAME, EncodeOnDemandResourceIndex(index));
    write_file(ON_DEMAND_DIGESTS_FILE_NAME, EncodeOnDemandResourceDigests(MakeOnDemandResourceDigests(index)));
    logging::write("Resources left for delivery on demand: {} of {}", selection.OnDemand.size(), selection.Outputs.size());
}

auto MasterBaker::CollectExpectedOutputs(vector<unique_ptr<PackBakeContext>>& pack_bake_contexts) const -> ExpectedOutputs
{
    FO_TRACE_ZONE(Baking);

    ExpectedOutputs expected {};

    for (auto& bake_context : pack_bake_contexts) {
        scoped_lock lock {bake_context->BakedFilePathsLocker};

        auto add_expected_output {[&](const string& res_name) {
            string expected_path {static_cast<string&&>(strex(bake_context->PackName).combine_path(res_name))};
            string folded_path {strex(expected_path).lower().str()};
            expected.ResourceNames.emplace(OutputResourceIdentity(folded_path));
            expected.Paths.insert_or_assign(std::move(folded_path), expected_path);
        }};

        for (const auto& res_name : bake_context->BakedFilePaths) {
            add_expected_output(res_name);
        }

        // A baker may rename its output; the written spelling must survive the stale-cased sweep
        for (const auto& output_name : bake_context->BakedOutputPaths) {
            add_expected_output(output_name);
        }

        if (bake_context->ImageDependencies) {
            const auto& graph {*bake_context->ImageDependencies};

            for (const FileHeader& source : bake_context->AllInputFiles) {
                string path {source.GetPath()};

                if (!graph.Consumed.contains(path)) {
                    continue;
                }

                expected.SuppressedImagePaths.emplace(strex(bake_context->PackName).combine_path(path).lower().str());

                if (auto resource {graph.ResourcePaths.find(path)}; resource != graph.ResourcePaths.end()) {
                    expected.SuppressedImagePaths.emplace(strex(bake_context->PackName).combine_path(resource->second).lower().str());
                }
            }
        }
    }

    return expected;
}

// Directories go stale by letter case exactly like files, and nothing else repairs them. Directories before files
// and shallowest first, so every rename lands inside a parent already spelled right
void MasterBaker::ReconcileStaleCasedOutputDirs(const ExpectedOutputs& expected)
{
    FO_TRACE_ZONE(Baking);

    set<string> expected_dirs {};

    for (const auto& expected_path : expected.Paths | std::views::values) {
        for (size_t pos {expected_path.find('/')}; pos != string::npos; pos = expected_path.find('/', pos + 1)) {
            expected_dirs.emplace(expected_path.substr(0, pos));
        }
    }

    vector<string> ordered_dirs {expected_dirs.begin(), expected_dirs.end()};

    std::ranges::sort(ordered_dirs, [](const string& lhs, const string& rhs) {
        size_t lhs_depth {numeric_cast<size_t>(std::count(lhs.begin(), lhs.end(), '/'))};
        size_t rhs_depth {numeric_cast<size_t>(std::count(rhs.begin(), rhs.end(), '/'))};
        return lhs_depth != rhs_depth ? lhs_depth < rhs_depth : lhs < rhs;
    });

    for (const string& expected_dir : ordered_dirs) {
        string parent_dir {MakeOutputPath(strex(expected_dir).extract_dir().str())};
        string expected_name {strex(expected_dir).extract_file_name().str()};

        if (!fs::is_dir(parent_dir)) {
            continue;
        }

        string stale_name {};
        bool expected_name_present {false};
        std::error_code ec {};

        for (const auto& entry : std::filesystem::directory_iterator {std::filesystem::path {fs::make_path(parent_dir)}, ec}) {
            if (!entry.is_directory()) {
                continue;
            }

            string entry_name {fs::path_to_string(entry.path().filename())};

            if (entry_name == expected_name) {
                expected_name_present = true;
                continue;
            }

            if (strvex(entry_name).compare_ignore_case(expected_name)) {
                stale_name = entry_name;
            }
        }

        if (stale_name.empty()) {
            continue;
        }

        // Both spellings listed means a case-sensitive file system kept the pre-rename leftover beside the
        // directory this run baked into, so it is dropped rather than renamed onto the live one
        if (expected_name_present) {
            bool remove_stale_ok {fs::remove_dir_tree(strex(parent_dir).combine_path(stale_name))};
            FO_VERIFY_AND_THROW(remove_stale_ok, "Unable to delete the stale-cased duplicate baked output dir", parent_dir, stale_name, expected_name);
            logging::write("Delete stale-cased duplicate dir {}, kept {}", strex(parent_dir).combine_path(stale_name), expected_dir);
            continue;
        }

        bool rename_ok {fs::rename(strex(parent_dir).combine_path(stale_name), strex(parent_dir).combine_path(expected_name))};
        FO_VERIFY_AND_THROW(rename_ok, "Unable to rename the stale-cased baked output dir", parent_dir, stale_name, expected_name);
        logging::write("Rename stale-cased dir {} to {}", strex(parent_dir).combine_path(stale_name), expected_dir);
    }
}

// Drops outputs no baker claims any more and re-spells the ones still wanted but sitting under a stale name; one
// pass because both decisions read the same directory
void MasterBaker::SweepOutdatedOutputs(const ExpectedOutputs& expected)
{
    FO_TRACE_ZONE(Baking);

    vector<pair<string, string>> stale_cased_paths {};

    // Exact spellings seen on disk. A case-sensitive file system can hold both the stale and the expected
    // spelling at once, and then the expected one is what this run just baked - see the rename loop below
    set<string> present_paths {};

    fs::iterate_dir(_settings->Baking.BakeOutput, true, [&](string_view path, size_t size, uint64_t write_time) {
        ignore_unused(size, write_time);

        present_paths.emplace(path);

        // Skip cache dir and report files
        if (path.starts_with(BAKER_CACHE_DIR) && (path.size() == BAKER_CACHE_DIR.size() || path[BAKER_CACHE_DIR.size()] == '/')) {
            return;
        }

        if (path.find('/') == string_view::npos && strex(path).lower().str().ends_with(REPORT_FILE_SUFFIX)) {
            return;
        }

        string folded_path {strex(path).lower().str()};
        bool suppressed_image {expected.SuppressedImagePaths.contains(folded_path) && !expected.Paths.contains(folded_path)};

        if (suppressed_image || expected.ResourceNames.count(OutputResourceIdentity(folded_path)) == 0) {
            bool remove_outdated_ok {fs::remove_file(MakeOutputPath(path))};
            FO_VERIFY_AND_THROW(remove_outdated_ok, "Unable to delete outdated baked resource", path);
            _report->RecordOutdatedFile(path);
            logging::write("Delete outdated file {}", path);
            return;
        }

        // Collected rather than renamed in place: renaming an entry while its directory is being iterated is
        // not defined, and the iterator could hand the same file back under its new name
        auto it {expected.Paths.find(folded_path)};

        if (it != expected.Paths.end() && it->second != path) {
            stale_cased_paths.emplace_back(string(path), it->second);
        }
    });

    for (const auto& [stale_path, expected_path] : stale_cased_paths) {
        // Both spellings listed means the leftover sits beside output this run just wrote, so renaming would
        // clobber fresh content with stale; a case-insensitive file system lists one name and takes the rename
        if (present_paths.count(expected_path) != 0) {
            bool remove_stale_ok {fs::remove_file(MakeOutputPath(stale_path))};
            FO_VERIFY_AND_THROW(remove_stale_ok, "Unable to delete the stale-cased duplicate baked resource", stale_path, expected_path);
            _report->RecordOutdatedFile(stale_path);
            logging::write("Delete stale-cased duplicate file {}, kept {}", stale_path, expected_path);
            continue;
        }

        bool rename_ok {fs::rename(MakeOutputPath(stale_path), MakeOutputPath(expected_path))};
        FO_VERIFY_AND_THROW(rename_ok, "Unable to rename the stale-cased baked resource", stale_path, expected_path);
        logging::write("Rename stale-cased file {} to {}", stale_path, expected_path);
    }
}

// Baker-private caches are keyed by the output they describe, so they go stale exactly when that output does
void MasterBaker::SweepOutdatedBakerCache(const ExpectedOutputs& expected)
{
    FO_TRACE_ZONE(Baking);

    string image_cache_dir {MakeOutputPath(strex(BAKER_CACHE_DIR).combine_path("Image").str())};

    if (fs::is_dir(image_cache_dir)) {
        fs::iterate_dir(image_cache_dir, true, [&](string_view path, size_t size, uint64_t write_time) {
            ignore_unused(size, write_time);
            constexpr string_view suffix {".deps"};

            if (path.ends_with(suffix)) {
                string output_path {strex(path.substr(0, path.size() - suffix.size())).lower().str()};

                if (!expected.Paths.contains(output_path)) {
                    string cache_path {strex(image_cache_dir).combine_path(path).str()};
                    bool removed {fs::remove_file(cache_path)};
                    FO_VERIFY_AND_THROW(removed, "Unable to delete outdated image dependency snapshot", cache_path);
                }
            }
        });
    }

    string effekseer_cache_dir {MakeOutputPath(strex(BAKER_CACHE_DIR).combine_path("Effekseer").str())};

    if (!fs::is_dir(effekseer_cache_dir)) {
        return;
    }

    constexpr string_view dependency_cache_suffix {".deps"};

    fs::iterate_dir(effekseer_cache_dir, true, [&](string_view path, size_t size, uint64_t write_time) {
        ignore_unused(size, write_time);

        if (path.ends_with(dependency_cache_suffix)) {
            string_view cached_output_path {path.substr(0, path.size() - dependency_cache_suffix.size())};

            if (expected.ResourceNames.count(OutputResourceIdentity(strex(cached_output_path).lower())) == 0) {
                (void)fs::remove_file(strex(effekseer_cache_dir).combine_path(path));
                logging::write("Delete outdated baker cache {}", path);
            }
        }
    });
}

auto BaseBaker::GetAllSidesProtoSectionNames() const -> unordered_set<string>
{
    FO_TRACE_ZONE(Baking);

    FO_VERIFY_AND_THROW(_context->GetBakedFiles(), "Baker context has no baked file registry");

    unordered_set<string> section_names {};

    auto collect_section_names {[&section_names](const EngineMetadata& meta) {
        for (const auto& [type_name, type_desc] : meta.GetEntityTypes()) {
            if (type_desc.HasProtos) {
                section_names.emplace(strex("Proto{}", type_name).str());
            }
        }

        for (const auto& type_name : meta.GetFixedTypes() | std::views::keys) {
            section_names.emplace(type_name.as_str());
        }
    }};

    collect_section_names(BakerServerEngine(*_context->GetBakedFiles()));
    collect_section_names(BakerClientEngine(*_context->GetBakedFiles()));
    collect_section_names(BakerMapperEngine(*_context->GetBakedFiles()));

    return section_names;
}

auto BaseBaker::ValidateProperties(const Properties& props, string_view context_str, nptr<const ScriptSystem> script_sys) const -> size_t
{
    struct ScriptFuncValidationRule
    {
        // Plain function pointers: every rule is a captureless check, so the table needs no wrapper
        bool (*VerifySignature)(hstring, ptr<const ScriptSystem>) {};
        bool (*VerifyAttribute)(hstring, ptr<const ScriptSystem>) {};
        string_view RequiredAttribute {};
    };

    static const unordered_map<string, ScriptFuncValidationRule> script_func_verify {
        {"ItemInit",
            ScriptFuncValidationRule {
                .VerifySignature = [](hstring func_name, ptr<const ScriptSystem> script_sys_) { return script_sys_->CheckFunc<void, ptr<BakerStub::Item>, bool>(func_name); },
            }},
        {"ItemStatic",
            ScriptFuncValidationRule {
                .VerifySignature = [](hstring func_name, ptr<const ScriptSystem> script_sys_) { return script_sys_->CheckFunc<bool, ptr<BakerStub::Critter>, ptr<BakerStub::StaticItem>, nptr<BakerStub::Item>, any_t>(func_name); },
                .VerifyAttribute = [](hstring func_name, ptr<const ScriptSystem> script_sys_) { return script_sys_->CheckFunc<bool, ptr<BakerStub::Critter>, ptr<BakerStub::StaticItem>, nptr<BakerStub::Item>, any_t>(func_name, "ItemStatic"); },
                .RequiredAttribute = "ItemStatic",
            }},
        {"ItemTrigger",
            ScriptFuncValidationRule {
                .VerifySignature = [](hstring func_name, ptr<const ScriptSystem> script_sys_) { return script_sys_->CheckFunc<void, ptr<BakerStub::Critter>, ptr<BakerStub::StaticItem>, bool, mdir>(func_name); },
                .VerifyAttribute = [](hstring func_name, ptr<const ScriptSystem> script_sys_) { return script_sys_->CheckFunc<void, ptr<BakerStub::Critter>, ptr<BakerStub::StaticItem>, bool, mdir>(func_name, "ItemTrigger"); },
                .RequiredAttribute = "ItemTrigger",
            }},
        {"CritterInit",
            ScriptFuncValidationRule {
                .VerifySignature = [](hstring func_name, ptr<const ScriptSystem> script_sys_) { return script_sys_->CheckFunc<void, ptr<BakerStub::Critter>, bool>(func_name); },
            }},
        {"MapInit",
            ScriptFuncValidationRule {
                .VerifySignature = [](hstring func_name, ptr<const ScriptSystem> script_sys_) { return script_sys_->CheckFunc<void, ptr<BakerStub::Map>, bool>(func_name); },
            }},
        {"LocationInit",
            ScriptFuncValidationRule {
                .VerifySignature = [](hstring func_name, ptr<const ScriptSystem> script_sys_) { return script_sys_->CheckFunc<void, ptr<BakerStub::Location>, bool>(func_name); },
            }},
    };

    FO_VERIFY_AND_THROW(_context->GetBakedFiles(), "Baker context has no baked file registry");

    // Resource properties that name a render effect, with the vertex layout of the pass that draws it
    static const unordered_map<string, EffectVertexInputs::Layout> effect_properties {
        {"SpriteEffect", EffectVertexInputs::Layout::Vertex2D},
    };

    size_t errors {0};

    auto registrar {props.GetRegistrar()};

    for (size_t i {1}; i < registrar->GetPropertiesCount(); i++) {
        auto prop {registrar->GetPropertyByIndexUnsafe(i)};

        if (prop->IsDisabled()) {
            continue;
        }

        if (prop->IsBaseTypeResource()) {
            if (prop->IsPlainData()) {
                auto res_name {props.GetValue<hstring>(prop)};

                if (res_name && !_context->GetBakedFiles()->IsFileExists(res_name)) {
                    logging::write("Resource {} not found for property {} in {}", res_name, prop->GetName(), context_str);
                    errors++;
                }
                else if (res_name) {
                    auto effect_property {effect_properties.find(string {prop->GetName()})};
                    string effect_error {effect_property != effect_properties.end() ? EffectVertexInputs::Check(*_context->GetBakedFiles(), res_name.as_str(), effect_property->second) : string {}};

                    if (!effect_error.empty()) {
                        logging::write("Resource {} does not fit property {} in {}: {}", res_name, prop->GetName(), context_str, effect_error);
                        errors++;
                    }
                }
            }
            else if (prop->IsArray()) {
                if (props.GetRawDataSize(prop) == 0) {
                    continue;
                }

                auto res_names {props.GetValue<vector<hstring>>(prop)};

                for (auto res_name : res_names) {
                    if (res_name && !_context->GetBakedFiles()->IsFileExists(res_name)) {
                        logging::write("Resource {} not found for property {} in {}", res_name, prop->GetName(), context_str);
                        errors++;
                    }
                }
            }
            else {
                logging::write("Resource {} can be as standalone or in array in {}", prop->GetName(), context_str);
                errors++;
            }
        }

        if (script_sys && !prop->GetBaseScriptFuncType().empty()) {
            if (prop->IsPlainData()) {
                auto func_name {props.GetValue<hstring>(prop)};

                auto rule_it {script_func_verify.find(prop->GetBaseScriptFuncType())};

                if (rule_it == script_func_verify.end()) {
                    logging::write("Invalid script func {} of type {} for property {} in {}", func_name, prop->GetBaseScriptFuncType(), prop->GetName(), context_str);
                    errors++;
                }
                else if (func_name && !rule_it->second.VerifySignature(func_name, script_sys)) {
                    logging::write("Verification failed for func {} of type {} for property {} in {}", func_name, prop->GetBaseScriptFuncType(), prop->GetName(), context_str);
                    errors++;
                }
                else if (func_name && !rule_it->second.RequiredAttribute.empty() && !rule_it->second.VerifyAttribute(func_name, script_sys)) {
                    logging::write("Function {} assigned to property {} in {} must be marked [[{}]]", func_name, prop->GetName(), context_str, rule_it->second.RequiredAttribute);
                    errors++;
                }
            }
            else {
                logging::write("Script {} must be as standalone (not in array or dict) in {}", prop->GetName(), context_str);
                errors++;
            }
        }
    }

    return errors;
}

BakerDataSource::BakerDataSource(ptr<BakingSettings> settings) :
    _settings {settings}
{
    _outputResources.AddCustomSource(safe_alloc::make_unique<DataSourceRef>(this));

    ignore_unused(Reindex());
}

auto BakerDataSource::Reindex() -> bool
{
    FO_TRACE_ZONE(Baking);

    // Prepare input resources
    auto res_packs {_settings->GetResourcePacks()};
    vector<ResourcesInputEntry> input_resources {};
    unordered_map<string, pair<size_t, uint64_t>> input_file_index {};
    auto excluded_content {safe_alloc::make_shared<ExcludedContent>()};
    input_resources.reserve(res_packs.size());

    for (const auto& res_pack : res_packs) {
        auto& res_entry {input_resources.emplace_back()};
        res_entry.Name = res_pack.Name;
        auto bake_checker {[this, res_pack_name = res_pack.Name](string_view path, uint64_t write_time) -> bool { return CheckData(res_pack_name, path, write_time); }};
        auto write_data {[this, res_pack_name = res_pack.Name](string_view path, span<const uint8_t> data) {
            WriteData(res_pack_name, path, data);
            return BakingWriteResult::Changed;
        }};

        res_entry.Bakers = BaseBaker::SetupBakers(res_pack.Bakers, res_pack.Name, *_settings, bake_checker, write_data, &_outputResources);

        // Live sources: the on-demand baker serves editors and viewers whose content is edited while the tool runs,
        // so a cached snapshot would go stale between the initial indexing and a later open
        for (const auto& dir : res_pack.InputDirs) {
            res_entry.InputDir.AddDirSource(dir, true, true);
        }
        for (const auto& path : res_pack.InputFiles) {
            string dir {strex(path).extract_dir().str()};
            string pack {strex(path).extract_file_name().erase_file_extension().str()};
            res_entry.InputDir.AddCustomSource(DataSource::MountPack(dir, pack, false));
        }

        vector<FileHeader> excluded_files {};
        unordered_set<string> matched_patterns {};
        FileCollection pack_files {res_entry.InputDir.FilterFiles(res_pack.IncludePatterns, res_pack.ExcludePatterns)};
        res_entry.InputFiles = ExcludeProfileContent(pack_files, res_pack, _settings->Baking.ExcludeContent, excluded_files, matched_patterns);
        res_entry.AllInputFiles = res_entry.InputDir.GetAllFiles();
        CollectExcludedContent(*excluded_content, res_pack.Name, excluded_files, _settings->Baking.ProtoFileExtensions);

        for (const auto& input_file : res_entry.InputFiles) {
            string index_key {strex("{}\n{}", res_entry.Name, input_file.GetPath()).str()};
            input_file_index.insert_or_assign(index_key, pair {input_file.GetSize(), input_file.GetWriteTime()});
        }
    }

    vector<ImageBakingInputs> image_inputs {};
    image_inputs.reserve(input_resources.size());

    for (auto& input : input_resources) {
        image_inputs.push_back({input.Name, &input.AllInputFiles, &input.InputFiles, &input.Bakers});
    }

    auto image_dependencies {PrepareImageDependencies(image_inputs, *_settings)};

    for (auto& input : input_resources) {
        input.ImageDependencies = image_dependencies;

        for (auto& baker : input.Bakers) {
            baker->SetExcludedContent(excluded_content);
        }

        for (const auto& output : GetRootOutputs(image_dependencies->Outputs, input.Name)) {
            string key {strex("Image\n{}\n{}\n{}", input.Name, output.ResourcePath, GetOutputFingerprint(*image_dependencies, output)).str()};
            input_file_index.emplace(std::move(key), pair<size_t, uint64_t> {0, 0});
        }
    }

    // Input resources must be published before the discovery pass runs the bakers: a baker may resolve another
    // baker's output through _outputResources, which re-enters this data source and needs the inputs to bake it
    _inputResources = std::move(input_resources);

    // Evaluate output files
    unordered_map<string, uint64_t> output_files {};
    unordered_map<string, string> output_packs {};

    unordered_map<string, uint64_t> previous_output_files {};
    unordered_map<string, string> previous_output_packs {};

    {
        scoped_lock locker {_outputFilesLocker};

        previous_output_files = _outputFiles;
        previous_output_packs = _outputPacks;
    }

    auto check_file {[&](string_view pack, string_view path, uint64_t write_time) {
        output_files.insert_or_assign(string(path), write_time);
        output_packs.insert_or_assign(string {path}, string {pack});

        // Published live so a later baker in this same pass can resolve an earlier one's output on-demand, and
        // additively so no entry is transiently missing for a concurrent reader
        {
            scoped_lock locker {_outputFilesLocker};

            _outputFiles.insert_or_assign(string(path), write_time);
            _outputPacks.insert_or_assign(string {path}, string {pack});
        }

        return false;
    }};

    auto write_file {[](string_view path, span<const uint8_t> data) -> BakingWriteResult {
        ignore_unused(path, data);
        FO_UNREACHABLE_PLACE();
    }};

    for (size_t i {0}; i < _inputResources.size(); i++) {
        const auto& res_pack {res_packs[i]};
        const auto& res_entry {_inputResources[i]};

        auto pack_checker {[&, pack = res_pack.Name](string_view path, uint64_t write_time) { return check_file(pack, path, write_time); }};
        auto bakers {BaseBaker::SetupBakers(res_pack.Bakers, res_pack.Name, *_settings, pack_checker, write_file, &_outputResources, nullptr, true)};

        for (size_t j {0}; j != bakers.size(); ++j) {
            bakers[j]->SetImageDependencies(image_dependencies);
            bakers[j]->SetExcludedContent(excluded_content);
            bakers[j]->BakeFiles(res_entry.InputFiles);
        }
    }

    bool input_files_changed {_inputFileIndex != input_file_index};
    _inputFileIndex = std::move(input_file_index);

    bool changed {input_files_changed};

    {
        scoped_lock locker {_outputFilesLocker};

        changed |= previous_output_files != output_files;
        changed |= previous_output_packs != output_packs;
        _outputFiles = std::move(output_files);
        _outputPacks = std::move(output_packs);
    }

    return changed;
}

auto BakerDataSource::MakeOutputPath(string_view res_pack_name, string_view path) const -> string
{
    return strex(_settings->Baking.BakeOutput).combine_path(res_pack_name).combine_path(path);
}

auto BakerDataSource::CheckData(string_view res_pack_name, string_view path, uint64_t write_time) -> bool
{
    string output_path {MakeOutputPath(res_pack_name, path)};

    if (write_time > fs::last_write_time(output_path)) {
        scoped_lock locker {_outputFilesLocker};

        _outputFiles.at(string(path)) = write_time;
        return true;
    }

    return false;
}

void BakerDataSource::WriteData(string_view res_pack_name, string_view path, span<const uint8_t> data)
{
    string output_path {MakeOutputPath(res_pack_name, path)};
    bool write_file_ok {fs::write_file(output_path, data)};
    FO_VERIFY_AND_THROW(write_file_ok, "Unable to write the baked output file", output_path);
}

auto BakerDataSource::ResolveFilePath(string_view path, uint64_t& write_time) const -> optional<string>
{
    FO_TRACE_ZONE(Baking);

    uint64_t input_write_time {0};
    string output_pack {};

    {
        scoped_lock locker {_outputFilesLocker};

        auto it {_outputFiles.find(path)};

        if (it == _outputFiles.end()) {
            return std::nullopt;
        }

        input_write_time = it->second;
        output_pack = _outputPacks.at(string {path});
    }

    auto accept_output_path {[&](string_view output_path, bool current_by_fingerprint) -> string {
        write_time = input_write_time;

        if (write_time == 0 && current_by_fingerprint) {
            write_time = fs::last_write_time(output_path);
        }

        FO_VERIFY_AND_THROW(write_time != 0, "Baked output file write time is not available", path, output_path);

        return string {output_path};
    }};

    auto image_is_current {[&](const ResourcesInputEntry& entry) -> optional<bool> {
        if (!entry.ImageDependencies) {
            return std::nullopt;
        }

        const auto& graph {*entry.ImageDependencies};
        const auto& roots {GetRootOutputs(graph.Outputs, entry.Name)};

        if (path == strex("{}/{}.foinfo", SPRITE_INFO_DIRECTORY, entry.Name).str()) {
            return IsImagePackInfoCurrent(*_settings, entry.Name, GetPackFingerprint(graph, entry.Name));
        }

        auto output {std::ranges::find_if(roots, [path](const ImageOutputCandidate& candidate) { return candidate.ResourcePath == path; })};

        return output != roots.end() ? optional<bool> {IsOutputCurrent(*_settings, *output, GetOutputFingerprint(graph, *output))} : std::nullopt;
    }};

    // Try find already baked
    for (size_t i {0}; i < _inputResources.size(); i++) {
        const auto& res_entry {_inputResources[_inputResources.size() - 1 - i]};

        if (res_entry.Name != output_pack) {
            continue;
        }

        string output_path {MakeOutputPath(res_entry.Name, path)};

        if (fs::exists(output_path)) {
            optional<bool> image_current {image_is_current(res_entry)};
            bool current {image_current.value_or(input_write_time <= fs::last_write_time(output_path))};

            if (!current) {
                bool delete_output_file_ok {fs::remove_file(output_path)};
                FO_VERIFY_AND_THROW(delete_output_file_ok, "Unable to delete the stale baked output file", output_path);
                break;
            }

            return accept_output_path(output_path, image_current.has_value());
        }
    }

    // Runtime baking
    for (size_t i {0}; i < _inputResources.size(); i++) {
        const auto& res_entry {_inputResources[_inputResources.size() - 1 - i]};

        if (res_entry.Name != output_pack) {
            continue;
        }

        string output_path {MakeOutputPath(res_entry.Name, path)};

        for (const auto& baker : res_entry.Bakers) {
            baker->BakeFiles(res_entry.InputFiles, path);
        }

        if (fs::exists(output_path)) {
            optional<bool> image_current {};

            {
                scoped_lock locker {_outputFilesLocker};

                input_write_time = _outputFiles.at(string(path));
                uint64_t output_write_time {fs::last_write_time(output_path)};
                image_current = image_is_current(res_entry);
                bool always_stale {input_write_time == ALWAYS_STALE_INPUT_WRITE_TIME};
                bool current {image_current.value_or(always_stale || input_write_time <= output_write_time)};
                FO_VERIFY_AND_THROW(current, "Baked output is not current for its source inputs", path, output_path, input_write_time, output_write_time);

                if (always_stale) {
                    input_write_time = output_write_time;
                    _outputFiles.at(string(path)) = output_write_time;
                }
            }

            return accept_output_path(output_path, image_current.has_value());
        }
    }

    throw ResourceBakingException("File not baked", path);
}

auto BakerDataSource::FindFile(string_view path, size_t& size, uint64_t& write_time) const -> bool
{
    auto output_path {ResolveFilePath(path, write_time)};

    if (!output_path) {
        return false;
    }

    auto output_size {fs::file_size(*output_path)};
    FO_VERIFY_AND_THROW(output_size, "Unable to query the size of the baked output file", *output_path);

    size = numeric_cast<size_t>(*output_size);
    return true;
}

auto BakerDataSource::IsFileExists(string_view path) const -> bool
{
    scoped_lock locker {_outputFilesLocker};

    return _outputFiles.contains(path);
}

auto BakerDataSource::GetFileInfo(string_view path, size_t& size, uint64_t& write_time) const -> bool
{
    return FindFile(path, size, write_time);
}

auto BakerDataSource::OpenFile(string_view path, size_t& size, uint64_t& write_time) const -> unique_del_nptr<const uint8_t>
{
    FO_TRACE_ZONE(FileSystem);

    auto output_path {ResolveFilePath(path, write_time)};

    if (!output_path) {
        return nullptr;
    }

    auto output_data {fs::read_file(*output_path)};
    FO_VERIFY_AND_THROW(output_data, "Unable to read the baked output file", *output_path);

    size = output_data->size();
    auto buf {safe_alloc::make_unique_arr<uint8_t>(size)};

    if (size != 0u) {
        memory::copy(buf, output_data->data(), size);
    }

    auto released_buf {make_ptr<const uint8_t*>(buf.release())};
    return make_unique_del_ptr(released_buf, [](ptr<const uint8_t> p) FO_DEFERRED {
        unique_arr_ptr<const uint8_t> owned_buf {p.get()};
        ignore_unused(owned_buf);
    });
}

auto BakerDataSource::GetFileNames(string_view dir, bool recursive, string_view ext) const -> vector<string>
{
    FO_TRACE_ZONE(FileSystem);

    string fixed_dir {static_cast<string&&>(strex(dir).normalize_path_slashes())};

    if (!dir.empty() && dir.back() == '/') {
        fixed_dir.resize(fixed_dir.size() - 1);
    }

    scoped_lock locker {_outputFilesLocker};

    vector<string> result {};
    result.reserve(_outputFiles.size());

    for (const auto& fpath : _outputFiles | std::views::keys) {
        if (fpath.size() <= fixed_dir.size()) {
            continue;
        }
        if (!fixed_dir.empty() && (!fpath.starts_with(fixed_dir) || fpath[fixed_dir.size()] != '/')) {
            continue;
        }
        if (!recursive && fpath.find('/', fixed_dir.size() + 1) != string_view::npos) {
            continue;
        }
        if (!ext.empty() && strex(fpath).get_file_extension() != ext) {
            continue;
        }

        result.emplace_back(fpath);
    }

    return result;
}

BakerServerEngine::BakerServerEngine(const FileSystem& resources) :
    EngineMetadata([&] { RegisterServerStubMetadata(this, &resources); })
{
    MapEngineType<BakerStub::Item>(EngineMetadata::GetBaseType("Item"));
    MapEngineType<BakerStub::StaticItem>(EngineMetadata::GetBaseType("StaticItem"));
    MapEngineType<BakerStub::Critter>(EngineMetadata::GetBaseType("Critter"));
    MapEngineType<BakerStub::Map>(EngineMetadata::GetBaseType("Map"));
    MapEngineType<BakerStub::Location>(EngineMetadata::GetBaseType("Location"));
}

BakerClientEngine::BakerClientEngine(const FileSystem& resources) :
    EngineMetadata([&] { RegisterClientStubMetadata(this, &resources); })
{
}

BakerMapperEngine::BakerMapperEngine(const FileSystem& resources) :
    EngineMetadata([&] { RegisterMapperStubMetadata(this, &resources); })
{
}

FO_END_NAMESPACE
