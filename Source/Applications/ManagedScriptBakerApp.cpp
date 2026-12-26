// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#if FO_MANAGED_SCRIPTING

#include "Application.h"
#include "Baker.h"
#include "BatchAppAgent.h"
#include "FileSystem.h"
#include "ManagedScriptBaker.h"
#include "MetadataBaker.h"
#include "ScriptSystem.h"
#include "Settings.h"

FO_USING_NAMESPACE();

#if !FO_TESTING_APP
int main(int argc, char** argv)
#else
[[maybe_unused]] static auto ManagedScriptBakerApp(CommandLineArgs args) -> int
#endif
{
#if !FO_TESTING_APP
    ProgramArgs program_args {numeric_cast<int32_t>(argc), argv};
    CommandLineArgs args {program_args.GetArgs()};
#endif

    try {
        InitApp(args, AppInitFlags::DisableLogTags);

        // exit_app runs no destructors, so every exit below finishes the agent report first
        BatchAppAgent agent {&GetApp()->Settings, "ManagedScriptBaker", false};

        string_view bake_output {GetApp()->Settings.Baking.BakeOutput};
        const_span<ResourcePackInfo> res_packs {GetApp()->Settings.GetResourcePacks()};
        auto output_lock {MasterBaker::LockOutput(bake_output)};

        // Even a failed compilation may publish metadata or one role. Only a complete bake can certify the tree
        if (std::ranges::any_of(res_packs, [](const ResourcePackInfo& pack) { return vec_exists(pack.Bakers, MetadataBaker::NAME) || vec_exists(pack.Bakers, ManagedScriptBaker::NAME); })) {
            for (string_view marker : {"Resources.build-hash", "Resources.usage.json"}) {
                string path {strex(bake_output).combine_path(marker).str()};
                bool removed {fs::remove_file(path)};
                FO_VERIFY_AND_THROW(removed, "Unable to invalidate the previous bake", path);
            }
        }

        auto write_output {[bake_output](string_view pack_name, string_view path, const_span<uint8_t> data) {
            string output_path {strex(bake_output).combine_path(pack_name).combine_path(path).str()};
            bool written {fs::write_file(output_path, data)};
            FO_VERIFY_AND_THROW(written, "Failed to write managed bake output", output_path, pack_name, path, data.size());
            return BakingWriteResult::Changed;
        }};

        // The report shows the current stage and pack as baker.progress, the same way the Baker publishes its own
        MasterBakerProgress progress {};

        logging::write("Prepare metadata");
        FileSystem metadata_files {};
        progress.PacksTotal = numeric_cast<size_t>(std::ranges::count_if(res_packs, [](const ResourcePackInfo& res_pack) { return vec_exists(res_pack.Bakers, MetadataBaker::NAME); }));

        for (const auto& res_pack : res_packs) {
            if (!vec_exists(res_pack.Bakers, MetadataBaker::NAME)) {
                continue;
            }

            FileSystem res_files {};

            for (const auto& dir : res_pack.InputDirs) {
                res_files.AddDirSource(dir, true);
            }

            auto write_file {[&](string_view path, const_span<uint8_t> data) FO_DEFERRED { return write_output(res_pack.Name, path, data); }};

            auto settings_ptr {make_nptr(&GetApp()->Settings)};
            auto baking_ctx {safe_alloc::make_shared<BakingContext>(BakingContextOptions {.Settings = settings_ptr, .PackName = res_pack.Name, .WriteData = write_file, .ForceSyncMode = true})};
            auto metadata_baker {MetadataBaker(std::move(baking_ctx))};

            progress.Stage = "metadata";
            progress.Order = metadata_baker.GetOrder();
            agent.ReportProgress(progress);

            try {
                metadata_baker.BakeFiles(res_files.FilterFiles(res_pack.IncludePatterns, res_pack.ExcludePatterns), "");
                metadata_files.AddDirSource(strex(GetApp()->Settings.Baking.BakeOutput).combine_path(res_pack.Name), false);
                progress.PacksDone++;
            }
            catch (const MetadataBakerException& ex) {
                const_span<string> params {ex.params()};

                if (params.size() >= 2 && !params.front().empty()) {
                    logging::write("{}", strex("{}({},{}): {} : {}", params[0], strex(params[1]).to_int64(), 0, "error", ex.message()));
                }
                else {
                    logging::write("{}", ex.what());
                }

                logging::write("Metadata preparing failed!");
                agent.Finish(false, ex.what());
                exit_app(false);
            }
            catch (const std::exception& ex) {
                logging::write("{}", ex.what());
                logging::write("Metadata preparing failed!");
                agent.Finish(false, ex.what());
                exit_app(false);
            }
        }

        logging::write("Generate and bake Managed scripts");
        progress.PacksDone = 0;
        progress.PacksTotal = numeric_cast<size_t>(std::ranges::count_if(res_packs, [](const ResourcePackInfo& res_pack) { return vec_exists(res_pack.Bakers, ManagedScriptBaker::NAME); }));

        for (const auto& res_pack : res_packs) {
            if (!vec_exists(res_pack.Bakers, ManagedScriptBaker::NAME)) {
                continue;
            }

            FileSystem res_files {};

            for (const auto& dir : res_pack.InputDirs) {
                res_files.AddDirSource(dir, true);
            }

            auto write_file {[&](string_view path, const_span<uint8_t> data) FO_DEFERRED { return write_output(res_pack.Name, path, data); }};

            auto settings_ptr {make_nptr(&GetApp()->Settings)};
            auto metadata_files_ptr {make_nptr(&metadata_files)};
            // Compiling a target takes minutes, so each one is a stage of its own
            auto report_step {[&agent, &progress](string_view step) {
                progress.Stage = step;
                agent.ReportProgress(progress);
            }};

            auto baking_ctx {safe_alloc::make_shared<BakingContext>(BakingContextOptions {.Settings = settings_ptr, .PackName = res_pack.Name, .WriteData = write_file, .BakedFiles = metadata_files_ptr, .ForceSyncMode = true, .Step = report_step})};
            auto managed_baker {ManagedScriptBaker(std::move(baking_ctx))};

            progress.Stage = "scripts";
            progress.Order = managed_baker.GetOrder();
            agent.ReportProgress(progress);

            try {
                managed_baker.BakeFiles(res_files.FilterFiles(res_pack.IncludePatterns, res_pack.ExcludePatterns), "");
                progress.PacksDone++;
            }
            catch (const ManagedScriptBakerException& ex) {
                logging::write("{}", ex.what());
                logging::write("Managed scripts generation failed!");
                agent.Finish(false, ex.what());
                exit_app(false);
            }
            catch (const std::exception& ex) {
                logging::write("{}", ex.what());
                logging::write("Managed scripts generation failed!");
                agent.Finish(false, ex.what());
                exit_app(false);
            }
        }

        logging::write("Managed scripts generation succeeded!");
        agent.Finish(true, {});
        exit_app(true);
    }
    catch (const std::exception& ex) {
        exceptions::report_and_exit(ex);
    }
    catch (...) {
        FO_UNKNOWN_EXCEPTION();
    }
}

#endif
