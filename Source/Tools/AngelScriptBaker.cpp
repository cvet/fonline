// FOnline Engine
// SPDX-License-Identifier: MIT

#include "AngelScriptBaker.h"

#include "BakingTaskGuard.h"

#if FO_ANGELSCRIPT_SCRIPTING

#include "AngelScriptScripting.h"
#include "Application.h"
#include "ResourceDefaults.h"

FO_BEGIN_NAMESPACE

struct ReportedMessages
{
    mutex Locker {};
    unordered_set<string> Messages FO_TSA_GUARDED_BY(Locker) {};
};

AngelScriptBaker::AngelScriptBaker(shared_ptr<BakingContext> ctx) :
    BaseBaker(std::move(ctx), NAME)
{
}

AngelScriptBaker::~AngelScriptBaker()
{
}

void AngelScriptBaker::BakeFiles(const FileCollection& files, string_view target_path) const
{
    FO_TRACE_ZONE(Baking);

    if (!target_path.empty() && !strex(target_path).get_file_extension().starts_with(ResourcePrefixes::Fos)) {
        return;
    }

    // Collect files
    vector<File> filtered_files {};
    uint64_t max_write_time {0};

    for (const auto& file_header : files) {
        string ext {static_cast<string&&>(strex(file_header.GetPath()).get_file_extension())};

        if (ext != ResourceExtensions::Fos) {
            continue;
        }

        max_write_time = std::max(max_write_time, file_header.GetWriteTime());
        filtered_files.emplace_back(File::Load(file_header));
    }

    if (filtered_files.empty()) {
        return;
    }

    bool bake_server {!_context->HasBakeChecker() || _context->CheckOutput(ResourceExtensions::MakePackOutputName(_context->GetPackName(), ResourceExtensions::FosBinServer), max_write_time)};
    bool bake_client {!_context->HasBakeChecker() || _context->CheckOutput(ResourceExtensions::MakePackOutputName(_context->GetPackName(), ResourceExtensions::FosBinClient), max_write_time)};
    bool bake_mapper {!_context->HasBakeChecker() || _context->CheckOutput(ResourceExtensions::MakePackOutputName(_context->GetPackName(), ResourceExtensions::FosBinMapper), max_write_time)};

    if (!bake_server && !bake_client && !bake_mapper) {
        return;
    }

#if defined(AS_DEBUG)
    async_launch_mode script_compile_mode {launch_deferred_only};
#else
    async_launch_mode script_compile_mode {GetAsyncMode()};
#endif
    vector<std::future<void>> file_bakings {};
    ReportedMessages reported {};

    auto message_callback {[&](string_view message) {
        scoped_lock lock {reported.Locker};

        if (reported.Messages.contains(message)) {
            return;
        }

        reported.Messages.emplace(message);
        logging::write(message);
    }};

    BakingTaskGuard baking_tasks {file_bakings};

    if (bake_server) {
        file_bakings.emplace_back(run_async(script_compile_mode, "BakeAngelScript-Server", [&] {
            auto engine {BakerServerEngine(*_context->GetBakedFiles())};
            auto data {CompileAngelScript(&engine, *_context->GetSettings(), filtered_files, message_callback)};
            _context->WriteData(ResourceExtensions::MakePackOutputName(_context->GetPackName(), ResourceExtensions::FosBinServer), data);
        }));
    }
    if (bake_client) {
        file_bakings.emplace_back(run_async(script_compile_mode, "BakeAngelScript-Client", [&] {
            auto engine {BakerClientEngine(*_context->GetBakedFiles())};
            auto data {CompileAngelScript(&engine, *_context->GetSettings(), filtered_files, message_callback)};
            _context->WriteData(ResourceExtensions::MakePackOutputName(_context->GetPackName(), ResourceExtensions::FosBinClient), data);
        }));
    }
    if (bake_mapper) {
        file_bakings.emplace_back(run_async(script_compile_mode, "BakeAngelScript-Mapper", [&] {
            auto engine {BakerMapperEngine(*_context->GetBakedFiles())};
            auto data {CompileAngelScript(&engine, *_context->GetSettings(), filtered_files, message_callback)};
            _context->WriteData(ResourceExtensions::MakePackOutputName(_context->GetPackName(), ResourceExtensions::FosBinMapper), data);
        }));
    }

    size_t errors {0};

    for (auto& file_baking : file_bakings) {
        try {
            file_baking.get();
        }
        catch (const ScriptCompilerException& ex) {
            logging::write("AngelScript compile error: {}", ex.what());
            errors++;
        }
        catch (const std::exception& ex) {
            if (_context->GetForceSyncMode().value_or(false)) {
                throw;
            }

            logging::write("AngelScript error: {}", ex.what());
            errors++;
        }
    }

    if (errors != 0) {
        throw AngelScriptBakerException("Errors during scripts compilation");
    }
}

FO_END_NAMESPACE

#endif
