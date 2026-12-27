// FOnline Engine
// SPDX-License-Identifier: MIT

#include "NativeScripting.h"

#if FO_NATIVE_SCRIPTING

#include "DiskSpace.h"
#include "NativeScriptBackend.h"
#include "NativeScriptManifest.h"

FO_BEGIN_NAMESPACE

static auto FindNativeScriptLibrary(const FileSystem& resources, string_view role) -> optional<File>;
static auto RestoreNativeScriptLibrary(const File& library, string_view cache_dir) -> string;
static auto LoadNativeScriptLibrary(const string& library_path) -> ptr<const FONativeScriptModuleInfo>;

void InitNativeScripting(ptr<EngineMetadata> meta, nptr<GlobalSettings> settings, const FileSystem& resources, string_view cache_dir, string_view role, FONativeScriptGetModuleInfoFunc linked_entry)
{
    FO_TRACE_ZONE(Script);

    nptr<ScriptSystem> script_sys {meta.dyn_cast<ScriptSystem>()};
    FO_VERIFY_AND_THROW(script_sys, "Native scripting needs a script system", role);

    bool library_required {meta->HasNativeScriptLibrary(role)};
    // A previous bake may have left a linked or packaged library behind. Only the baker has no role marker
    if (!library_required && role != "Baker") {
        logging::write("Native scripting: no {} library baked", role);
        return;
    }

    nptr<const FONativeScriptModuleInfo> module_info {};
    string origin {};

    if (linked_entry != nullptr) {
        module_info = linked_entry();
        origin = strex("statically linked {} library", role).str();
    }
    else if (GetNativeScriptHostTarget().empty()) {
        // Nothing loads dynamically here, so only the executable itself could have carried the library
        if (library_required) {
            throw ScriptSystemException("Executable is built without the native script library its resources need", role);
        }

        return;
    }
    else {
        optional<File> library {FindNativeScriptLibrary(resources, role)};

        if (!library.has_value()) {
            if (library_required) {
                throw ScriptSystemException("Native script library the resources were baked with is missing", role, GetNativeScriptHostTarget());
            }

            logging::write("Native scripting: no {} library baked", role);
            return;
        }

        string library_path {RestoreNativeScriptLibrary(*library, cache_dir)};
        module_info = LoadNativeScriptLibrary(library_path);
        origin = std::move(library_path);
    }

    FO_VERIFY_AND_THROW(module_info, "Native script library returned no module info", origin);

    auto backend {safe_alloc::make_unique<NativeScriptBackend>(meta, settings, BuildNativeScriptManifest(*meta, role))};
    ptr<NativeScriptBackend> backend_ptr {backend.get()};

    // Registered before the library starts, so whatever its initializers subscribe is torn down with the backend
    script_sys->RegisterBackend(ScriptSystemBackend::NATIVE_BACKEND_INDEX, std::move(backend));
    backend_ptr->Start(*module_info, origin);
}

auto IsNativeScriptLibraryOutdated(FONativeScriptGetModuleInfoFunc linked_entry, string_view server_metadata_version) -> bool
{
    if (linked_entry == nullptr || server_metadata_version.empty()) {
        return false;
    }

    nptr<const FONativeScriptModuleInfo> module_info {linked_entry()};
    FO_VERIFY_AND_THROW(module_info, "Statically linked native script library returned no module info");

    if (module_info->StructSize < sizeof(FONativeScriptModuleInfo) || module_info->AbiVersion != FO_NATIVE_SCRIPT_ABI_VERSION) {
        return true;
    }

    string_view metadata_version {module_info->MetadataVersion != nullptr ? string_view {module_info->MetadataVersion} : string_view {}};
    return metadata_version != server_metadata_version;
}

static auto FindNativeScriptLibrary(const FileSystem& resources, string_view role) -> optional<File>
{
    FO_TRACE_ZONE(Script);

    string resource_dir {MakeNativeScriptResourceDir(role)};
    FileCollection files {resources.FilterFiles("", resource_dir, false)};

    if (files.GetFilesCount() == 0) {
        return std::nullopt;
    }

    string_view target {GetNativeScriptHostTarget()};
    string suffix {strex(".{}.{}.{}", role, target, GetNativeScriptLibraryExtension(target)).str()};
    vector<string> available {};
    optional<File> found {};

    for (const FileHeader& file : files) {
        available.emplace_back(file.GetPath());

        if (file.GetPath().ends_with(suffix)) {
            FO_VERIFY_AND_THROW(!found.has_value(), "More than one native script library for this role", role, found->GetPath(), file.GetPath());
            found = File::Load(file);
        }
    }

    if (!found.has_value()) {
        throw ScriptSystemException("Native script library is not built for this target", role, target, strex(", ").join(available));
    }

    return found;
}

static auto RestoreNativeScriptLibrary(const File& library, string_view cache_dir) -> string
{
    FO_TRACE_ZONE(Script);

    // A loaded library stays locked on some platforms, so the process loads a private copy named by its content and
    // a running server or client never blocks the next bake
    const_span<uint8_t> data {library.GetDataSpan()};
    uint64_t content_hash {hashing::detail::hash_bytes(data.data(), data.size())};
    auto library_dir {std::filesystem::path {fs::make_path(cache_dir)} / "NativeScripts" / fs::make_path(strex("{:016x}", content_hash).str())};
    auto library_path {library_dir / fs::make_path(strex(library.GetPath()).extract_file_name().str())};
    string library_path_str {fs::path_to_string(library_path)};

    if (!fs::create_directories(fs::path_to_string(library_dir))) {
        ThrowIfDiskWriteLackedSpace(fs::path_to_string(library_dir), data.size());
        throw ScriptSystemException("Can't create native script library cache directory", fs::path_to_string(library_dir));
    }

    if (!fs::compare_file_content(library_path_str, data) && !fs::write_file(library_path_str, data)) {
        ThrowIfDiskWriteLackedSpace(fs::path_to_string(library_dir), data.size());
        throw ScriptSystemException("Can't restore native script library from resources", library.GetPath(), library_path_str);
    }

    return library_path_str;
}

static auto LoadNativeScriptLibrary(const string& library_path) -> ptr<const FONativeScriptModuleInfo>
{
    FO_TRACE_ZONE(Script);

    // Never unloaded: callback records the engine still holds release their contexts through library code
    nptr<void> module {platform::load_module(library_path)};

    if (!module) {
        throw ScriptSystemException("Can't load native script library", library_path, platform::get_last_module_error());
    }

    auto get_module_info {platform::get_func_addr<FONativeScriptGetModuleInfoFunc>(module, FO_NATIVE_SCRIPT_ENTRY_NAME)};

    if (get_module_info == nullptr) {
        throw ScriptSystemException("Native script library has no entry point", library_path, FO_NATIVE_SCRIPT_ENTRY_NAME, platform::get_last_module_error());
    }

    nptr<const FONativeScriptModuleInfo> module_info {get_module_info()};
    FO_VERIFY_AND_THROW(module_info, "Native script library returned no module info", library_path);
    return module_info.as_ptr();
}

FO_END_NAMESPACE

#endif
