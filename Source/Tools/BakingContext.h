// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "BakingReport.h"
#include "ResourceUsage.h"
#include "TextBakingRules.h"

FO_BEGIN_NAMESPACE

struct BakingSettings;
class FileSystem;
struct ImageDependencyGraph;

using BakeCheckerCallback = copyable_function<bool(string_view, uint64_t)>;
using AsyncWriteDataCallback = copyable_function<BakingWriteResult(string_view, const_span<uint8_t>)>;
using BakingStepCallback = copyable_function<void(string_view)>;

enum class BakingDiagnosticSeverity : uint8_t
{
    Warning,
    Error,
};

// Pure input configuration of one baking run; the baker name is identity of a concrete
// BaseBaker instance and therefore belongs to BakingContext itself, not to the caller
struct BakingContextOptions
{
    nptr<const BakingSettings> Settings {};
    string PackName {};
    BakeCheckerCallback BakeChecker {};
    AsyncWriteDataCallback WriteData {};
    nptr<const FileSystem> BakedFiles {};
    nptr<const FileSystem> PackBakedFiles {};
    optional<bool> ForceSyncMode {};
    shared_ptr<BakingReport> Report {};
    bool OutputDiscovery {};
    shared_ptr<const ImageDependencyGraph> ImageDependencies {};
    shared_ptr<ResourceUsage> Usage {};
    vector<string> RequestedBakers {};
    BakingStepCallback Step {};
    bool DryRun {}; // For tests: a baker that builds with an external tool writes a text marker instead
};

class BakingContext final
{
public:
    explicit BakingContext(BakingContextOptions options);

    // Per-baker identity copy: shares the borrowed settings/files and the shared
    // report/graph owners with the source context, but carries its own baker name
    BakingContext(const BakingContext& context, string_view baker_name, BakingOutputKind output_kind = BakingOutputKind::Required);
    BakingContext(const BakingContext&) = delete;
    BakingContext(BakingContext&&) noexcept = delete;
    auto operator=(const BakingContext&) = delete;
    auto operator=(BakingContext&&) noexcept = delete;
    ~BakingContext() = default;

    [[nodiscard]] auto GetSettings() const -> nptr<const BakingSettings>;
    [[nodiscard]] auto GetPackName() const -> const string&;
    [[nodiscard]] auto GetBakedFiles() const -> nptr<const FileSystem>;
    [[nodiscard]] auto GetPackBakedFiles() const -> nptr<const FileSystem>;
    [[nodiscard]] auto GetForceSyncMode() const -> optional<bool>;
    [[nodiscard]] auto HasBakeChecker() const -> bool;
    [[nodiscard]] auto IsOutputDiscovery() const -> bool;
    [[nodiscard]] auto IsDryRun() const -> bool;
    [[nodiscard]] auto IsBakingReportEnabled() const noexcept -> bool;
    [[nodiscard]] auto GetImageDependencies() const -> shared_ptr<const ImageDependencyGraph>;
    [[nodiscard]] auto GetAsyncMode() const -> async_launch_mode;
    [[nodiscard]] auto IsImageOutputOwned(string_view path) const -> bool;
    [[nodiscard]] auto GetTextOutputName(string_view collection, string_view language) const -> string;
    [[nodiscard]] auto IsServerOnlyTextCollection(string_view collection) const -> bool;
    [[nodiscard]] auto IsBakerRequested(string_view baker_name) const -> bool;
    [[nodiscard]] auto GetExcludedContent() const -> const ExcludedContent&;
    [[nodiscard]] auto GetExcludedContentWriteTime() const -> uint64_t;
    [[nodiscard]] auto GetTextRules() const -> const TextBakingRules&;

    // The original checker runs at most once even when required overrides the answer,
    // and the report always receives exactly the final decision under this pack/baker
    auto CheckOutput(string_view path, uint64_t write_time, optional<bool> required = {}) const -> bool;
    auto WriteData(string_view path, const_span<uint8_t> data) const -> BakingWriteResult;
    // Every baked text pack is written here, so the text filters of the project see each of them
    auto WriteTextPack(string_view collection, string_view language, TextPack& pack) const -> BakingWriteResult;
    void AddBakingReportCounter(string_view name, uint64_t value = 1) const;
    void AddBakingReportHistogramValue(string_view name, string_view value, uint64_t count = 1) const;
    // Logs one compiler-style line that batch run reports turn into a diagnostic event and count; line 0 names the whole
    // file. Reporting an error does not stop the bake: the baker still throws when it cannot finish its output
    void ReportDiagnostic(string_view file, int32_t line, BakingDiagnosticSeverity severity, string_view code, string_view text) const;
    // Names the long step a baker starts, such as compiling one managed target; a batch application that runs a single
    // baker shows it as its progress, a context without a step receiver ignores it
    void ReportStep(string_view step) const;
    void RecordSpriteMeshBakingSettings(const SpriteMeshBakingReportSettings& settings) const;
    void RecordSpriteMeshBakingFrame(const SpriteMeshBakingFrameReport& frame) const;
    void RecordSharedSpriteMeshBakingFrames(uint64_t count) const;

    void KeepOutput(string_view path) const;

    void SetForceSyncMode(optional<bool> force_sync_mode);
    void SetOutputDiscovery(bool output_discovery);
    void SetImageDependencies(shared_ptr<const ImageDependencyGraph> graph);
    void SetExcludedContent(shared_ptr<const ExcludedContent> content);
    // The project registers its rules here; every baker of the pack shares them
    auto GetTextRules() -> TextBakingRules&;

private:
    nptr<const BakingSettings> _settings {};
    string _packName {};
    BakeCheckerCallback _bakeChecker {};
    AsyncWriteDataCallback _writeData {};
    nptr<const FileSystem> _bakedFiles {};
    nptr<const FileSystem> _packBakedFiles {};
    optional<bool> _forceSyncMode {};
    shared_ptr<BakingReport> _report {};
    string _bakerName {};
    bool _outputDiscovery {};
    shared_ptr<const ImageDependencyGraph> _imageDependencies {};
    shared_ptr<ResourceUsage> _usage {};
    BakingOutputKind _outputKind {};
    vector<string> _requestedBakers {};
    shared_ptr<const ExcludedContent> _excludedContent {};
    // One set of rules for every baker of the pack: the bakers copy the context before the project hook adds them
    shared_ptr<TextBakingRules> _textRules {};
    BakingStepCallback _step {};
    bool _dryRun {};
};

FO_END_NAMESPACE
