// FOnline Engine
// SPDX-License-Identifier: MIT

#include "SpriteGeometryBaker.h"

#include "ConfigFile.h"
#include "ImageRecipe.h"
#include "SpriteGeometry.h"

FO_BEGIN_NAMESPACE

// A recipe with a box, awaiting its per-angle placement
struct SpriteGeometryWork
{
    string Path {};
    SpriteGeometryBox Box {};
    vector<int16_t> Angles {};
};

// The previous pack output is current when written for the same coverage, format and boxed descriptors; the shared baked
// files are not read, as they would bake this very index again, and descriptor content changes are left to the write time check
static auto IsSpriteGeometryIndexCurrent(const BakingContext& ctx, string_view output_path, int32_t coverage, const set<string>& boxed_paths) -> bool
{
    nptr<const FileSystem> baked_files {ctx.GetPackBakedFiles()};

    if (!baked_files || !baked_files->IsFileExists(output_path)) {
        return false;
    }

    File previous {baked_files->ReadFile(output_path)};

    if (!previous) {
        return false;
    }

    string expected_version {strex("{}", SPRITE_GEOMETRY_VERSION).str()};
    string expected_coverage {strex("{}", coverage).str()};
    ConfigFile config {string {previous.GetStr()}};
    set<string> previous_paths {};

    for (const auto& [section_name, values] : *config.GetSections()) {
        if (section_name.empty()) {
            continue;
        }

        auto version_it {values.find("GeometryVersion")};
        auto coverage_it {values.find("FootprintCoverage")};

        if (version_it == values.end() || version_it->second != expected_version || coverage_it == values.end() || coverage_it->second != expected_coverage) {
            return false;
        }

        previous_paths.emplace(section_name);
    }

    return previous_paths == boxed_paths;
}

SpriteGeometryBaker::SpriteGeometryBaker(shared_ptr<BakingContext> ctx) :
    BaseBaker(std::move(ctx), NAME, BakingOutputKind::Resource)
{
}

void SpriteGeometryBaker::BakeFiles(const FileCollection& files, string_view target_path) const
{
    FO_TRACE_ZONE(Baking);

    FO_VERIFY_AND_THROW(_context->GetSettings(), "Baker context has no baking settings");

    string output_path {strex("{}/{}.foinfo", SPRITE_GEOMETRY_DIRECTORY, _context->GetPackName()).str()};

    if (!target_path.empty() && target_path != output_path) {
        return;
    }

    int32_t coverage {_context->GetSettings()->Baking.FootprintCoverage};
    FO_VERIFY_AND_THROW(coverage >= 1 && coverage <= 100, "Baking.FootprintCoverage must be within 1..100", coverage);

    vector<ptr<const FileHeader>> descriptors {};
    uint64_t max_write_time {NO_SOURCES_INPUT_WRITE_TIME};

    for (const FileHeader& file_header : files) {
        if (strex(file_header.GetPath()).get_file_extension() == "fofrm") {
            descriptors.emplace_back(make_ptr(&file_header));
            max_write_time = std::max(max_write_time, file_header.GetWriteTime());
        }
    }

    _context->KeepOutput(output_path);

    if (_context->IsOutputDiscovery()) {
        (void)CheckOutput(output_path, max_write_time, false);
        return;
    }

    vector<SpriteGeometryWork> work {};
    set<string> boxed_paths {};

    for (const ptr<const FileHeader>& descriptor : descriptors) {
        File file {File::Load(*descriptor)};
        ImageRecipe recipe {ParseImageRecipe(file.GetPath(), file.GetStr())};

        if (!recipe.Box.has_value()) {
            continue;
        }

        SpriteGeometryWork item {.Path = string {file.GetPath()}, .Box = recipe.Box.value()};

        for (const auto& [angle, section] : recipe.AngleSections) {
            ignore_unused(section);
            item.Angles.emplace_back(angle);
        }

        boxed_paths.emplace(item.Path);
        work.emplace_back(std::move(item));
    }

    // Without a usable previous output the index is always rebuilt; otherwise the checker decides by write time
    optional<bool> required {};

    if (!IsSpriteGeometryIndexCurrent(*_context, output_path, coverage, boxed_paths)) {
        required = true;
    }

    if (!CheckOutput(output_path, max_write_time, required)) {
        return;
    }

    vector<std::future<SpriteGeometry>> tasks {};
    tasks.reserve(work.size());

    for (const SpriteGeometryWork& item : work) {
        tasks.emplace_back(run_async(GetAsyncMode(), strex("BakeSpriteGeometry-{}", item.Path).str(), [&item, coverage]() FO_DEFERRED -> SpriteGeometry {
            SpriteGeometry geometry {};
            geometry.Box = item.Box;
            geometry.FootprintCoverage = coverage;

            for (int16_t angle : item.Angles) {
                geometry.Angles.emplace_back(SpriteGeometryHelper::ComputeAngle(item.Box, angle, coverage));
            }

            return geometry;
        }));
    }

    // Every task is awaited before the failure is reported, so no placement search outlives the work list
    vector<SpriteGeometryFileEntry> entries {};
    entries.reserve(work.size());
    int32_t errors {0};
    string first_error {};
    int32_t angle_count {0};

    for (size_t index {0}; index < tasks.size(); index++) {
        try {
            SpriteGeometry geometry {tasks[index].get()};
            angle_count = checked_add(angle_count, numeric_cast<int32_t>(geometry.Angles.size()));
            entries.push_back({.SourcePath = work[index].Path, .ResourcePath = work[index].Path, .Geometry = std::move(geometry)});
        }
        catch (const std::exception& ex) {
            logging::write("Sprite geometry baking error for '{}': {}", work[index].Path, ex.what());

            if (errors == 0) {
                first_error = ex.what();
            }

            errors = checked_add(errors, int32_t {1});
        }
    }

    if (errors != 0) {
        throw SpriteGeometryBakerException("Errors during sprite geometry baking", errors, first_error);
    }

    string text {SpriteGeometryHelper::WriteFile(entries)};
    _context->WriteData(output_path, make_const_span(text));

    AddBakingReportCounter("spriteGeometries", numeric_cast<uint64_t>(entries.size()));
    AddBakingReportCounter("spriteGeometryAngles", numeric_cast<uint64_t>(angle_count));
}

FO_END_NAMESPACE
