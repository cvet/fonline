// FOnline Engine
// SPDX-License-Identifier: MIT

#include "BakingContext.h"

#include "DataSource.h"
#include "ImageDependencyGraph.h"
#include "ResourceDefaults.h"
#include "Settings.h"
#include "TextPack.h"

FO_BEGIN_NAMESPACE

BakingContext::BakingContext(BakingContextOptions options) :
    _settings {options.Settings},
    _packName {std::move(options.PackName)},
    _bakeChecker {std::move(options.BakeChecker)},
    _writeData {std::move(options.WriteData)},
    _bakedFiles {options.BakedFiles},
    _packBakedFiles {options.PackBakedFiles},
    _forceSyncMode {options.ForceSyncMode},
    _report {std::move(options.Report)},
    _outputDiscovery {options.OutputDiscovery},
    _imageDependencies {std::move(options.ImageDependencies)},
    _usage {std::move(options.Usage)},
    _requestedBakers {std::move(options.RequestedBakers)},
    _excludedContent {safe_alloc::make_shared<ExcludedContent>()},
    _textRules {safe_alloc::make_shared<TextBakingRules>()},
    _step {std::move(options.Step)},
    _dryRun {options.DryRun}
{
}

BakingContext::BakingContext(const BakingContext& context, string_view baker_name, BakingOutputKind output_kind) :
    _settings {context._settings},
    _packName {context._packName},
    _bakeChecker {context._bakeChecker},
    _writeData {context._writeData},
    _bakedFiles {context._bakedFiles},
    _packBakedFiles {context._packBakedFiles},
    _forceSyncMode {context._forceSyncMode},
    _report {context._report},
    _bakerName {baker_name},
    _outputDiscovery {context._outputDiscovery},
    _imageDependencies {context._imageDependencies},
    _usage {context._usage},
    _outputKind {context._packName == EMBEDDED_PACK_NAME ? BakingOutputKind::Required : output_kind},
    _requestedBakers {context._requestedBakers},
    _excludedContent {context._excludedContent},
    _textRules {context._textRules},
    _step {context._step},
    _dryRun {context._dryRun}
{
    FO_VERIFY_AND_THROW(_writeData, "Baker context has no output writer");
    FO_VERIFY_AND_THROW(!_bakerName.empty(), "Baker name is empty");
}

auto BakingContext::GetSettings() const -> nptr<const BakingSettings>
{
    return _settings;
}

auto BakingContext::GetPackName() const -> const string&
{
    return _packName;
}

auto BakingContext::GetTextOutputName(string_view collection, string_view language) const -> string
{
    FO_VERIFY_AND_THROW(_settings, "Text output name requires baking settings", _packName, collection, language);

    return strex("{}.{}.{}.{}", _packName, collection, language, IsServerOnlyTextCollection(collection) ? ResourceExtensions::FotxtBinServer : ResourceExtensions::FotxtBin).str();
}

// A client pack carries only the collections the project lists; every other one stays on the server
auto BakingContext::IsServerOnlyTextCollection(string_view collection) const -> bool
{
    FO_VERIFY_AND_THROW(_settings, "Text collection side requires baking settings", _packName, collection);

    const vector<string>& client_collections {_settings->Baking.ClientTextCollections};
    return std::ranges::find(client_collections, collection) == client_collections.end();
}

auto BakingContext::GetBakedFiles() const -> nptr<const FileSystem>
{
    return _bakedFiles;
}

auto BakingContext::GetPackBakedFiles() const -> nptr<const FileSystem>
{
    return _packBakedFiles;
}

auto BakingContext::GetForceSyncMode() const -> optional<bool>
{
    return _forceSyncMode;
}

auto BakingContext::HasBakeChecker() const -> bool
{
    return !!_bakeChecker;
}

auto BakingContext::IsOutputDiscovery() const -> bool
{
    return _outputDiscovery;
}

auto BakingContext::IsDryRun() const -> bool
{
    return _dryRun;
}

auto BakingContext::IsBakingReportEnabled() const noexcept -> bool
{
    return !!_report;
}

auto BakingContext::GetImageDependencies() const -> shared_ptr<const ImageDependencyGraph>
{
    return _imageDependencies;
}

auto BakingContext::GetAsyncMode() const -> async_launch_mode
{
    return _forceSyncMode.value_or(_settings->Baking.SingleThreadBaking) ? launch_deferred_only : launch_async_and_deferred;
}

auto BakingContext::IsImageOutputOwned(string_view path) const -> bool
{
    if (!_imageDependencies) {
        return false;
    }

    if (_imageDependencies->Consumed.contains(string {path})) {
        return true;
    }

    const auto& image_outputs {GetRootOutputs(_imageDependencies->Outputs, _packName)};

    return std::ranges::any_of(image_outputs, [path](const ImageOutputCandidate& output) { return output.ResourcePath == path; });
}

auto BakingContext::IsBakerRequested(string_view baker_name) const -> bool
{
    return std::ranges::find(_requestedBakers, baker_name) != _requestedBakers.end();
}

auto BakingContext::GetExcludedContent() const -> const ExcludedContent&
{
    return *_excludedContent;
}

// Text outputs leave out the texts of excluded prototypes, so one built before an excluded file changed is stale
auto BakingContext::GetExcludedContentWriteTime() const -> uint64_t
{
    return _excludedContent->MaxWriteTime;
}

auto BakingContext::GetTextRules() const -> const TextBakingRules&
{
    return *_textRules;
}

auto BakingContext::CheckOutput(string_view path, uint64_t write_time, optional<bool> required) const -> bool
{
    if (_usage) {
        shared_ptr<ResourceUsage> usage {_usage};
        usage->RegisterOutput(_packName, path, _bakerName, _outputKind);
    }

    bool scheduled {!_bakeChecker || _bakeChecker(path, write_time)};

    if (required.has_value()) {
        scheduled = *required;
    }

    if (_report) {
        shared_ptr<BakingReport> report {_report};
        report->RecordOutputCheck(_packName, _bakerName, path, scheduled);
    }

    return scheduled;
}

auto BakingContext::WriteData(string_view path, const_span<uint8_t> data) const -> BakingWriteResult
{
    BakingWriteResult result {_writeData(path, data)};

    if (_usage) {
        shared_ptr<ResourceUsage> usage {_usage};
        usage->RegisterOutput(_packName, path, _bakerName, _outputKind);
    }

    if (_report) {
        shared_ptr<BakingReport> report {_report};
        report->RecordOutputSubmission(_packName, _bakerName, path, data.size(), result);
    }

    return result;
}

auto BakingContext::WriteTextPack(string_view collection, string_view language, TextPack& pack) const -> BakingWriteResult
{
    TextPackOutput output {.Collection = collection, .Language = language, .ServerOnly = IsServerOnlyTextCollection(collection), .Excluded = _excludedContent.as_nptr()};

    for (const auto& [filter_name, dropped] : _textRules->FilterTextPack(pack, output)) {
        if (dropped != 0) {
            AddBakingReportCounter(strex("TextFilter.{}.{}.{}", filter_name, collection, language), numeric_cast<uint64_t>(dropped));
            logging::write("Text filter {} left {} entries out of {} {}", filter_name, dropped, collection, language);
        }
    }

    return WriteData(GetTextOutputName(collection, language), pack.GetBinaryData());
}

void BakingContext::AddBakingReportCounter(string_view name, uint64_t value) const
{
    if (_report) {
        shared_ptr<BakingReport> report {_report};
        report->AddCounter(_packName, _bakerName, name, value);
    }
}

void BakingContext::AddBakingReportHistogramValue(string_view name, string_view value, uint64_t count) const
{
    if (_report) {
        shared_ptr<BakingReport> report {_report};
        report->AddHistogramValue(_packName, _bakerName, name, value, count);
    }
}

void BakingContext::ReportDiagnostic(string_view file, int32_t line, BakingDiagnosticSeverity severity, string_view code, string_view text) const
{
    // The line keeps the MSBuild form "file(line): error|warning code: text" that the batch reports parse
    FO_VERIFY_AND_THROW(!file.empty() && file.find_first_of("\r\n") == string_view::npos, "Baking diagnostic file must be one non-empty line", file);
    FO_VERIFY_AND_THROW(line >= 0, "Baking diagnostic line must not be negative", file, line);
    FO_VERIFY_AND_THROW(code.find_first_of(" \t\r\n:") == string_view::npos, "Baking diagnostic code must not contain spaces or colons", file, code);
    FO_VERIFY_AND_THROW(!text.empty() && text.find_first_of("\r\n") == string_view::npos, "Baking diagnostic text must be one non-empty line", file, line);

    bool error {severity == BakingDiagnosticSeverity::Error};

    logging::write(error ? logging::type::error : logging::type::warning, "{}({}): {} {}: {}", file, line, error ? "error" : "warning", code, text);
    AddBakingReportCounter(error ? "Diagnostics.Errors" : "Diagnostics.Warnings");
}

void BakingContext::ReportStep(string_view step) const
{
    FO_VERIFY_AND_THROW(!step.empty(), "Baking step name is empty");

    if (_step) {
        _step(step);
    }
}

void BakingContext::RecordSpriteMeshBakingSettings(const SpriteMeshBakingReportSettings& settings) const
{
    if (_report) {
        shared_ptr<BakingReport> report {_report};
        report->RecordSpriteMeshSettings(_packName, _bakerName, settings);
    }
}

void BakingContext::RecordSpriteMeshBakingFrame(const SpriteMeshBakingFrameReport& frame) const
{
    if (_report) {
        shared_ptr<BakingReport> report {_report};
        report->RecordSpriteMeshFrame(_packName, _bakerName, frame);
    }
}

void BakingContext::RecordSharedSpriteMeshBakingFrames(uint64_t count) const
{
    if (_report) {
        shared_ptr<BakingReport> report {_report};
        report->RecordSharedSpriteMeshFrames(_packName, _bakerName, count);
    }
}

void BakingContext::KeepOutput(string_view path) const
{
    if (_usage) {
        shared_ptr<ResourceUsage> usage {_usage};
        usage->RegisterOutput(_packName, path, _bakerName, BakingOutputKind::Required);
    }
}

void BakingContext::SetForceSyncMode(optional<bool> force_sync_mode)
{
    _forceSyncMode = force_sync_mode;
}

void BakingContext::SetOutputDiscovery(bool output_discovery)
{
    _outputDiscovery = output_discovery;
}

void BakingContext::SetImageDependencies(shared_ptr<const ImageDependencyGraph> graph)
{
    _imageDependencies = std::move(graph);
}

void BakingContext::SetExcludedContent(shared_ptr<const ExcludedContent> content)
{
    FO_VERIFY_AND_THROW(content, "Excluded content is missing", _packName);

    _excludedContent = std::move(content);
}

auto BakingContext::GetTextRules() -> TextBakingRules&
{
    return *_textRules;
}

FO_END_NAMESPACE
